#include "TraceSession.h"
#include "TracePipeline.h"
#include "TraceGeometry.h"
#include "TraceShading.h"
#include "EnvironmentMap.h"
#include "LaunchParams.h"
#include "PixelIndex.h"
#include "SceneTrace.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <stdexcept>

namespace rt
{
struct TraceSession::State
{
    // Destroy after every CUDA-backed scene and render resource.
    detail::TracePipeline pipeline;
    detail::TraceGeometry geometry;
    detail::TraceMaterials shading;
    detail::TraceEnvironment environment;
    detail::TraceEmitters emitters;
    detail::Buffer radiance, accumulation, aovs, sums;
    std::vector<uint64_t> objectIds;
    unsigned batchSamples{};
    TraceMetrics metrics;
    bool countRays{};
    detail::Buffer rayCounts;
    std::vector<unsigned> hostCounts;
    PathLaunch path{};
    detail::Buffer rays, hits, materialSamples;

    explicit State(const std::filesystem::path& file) : pipeline(file), geometry(pipeline.Context())
    {
        metrics.uploadMs += pipeline.RecordUploadMs();
    }

    void PreparePathBuffers(size_t count, unsigned samples, std::span<FilmAov> layers)
    {
        if (countRays)
        {
            rayCounts.Reserve(count * sizeof(unsigned));
            path.rayCounts = reinterpret_cast<unsigned*>(rayCounts.data);
        }
        if (!layers.empty())
            aovs.Reserve(layers.size_bytes());
        path.aovs = layers.empty() ? nullptr : reinterpret_cast<FilmAov*>(aovs.data);

        // Only another launch for this tile needs the unrounded sums. A previous
        // multi-batch frame may have left capacity behind; do not expose it here.
        const bool continued = samples > batchSamples;
        if (continued)
        {
            accumulation.Reserve(count * 3 * sizeof(double));
            if (!layers.empty())
                sums.Reserve(count * sizeof(FilmSum));
        }
        path.accumulation = continued ? reinterpret_cast<double*>(accumulation.data) : nullptr;
        path.sums = continued && path.aovs ? reinterpret_cast<FilmSum*>(sums.data) : nullptr;
    }

    void Launch(unsigned width, unsigned height, bool indicesOnly, bool sample, EnvironmentLaunch lighting = {})
    {
        LaunchParams launch{geometry.Scene(),
                            geometry.Geometries(),
                            reinterpret_cast<const ProbeRay*>(rays.data),
                            reinterpret_cast<ProbeHit*>(hits.data),
                            geometry.InstanceCount(),
                            indicesOnly,
                            shading.Table(),
                            sample ? reinterpret_cast<MaterialSample*>(materialSamples.data) : nullptr,
                            lighting,
                            lighting.output ? path : PathLaunch{}};
        if (lighting.output)
            emitters.Bind(launch.path);
        pipeline.Launch(launch, width, height);
    }

    void UpdateObjectIds(const ScenePacket& packet)
    {
        objectIds.clear();
        objectIds.reserve(packet.objects.size());
        for (const auto& object : packet.objects)
            objectIds.push_back(object.id);
    }
};

TraceSession::TraceSession(const Mesh& mesh, std::span<const Instance> instances, const std::filesystem::path& ptxFile)
    : TraceSession(std::span{&mesh, 1}, instances, ptxFile)
{
}

TraceSession::TraceSession(std::span<const Mesh> meshes, std::span<const Instance> instances,
                           const std::filesystem::path& ptxFile)
    : m_State(std::make_unique<State>(ptxFile))
{
    m_State->geometry.Initialize(meshes, instances, m_State->metrics);
}

TraceSession::TraceSession(const ScenePacket& scene, const std::filesystem::path& ptxFile, bool materials)
    : TraceSession(scene.meshes, TraceInstances(scene), ptxFile)
{
    auto& state = *m_State;
    state.UpdateObjectIds(scene);
    if (materials)
        state.shading.Initialize(scene, state.metrics);
}

TraceSession::TraceSession(const ScenePacket& scene, const std::filesystem::path& ptxFile, const EnvironmentMap& map,
                           PathSettings settings)
    : TraceSession(scene, ptxFile, true)
{
    SetEnvironment(map);
    if (settings.bounces)
    {
        m_State->countRays = settings.countRays;
        SetPath(settings);
        m_State->emitters.Rebuild(scene, m_State->metrics);
    }
}

void TraceSession::SetEnvironment(const EnvironmentMap& map)
{
    m_State->environment.Upload(map, m_State->metrics);
}

void TraceSession::SetPath(PathSettings settings)
{
    auto& state = *m_State;
    if (!settings.bounces || settings.bounces > 32)
        throw std::invalid_argument("Path bounces must be in 1..32");
    if (!settings.batchSamples || settings.batchSamples > 512)
        throw std::invalid_argument("Path batch samples must be in 1..512");
    if (!std::isfinite(settings.rotationDegrees) || !std::isfinite(settings.nearClip) || settings.nearClip < 0)
        throw std::invalid_argument("Invalid path orientation or clipping distance");
    if (settings.countRays != state.countRays)
        throw std::invalid_argument("Path ray counting is fixed at construction");
    if (!state.shading.HasInstances())
        throw std::invalid_argument("Path settings require an uploaded material scene");

    state.batchSamples = settings.batchSamples;
    state.path.bounces = settings.bounces;
    state.path.dx = settings.dx;
    state.path.dy = settings.dy;
    // Keep cardinal rotations exact: a tiny negative longitude reads the last HDR column.
    const double degrees = std::remainder(settings.rotationDegrees, 360.0);
    const double angle = degrees * std::numbers::pi / 180;
    state.path.skyCos = std::abs(degrees) == 90 ? 0.f : static_cast<float>(std::cos(angle));
    state.path.skySin = std::abs(degrees) == 180 ? 0.f : static_cast<float>(std::sin(angle));
    state.path.nearClip = settings.nearClip;
}

void TraceSession::UpdateScene(const ScenePacket& scene, bool instances, bool materials, bool lights)
{
    auto& state = *m_State;
    if (materials && !state.shading.HasInstances())
        throw std::invalid_argument("Material updates require an uploaded material scene");
    if (instances)
    {
        state.geometry.UpdateInstances(scene.meshes, TraceInstances(scene), state.metrics);
        state.UpdateObjectIds(scene);
    }
    else if ((materials || lights) && scene.objects.size() != state.geometry.InstanceCount())
        throw std::invalid_argument("Scene instance count changed without an instance update");
    if (materials)
        state.shading.UploadMaterials(scene, state.metrics);
    if ((instances || materials) && state.shading.HasInstances())
        state.shading.UploadInstances(scene);
    if (lights)
        state.emitters.Rebuild(scene, state.metrics);
}

TraceMetrics TraceSession::Metrics() const
{
    const auto& s = *m_State;
    auto result = s.metrics;
    auto& memory = result.deviceMemory;
    memory.geometryBytes = s.geometry.GeometryBytes();
    memory.gasBytes = s.geometry.GasBytes();
    memory.iasBytes = s.geometry.IasBytes();
    memory.accelBuildTemporaryPeakBytes = s.geometry.BuildTemporaryPeakBytes();
    s.shading.AccumulateStorage(result);
    memory.environmentBytes = s.environment.AccumulateStorage(result.uploadMs);
    memory.emitterBytes = s.emitters.AccumulateStorage(result.uploadMs);
    memory.pipelineBytes = s.pipeline.RecordBytes() + s.pipeline.ParameterBytes();
    memory.frameBytes = s.radiance.capacity + s.aovs.capacity;
    memory.workspaceBytes = s.rays.capacity + s.hits.capacity + s.materialSamples.capacity + s.accumulation.capacity +
                            s.sums.capacity + s.rayCounts.capacity;
    // Preserve the existing peak estimate: compare the geometry build phase with the resident snapshot.
    result.peakBytes = std::max(s.pipeline.RecordBytes() + s.geometry.PeakBytes(), memory.ResidentBytes());
    return result;
}

void TraceSession::Illuminate(std::span<const ProbeRay> rays, std::span<Vec3> output, unsigned firstPixel,
                              unsigned samples, unsigned seed, float maxDistance, std::span<FilmAov> layers,
                              std::uint64_t deviceOutput)
{
    auto& state = *m_State;
    auto lighting = state.environment.LaunchData();
    if (!layers.empty() && (!state.path.bounces || layers.size() != rays.size()))
        throw std::invalid_argument("Expected one path AOV record per ray");
    if (deviceOutput && (!state.path.bounces || state.countRays))
        throw std::invalid_argument("Device output requires path mode without ray counting");
    if (!lighting.texels || rays.empty() || rays.size() >= (1u << 31) ||
        ((!deviceOutput || !output.empty()) && rays.size() != output.size()) ||
        rays.size() > 0xffffffffu - firstPixel || !samples || samples > 65536 || !std::isfinite(maxDistance) ||
        maxDistance < 0)
        throw std::invalid_argument("Invalid environment launch");

    state.rays.Upload(rays.data(), rays.size_bytes());
    state.hits.Reserve(rays.size() * sizeof(ProbeHit));
    state.materialSamples.Reserve(rays.size() * sizeof(MaterialSample));
    const auto radianceBytes = rays.size() * sizeof(Vec3);
    // Launch synchronizes before return. A device-only preview can write directly
    // into the caller's unpublished tile; keep staging for host color validation.
    const bool direct = deviceOutput && output.empty();
    if (!direct)
        state.radiance.Reserve(radianceBytes);
    lighting.output = reinterpret_cast<Vec3*>(direct ? deviceOutput : state.radiance.data);
    lighting.samples = samples;
    lighting.seed = seed;
    lighting.firstPixel = firstPixel;
    lighting.maxDistance = maxDistance;
    const auto count = static_cast<unsigned>(rays.size());
    if (state.path.bounces)
    {
        state.PreparePathBuffers(count, samples, layers);
        for (unsigned first = 0; first < samples; first += state.batchSamples)
        {
            state.path.firstSample = first;
            lighting.samples = std::min(state.batchSamples, samples - first);
            state.Launch(count, 1, false, true, lighting);
        }
    }
    else
        state.Launch(count, 1, false, true, lighting);
    if (!output.empty())
    {
        CUDA(cuMemcpyDtoH(output.data(), state.radiance.data, radianceBytes));
        for (const auto& c : output)
            if (!std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.z) || c.x < 0 || c.y < 0 || c.z < 0)
                throw std::runtime_error("Invalid linear radiance from lighting pass");
    }
    if (deviceOutput && !direct)
    {
        CUDA(cuMemcpyDtoD(static_cast<CUdeviceptr>(deviceOutput), state.radiance.data, radianceBytes));
        // The target may be consumed on a different stream after return.
        CUDA(cuStreamSynchronize(nullptr));
    }
    if (state.countRays)
    {
        state.hostCounts.resize(rays.size());
        CUDA(cuMemcpyDtoH(state.hostCounts.data(), state.rayCounts.data, rays.size() * sizeof(unsigned)));
        for (unsigned n : state.hostCounts)
            state.metrics.rays += n;
    }
    if (layers.empty())
        return;
    CUDA(cuMemcpyDtoH(layers.data(), state.aovs.data, layers.size_bytes()));
    for (auto& pixel : layers)
    {
        const auto finite = [](Vec3 c) { return std::isfinite(c.x) && std::isfinite(c.y) && std::isfinite(c.z); };
        if (!finite(pixel.normal) || !finite(pixel.albedo) || !std::isfinite(pixel.depth) || pixel.depth < 0)
            throw std::runtime_error("Invalid surface AOV");
        for (auto c : {pixel.direct, pixel.indirect, pixel.emission})
            if (!finite(c) || c.x < 0 || c.y < 0 || c.z < 0)
                throw std::runtime_error("Invalid lighting AOV");
        const uint64_t id = pixel.objectLow == kNone ? 0 : state.objectIds.at(pixel.objectLow);
        pixel.objectLow = static_cast<unsigned>(id);
        pixel.objectHigh = static_cast<unsigned>(id >> 32);
        pixel.material = state.shading.AovMaterial(pixel.material);
    }
}

TraceSession::~TraceSession() = default;

std::vector<ProbeHit> TraceSession::Trace(std::span<const ProbeRay> rays, unsigned width, unsigned height,
                                          bool indicesOnly, std::span<MaterialSample> samples)
{
    if (!ValidLaunch(width, height, rays.size()))
        throw std::invalid_argument("Launch dimensions must match the ray count");

    auto& state = *m_State;
    if (!samples.empty())
    {
        if (indicesOnly || samples.size() != rays.size() || !state.shading.HasInstances())
            throw std::invalid_argument("Expected one material sample per ray and an uploaded scene");
        state.materialSamples.Reserve(samples.size_bytes());
    }
    std::vector<ProbeHit> result(rays.size());
    if (indicesOnly)
    {
        for (auto& hit : result)
            hit.primitiveIndex = 0xffffffffu; // Not a valid index for any valid launch.
        state.hits.Upload(result.data(), result.size() * sizeof(ProbeHit));
    }
    else
    {
        state.rays.Upload(rays.data(), rays.size_bytes());
        state.hits.Reserve(result.size() * sizeof(ProbeHit));
    }
    state.Launch(width, height, indicesOnly, !samples.empty());
    CUDA(cuMemcpyDtoH(result.data(), state.hits.data, result.size() * sizeof(ProbeHit)));
    if (!indicesOnly)
    {
        const auto finite = [](Vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
        if (!samples.empty())
            CUDA(cuMemcpyDtoH(samples.data(), state.materialSamples.data, samples.size_bytes()));
        for (size_t i = 0; i < result.size(); ++i)
        {
            const auto& hit = result[i];
            if (hit.hit > 1 ||
                (hit.hit && (!std::isfinite(hit.t) || !finite(hit.worldNormal) || !finite(hit.barycentrics))))
                throw std::runtime_error("OptiX returned invalid hit data");
            if (hit.hit && !samples.empty())
            {
                const auto& s = samples[i];
                if (!finite(s.baseColor) || !finite(s.normal) || !finite(s.emissive) || !std::isfinite(s.alpha) ||
                    !std::isfinite(s.metallic) || !std::isfinite(s.roughness) || !std::isfinite(s.occlusion))
                    throw std::runtime_error("OptiX returned invalid material data");
            }
        }
    }
    std::fprintf(stderr, "[OptiX] launch %ux%u GAS=%zu IAS=%u\n", width, height, state.geometry.MeshCount(),
                 state.geometry.InstanceCount());
    return result;
}
}
