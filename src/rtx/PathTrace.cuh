#pragma once

#include "Bsdf.h"
#include "Environment.cuh"
#include "Integrator.cuh"
#include "LaunchParams.h"
#include "Lighting.cuh"
#include "Materials.cuh"
#include "Transport.h"

namespace rt::path
{
using namespace rt::lighting;

__device__ inline float Uniform(env::Random& rng)
{
    return static_cast<float>(rng.Next() >> 8) * 0x1p-24f;
}

__device__ inline Spectrum Direct(const MaterialSample& m, Vec3 wo, Vec3 ng, Spectrum throughput, LightSample light)
{
    if (!(light.pdf > 0) || Dot(ng, light.wi) <= 0)
        return {};
    const float cosine = Dot(m.normal, light.wi);
    if (cosine <= 0)
        return {};
    const auto f = bsdf::Evaluate(m, wo, light.wi);
    const double weight = Power(light.pdf, f.pdf) * cosine / light.pdf;
    return throughput.Product(f.value, weight).Product(light.radiance, 1);
}

__device__ inline Spectrum Invalid()
{
    const auto bad = env::InvalidLighting();
    return {bad.x, bad.y, bad.z};
}

__device__ inline Vec3 RotateSky(Vec3 w, float c, float s)
{
    if (c == 1.0f && s == 0.0f)
        return w;
    return {c * w.x - s * w.z, w.y, s * w.x + c * w.z};
}

__device__ inline void Accumulate(Spectrum& beauty, FilmSum* film, Spectrum value, unsigned scatter)
{
    beauty.Accumulate(value);
    if (film)
    {
        auto* rgb = scatter == 0 ? film->emission : scatter == 1 ? film->direct : film->indirect;
        rgb[0] += value.x;
        rgb[1] += value.y;
        rgb[2] += value.z;
    }
}

// Each surface samples both disjoint light domains: a sky direction and,
// if present, one triangle. A BSDF escape competes only with the sky;
// an emissive surface hit competes only with its own triangle's density.
__device__ inline Spectrum Integrate(const LaunchParams& launch, ProbeRay ray, unsigned index, env::Random& rng,
                                     FilmSum* film, unsigned& rays, unsigned lightStratum)
{
    const auto& sky = launch.environment;
    const auto& path = launch.path;
    Spectrum result{}, beta{1, 1, 1};
    double previousPdf = 0;
    Vec3 previousPoint{};
    launch.hits[index] = {};
    for (unsigned depth = 0; depth <= path.bounces; ++depth)
    {
        ++rays;
        integrator::TraceSurface(launch, ray, index);
        const auto hit = launch.hits[index];
        if (hit.hit > 1 || (hit.hit && !isfinite(hit.t)))
            return Invalid();
        if (!hit.hit || (!depth && sky.maxDistance > 0 && hit.t > sky.maxDistance))
        {
            const Vec3 direction = RotateSky(ray.direction, path.skyCos, -path.skySin);
            const auto& texel = env::Lookup(sky, direction, sqrt(Distance2(ray.direction)));
            Accumulate(result, film, beta.Product(texel.radiance, depth ? Power(previousPdf, texel.pdf) : 1), depth);
            break;
        }

        const auto p = sky.output[index];
        const auto m = launch.samples[index];
        if (!env::Finite(p) || !env::Finite(m.normal) || !env::Finite(hit.worldNormal))
            return Invalid();
        const Vec3 wo = Scale(Unit(ray.direction), -1);
        const Vec3 ng = Dot(wo, hit.worldNormal) < 0 ? Scale(hit.worldNormal, -1) : hit.worldNormal;
        double emissionWeight = 1;
        if (depth && (m.emissive.x > 0 || m.emissive.y > 0 || m.emissive.z > 0))
        {
            if (const auto* light = FindLight(path, hit))
            {
                // Keep the ray's local displacement, including its origin offset.
                const Vec3 delta = Add(Sub(ray.origin, previousPoint), Scale(ray.direction, hit.t));
                emissionWeight = Power(previousPdf, TrianglePdf(*light, Unit(delta), Distance2(delta)));
            }
        }
        Accumulate(result, film, beta.Product(m.emissive, emissionWeight), depth);
        if (depth == path.bounces || Dot(wo, m.normal) <= 0)
            break;

        const Vec3 origin = integrator::OffsetOrigin(p, ng);
        Vec3 wi;
        const auto* texel = env::SampleSky(sky, rng, wi);
        if (!texel)
            return Invalid();
        wi = RotateSky(wi, path.skyCos, path.skySin);
        if (Dot(m.normal, wi) > 0 && Dot(ng, wi) > 0)
        {
            ++rays;
            if (integrator::Visible(launch.scene, origin, wi))
                Accumulate(result, film, Direct(m, wo, ng, beta, {wi, texel->radiance, texel->pdf}), depth + 1);
        }
        if (path.lightCount)
        {
            const auto light =
                SampleTriangle(launch, hit, p, origin, rng, rays, depth ? kIndependentLight : lightStratum);
            Accumulate(result, film, Direct(m, wo, ng, beta, light), depth + 1);
        }

        const float choice = Uniform(rng);
        const float u = Uniform(rng);
        const Vec3 next = bsdf::Sample(m, wo, choice, u, Uniform(rng));
        const float cosine = Dot(m.normal, next);
        if (cosine <= 0 || Dot(ng, next) <= 0)
            break;
        const auto f = bsdf::Evaluate(m, wo, next);
        if (!(f.pdf > 0) || !isfinite(f.pdf) || !env::Finite(f.value))
            return Invalid();
        beta = beta.Product(f.value, static_cast<double>(cosine) / f.pdf);
        previousPdf = f.pdf;
        previousPoint = p;
        ray = {origin, next};

        if (depth >= 2)
        {
            const double survival = fmin(0.95, fmax(beta.x, fmax(beta.y, beta.z)));
            if (rng.UnitOpen() >= survival)
                break;
            beta = beta.Compensate(survival);
        }
    }
    return result;
}

__device__ inline ProbeRay Jitter(ProbeRay center, const PathLaunch& path, float x, float y)
{
    return {Add(center.origin, Add(Scale(path.dx.origin, x), Scale(path.dy.origin, y))),
            Add(center.direction, Add(Scale(path.dx.direction, x), Scale(path.dy.direction, y)))};
}

__device__ inline FilmAov CenterAov(const LaunchParams& launch, ProbeRay center, unsigned index)
{
    launch.hits[index] = {};
    integrator::TraceSurface(launch, center, index);
    const auto hit = launch.hits[index];
    FilmAov aov{};
    aov.material = aov.objectLow = ~0u;
    if (hit.hit > 1 || (hit.hit && (!isfinite(hit.t) || hit.t < 0)))
        aov.depth = env::InvalidLighting().x;
    else if (hit.hit && !(launch.environment.maxDistance > 0 && hit.t > launch.environment.maxDistance))
    {
        const auto m = launch.samples[index];
        aov.albedo = m.baseColor;
        aov.normal = m.normal;
        aov.depth = hit.t + launch.path.nearClip;
        aov.material = m.material;
        aov.objectLow = hit.instanceId;
    }
    return aov;
}

__device__ inline Vec3 MeanFilm(const double (&rgb)[3], unsigned samples)
{
    return Spectrum{rgb[0], rgb[1], rgb[2]}.Mean(samples);
}

__device__ inline void RenderPixel(const LaunchParams& launch, ProbeRay center, unsigned index)
{
    const auto& sky = launch.environment;
    const auto& path = launch.path;
    const unsigned pixel = sky.firstPixel + index;
    auto* rgb = path.accumulation ? path.accumulation + 3ull * index : nullptr;
    Spectrum sum{};
    if (path.firstSample)
        sum = {rgb[0], rgb[1], rgb[2]};
    unsigned rays = path.rayCounts && path.firstSample ? path.rayCounts[index] : 0;
    FilmSum film{};
    if (path.aovs)
    {
        if (path.firstSample)
            film = path.sums[index];
        else
        {
            ++rays;
            path.aovs[index] = CenterAov(launch, center, index);
        }
    }
    const unsigned end = path.firstSample + sky.samples;
    for (unsigned s = path.firstSample; s < end; ++s)
    {
        // Independent of launch tiling, batch size and the preceding path length.
        env::Random rng{(static_cast<unsigned long long>(sky.seed) << 32) | pixel};
        rng.state ^= 0xd1b54a32d192ed03ull * (s + 1);
        const float x = Uniform(rng) - 0.5f;
        const float y = Uniform(rng) - 0.5f;
        const auto ray = Jitter(center, path, x, y);
        unsigned stratum = kIndependentLight;
#ifdef PN_STRATIFIED_LIGHTS
        if (path.lightCount)
            stratum = LightStratum(sky.seed, pixel, s);
#endif
        sum.Accumulate(Integrate(launch, ray, index, rng, path.aovs ? &film : nullptr, rays, stratum));
    }
    if (path.rayCounts)
        path.rayCounts[index] = rays;
    if (rgb)
    {
        rgb[0] = sum.x;
        rgb[1] = sum.y;
        rgb[2] = sum.z;
    }
    sky.output[index] = sum.Mean(end);
    if (path.aovs)
    {
        if (path.sums)
            path.sums[index] = film;
        auto& aov = path.aovs[index];
        aov.direct = MeanFilm(film.direct, end);
        aov.indirect = MeanFilm(film.indirect, end);
        aov.emission = MeanFilm(film.emission, end);
    }
}
}
