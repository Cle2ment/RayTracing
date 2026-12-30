#include "LaunchParams.h"
#include "PathTrace.cuh"
#include "Integrator.cuh"
#include "Materials.cuh"
#include "PixelIndex.h"

extern "C"
{
    __constant__ rt::LaunchParams params;
}

extern "C" __global__ void __raygen__probe()
{
    const uint3 pixel = optixGetLaunchIndex();
    const uint3 dimensions = optixGetLaunchDimensions();
    const unsigned index = rt::PixelIndex(pixel.x, pixel.y, dimensions.x);
    if (params.indicesOnly)
    {
        // Use a separate slot mapping so a bad production index is observable safely.
        const unsigned slot = pixel.x * dimensions.y + pixel.y;
        params.hits[slot].primitiveIndex = index;
        return;
    }
    const rt::ProbeRay ray = params.rays[index];
    if (params.path.bounces)
    {
        rt::path::RenderPixel(params, ray, index);
        return;
    }
    rt::integrator::TraceSurface(params, ray, index);
    if (params.environment.output)
        params.environment.output[index] =
            rt::integrator::DirectEnvironment(params.environment, params.scene, ray, params.hits[index],
                                              params.samples ? params.samples + index : nullptr, index);
}

extern "C" __global__ void __miss__probe()
{
    const unsigned index = optixGetPayload_0();
    if (rt::integrator::IsShadow(index, params.path))
    {
        optixSetPayload_0(0);
        return;
    }
    params.hits[index] = {};
    if (params.samples)
        params.samples[index] = {};
}

static __forceinline__ __device__ const rt::Triangle* HitTriangle(unsigned instance, unsigned primitive)
{
    if (instance >= params.instanceCount)
        return nullptr;
    const auto& geometry = params.geometries[instance];
    if (primitive >= geometry.triangleCount)
        return nullptr;
    const auto& tri = geometry.triangles[primitive];
    if (tri.indices[0] >= geometry.vertexCount || tri.indices[1] >= geometry.vertexCount ||
        tri.indices[2] >= geometry.vertexCount)
        return nullptr;
    return &tri;
}

static __forceinline__ __device__ rt::Vec3 HitWeights()
{
    const float2 uv = optixGetTriangleBarycentrics();
    return {1.0f - uv.x - uv.y, uv.x, uv.y};
}

extern "C" __global__ void __anyhit__material()
{
    if (!params.samples)
        return;
    const unsigned instance = optixGetInstanceIndex();
    const unsigned primitive = optixGetPrimitiveIndex();
    const unsigned payload = optixGetPayload_0();
    if (params.path.bounces || payload == rt::integrator::kShadowPayload)
    {
        const auto pixel = optixGetLaunchIndex();
        const auto& source = params.hits[rt::PixelIndex(pixel.x, pixel.y, optixGetLaunchDimensions().x)];
        // A ray leaving a planar triangle cannot hit that same triangle again.
        const unsigned target = payload & ~rt::integrator::kShadowBit;
        const auto& path = params.path;
        const bool endpoint = (payload & rt::integrator::kShadowBit) && target < path.lightCount &&
                              path.lights[target].instance == instance && path.lights[target].primitive == primitive;
        if (endpoint || (source.hit && source.instanceId == optixGetInstanceId() && source.primitiveIndex == primitive))
        {
            optixIgnoreIntersection();
            return;
        }
    }
    const auto* tri = HitTriangle(instance, primitive);
    if (!tri)
        return; // Let closest-hit report the invalid-geometry sentinel if this candidate wins.
    const auto& table = params.table;
    const auto& entry = table.instances[instance];
    const auto& material = table.materials[rt::ResolveMaterial(table, entry, tri->materialSlot)];
    // Use object-space facing, even if the instance transform has negative determinant.
    if (!material.doubleSided && !optixIsTriangleFrontFaceHit())
    {
        optixIgnoreIntersection();
        return;
    }
    if (material.alphaMode == rt::kMask)
    {
        const auto* vertices = table.vertices + entry.vertices;
        const auto uv = rt::InterpolateUV(vertices[tri->indices[0]], vertices[tri->indices[1]],
                                          vertices[tri->indices[2]], HitWeights());
        if (material.alpha * rt::SampleTexture(material.textures[0], uv).w < material.alphaCutoff)
            optixIgnoreIntersection();
    }
}

extern "C" __global__ void __closesthit__probe()
{
    const unsigned index = optixGetPayload_0();
    auto& hit = params.hits[index];
    // Invalid geometry is not a miss. The host rejects this sentinel.
    hit.hit = 2;
    const unsigned instance = optixGetInstanceIndex();
    const unsigned primitive = optixGetPrimitiveIndex();
    const auto* tri = HitTriangle(instance, primitive);
    if (!tri)
    {
        if (params.samples)
            params.samples[index] = {};
        return;
    }
    const auto* positions = params.geometries[instance].positions;
    const auto a = positions[tri->indices[0]];
    const auto e1 = rt::Sub(positions[tri->indices[1]], a);
    const auto e2 = rt::Sub(positions[tri->indices[2]], a);
    // Cross the transformed edges to preserve winding even for a mirrored instance.
    const auto u = rt::ToVec3(optixTransformVectorFromObjectToWorldSpace(rt::ToFloat3(e1)));
    const auto v = rt::ToVec3(optixTransformVectorFromObjectToWorldSpace(rt::ToFloat3(e2)));
    const auto winding = rt::Unit(rt::Cross(u, v));
    const auto weights = HitWeights();
    if (params.environment.output)
        params.environment.output[index] =
            rt::integrator::SurfacePoint(a, positions[tri->indices[1]], positions[tri->indices[2]], weights);
    hit = {1, optixGetInstanceId(), primitive, optixGetRayTmax(), weights, winding};

    if (params.samples)
    {
        const auto& table = params.table;
        const auto& entry = table.instances[instance];
        const unsigned materialIndex = rt::ResolveMaterial(table, entry, tri->materialSlot);
        const auto& material = table.materials[materialIndex];
        const auto* vertices = table.vertices + entry.vertices;
        const auto& va = vertices[tri->indices[0]];
        const auto& vb = vertices[tri->indices[1]];
        const auto& vc = vertices[tri->indices[2]];
        const auto uv = rt::InterpolateUV(va, vb, vc, weights);
        const auto normal = rt::SampleNormal(material, entry, va, vb, vc, weights, uv, e1, e2, winding);
        params.samples[index] = rt::SampleMaterial(material, materialIndex, uv, normal);
    }
}
