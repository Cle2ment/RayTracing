#include "TraceGeometry.h"
#include "TraceSession.h"

#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace rt::detail
{
void TraceGeometry::Initialize(std::span<const Mesh> meshes, std::span<const Instance> instances, TraceMetrics& metrics)
{
    BuildScene(meshes, instances, GasPolicy::BuildMissing, metrics);
}

void TraceGeometry::UpdateInstances(std::span<const Mesh> meshes, std::span<const Instance> instances,
                                    TraceMetrics& metrics)
{
    BuildScene(meshes, instances, GasPolicy::ReuseOnly, metrics);
}

OptixTraversableHandle TraceGeometry::Build(const OptixBuildInput& input, Buffer& storage, size_t temporaryBytes,
                                            TraceMetrics& metrics)
{
    const auto start = Clock::now();
    OptixAccelBuildOptions options{};
    options.operation = OPTIX_BUILD_OPERATION_BUILD;
    OptixAccelBufferSizes sizes{};
    OPTIX(optixAccelComputeMemoryUsage(m_Context, &options, &input, 1, &sizes));
    Buffer scratch;
    scratch.Reserve(sizes.tempSizeInBytes);
    const size_t oldCapacity = storage.capacity;
    storage.Reserve(sizes.outputSizeInBytes);

    OptixTraversableHandle handle{};
    OPTIX(optixAccelBuild(m_Context, nullptr, &options, &input, 1, scratch.data, scratch.capacity, storage.data,
                          storage.capacity, &handle, nullptr, 0));
    CUDA(cuStreamSynchronize(nullptr)); // Scratch and build inputs may now be released.
    const double elapsed = Milliseconds(start);
    if (input.type == OPTIX_BUILD_INPUT_TYPE_INSTANCES)
    {
        metrics.iasMs += elapsed;
        ++metrics.iasBuilds;
    }
    else
    {
        metrics.gasMs += elapsed;
        ++metrics.gasBuilds;
    }
    m_ResidentBytes += storage.capacity - oldCapacity;
    m_PeakBytes = std::max(m_PeakBytes, m_ResidentBytes + temporaryBytes + scratch.capacity);
    return handle;
}

void TraceGeometry::BuildMesh(const Mesh& mesh, MeshGas& storage, TraceMetrics& metrics)
{
    if (mesh.positions.empty() || mesh.triangles.empty() || mesh.positions.size() > UINT32_MAX ||
        mesh.triangles.size() > UINT32_MAX)
        throw std::invalid_argument("Invalid mesh or instance count");
    for (const auto& triangle : mesh.triangles)
        for (unsigned index : triangle.indices)
            if (index >= mesh.positions.size())
                throw std::invalid_argument("Triangle vertex index out of range");

    storage.positions.Upload(mesh.positions.data(), mesh.positions.size() * sizeof(Vec3));
    storage.triangles.Upload(mesh.triangles.data(), mesh.triangles.size() * sizeof(Triangle));
    const unsigned flags = OPTIX_GEOMETRY_FLAG_NONE;
    OptixBuildInput geometry{};
    geometry.type = OPTIX_BUILD_INPUT_TYPE_TRIANGLES;
    auto& array = geometry.triangleArray;
    array.vertexBuffers = &storage.positions.data;
    array.vertexFormat = OPTIX_VERTEX_FORMAT_FLOAT3;
    array.vertexStrideInBytes = sizeof(Vec3);
    array.numVertices = static_cast<unsigned>(mesh.positions.size());
    array.indexBuffer = storage.triangles.data;
    array.indexFormat = OPTIX_INDICES_FORMAT_UNSIGNED_INT3;
    array.indexStrideInBytes = sizeof(Triangle);
    array.numIndexTriplets = static_cast<unsigned>(mesh.triangles.size());
    array.flags = &flags;
    array.numSbtRecords = 1;
    m_ResidentBytes += storage.positions.capacity + storage.triangles.capacity;
    metrics.uploadMs += storage.positions.uploadMs + storage.triangles.uploadMs;
    storage.handle = Build(geometry, storage.gas, 0, metrics);
    storage.geometry = {reinterpret_cast<const Vec3*>(storage.positions.data),
                        reinterpret_cast<const Triangle*>(storage.triangles.data), array.numVertices,
                        array.numIndexTriplets};
}

void TraceGeometry::BuildScene(std::span<const Mesh> meshes, std::span<const Instance> instances, GasPolicy policy,
                               TraceMetrics& metrics)
{
    if (meshes.empty() || instances.empty() || instances.size() > UINT32_MAX)
        throw std::invalid_argument("Invalid mesh or instance count");

    unsigned maxId{};
    OPTIX(optixDeviceContextGetProperty(m_Context, OPTIX_DEVICE_PROPERTY_LIMIT_MAX_INSTANCE_ID, &maxId, sizeof(maxId)));
    std::vector<OptixInstance> descriptors(instances.size());
    std::vector<ProbeGeometry> instanceGeometries(instances.size());
    for (size_t i = 0; i < instances.size(); ++i)
    {
        const auto& src = instances[i];
        if (src.id > maxId)
            throw std::invalid_argument("Instance ID exceeds OptiX limit");
        if (src.mesh >= meshes.size())
            throw std::invalid_argument("Instance mesh index out of range");
        auto entry = m_MeshGas.find(src.mesh);
        if (entry == m_MeshGas.end())
        {
            if (policy == GasPolicy::ReuseOnly)
                throw std::invalid_argument("Instance update requires an existing mesh GAS");
            entry = m_MeshGas.try_emplace(src.mesh).first;
            BuildMesh(meshes[src.mesh], entry->second, metrics);
        }
        const auto& storage = entry->second;
        instanceGeometries[i] = storage.geometry;
        auto& dst = descriptors[i];
        std::copy_n(src.transform, 12, dst.transform);
        dst.instanceId = src.id;
        dst.visibilityMask = 0xff;
        dst.traversableHandle = storage.handle;
    }
    const size_t oldCapacity = m_Geometries.capacity;
    m_Geometries.Upload(instanceGeometries.data(), instanceGeometries.size() * sizeof(ProbeGeometry));
    Buffer uploaded;
    uploaded.Upload(descriptors.data(), descriptors.size() * sizeof(OptixInstance));
    OptixBuildInput world{};
    world.type = OPTIX_BUILD_INPUT_TYPE_INSTANCES;
    world.instanceArray.instances = uploaded.data;
    m_InstanceCount = static_cast<unsigned>(instances.size());
    world.instanceArray.numInstances = m_InstanceCount;
    m_ResidentBytes += m_Geometries.capacity - oldCapacity;
    metrics.uploadMs += m_Geometries.uploadMs + uploaded.uploadMs;
    m_Scene = Build(world, m_Ias, uploaded.capacity, metrics);
}
}
