#pragma once

#include "Environment.h"

namespace rt::env
{
inline constexpr double kPi = 3.14159265358979323846;
struct Random
{
    unsigned long long state;

    __device__ unsigned Next()
    {
        // SplitMix64: seed and absolute pixel index occupy separate halves of the key.
        auto z = (state += 0x9e3779b97f4a7c15ull);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return static_cast<unsigned>((z ^ (z >> 31)) >> 32);
    }

    __device__ double UnitOpen() { return (static_cast<double>(Next()) + 0.5) * 0x1p-32; }

    __device__ unsigned UniformIndex(unsigned count)
    {
        // Multiply-high with rejection removes the bias for non-power-of-two tables.
        for (;;)
        {
            const auto product = static_cast<unsigned long long>(Next()) * count;
            const auto lo = static_cast<unsigned>(product);
            if (lo >= count || lo >= (0u - count) % count)
                return static_cast<unsigned>(product >> 32);
        }
    }
};

__device__ inline bool Finite(Vec3 v)
{
    return isfinite(v.x) && isfinite(v.y) && isfinite(v.z);
}

__device__ inline Vec3 InvalidLighting()
{
    const float invalid = __int_as_float(0x7fc00000);
    return {invalid, invalid, invalid};
}

__device__ inline const EnvironmentTexel& Lookup(const EnvironmentLaunch& env, Vec3 direction, double length)
{
    double u = atan2(static_cast<double>(direction.z), static_cast<double>(direction.x)) / (2 * kPi);
    u -= floor(u);
    const double y = static_cast<double>(direction.y) / length;
    const double v = acos(fmax(-1.0, fmin(1.0, y))) / kPi;
    const unsigned col = min(static_cast<unsigned>(u * env.width), env.width - 1);
    const unsigned row = min(static_cast<unsigned>(v * env.height), env.height - 1);
    return env.texels[row * env.width + col];
}

__device__ inline Vec3 Background(const EnvironmentLaunch& env, Vec3 direction, double length)
{
    return Lookup(env, direction, length).radiance;
}

__device__ inline Vec3 SampleDirection(const EnvironmentLaunch& env, unsigned texel, Random& rng)
{
    const unsigned col = texel % env.width, row = texel / env.width;
    const double dPhi = 2 * kPi / env.width, dTheta = kPi / env.height;
    const double phi = (col + rng.UnitOpen()) * dPhi;
    // Uniform in cos(theta), not theta: the table PDF is per steradian.
    const double north = cos(row * dTheta), south = cos((row + 1.0) * dTheta);
    const double y = fma(rng.UnitOpen(), south - north, north);
    const double r = sqrt(fmax(0.0, (1.0 - y) * (1.0 + y)));
    double sinPhi, cosPhi;
    sincos(phi, &sinPhi, &cosPhi);
    return {static_cast<float>(r * cosPhi), static_cast<float>(y), static_cast<float>(r * sinPhi)};
}

// Return the same discrete texel and density used for a sampled sky direction.
__device__ inline const EnvironmentTexel* SampleSky(const EnvironmentLaunch& env, Random& rng, Vec3& wi)
{
    const unsigned count = env.width * env.height;
    const unsigned column = rng.UniformIndex(count);
    const auto& entry = env.texels[column];
    if (!isfinite(entry.threshold))
        return nullptr;
    const unsigned selected = rng.UnitOpen() < entry.threshold ? column : entry.alias;
    if (selected >= count)
        return nullptr;
    const auto& texel = env.texels[selected];
    if (!(texel.pdf > 0.0f) || !isfinite(texel.pdf) || !Finite(texel.radiance))
        return nullptr;
    wi = SampleDirection(env, selected, rng);
    return &texel;
}
}
