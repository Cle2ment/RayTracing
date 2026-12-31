#include "TraceSession.h"
#include "TracePipeline.h"
#include "TraceGeometry.h"
#include "EnvironmentMap.h"
#include "TriangleLights.h"
#include "LaunchParams.h"
#include "PixelIndex.h"
#include "SceneTrace.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <stdexcept>
#include <unordered_map>

namespace
{
using rt::detail::Buffer;
using rt::detail::Clock;
using rt::detail::Milliseconds;
using rt::detail::Release;

struct CudaImage
{
    CUarray array{};
    CUtexObject handle{};
    double uploadMs{};
    size_t bytes{};

    CudaImage() = default;
    CudaImage(const CudaImage&) = delete;
    CudaImage& operator=(const CudaImage&) = delete;

    ~CudaImage()
    {
        if (handle)
            Release(cuTexObjectDestroy(handle), "cuTexObjectDestroy");
        if (array)
            Release(cuArrayDestroy(array), "cuArrayDestroy");
    }

    void Upload(const rt::Texture& image)
    {
        CUDA_ARRAY_DESCRIPTOR desc{};
        desc.Width = image.width;
        desc.Height = image.height;
        desc.Format = image.bits == 8 ? CU_AD_FORMAT_UNSIGNED_INT8 : CU_AD_FORMAT_UNSIGNED_INT16;
        desc.NumChannels = 4;
        CUDA(cuArrayCreate(&array, &desc));
        CUDA_MEMCPY2D copy{};
        copy.srcMemoryType = CU_MEMORYTYPE_HOST;
        copy.srcHost = image.pixels.data();
        copy.srcPitch = image.width * 4 * (image.bits / 8);
        copy.dstMemoryType = CU_MEMORYTYPE_ARRAY;
        copy.dstArray = array;
        copy.WidthInBytes = copy.srcPitch;
        copy.Height = image.height;
        bytes = copy.srcPitch * copy.Height;
        const auto start = Clock::now();
        CUDA(cuMemcpy2D(&copy));
        uploadMs = Milliseconds(start);

        // One point-sampled array per image. Wrap and color space belong to the binding.
        CUDA_RESOURCE_DESC resource{};
        resource.resType = CU_RESOURCE_TYPE_ARRAY;
        resource.res.array.hArray = array;
        CUDA_TEXTURE_DESC sampler{};
        sampler.addressMode[0] = sampler.addressMode[1] = CU_TR_ADDRESS_MODE_CLAMP;
        sampler.filterMode = CU_TR_FILTER_MODE_POINT;
        CUDA(cuTexObjectCreate(&handle, &resource, &sampler, nullptr));
    }
};

template <typename T> const T* UploadTable(Buffer& buffer, const std::vector<T>& values)
{
    if (values.empty())
        return nullptr;
    buffer.Upload(values.data(), values.size() * sizeof(T));
    return reinterpret_cast<const T*>(buffer.data);
}

float Handedness(const rt::Transform& m)
{
    const double a = m[0], b = m[1], c = m[2];
    const double d = m[4], e = m[5], f = m[6];
    const double g = m[8], h = m[9], i = m[10];
    return a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g) < 0 ? -1.0f : 1.0f;
}

struct MaterialResources
{
    std::unordered_map<unsigned, CudaImage> images;
    Buffer instances, vertices, slots, overrides, materials, samples;
    rt::MaterialTable table{};
    std::unordered_map<unsigned, rt::MaterialInstance> bases;
    std::vector<unsigned> defaults;
    std::vector<rt::MaterialOverride> uploadedOverrides;
    unsigned fallback = rt::kNone;

    rt::DeviceMaterial Pack(const rt::ScenePacket& scene, const rt::Material& src, rt::TraceMetrics& metrics)
    {
        const auto& c = src.baseColor;
        rt::DeviceMaterial dst{{c[0], c[1], c[2]},
                               c[3],
                               src.metallic,
                               src.roughness,
                               src.emissive,
                               src.normalScale,
                               src.occlusionStrength,
                               src.alphaCutoff,
                               src.alphaMode,
                               src.doubleSided,
                               {}};
        for (size_t i = 0; i < src.textures.size(); ++i)
        {
            const auto& binding = src.textures[i];
            if (binding.image == rt::kNone)
                continue;
            const auto& image = scene.images.at(binding.image);
            auto [it, inserted] = images.try_emplace(binding.image);
            if (inserted)
            {
                it->second.Upload(image);
                ++metrics.textureUploads;
            }
            dst.textures[i] = {it->second.handle, image.width, image.height, binding.wrapS, binding.wrapT, binding.mag};
        }
        return dst;
    }

    void UploadMaterials(const rt::ScenePacket& scene, rt::TraceMetrics& metrics)
    {
        if (scene.materials.size() >= rt::kNone)
            throw std::invalid_argument("Invalid material count");
        const unsigned count = static_cast<unsigned>(scene.materials.size());
        for (unsigned index : defaults)
            if (index != rt::kNone && index >= count)
                throw std::invalid_argument("Invalid default material index");
        std::vector<rt::DeviceMaterial> packed;
        packed.reserve(scene.materials.size() + 1);
        for (const auto& material : scene.materials)
        {
            if (material.alphaMode == 2)
                throw std::invalid_argument("BLEND is not supported by the GPU material pass");
            packed.push_back(Pack(scene, material, metrics));
        }
        rt::Material defaultMaterial;
        defaultMaterial.metallic = defaultMaterial.roughness = 1;
        packed.push_back(Pack(scene, defaultMaterial, metrics));
        table.materials = UploadTable(materials, packed);
        ++metrics.materialUploads;
        if (fallback == rt::kNone ||
            (fallback != count && std::find(defaults.begin(), defaults.end(), rt::kNone) != defaults.end()))
        {
            auto resolved = defaults;
            std::replace(resolved.begin(), resolved.end(), rt::kNone, count);
            table.slots = UploadTable(slots, resolved);
        }
        fallback = count;
    }

    void UploadVertices(const rt::ScenePacket& scene)
    {
        std::vector<rt::VertexAttributes> attributes;
        for (const auto& obj : scene.objects)
        {
            auto [it, inserted] = bases.try_emplace(obj.mesh);
            if (!inserted)
                continue;
            auto& base = it->second;
            base.vertices = static_cast<unsigned>(attributes.size());
            base.slots = static_cast<unsigned>(defaults.size());
            attributes.resize(attributes.size() + scene.meshes.at(obj.mesh).positions.size());
            for (const auto& part : scene.surfaces.at(obj.mesh))
            {
                defaults.push_back(part.material);
                auto* dst = attributes.data() + base.vertices + part.firstVertex;
                // glTF: a primitive without normals uses flat shading and ignores supplied tangents.
                for (size_t i = 0; i < part.normals.size(); ++i)
                {
                    dst[i].normal = part.normals[i];
                    if (part.tangents.empty())
                        continue;
                    const auto& t = part.tangents[i];
                    dst[i].tangent = {t[0], t[1], t[2]};
                    dst[i].sign = t[3];
                }
                for (size_t i = 0; i < part.uvs.size(); ++i)
                {
                    dst[i].u = part.uvs[i][0];
                    dst[i].v = part.uvs[i][1];
                }
            }
        }
        table.vertices = UploadTable(vertices, attributes);
    }

    void UploadInstances(const rt::ScenePacket& scene)
    {
        std::vector<rt::MaterialInstance> objects;
        std::vector<rt::MaterialOverride> edits;
        objects.reserve(scene.objects.size());
        for (const auto& obj : scene.objects)
        {
            auto instance = bases.at(obj.mesh);
            instance.handedness = Handedness(obj.world);
            instance.overrides = static_cast<unsigned>(edits.size());
            instance.overrideCount = static_cast<unsigned>(obj.overrides.size());
            for (const auto& [slot, material] : obj.overrides)
            {
                if (material >= fallback)
                    throw std::invalid_argument("Invalid material override");
                edits.push_back({slot, material});
            }
            objects.push_back(instance);
        }
        table.instances = UploadTable(instances, objects);
        if (!std::equal(edits.begin(), edits.end(), uploadedOverrides.begin(), uploadedOverrides.end(),
                        [](auto a, auto b) { return a.slot == b.slot && a.material == b.material; }))
        {
            table.overrides = UploadTable(overrides, edits);
            uploadedOverrides.swap(edits);
        }
    }
};

}

namespace rt
{
struct TraceSession::State
{
    // Destroy after every CUDA-backed scene and render resource.
    detail::TracePipeline pipeline;
    detail::TraceGeometry geometry;
    MaterialResources shading;
    Buffer sky, radiance, emitters, accumulation, aovs, sums;
    std::vector<uint64_t> objectIds;
    unsigned materialCount{};
    unsigned batchSamples{};
    TraceMetrics metrics;
    bool countRays{};
    Buffer rayCounts;
    std::vector<unsigned> hostCounts;
    PathLaunch path{};
    EnvironmentLaunch environment{};
    Buffer rays, hits;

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
        const LaunchParams launch{geometry.Scene(),
                                  geometry.Geometries(),
                                  reinterpret_cast<const ProbeRay*>(rays.data),
                                  reinterpret_cast<ProbeHit*>(hits.data),
                                  geometry.InstanceCount(),
                                  indicesOnly,
                                  shading.table,
                                  sample ? reinterpret_cast<MaterialSample*>(shading.samples.data) : nullptr,
                                  lighting,
                                  lighting.output ? path : PathLaunch{}};
        pipeline.Launch(launch, width, height);
    }

    void UpdateObjectIds(const ScenePacket& packet)
    {
        objectIds.clear();
        objectIds.reserve(packet.objects.size());
        for (const auto& object : packet.objects)
            objectIds.push_back(object.id);
    }

    void UploadMaterials(const ScenePacket& packet)
    {
        shading.UploadMaterials(packet, metrics);
        materialCount = shading.fallback;
    }

    void BuildLights(const ScenePacket& packet)
    {
        const auto lights = BuildTriangleLights(packet);
        ++metrics.lightBuilds;
        path.lights = UploadTable(emitters, lights);
        path.lightCount = static_cast<unsigned>(lights.size());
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
    {
        state.shading.UploadVertices(scene);
        state.UploadMaterials(scene);
        state.shading.UploadInstances(scene);
    }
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
        m_State->BuildLights(scene);
    }
}

void TraceSession::SetEnvironment(const EnvironmentMap& map)
{
    if (!ValidLaunch(map.width, map.height, map.texels.size()))
        throw std::invalid_argument("Invalid environment dimensions");
    auto& state = *m_State;
    state.environment.texels = UploadTable(state.sky, map.texels);
    state.environment.width = map.width;
    state.environment.height = map.height;
    ++state.metrics.skyUploads;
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
    if (!state.shading.table.instances)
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
    if (materials && !state.shading.table.instances)
        throw std::invalid_argument("Material updates require an uploaded material scene");
    if (instances)
    {
        state.geometry.UpdateInstances(scene.meshes, TraceInstances(scene), state.metrics);
        state.UpdateObjectIds(scene);
    }
    else if ((materials || lights) && scene.objects.size() != state.geometry.InstanceCount())
        throw std::invalid_argument("Scene instance count changed without an instance update");
    if (materials)
        state.UploadMaterials(scene);
    if ((instances || materials) && state.shading.table.instances)
        state.shading.UploadInstances(scene);
    if (lights)
        state.BuildLights(scene);
}

TraceMetrics TraceSession::Metrics() const
{
    const auto& s = *m_State;
    auto result = s.metrics;
    const auto& m = s.shading;
    size_t bytes = s.geometry.ResidentBytes() + s.pipeline.ParameterBytes();
    for (const auto& [id, texture] : m.images)
    {
        bytes += texture.bytes;
        result.uploadMs += texture.uploadMs;
    }
    for (const auto* b : {&m.vertices, &m.instances, &m.overrides, &m.slots, &m.materials, &s.sky, &s.emitters})
    {
        bytes += b->capacity;
        result.uploadMs += b->uploadMs;
    }
    for (const auto* b : {&s.radiance, &s.rays, &s.hits, &m.samples, &s.accumulation, &s.sums, &s.aovs, &s.rayCounts})
        bytes += b->capacity;
    result.peakBytes = s.pipeline.RecordBytes() + std::max(s.geometry.PeakBytes(), bytes);
    return result;
}

void TraceSession::Illuminate(std::span<const ProbeRay> rays, std::span<Vec3> output, unsigned firstPixel,
                              unsigned samples, unsigned seed, float maxDistance, std::span<FilmAov> layers,
                              std::uint64_t deviceOutput)
{
    auto& state = *m_State;
    auto lighting = state.environment;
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
    state.shading.samples.Reserve(rays.size() * sizeof(MaterialSample));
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
        if (pixel.material == state.materialCount)
            pixel.material = kNone;
        if (pixel.material != kNone && pixel.material >= state.materialCount)
            throw std::runtime_error("Invalid material AOV");
    }
}

TraceSession::~TraceSession() = default;

std::vector<ProbeHit> TraceSession::Trace(std::span<const ProbeRay> rays, unsigned width, unsigned height,
                                          bool indicesOnly, std::span<MaterialSample> samples)
{
    if (!ValidLaunch(width, height, rays.size()))
        throw std::invalid_argument("Launch dimensions must match the ray count");

    auto& state = *m_State;
    auto& shading = state.shading;
    if (!samples.empty())
    {
        if (indicesOnly || samples.size() != rays.size() || !shading.table.instances)
            throw std::invalid_argument("Expected one material sample per ray and an uploaded scene");
        shading.samples.Reserve(samples.size_bytes());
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
            CUDA(cuMemcpyDtoH(samples.data(), shading.samples.data, samples.size_bytes()));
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
