#pragma once

#include "Environment.h"
#include "Materials.h"
#include "ScenePacket.h"
#include "TraceResources.h"

#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace rt
{
struct EnvironmentMap;
struct PathLaunch;
struct TraceMetrics;
struct TriangleEmitter;

namespace detail
{
class TraceMaterials
{
public:
    void Initialize(const ScenePacket& scene, TraceMetrics& metrics);
    void UploadMaterials(const ScenePacket& scene, TraceMetrics& metrics);
    void UploadInstances(const ScenePacket& scene);

    [[nodiscard]] const MaterialTable& Table() const { return m_Table; }
    [[nodiscard]] bool HasInstances() const { return m_Table.instances != nullptr; }
    [[nodiscard]] unsigned AovMaterial(unsigned material) const
    {
        if (material == m_Fallback)
            return kNone;
        if (material != kNone && material >= m_Fallback)
            throw std::runtime_error("Invalid material AOV");
        return material;
    }
    [[nodiscard]] size_t AccumulateStorage(double& uploadMs) const;

private:
    struct CudaImage
    {
        CUarray array{};
        CUtexObject handle{};
        double uploadMs{};
        size_t bytes{};

        CudaImage() = default;
        CudaImage(const CudaImage&) = delete;
        CudaImage& operator=(const CudaImage&) = delete;
        ~CudaImage();

        void Upload(const Texture& image);
    };

    DeviceMaterial Pack(const ScenePacket& scene, const Material& src, TraceMetrics& metrics);
    void UploadVertices(const ScenePacket& scene);

    std::unordered_map<unsigned, CudaImage> m_Images;
    Buffer m_Instances, m_Vertices, m_Slots, m_Overrides, m_Materials;
    MaterialTable m_Table{};
    std::unordered_map<unsigned, MaterialInstance> m_Bases;
    std::vector<unsigned> m_Defaults;
    std::vector<MaterialOverride> m_UploadedOverrides;
    unsigned m_Fallback = kNone;
};

class TraceEnvironment
{
public:
    void Upload(const EnvironmentMap& map, TraceMetrics& metrics);

    [[nodiscard]] EnvironmentLaunch LaunchData() const { return m_Launch; }
    [[nodiscard]] size_t AccumulateStorage(double& uploadMs) const;

private:
    Buffer m_Sky;
    EnvironmentLaunch m_Launch{};
};

class TraceEmitters
{
public:
    void Rebuild(const ScenePacket& scene, TraceMetrics& metrics);
    void Bind(PathLaunch& path) const;
    [[nodiscard]] size_t AccumulateStorage(double& uploadMs) const;

private:
    Buffer m_Emitters;
    const TriangleEmitter* m_Lights{};
    unsigned m_Count{};
};
}
}
