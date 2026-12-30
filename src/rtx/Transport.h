#pragma once

#include "Probe.h"

#if defined(__CUDACC__)
#define RT_TRANSPORT_HD __host__ __device__
#else
#define RT_TRANSPORT_HD
#endif

namespace rt::path
{
// Power heuristic for one NEE proposal and one BSDF proposal.
RT_TRANSPORT_HD inline double Power(double a, double b)
{
    if (a <= 0)
        return 0;
    const double ratio = b / a;
    return 1.0 / (1.0 + ratio * ratio);
}

struct Spectrum
{
    double x, y, z;

    RT_TRANSPORT_HD Spectrum Product(Vec3 c, double w) const { return {x * c.x * w, y * c.y * w, z * c.z * w}; }

    RT_TRANSPORT_HD void Accumulate(Spectrum value)
    {
        x += value.x;
        y += value.y;
        z += value.z;
    }

    // Called only for surviving paths, with 0 < probability <= 1.
    RT_TRANSPORT_HD Spectrum Compensate(double probability) const { return Product({1, 1, 1}, 1 / probability); }

    RT_TRANSPORT_HD Vec3 Mean(unsigned count) const
    {
        return {static_cast<float>(x / count), static_cast<float>(y / count), static_cast<float>(z / count)};
    }
};
}

#undef RT_TRANSPORT_HD
