#include "Preview.h"
#include "../project/Import.h"
#include "../rtx/Offline.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>

namespace studio
{
namespace
{
// Keep camera framing in project coordinates. Only the raster and the work
// per sample change; neither is written back to the document.
rt::RenderSettings PreviewRaster(rt::RenderSettings render, uint64_t capacity, bool fast)
{
    const auto pixels = uint64_t{render.width} * render.height;
    if (capacity && pixels > capacity)
    {
        const double scale = std::sqrt(static_cast<double>(capacity) / static_cast<double>(pixels));
        render.width = std::max(1u, static_cast<unsigned>(render.width * scale));
        render.height = std::max(1u, static_cast<unsigned>(render.height * scale));
        if (uint64_t{render.width} * render.height > capacity)
            throw std::invalid_argument("Preview exceeds the device slot capacity");
    }
    if (fast)
    {
        render.width = std::max(1u, render.width / 2);
        render.height = std::max(1u, render.height / 2);
        render.samples = 1;
        render.bounces = std::min(render.bounces, 2u);
        render.aovs = false;
    }
    return render;
}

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

void Preview::RequireOutsidePresentation() const
{
    if (m_Presenting)
        throw std::logic_error("Cannot modify preview during presentation");
}

void Preview::Load(std::filesystem::path scene, std::filesystem::path environment, Relink retry)
{
    RequireOutsidePresentation();
    if (scene.empty() && environment.empty())
        return;
    if (!environment.empty() && IsProject(scene.empty() ? m_OpenScene : scene))
        throw std::invalid_argument("Open a project by itself, then choose a new environment");
    m_Retry = std::move(retry);
    const bool replaceDocument = !scene.empty();
    if (replaceDocument)
    {
        // An uncommitted scene and its environment are one replacement. Do not
        // carry that environment into a different scene if the pair is superseded.
        if (!m_OpenScene.empty() || IsProject(scene))
            m_OpenSky.clear();
        m_OpenScene = std::move(scene);
    }
    if (!environment.empty())
        m_OpenSky = std::move(environment);
    if (m_Schedule.Load(replaceDocument))
        m_Stop.request_stop();
}

void Preview::Request(bool sceneChanged)
{
    RequireOutsidePresentation();
    if (m_Schedule.Request(sceneChanged))
        m_Stop.request_stop();
}

void Preview::Motion(bool sceneChanged)
{
    RequireOutsidePresentation();
    if (m_Schedule.Motion(std::chrono::steady_clock::now(), sceneChanged))
        m_Stop.request_stop();
}

void Preview::ClearLoad()
{
    m_OpenScene.clear();
    m_OpenSky.clear();
    m_Retry = {};
}

void Preview::Start(PreviewSettings settings, const PreviewSchedule::Job& job)
{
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
        if (!a || !b || a == b)
            throw std::invalid_argument("Invalid device display targets");
        output = m_Frame.deviceOutput == a ? b : a;
    }
    const bool edit =
        m_OpenScene.empty() && m_Document && (job.sceneChanged || m_Storage->Camera() != settings.render.camera);
    auto edits = edit ? m_Document->ExportEdits() : SceneEdits{};
    m_Work = m_Worker->Submit(Worker::Task{
        [settings, output, scene = m_OpenScene, environment = m_OpenSky, storage = m_Storage, sky = m_Sky,
         sources = Loading() ? std::optional(m_Sources) : std::nullopt, retry = m_Retry,
         framing = m_OpenScene.empty() && m_Document ? m_Document->framing : FrameBounds{}, edits = std::move(edits),
         identity = job.version.document, fast = job.fast, stop = m_Stop.get_token()](Renderer& renderer) mutable
        {
            Result out;
            if (stop.stop_requested())
                return out;
            if (!scene.empty() && IsProject(scene))
            {
                auto project = OpenProject(scene, retry);
                if (stop.stop_requested())
                    return out;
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
                const auto raster = PreviewRaster(settings.render, settings.targets.capacity, fast);
                out.size = {raster.width, raster.height};
                try
                {
                    out.frame =
                        renderer.Render(storage->Packet(), view, out.sky, raster, identity, dirty, stop, output);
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
    RequireOutsidePresentation();
    using namespace std::chrono_literals;
    m_Schedule.QueueRefinement(std::chrono::steady_clock::now());
    if (m_Work.valid() && m_Work.wait_for(0s) != std::future_status::ready)
        return false;
    bool presented = false;
    try
    {
        if (m_Work.valid())
        {
            // Observe exceptions even from superseded jobs, but never publish an old result.
            auto result = m_Work.get();
            if (m_Schedule.CanPublish())
            {
                if (present && result.frame.deviceOutput)
                {
                    m_Presenting = true;
                    present(result.frame, result.settings, result.size);
                    m_Presenting = false;
                }
                if (result.replacement)
                {
                    m_Document = std::move(result.replacement);
                    m_Opened = result.settings;
                }
                if (result.sources)
                {
                    m_Sources = std::move(*result.sources);
                    ClearLoad();
                }
                m_Storage = std::move(result.storage);
                m_Sky = std::move(result.sky);
                m_Frame = std::move(result.frame);
                m_Width = result.size.width;
                m_Height = result.size.height;
                m_Metrics = result.metrics;
                presented = true;
            }
            m_Schedule.Complete(presented);
        }
        if (const auto job = m_Schedule.Start())
            Start(settings, *job);
    }
    catch (...)
    {
        m_Presenting = false;
        if (m_Schedule.Failed())
            ClearLoad();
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
