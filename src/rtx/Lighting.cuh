#pragma once

#include "Environment.cuh"
#include "Integrator.cuh"
#include "LaunchParams.h"
#include "Materials.cuh"
#include "TriangleEmitter.h"

namespace rt::lighting
{
struct LightSample
{
    Vec3 wi, radiance;
    double pdf; // Solid angle density, including discrete emitter selection.
};

__device__ inline double Distance2(Vec3 d)
{
    return double(d.x) * d.x + double(d.y) * d.y + double(d.z) * d.z;
}

__device__ inline double TrianglePdf(const TriangleEmitter& light, Vec3 wi, double distance2)
{
    const double cosine = fabs(static_cast<double>(Dot(light.normal, wi)));
    return cosine > 0 ? light.pmf * distance2 / (cosine * light.area) : 0;
}

__device__ inline const TriangleEmitter* FindLight(const PathLaunch& path, const ProbeHit& hit)
{
    unsigned lo = 0, hi = path.lightCount;
    while (lo < hi)
    {
        const auto mid = lo + (hi - lo) / 2;
        const auto& light = path.lights[mid];
        if (light.instance == hit.instanceId && light.primitive == hit.primitiveIndex)
            return &light;
        if (light.instance < hit.instanceId ||
            (light.instance == hit.instanceId && light.primitive < hit.primitiveIndex))
            lo = mid + 1;
        else
            hi = mid;
    }
    return nullptr;
}

__device__ inline unsigned SelectLight(const PathLaunch& path, double u)
{
    unsigned lo = 0, hi = path.lightCount - 1;
    while (lo < hi)
    {
        const auto mid = lo + (hi - lo) / 2;
        if (path.lights[mid].cdf <= u)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

__device__ inline Vec3 Emission(const LaunchParams& launch, const TriangleEmitter& light, Vec3 weights, Vec3 wi)
{
    const auto& triangle = launch.geometries[light.instance].triangles[light.primitive];
    const auto& table = launch.table;
    const auto& instance = table.instances[light.instance];
    const auto& m = table.materials[ResolveMaterial(table, instance, triangle.materialSlot)];
    if (!m.doubleSided && Dot(light.normal, wi) >= 0)
        return {};
    const auto* vertices = table.vertices + instance.vertices;
    const auto uv = InterpolateUV(vertices[triangle.indices[0]], vertices[triangle.indices[1]],
                                  vertices[triangle.indices[2]], weights);
    if (m.alphaMode == kMask && m.alpha * SampleTexture(m.textures[0], uv).w < m.alphaCutoff)
        return {};
    const auto tex = SampleTexture(m.textures[2], uv, true);
    return {m.emissive.x * tex.x, m.emissive.y * tex.y, m.emissive.z * tex.z};
}

inline constexpr unsigned kIndependentLight = 16;

#ifdef PN_STRATIFIED_LIGHTS
// Reverse the low four bits so even 2/4/8-sample prefixes span the CDF.
// A separate scramble per pixel and block keeps the path RNG stream intact.
__device__ inline unsigned LightStratum(unsigned seed, unsigned pixel, unsigned sample)
{
    env::Random block{(static_cast<unsigned long long>(seed) << 32) | pixel};
    block.state ^= 0x93f824c34278b6a1ull * (sample / 16 + 1);
    return (block.Next() >> 28) ^ (__brev(sample) >> 28);
}
#endif

// Uniform area sampling. Evaluate the actual texture and mask at the proposed point.
__device__ inline LightSample SampleTriangle(const LaunchParams& launch, const ProbeHit& source, Vec3 p, Vec3 origin,
                                             env::Random& rng, unsigned& rays, unsigned stratum)
{
    // Draw 52 bits: even the smallest supported CDF interval has >= 2^22 bins.
    unsigned hi = rng.Next();
    if (stratum != kIndependentLight)
        hi = (stratum << 28) | (hi & 0x0fffffffu);
    const double bin = double(hi) * 0x1p20 + (rng.Next() >> 12);
    const auto selected = SelectLight(launch.path, bin / kLightBins);
    const auto& light = launch.path.lights[selected];
    if (light.instance == source.instanceId && light.primitive == source.primitiveIndex)
        return {};
    const float r = static_cast<float>(sqrt(rng.UnitOpen()));
    const float b = r * static_cast<float>(rng.UnitOpen());
    const Vec3 weights{1 - r, b, r - b};
    // Interpolate relative to the receiver: rounding a world-space point first
    // can quantize an entire distant, small light to just a few directions.
    const Vec3 anchor{float(light.a.x - p.x), float(light.a.y - p.y), float(light.a.z - p.z)};
    const Vec3 delta = Add(anchor, Add(Scale(light.ab, b), Scale(light.ac, r - b)));
    const Vec3 wi = Unit(delta);
    const double pdf = TrianglePdf(light, wi, Distance2(delta));
    if (!(pdf > 0))
        return {};
    const auto le = Emission(launch, light, weights, wi);
    if (!(le.x > 0 || le.y > 0 || le.z > 0))
        return {};
    // Parameterize the finite segment from the offset origin to the light
    // by [0,1]. Ignore its endpoints by identity, not a fixed epsilon.
    const Vec3 segment = Add(delta, Sub(p, origin));
    if (!(Distance2(segment) > 0))
        return {};
    ++rays;
    if (!integrator::Visible(launch.scene, origin, segment, 1.0f, selected))
        return {};
    return {wi, le, pdf};
}
}
