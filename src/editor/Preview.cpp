#include "Preview.h"
#include "../project/Import.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>

namespace studio
{
namespace
{
// Lives entirely on the render thread, including destruction of the CUDA context.
struct Renderer
{
    std::unique_ptr<rt::TraceSession> session;
    uint64_t document{};
    std::shared_ptr<const rt::EnvironmentMap> environment;
    float intensity{};

    rt::Frame Render(const rt::ScenePacket& packet, const rt::View& view,
                     const std::shared_ptr<const rt::EnvironmentMap>& sky, const rt::RenderSettings& options,
                     uint64_t identity, Changes dirty, std::stop_token stop, uint64_t output)
    {
        const auto path = rt::MakePathSettings(view, options);
        if (identity != document)
            session.reset();
        if (!session || environment != sky || intensity != options.intensity)
        {
            rt::EnvironmentMap scaled;
            if (options.intensity != 1)
                scaled = rt::ScaleEnvironment(*sky, options.intensity);
            const auto& map = options.intensity == 1 ? *sky : scaled;
            if (!session)
            {
                session = std::make_unique<rt::TraceSession>(packet, BinaryDirectory() / "Probe.ptx", map, path);
                document = identity;
                dirty = {};
            }
            else
                session->SetEnvironment(map);
            environment = sky;
            intensity = options.intensity;
        }
        if (dirty.instances || dirty.materials || dirty.lights)
            session->UpdateScene(packet, dirty.instances, dirty.materials, dirty.lights);
        session->SetPath(path);
        return rt::RenderPass(*session, view, options, stop, output);
    }
};
}

// A single-slot mailbox. The UI submits only after consuming the previous future;
// a busy worker never owns a backlog of camera snapshots.
struct Preview::Worker
{
    using Task = std::packaged_task<Result(Renderer&)>;
    std::mutex mutex;
    std::condition_variable_any wake;
    Task pending;
    std::jthread thread{[this](std::stop_token stop)
                        {
                            Renderer renderer;
                            for (;;)
                            {
                                std::unique_lock lock(mutex);
                                if (!wake.wait(lock, stop, [this] { return pending.valid(); }))
                                    break;
                                auto task = std::move(pending);
                                lock.unlock();
                                task(renderer);
                            }
                        }};

    std::future<Result> Submit(Task task)
    {
        auto result = task.get_future();
        {
            std::lock_guard lock(mutex);
            pending = std::move(task);
        }
        wake.notify_one();
        return result;
    }
};

Preview::Preview() : m_Worker(std::make_unique<Worker>())
{
}

Preview::~Preview()
{
    m_Stop.request_stop();
    m_Worker.reset();
}

void Preview::Load(std::filesystem::path scene, std::filesystem::path environment, Relink retry)
{
    if (scene.empty() && environment.empty())
        return;
    if (!environment.empty() && IsProject(scene.empty() ? m_OpenScene : scene))
        throw std::invalid_argument("Open a project by itself, then choose a new environment");
    m_Retry = std::move(retry);
    m_Stop.request_stop();
    m_Interactive = false;
    if (!scene.empty())
    {
        // An uncommitted scene and its environment are one replacement. Do not
        // carry that environment into a different scene if the pair is superseded.
        if (!m_OpenScene.empty() || IsProject(scene))
            m_OpenSky.clear();
        m_OpenScene = std::move(scene);
        m_Requested.document = ++m_Next;
    }
    if (!environment.empty())
        m_OpenSky = std::move(environment);
    m_Requested.revision = ++m_Revision;
    m_Queued = true;
}

void Preview::Request(bool sceneChanged)
{
    m_Dirty = true;
    m_SceneDirty |= sceneChanged;
    m_Interactive = false;
    m_Stop.request_stop();
    m_Requested.revision = ++m_Revision;
    m_Queued = true;
}

void Preview::Motion(bool sceneChanged)
{
    if (!m_Document || !m_OpenScene.empty() || !m_OpenSky.empty())
    {
        Request(sceneChanged);
        return;
    }
    m_Dirty = true;
    m_SceneDirty |= sceneChanged;
    m_RefineAt = std::chrono::steady_clock::now() + std::chrono::milliseconds(110);
    if (!m_Interactive)
    {
        m_Stop.request_stop();
        m_Requested.revision = ++m_Revision;
        m_Interactive = true;
    }
    // Motion samples are coalesced until a free slot is available, not committed
    // revisions. Otherwise a continuous stream of input invalidates every frame.
    m_Queued = true;
}

void Preview::Start(PreviewSettings settings)
{
    m_Fast = m_Interactive;
    if (m_Fast)
    {
        m_Requested.revision = ++m_Revision;
        auto& render = settings.render;
        render.width = std::max(1u, render.width / 2);
        render.height = std::max(1u, render.height / 2);
        render.samples = 1;
        render.bounces = std::min(render.bounces, 2u);
        render.aovs = false;
    }
    m_Running = m_Requested;
    m_Queued = false;
    m_Stop = std::stop_source{};
    if (!m_OpenScene.empty())
    {
        settings.render.camera = 0;
        settings.yaw = settings.pitch = 0;
        settings.zoom = 1;
        settings.orbitBase.reset();
    }
    // Don't overwrite the linear slot currently being displayed. A rejected
    // candidate may have written any prefix of the other slot.
    uint64_t output = 0;
    if (settings.targets.capacity)
    {
        const auto [a, b] = settings.targets.slots;
        if (!a || !b || a == b || uint64_t{settings.render.width} * settings.render.height > settings.targets.capacity)
            throw std::invalid_argument("Invalid device display targets");
        output = m_Frame.deviceOutput == a ? b : a;
    }
    const bool edit =
        m_OpenScene.empty() && m_Document && (m_SceneDirty || m_Storage->Camera() != settings.render.camera);
    auto edits = edit ? m_Document->ExportEdits() : SceneEdits{};
    m_Work = m_Worker->Submit(Worker::Task{
        [settings, output, scene = m_OpenScene, environment = m_OpenSky, storage = m_Storage, sky = m_Sky,
         sources = Loading() ? std::optional(m_Sources) : std::nullopt, retry = m_Retry,
         framing = m_OpenScene.empty() && m_Document ? m_Document->framing : FrameBounds{}, edits = std::move(edits),
         identity = m_Running.document, stop = m_Stop.get_token()](Renderer& renderer) mutable
        {
            Result out;
            if (stop.stop_requested())
                return out;
            if (!scene.empty() && IsProject(scene))
            {
                auto project = OpenProject(scene, retry);
                if (stop.stop_requested())
                    return out;
                const auto& render = project.settings.render;
                if (output && (render.width != settings.render.width || render.height != settings.render.height))
                    throw std::invalid_argument("Project resolution does not match the Studio viewport");
                static_cast<ProjectSettings&>(settings) = project.settings;
                storage = std::make_shared<ProjectScene>(std::move(project.packet), project.workspace.anchor);
                framing = project.workspace.framing;
                edits = project.workspace.ExportEdits();
                out.replacement = std::move(project.workspace);
                sky = std::move(project.sky);
                sources = std::move(project.sources);
            }
            else
            {
                if (!environment.empty())
                {
                    sources->sky = {};
                    sources->sky.file = environment;
                    sky = LoadSky(sources->sky);
                }
                else if (!sky)
                {
                    Asset neutral;
                    sky = LoadSky(neutral);
                }
                if (!scene.empty())
                {
                    sources->scene = {};
                    sources->scene.file = scene;
                    sources->project.clear();
                    sources->revision.reset();
                    sources->relinked = false;
                    auto packet = LoadModel(sources->scene);
                    if (stop.stop_requested())
                        return out;
                    out.replacement = Workspace::From(packet);
                    framing = out.replacement->framing;
                    storage = std::make_shared<ProjectScene>(std::move(packet), out.replacement->anchor);
                }
            }
            out.sky = std::move(sky);
            out.sources = std::move(sources);
            out.settings = settings;
            if (storage)
            {
                const auto [view, dirty] = storage->Prepare(settings, std::move(edits), framing);
                try
                {
                    out.frame = renderer.Render(storage->Packet(), view, out.sky, settings.render, identity, dirty,
                                                stop, output);
                    out.metrics = renderer.session->Metrics();
                }
                catch (...)
                {
                    // Never reuse a partially updated scene after a driver or upload error.
                    renderer.session.reset();
                    throw;
                }
                out.storage = std::move(storage);
            }
            return out;
        }});
}

bool Preview::Update(const PreviewSettings& settings, const Present& present)
{
    using namespace std::chrono_literals;
    if (m_Interactive && !m_Work.valid() && !m_Queued && std::chrono::steady_clock::now() >= m_RefineAt)
        Request(false);
    if (m_Work.valid() && m_Work.wait_for(0s) != std::future_status::ready)
        return false;
    bool presented = false;
    try
    {
        if (m_Work.valid())
        {
            // Observe exceptions even from superseded jobs, but never publish an old result.
            auto result = m_Work.get();
            if (m_Running == m_Requested)
            {
                if (present && result.frame.deviceOutput)
                    present(result.frame, result.settings);
                if (result.replacement)
                {
                    m_Document = std::move(result.replacement);
                    m_Opened = result.settings;
                }
                if (result.sources)
                {
                    m_Sources = std::move(*result.sources);
                    m_OpenScene.clear();
                    m_OpenSky.clear();
                    m_Retry = {};
                }
                m_Storage = std::move(result.storage);
                m_Sky = std::move(result.sky);
                m_Frame = std::move(result.frame);
                m_Presented = m_Running;
                m_Width = result.settings.render.width;
                m_Height = result.settings.render.height;
                m_Metrics = result.metrics;
                m_Dirty = m_Fast;
                if (!m_Queued)
                    m_SceneDirty = false;
                presented = true;
            }
        }
        if (m_Queued)
            Start(settings);
    }
    catch (...)
    {
        if (m_Running == m_Requested)
        {
            // Motion coalesces new input without invalidating a sample already
            // running. Report a failed sample, but keep that newer input alive.
            if (m_Fast && m_Queued)
                throw;
            m_Interactive = false;
            m_Queued = false;
            const bool loading = Loading();
            m_Retry = {};
            m_OpenScene.clear();
            m_OpenSky.clear();
            if (loading)
            {
                // Restore both fields together. A pending edit gets a fresh revision
                // even when the rejected document had a different revision history.
                m_Requested = m_Presented;
                if (m_Dirty && m_Document)
                    Request(false);
            }
        }
        // Cancellation returns an empty result. An actual failure, even from
        // superseded work, must reach the caller without losing the new request.
        throw;
    }
    return presented;
}

uint64_t Preview::Pick(unsigned x, unsigned y) const
{
    if (!Pickable() || x >= m_Width || y >= m_Height)
        throw std::out_of_range("No current pixel to select");
    const auto& pixel = m_Frame.layers.at(static_cast<size_t>(y) * m_Width + x);
    return (uint64_t{pixel.objectHigh} << 32) | pixel.objectLow;
}
}
