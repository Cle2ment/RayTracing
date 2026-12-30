#include "SceneTrace.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace rt
{
std::vector<Instance> TraceInstances(const ScenePacket& scene)
{
    std::vector<Instance> instances(scene.objects.size());
    for (size_t i = 0; i < instances.size(); ++i)
    {
        const auto& obj = scene.objects[i];
        auto& instance = instances[i];
        instance.id = static_cast<unsigned>(i);
        instance.mesh = obj.mesh;
        std::copy(obj.world.begin(), obj.world.end(), instance.transform);
    }
    return instances;
}

SurfaceHit ResolveHit(const ScenePacket& scene, const ProbeHit& hit)
{
    if (hit.hit != 1)
        throw std::invalid_argument("Expected a surface hit");
    const auto& obj = scene.objects.at(hit.instanceId);
    const auto& tri = scene.meshes.at(obj.mesh).triangles.at(hit.primitiveIndex);
    const auto& part = scene.surfaces.at(obj.mesh).at(tri.materialSlot);
    SurfaceHit result{obj.id,          obj.mesh, tri.materialSlot, scene.MaterialIndex(obj, tri.materialSlot),
                      hit.worldNormal, {},       !part.uvs.empty()};
    const float weights[] = {hit.barycentrics.x, hit.barycentrics.y, hit.barycentrics.z};
    glm::vec3 normal(0);
    for (unsigned i = 0; i < 3; ++i)
    {
        const auto vertex = tri.indices[i] - part.firstVertex;
        if (result.hasUV)
        {
            const auto& uv = part.uvs.at(vertex);
            result.uv[0] += weights[i] * uv[0];
            result.uv[1] += weights[i] * uv[1];
        }
        if (!part.normals.empty())
        {
            const auto& n = part.normals.at(vertex);
            normal += weights[i] * glm::vec3(n.x, n.y, n.z);
        }
    }
    if (!std::isfinite(result.uv[0]) || !std::isfinite(result.uv[1]))
        throw std::runtime_error("Non-finite interpolated UV");
    if (!part.normals.empty())
    {
        // Columns of this matrix are the rows of the object transform.
        // Preserve authored normals, independent of mirrored triangle winding.
        const auto& m = obj.world;
        const glm::dmat3 transposed(m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10]);
        const auto n = glm::inverse(transposed) * glm::dvec3(normal);
        const double length = glm::length(n);
        if (!std::isfinite(length))
            throw std::runtime_error("Invalid transformed normal");
        if (length > 0)
        {
            const glm::vec3 unit(n / length);
            result.shadingNormal = {unit.x, unit.y, unit.z};
        }
    }
    return result;
}
}
