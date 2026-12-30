#pragma once

#include "Environment.cuh"
#include "LaunchParams.h"
#include "Materials.cuh"

#include <cfloat>

namespace rt::integrator
{
using namespace rt::env;

// A valid launch can have at most ~0u pixels, so this is not a pixel index.
inline constexpr unsigned kShadowPayload = ~0u;

// Only path launches encode a sampled emitter in the high-bit shadow range.
// Probe launches keep all 32 index bits except the original miss sentinel.
inline constexpr unsigned kShadowBit = 1u << 31;
__device__ inline bool IsShadow(unsigned payload, const PathLaunch& path)
{
    return payload == kShadowPayload || (path.bounces && (payload & kShadowBit));
}

__device__ inline void TraceSurface(const LaunchParams& launch, const ProbeRay& ray, unsigned index)
{
    unsigned payload = index;
    optixTrace(launch.scene, ToFloat3(ray.origin), ToFloat3(ray.direction), 0.0f, 1.0e30f, 0.0f, 0xff,
               launch.samples ? OPTIX_RAY_FLAG_NONE : OPTIX_RAY_FLAG_DISABLE_ANYHIT, 0, 1, 0, payload);
}

// Reconstruct from the triangle, not origin + t * direction: the latter
// loses small gaps with distant cameras. Add translation last, in double.
__device__ inline Vec3 SurfacePoint(Vec3 a, Vec3 b, Vec3 c, Vec3 w)
{
    const double u = w.y, v = w.z;
    const double x = a.x + u * (double(b.x) - a.x) + v * (double(c.x) - a.x);
    const double y = a.y + u * (double(b.y) - a.y) + v * (double(c.y) - a.y);
    const double z = a.z + u * (double(b.z) - a.z) + v * (double(c.z) - a.z);
    float m[12];
    optixGetObjectToWorldTransformMatrix(m);
    return {static_cast<float>(m[0] * x + m[1] * y + m[2] * z + m[3]),
            static_cast<float>(m[4] * x + m[5] * y + m[6] * z + m[7]),
            static_cast<float>(m[8] * x + m[9] * y + m[10] * z + m[11])};
}

__device__ inline float OffsetCoordinate(float p, float n)
{
    // Just one representable step. Any-hit also excludes the source triangle.
    return n == 0 || !isfinite(p) ? p : nextafterf(p, n > 0 ? FLT_MAX : -FLT_MAX);
}

__device__ inline Vec3 OffsetOrigin(Vec3 p, Vec3 ng)
{
    return {OffsetCoordinate(p.x, ng.x), OffsetCoordinate(p.y, ng.y), OffsetCoordinate(p.z, ng.z)};
}

__device__ inline bool Visible(OptixTraversableHandle scene, Vec3 origin, Vec3 direction, float limit = FLT_MAX,
                               unsigned target = kShadowPayload)
{
    unsigned payload = kShadowBit | target; // Occluded unless miss writes zero.
    optixTrace(scene, ToFloat3(origin), ToFloat3(direction), 0.0f, limit, 0.0f, 0xff,
               OPTIX_RAY_FLAG_TERMINATE_ON_FIRST_HIT | OPTIX_RAY_FLAG_DISABLE_CLOSESTHIT, 0, 1, 0, payload);
    return payload == 0;
}

__device__ inline Vec3 DirectEnvironment(const EnvironmentLaunch& env, OptixTraversableHandle scene,
                                         const ProbeRay& ray, const ProbeHit& hit, const MaterialSample* sample,
                                         unsigned index)
{
    const auto count = static_cast<unsigned long long>(env.width) * env.height;
    if (count == 0 || count > ~0u || !env.texels || !isfinite(env.maxDistance) || hit.hit > 1 ||
        !Finite(ray.direction) || !Finite(ray.origin))
        return InvalidLighting();
    const double dx = ray.direction.x, dy = ray.direction.y, dz = ray.direction.z;
    const double length = sqrt(dx * dx + dy * dy + dz * dz);
    if (!(length > 0.0))
        return InvalidLighting();
    if (!hit.hit)
        return Background(env, ray.direction, length);
    if (!isfinite(hit.t) || hit.t < 0.0f || !Finite(hit.barycentrics) || !Finite(hit.worldNormal) ||
        !(Dot(hit.worldNormal, hit.worldNormal) > 0.0f) || !sample || !Finite(sample->normal) ||
        !(Dot(sample->normal, sample->normal) > 0.0f) || !Finite(sample->baseColor) || !Finite(sample->emissive) ||
        !isfinite(sample->metallic) || !isfinite(sample->alpha) || !isfinite(sample->roughness) ||
        !isfinite(sample->occlusion))
        return InvalidLighting();
    // Camera rays are not normalized: t measures axial distance from the near plane.
    if (env.maxDistance > 0.0f && hit.t > env.maxDistance)
        return Background(env, ray.direction, length);
    if (env.samples == 0)
        return InvalidLighting();

    const float facing = Dot(hit.worldNormal, ray.direction);
    const auto ng = facing > 0.0f ? Scale(hit.worldNormal, -1.0f) : hit.worldNormal;
    // Closest-hit stored the surface point in this pixel's slot before
    // raygen replaces it with the final radiance.
    const Vec3 p = env.output[index];
    const Vec3 origin = OffsetOrigin(p, ng);
    if (!Finite(origin))
        return InvalidLighting();

    Random rng{(static_cast<unsigned long long>(env.seed) << 32) | (env.firstPixel + index)};
    double3 sum{};
    for (unsigned s = 0; s < env.samples; ++s)
    {
        Vec3 wi;
        const auto* sky = SampleSky(env, rng, wi);
        if (!sky)
            return InvalidLighting();
        const auto& texel = *sky;
        const float cosine = Dot(sample->normal, wi);
        if (cosine <= 0.0f || Dot(ng, wi) <= 0.0f || !Visible(scene, origin, wi))
            continue;
        const double weight = static_cast<double>(cosine) / texel.pdf;
        sum.x += texel.radiance.x * weight;
        sum.y += texel.radiance.y * weight;
        sum.z += texel.radiance.z * weight;
    }
    const double diffuse = (1.0 - sample->metallic) / (kPi * env.samples);
    return {static_cast<float>(sample->emissive.x + sample->baseColor.x * diffuse * sum.x),
            static_cast<float>(sample->emissive.y + sample->baseColor.y * diffuse * sum.y),
            static_cast<float>(sample->emissive.z + sample->baseColor.z * diffuse * sum.z)};
}
}
