#include "Offline.h"
#include "View.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace rt
{
using glm::vec3;

void ValidateResolution(unsigned width, unsigned height)
{
    if (!width || !height || width > 8192 || height > 8192 || size_t(width) * height > 16'777'216)
        throw std::invalid_argument("Invalid render resolution");
}

namespace
{
vec3 Vector(rt::Vec3 v) { return {v.x, v.y, v.z}; }
rt::Vec3 Packed(vec3 v) { return {v.x, v.y, v.z}; }
vec3 Column(const rt::Transform& m, unsigned i) { return {m[i], m[i + 4], m[i + 8]}; }

void CheckFinite(vec3 v)
{
    if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z))
        throw std::runtime_error("Non-finite camera or world bounds");
}

struct Bounds
{
    vec3 low{std::numeric_limits<float>::max()};
    vec3 high{-std::numeric_limits<float>::max()};

    void Add(vec3 p)
    {
        CheckFinite(p);
        low = glm::min(low, p);
        high = glm::max(high, p);
    }
};

}

ProbeRay View::Ray(float x, float y) const
{
    const vec3 offset = right * (x * halfWidth) + up * (y * halfHeight);
    const vec3 direction = orthographic ? forward : forward + offset;
    const vec3 start = origin + (orthographic ? offset : vec3(0)) + direction * nearClip;
    CheckFinite(start);
    CheckFinite(direction);
    return {Packed(start), Packed(direction)};
}

static View FrameScene(const rt::ScenePacket& scene, float aspect)
{
    // Transform only the eight corners per instance, not the whole shared mesh.
    std::vector<Bounds> local(scene.meshes.size());
    for (size_t i = 0; i < local.size(); ++i)
        for (auto p : scene.meshes[i].positions)
            local[i].Add(Vector(p));

    Bounds world;
    for (const auto& obj : scene.objects)
    {
        const auto& box = local[obj.mesh];
        const auto& m = obj.world;
        for (unsigned i = 0; i < 8; ++i)
        {
            const float x = i & 1 ? box.high.x : box.low.x;
            const float y = i & 2 ? box.high.y : box.low.y;
            const float z = i & 4 ? box.high.z : box.low.z;
            world.Add(Column(m, 3) + x * Column(m, 0) + y * Column(m, 1) + z * Column(m, 2));
        }
    }
    const vec3 extent = world.high - world.low;
    const float size = std::max(extent.x / aspect, extent.y);
    if (!(size > 0) || !std::isfinite(size))
        throw std::runtime_error("Cannot frame degenerate scene");
    View view;
    view.pivot = world.low + 0.5f * extent;
    view.origin = view.pivot;
    view.origin.z = world.high.z + size;
    view.halfHeight = 0.55f * size;
    view.halfWidth = aspect * view.halfHeight;
    return view;
}

View SelectView(const rt::ScenePacket& scene, float aspect, uint64_t camera)
{
    if (!camera)
        return FrameScene(scene, aspect);
    for (const auto& c : scene.cameras)
    {
        if (c.id != camera)
            continue;
        View view;
        view.orthographic = c.orthographic;
        view.origin = Column(c.world, 3);
        view.forward = glm::normalize(-Column(c.world, 2));
        view.right = glm::normalize(glm::cross(view.forward, Column(c.world, 1)));
        view.up = glm::cross(view.right, view.forward);
        view.nearClip = c.nearClip;
        view.farClip = c.farClip;
        view.halfHeight = c.orthographic ? c.y : std::tan(c.x * 0.5f);
        view.halfWidth = c.orthographic ? c.x : view.halfHeight * (c.y > 0 ? c.y : aspect);
        return view;
    }
    throw std::invalid_argument("Camera object ID not present in scene");
}

// Keep the path launch near its camera so float ray origins retain subpixel
// jitter and a one-ULP shadow offset stays small relative to the geometry.
// For automatic framing, rebase before measuring bounds, not afterwards.
View PathView(rt::ScenePacket& scene, float aspect, uint64_t camera)
{
    View view;
    if (camera)
        view = SelectView(scene, aspect, camera);
    else if (scene.objects.empty())
        throw std::invalid_argument("Cannot frame empty scene");

    const vec3 anchor = camera ? view.origin : Column(scene.objects.front().world, 3);
    for (auto& obj : scene.objects)
    {
        auto& m = obj.world;
        m[3] -= anchor.x;
        m[7] -= anchor.y;
        m[11] -= anchor.z;
        CheckFinite(Column(m, 3));
    }
    if (!camera)
        return FrameScene(scene, aspect);
    view.origin = vec3(0);
    return view;
}

void CameraRays(const View& view, unsigned width, unsigned height, unsigned first,
                std::span<rt::ProbeRay> rays)
{
    for (auto& ray : rays)
    {
        const unsigned row = first / width;
        const float u = (2 * static_cast<float>(first % width) + 1) / static_cast<float>(width) - 1;
        const float v = 1 - (2 * static_cast<float>(row) + 1) / static_cast<float>(height);
        ray = view.Ray(u, v);
        ++first;
    }
}

static void ValidateIntensity(float intensity)
{
    if (!(intensity >= 0) || !std::isfinite(intensity))
        throw std::invalid_argument("Invalid environment intensity");
}

static void Validate(const RenderSettings& options, const Benchmark* benchmark)
{
    const auto& [width, height, samples, seed, bounces, batchSamples, camera, intensity, rotation, aovs] = options;
    if (benchmark && (!benchmark->warmFrames || benchmark->warmFrames > 100 || !options.bounces))
        throw std::invalid_argument("--benchmark requires 1..100 warm frames and path tracing");
    ValidateResolution(width, height);
    if (bounces > 32 || !batchSamples || batchSamples > 512 || (!bounces && aovs))
        throw std::invalid_argument("Invalid bounces or batch samples");
    ValidateIntensity(intensity);
    if (!samples || samples > 65536)
        throw std::invalid_argument("Environment samples must be in 1..65536");
}

Frame RenderOffline(const std::filesystem::path& sceneFile, const std::filesystem::path& hdr,
    const std::filesystem::path& ptx, const RenderSettings& options, Benchmark* benchmark,
    void (*progress)(unsigned))
{
    Validate(options, benchmark);
    const auto start = std::chrono::steady_clock::now();
    const auto width = options.width, height = options.height;
    auto scene = rt::LoadScene(sceneFile);
    const float aspect = static_cast<float>(width) / static_cast<float>(height);
    const auto view = options.bounces ? PathView(scene, aspect, options.camera)
                                      : SelectView(scene, aspect, options.camera);
    const auto sky = LoadEnvironment(hdr);
    if (benchmark)
        benchmark->loadMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
    return RenderFrame(scene, view, sky, ptx, options, benchmark, progress);
}

static PathSettings PathSettingsForView(const View& view, const RenderSettings& options, bool countRays)
{
    const auto& [width, height, samples, seed, bounces, batchSamples, camera, intensity, rotation, aovs] = options;
    const auto delta = [&](vec3 step) -> rt::ProbeRay {
        const vec3 direction = view.orthographic ? vec3(0) : step;
        const vec3 origin = view.orthographic ? step : step * view.nearClip;
        CheckFinite(direction);
        CheckFinite(origin);
        return {Packed(origin), Packed(direction)};
    };
    return {bounces, batchSamples,
        delta(view.right * (2 * view.halfWidth / static_cast<float>(width))),
        delta(view.up * (-2 * view.halfHeight / static_cast<float>(height))),
        rotation, view.nearClip, countRays};
}

PathSettings MakePathSettings(const View& view, const RenderSettings& options, bool countRays)
{
    Validate(options, nullptr);
    return PathSettingsForView(view, options, countRays);
}

EnvironmentMap ScaleEnvironment(const EnvironmentMap& sky, float intensity)
{
    ValidateIntensity(intensity);
    auto scaled = sky;
    if (intensity == 1)
        return scaled;
    for (auto& texel : scaled.texels)
    {
        // Constant scaling does not change the normalized sampling distribution.
        const auto rgb = Vector(texel.radiance) * intensity;
        if (!std::isfinite(rgb.x) || !std::isfinite(rgb.y) || !std::isfinite(rgb.z))
            throw std::invalid_argument("Environment intensity overflow");
        texel.radiance = Packed(rgb);
    }
    return scaled;
}

using Clock = std::chrono::steady_clock;

static double Elapsed(Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

static Frame RenderPassImpl(TraceSession& session, const View& view, const RenderSettings& options,
    std::stop_token stop, std::uint64_t deviceOutput, Benchmark* benchmark = nullptr,
    void (*progress)(unsigned) = nullptr, Clock::time_point setup = {})
{
    if (stop.stop_requested())
        return {};

    const auto& [width, height, samples, seed, bounces, batchSamples, camera, intensity, rotation, aovs] = options;
    const float farDistance = view.farClip ? view.farClip - view.nearClip : 0;
    const unsigned count = width * height;
    if (deviceOutput && std::uint64_t{count} * sizeof(Vec3) - 1 >
        std::numeric_limits<std::uint64_t>::max() - deviceOutput)
        throw std::invalid_argument("Device output address range overflow");

    Frame frame;
    if (!deviceOutput)
        frame.beauty.resize(count);
    if (aovs)
        frame.layers.resize(count);
    // Bound temporary GPU storage and path work per launch.
    const unsigned work = bounces ? std::min(batchSamples, samples) * bounces : samples;
    unsigned batch = std::min(262144u, 4'194'304u / work);
    if (stop.stop_possible())
    {
        // Illuminate runs all sample batches before control returns to the caller.
        const unsigned blockWork = samples * std::max(1u, bounces);
        batch = std::clamp(1'048'576u / blockWork, 1u, 131072u);
    }
    std::vector<ProbeRay> rays;
    const unsigned repeats = benchmark ? benchmark->warmFrames : 0;
    uint64_t previousRays = 0;
    for (unsigned pass = 0; pass <= repeats; ++pass)
    {
        unsigned nextProgress = 10;
        const auto begin = Clock::now();
        for (unsigned first = 0; first < count; first += batch)
        {
            if (stop.stop_requested())
                return {};
            rays.resize(std::min(batch, count - first));
            CameraRays(view, width, height, first, rays);
            if (stop.stop_requested())
                return {};
            auto layers = aovs ? std::span(frame.layers).subspan(first, rays.size()) : std::span<FilmAov>{};
            auto output = deviceOutput ? std::span<Vec3>{} : std::span(frame.beauty).subspan(first, rays.size());
            const auto destination = deviceOutput ? deviceOutput + std::uint64_t{first} * sizeof(Vec3) : 0;
            session.Illuminate(rays, output, first, samples, seed, farDistance, layers, destination);
            if (progress && !pass)
            {
                const unsigned percent = static_cast<unsigned>((first + rays.size()) * 100 / count);
                if (percent >= nextProgress)
                {
                    progress(percent);
                    nextProgress = (percent / 10 + 1) * 10;
                }
            }
        }
        if (benchmark)
        {
            benchmark->framesMs.push_back(Elapsed(begin));
            if (!pass)
                benchmark->firstMs = benchmark->loadMs + Elapsed(setup);
            const auto metrics = session.Metrics();
            const auto raysThisFrame = metrics.rays - previousRays;
            if (pass && raysThisFrame != benchmark->trace.rays)
                throw std::runtime_error("Ray count changed between identical benchmark frames");
            previousRays = metrics.rays;
            benchmark->trace = metrics;
            benchmark->trace.rays = raysThisFrame;
        }
    }
    if (stop.stop_requested())
        return {};
    frame.deviceOutput = deviceOutput;
    return frame;
}

Frame RenderPass(TraceSession& session, const View& view, const RenderSettings& options,
    std::stop_token stop, std::uint64_t deviceOutput)
{
    Validate(options, nullptr);
    return RenderPassImpl(session, view, options, stop, deviceOutput);
}

Frame RenderFrame(const ScenePacket& scene, const View& view, const EnvironmentMap& sky,
    const std::filesystem::path& ptx, const RenderSettings& options, Benchmark* benchmark,
    void (*progress)(unsigned))
{
    Validate(options, benchmark);
    const auto start = Clock::now();
    const auto settings = PathSettingsForView(view, options, benchmark != nullptr);
    const bool scale = options.intensity != 1;
    const auto scaled = scale ? ScaleEnvironment(sky, options.intensity) : EnvironmentMap{};
    const auto setup = Clock::now();
    if (benchmark)
    {
        benchmark->loadMs += Elapsed(start);
        benchmark->framesMs.clear();
    }
    TraceSession session(scene, ptx, scale ? scaled : sky, settings);
    if (benchmark)
        benchmark->setupMs = Elapsed(setup);
    return RenderPassImpl(session, view, options, {}, 0, benchmark, progress, setup);
}
}
