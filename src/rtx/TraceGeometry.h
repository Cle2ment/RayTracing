#pragma once

#include "LaunchParams.h"
#include "TraceResources.h"

#include <span>
#include <unordered_map>

namespace rt
{
struct Mesh;
struct TraceMetrics;

namespace detail
{
class TraceGeometry
{
public:
    // The pipeline must keep its CUDA context current until this geometry is destroyed.
    explicit TraceGeometry(OptixDeviceContext context) : m_Context(context) {}
    TraceGeometry(const TraceGeometry&) = delete;
    TraceGeometry& operator=(const TraceGeometry&) = delete;

    void Initialize(std::span<const Mesh> meshes, std::span<const Instance> instances, TraceMetrics& metrics);
    void UpdateInstances(std::span<const Mesh> meshes, std::span<const Instance> instances, TraceMetrics& metrics);

    [[nodiscard]] OptixTraversableHandle Scene() const { return m_Scene; }
    [[nodiscard]] const ProbeGeometry* Geometries() const
    {
        return reinterpret_cast<const ProbeGeometry*>(m_Geometries.data);
    }
    [[nodiscard]] unsigned InstanceCount() const { return m_InstanceCount; }
    [[nodiscard]] size_t MeshCount() const { return m_MeshGas.size(); }
    [[nodiscard]] size_t GeometryBytes() const { return m_MeshBytes + m_Geometries.capacity; }
    [[nodiscard]] size_t GasBytes() const { return m_GasBytes; }
    [[nodiscard]] size_t IasBytes() const { return m_Ias.capacity; }
    [[nodiscard]] size_t PeakBytes() const { return m_PeakBytes; }
    [[nodiscard]] size_t BuildTemporaryPeakBytes() const { return m_BuildTemporaryPeakBytes; }

private:
    enum class GasPolicy
    {
        BuildMissing,
        ReuseOnly
    };

    struct MeshGas
    {
        Buffer positions, triangles, gas;
        OptixTraversableHandle handle{};
        ProbeGeometry geometry{};
    };

    void BuildScene(std::span<const Mesh> meshes, std::span<const Instance> instances, GasPolicy policy,
                    TraceMetrics& metrics);
    void BuildMesh(const Mesh& mesh, MeshGas& storage, TraceMetrics& metrics);
    OptixTraversableHandle Build(const OptixBuildInput& input, Buffer& storage, size_t temporaryBytes,
                                 TraceMetrics& metrics);

    OptixDeviceContext m_Context;
    std::unordered_map<unsigned, MeshGas> m_MeshGas;
    Buffer m_Geometries, m_Ias;
    OptixTraversableHandle m_Scene{};
    unsigned m_InstanceCount{};
    size_t m_MeshBytes{}, m_GasBytes{};
    size_t m_PeakBytes{}, m_BuildTemporaryPeakBytes{};
};
}
}
