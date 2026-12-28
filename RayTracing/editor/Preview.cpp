#include "Preview.h"
#include "Import.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <thread>
#include <utility>

namespace studio
{
namespace
{
    rt::View Orbit(rt::View view, const PreviewSettings& settings)
    {
        if (!std::isfinite(settings.yaw) || !std::isfinite(settings.pitch)
            || !std::isfinite(settings.zoom) || settings.zoom <= 0)
            throw std::invalid_argument("Invalid orbit parameters");
        if (settings.yaw != 0 || settings.pitch != 0)
        {
            const float yaw = settings.yaw * std::numbers::pi_v<float> / 180;
            const float pitch = settings.pitch * std::numbers::pi_v<float> / 180;
            const float s = std::sin(yaw), c = std::cos(yaw);
            const float t = std::sin(pitch), u = std::cos(pitch);
            view.right = {c, 0, -s};
            view.up = {-s * t, u, -c * t};
            view.forward = {-s * u, -t, -c * u};
            // Preserve the auto-frame radius at the first pixel of motion.
            // Adding a fixed margin only while dragging made the depth AOV jump.
            const float distance = view.origin.z - view.pivot.z;
            view.origin = view.pivot - view.forward * distance;
        }
        view.halfWidth /= settings.zoom;
        view.halfHeight /= settings.zoom;
        return view;
    }

    rt::EnvironmentMap Neutral()
    {
        constexpr float pdf = 1.f / (4.f * std::numbers::pi_v<float>);
        return {1, 1, {{{0.6f, 0.6f, 0.6f}, pdf, 1, 0}}};
    }

    struct Changes
    {
        bool instances{}, materials{}, lights{};
    };

    bool Emits(const rt::Material& m)
    {
        return m.emissive.x > 0 || m.emissive.y > 0 || m.emissive.z > 0;
    }

    bool SameEmission(const rt::Material& a, const rt::Material& b)
    {
        return a.emissive.x == b.emissive.x && a.emissive.y == b.emissive.y
            && a.emissive.z == b.emissive.z && a.doubleSided == b.doubleSided;
    }

    // Workspace edits factors and slot overrides only. Meshes and texture bindings
    // are immutable for the lifetime of a document.
    Changes Apply(rt::ScenePacket& packet, glm::vec3 anchor, std::vector<rt::Object> objects,
                  std::vector<rt::Material> materials)
    {
        Changes dirty;
        dirty.instances = objects.size() != packet.objects.size();
        dirty.materials = materials.size() != packet.materials.size();
        const bool emissive = std::ranges::any_of(materials, Emits) || std::ranges::any_of(packet.materials, Emits);
        for (size_t i = 0; i < objects.size(); ++i)
        {
            auto& obj = objects[i];
            obj.world[3] -= anchor.x;
            obj.world[7] -= anchor.y;
            obj.world[11] -= anchor.z;
            if (!std::isfinite(obj.world[3]) || !std::isfinite(obj.world[7]) || !std::isfinite(obj.world[11]))
                throw std::invalid_argument("Instance outside the scene coordinate range");
            const auto* old = i < packet.objects.size() ? &packet.objects[i] : nullptr;
            const bool moved = !old || old->world != obj.world || old->mesh != obj.mesh || old->id != obj.id;
            const bool reassigned = old && old->overrides != obj.overrides;
            dirty.instances |= moved;
            dirty.materials |= reassigned;
            if (emissive && !dirty.lights && (moved || reassigned))
            {
                // A transform matters to the light distribution only for an emitter.
                for (unsigned slot = 0; slot < packet.surfaces.at(obj.mesh).size(); ++slot)
                {
                    const auto before = old ? packet.MaterialIndex(*old, slot) : rt::kNone;
                    const auto after = packet.MaterialIndex(obj, slot);
                    const rt::Material unlit{};
                    const auto& a = before == rt::kNone ? unlit : packet.materials.at(before);
                    const auto& b = after == rt::kNone ? unlit : materials.at(after);
                    if ((Emits(a) || Emits(b)) && (moved || !SameEmission(a, b)))
                    {
                        dirty.lights = true;
                        break;
                    }
                }
            }
        }
        for (size_t i = 0; i < std::min(materials.size(), packet.materials.size()); ++i)
        {
            const auto& a = packet.materials[i];
            const auto& b = materials[i];
            dirty.lights |= !SameEmission(a, b);
            dirty.materials |= a.baseColor != b.baseColor || a.metallic != b.metallic || a.roughness != b.roughness
                || a.normalScale != b.normalScale || a.occlusionStrength != b.occlusionStrength
                || a.alphaCutoff != b.alphaCutoff || a.alphaMode != b.alphaMode || !SameEmission(a, b);
        }
        packet.objects = std::move(objects);
        packet.materials = std::move(materials);
        return dirty;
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
    std::jthread thread{[this](std::stop_token stop) {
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

Preview::Preview() : m_Worker(std::make_unique<Worker>()) {}

Preview::~Preview()
{
    m_Stop.request_stop();
    m_Worker.reset();
}

void Preview::Load(std::filesystem::path scene, std::filesystem::path environment)
{
    if (scene.empty() && environment.empty())
        return;
    m_Stop.request_stop();
    m_Interactive = false;
    if (!scene.empty())
    {
        // An uncommitted scene and its environment are one replacement. Do not
        // carry that environment into a different scene if the pair is superseded.
        if (!m_OpenScene.empty())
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
    }
    m_LaunchWidth = settings.render.width;
    m_LaunchHeight = settings.render.height;
    // A cancelled render may have written any prefix of its destination.
    // Never let the worker write the frame used for display-only edits.
    uint64_t output = 0;
    if (settings.targets.capacity)
    {
        const auto [a, b] = settings.targets.slots;
        if (!a || !b || a == b || uint64_t{m_LaunchWidth} * m_LaunchHeight > settings.targets.capacity)
            throw std::invalid_argument("Invalid device display targets");
        output = m_Frame.deviceOutput == a ? b : a;
    }
    // The previous future is consumed before Start. Recreate absolute transforms
    // on a camera switch rather than undoing a lossy floating-point translation.
    const bool edit = m_OpenScene.empty() && m_Document
        && (m_SceneDirty || m_Storage->camera != settings.render.camera);
    auto objects = edit ? m_Document->Objects() : std::vector<rt::Object>{};
    auto materials = edit ? m_Document->materials : std::vector<rt::Material>{};
    m_Work = m_Worker->Submit(Worker::Task{
        [settings, output, scene = m_OpenScene, environment = m_OpenSky, storage = m_Storage, sky = m_Sky,
         objects = std::move(objects), materials = std::move(materials), identity = m_Running.document,
         stop = m_Stop.get_token()](Renderer& renderer) mutable {
            Result out;
            if (stop.stop_requested())
                return out;
            if (!environment.empty())
                sky = std::make_shared<rt::EnvironmentMap>(rt::LoadEnvironment(environment));
            else if (!sky)
                sky = std::make_shared<rt::EnvironmentMap>(Neutral());
            out.sky = std::move(sky);

            const auto& options = settings.render;
            rt::ValidateResolution(options.width, options.height);
            const float aspect = static_cast<float>(options.width) / static_cast<float>(options.height);
            if (!scene.empty())
            {
                storage = std::make_shared<Storage>();
                auto& packet = storage->packet;
                packet = Import(scene);
                if (stop.stop_requested())
                    return out;
                if (packet.objects.empty())
                    throw std::runtime_error("The scene has no mesh instances");
                out.replacement = Workspace::From(packet);
                const auto& first = packet.objects.front().world;
                storage->homeAnchor = {first[3], first[7], first[11]};
                storage->home = rt::PathView(packet, aspect, 0);
            }
            if (storage)
            {
                auto& packet = storage->packet;
                auto view = options.camera ? rt::SelectView(packet, aspect, options.camera)
                                           : Orbit(storage->home, settings);
                const auto anchor = options.camera ? view.origin : storage->homeAnchor;
                if (options.camera)
                    view.origin = glm::vec3(0);
                Changes dirty;
                if (!objects.empty())
                {
                    dirty = Apply(packet, anchor, std::move(objects), std::move(materials));
                    storage->camera = options.camera;
                }
                try
                {
                    out.frame = renderer.Render(packet, view, out.sky, options, identity, dirty, stop, output);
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
                    present(result.frame, m_LaunchWidth, m_LaunchHeight);
                if (result.replacement)
                {
                    m_Document = std::move(result.replacement);
                    m_SceneFile = std::exchange(m_OpenScene, {});
                }
                if (!m_OpenSky.empty())
                    m_SkyFile = std::exchange(m_OpenSky, {});
                m_Storage = std::move(result.storage);
                m_Sky = std::move(result.sky);
                m_Frame = std::move(result.frame);
                m_Presented = m_Running;
                m_Width = m_LaunchWidth;
                m_Height = m_LaunchHeight;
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
            const bool loading = !m_OpenScene.empty() || !m_OpenSky.empty();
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
