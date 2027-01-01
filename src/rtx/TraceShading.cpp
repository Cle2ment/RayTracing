#include "TraceShading.h"
#include "EnvironmentMap.h"
#include "LaunchParams.h"
#include "PixelIndex.h"
#include "ScenePacket.h"
#include "TraceSession.h"
#include "TriangleLights.h"

#include <algorithm>
#include <stdexcept>

namespace rt::detail
{
namespace
{
template <typename T> const T* UploadTable(Buffer& buffer, const std::vector<T>& values)
{
    if (values.empty())
        return nullptr;
    buffer.Upload(values.data(), values.size() * sizeof(T));
    return reinterpret_cast<const T*>(buffer.data);
}

float Handedness(const Transform& m)
{
    const double a = m[0], b = m[1], c = m[2];
    const double d = m[4], e = m[5], f = m[6];
    const double g = m[8], h = m[9], i = m[10];
    return a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g) < 0 ? -1.0f : 1.0f;
}
}

TraceMaterials::CudaImage::~CudaImage()
{
    if (handle)
        Release(cuTexObjectDestroy(handle), "cuTexObjectDestroy");
    if (array)
        Release(cuArrayDestroy(array), "cuArrayDestroy");
}

void TraceMaterials::CudaImage::Upload(const Texture& image)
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

void TraceMaterials::Initialize(const ScenePacket& scene, TraceMetrics& metrics)
{
    UploadVertices(scene);
    UploadMaterials(scene, metrics);
    UploadInstances(scene);
}

DeviceMaterial TraceMaterials::Pack(const ScenePacket& scene, const Material& src, TraceMetrics& metrics)
{
    const auto& c = src.baseColor;
    DeviceMaterial dst{{c[0], c[1], c[2]},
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
        if (binding.image == kNone)
            continue;
        const auto& image = scene.images.at(binding.image);
        auto [it, inserted] = m_Images.try_emplace(binding.image);
        if (inserted)
        {
            it->second.Upload(image);
            ++metrics.textureUploads;
        }
        dst.textures[i] = {it->second.handle, image.width, image.height, binding.wrapS, binding.wrapT, binding.mag};
    }
    return dst;
}

void TraceMaterials::UploadMaterials(const ScenePacket& scene, TraceMetrics& metrics)
{
    if (scene.materials.size() >= kNone)
        throw std::invalid_argument("Invalid material count");
    const unsigned count = static_cast<unsigned>(scene.materials.size());
    for (unsigned index : m_Defaults)
        if (index != kNone && index >= count)
            throw std::invalid_argument("Invalid default material index");
    std::vector<DeviceMaterial> packed;
    packed.reserve(scene.materials.size() + 1);
    for (const auto& material : scene.materials)
    {
        if (material.alphaMode == 2)
            throw std::invalid_argument("BLEND is not supported by the GPU material pass");
        packed.push_back(Pack(scene, material, metrics));
    }
    Material defaultMaterial;
    defaultMaterial.metallic = defaultMaterial.roughness = 1;
    packed.push_back(Pack(scene, defaultMaterial, metrics));
    m_Table.materials = UploadTable(m_Materials, packed);
    ++metrics.materialUploads;
    if (m_Fallback == kNone ||
        (m_Fallback != count && std::find(m_Defaults.begin(), m_Defaults.end(), kNone) != m_Defaults.end()))
    {
        auto resolved = m_Defaults;
        std::replace(resolved.begin(), resolved.end(), kNone, count);
        m_Table.slots = UploadTable(m_Slots, resolved);
    }
    m_Fallback = count;
}

void TraceMaterials::UploadVertices(const ScenePacket& scene)
{
    std::vector<VertexAttributes> attributes;
    for (const auto& obj : scene.objects)
    {
        auto [it, inserted] = m_Bases.try_emplace(obj.mesh);
        if (!inserted)
            continue;
        auto& base = it->second;
        base.vertices = static_cast<unsigned>(attributes.size());
        base.slots = static_cast<unsigned>(m_Defaults.size());
        attributes.resize(attributes.size() + scene.meshes.at(obj.mesh).positions.size());
        for (const auto& part : scene.surfaces.at(obj.mesh))
        {
            m_Defaults.push_back(part.material);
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
    m_Table.vertices = UploadTable(m_Vertices, attributes);
}

void TraceMaterials::UploadInstances(const ScenePacket& scene)
{
    std::vector<MaterialInstance> objects;
    std::vector<MaterialOverride> edits;
    objects.reserve(scene.objects.size());
    for (const auto& obj : scene.objects)
    {
        auto instance = m_Bases.at(obj.mesh);
        instance.handedness = Handedness(obj.world);
        instance.overrides = static_cast<unsigned>(edits.size());
        instance.overrideCount = static_cast<unsigned>(obj.overrides.size());
        for (const auto& [slot, material] : obj.overrides)
        {
            if (material >= m_Fallback)
                throw std::invalid_argument("Invalid material override");
            edits.push_back({slot, material});
        }
        objects.push_back(instance);
    }
    m_Table.instances = UploadTable(m_Instances, objects);
    if (!std::equal(edits.begin(), edits.end(), m_UploadedOverrides.begin(), m_UploadedOverrides.end(),
                    [](auto a, auto b) { return a.slot == b.slot && a.material == b.material; }))
    {
        m_Table.overrides = UploadTable(m_Overrides, edits);
        m_UploadedOverrides.swap(edits);
    }
}

void TraceMaterials::AccumulateStorage(TraceMetrics& metrics) const
{
    for (const auto& [id, texture] : m_Images)
    {
        metrics.deviceMemory.textureBytes += texture.bytes;
        metrics.uploadMs += texture.uploadMs;
    }
    for (const auto* b : {&m_Vertices, &m_Instances, &m_Overrides, &m_Slots, &m_Materials})
    {
        metrics.deviceMemory.materialBytes += b->capacity;
        metrics.uploadMs += b->uploadMs;
    }
}

void TraceEnvironment::Upload(const EnvironmentMap& map, TraceMetrics& metrics)
{
    if (!ValidLaunch(map.width, map.height, map.texels.size()))
        throw std::invalid_argument("Invalid environment dimensions");
    m_Launch.texels = UploadTable(m_Sky, map.texels);
    m_Launch.width = map.width;
    m_Launch.height = map.height;
    ++metrics.skyUploads;
}

size_t TraceEnvironment::AccumulateStorage(double& uploadMs) const
{
    uploadMs += m_Sky.uploadMs;
    return m_Sky.capacity;
}

void TraceEmitters::Rebuild(const ScenePacket& scene, TraceMetrics& metrics)
{
    const auto lights = BuildTriangleLights(scene);
    ++metrics.lightBuilds;
    m_Lights = UploadTable(m_Emitters, lights);
    m_Count = static_cast<unsigned>(lights.size());
}

void TraceEmitters::Bind(PathLaunch& path) const
{
    path.lights = m_Lights;
    path.lightCount = m_Count;
}

size_t TraceEmitters::AccumulateStorage(double& uploadMs) const
{
    uploadMs += m_Emitters.uploadMs;
    return m_Emitters.capacity;
}
}
