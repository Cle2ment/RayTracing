#pragma once

#include "Probe.h"

namespace rt
{
// Each CDF boundary is a multiple of the device selector's resolution.
inline constexpr double kLightBins = 0x1p52;

struct TriangleEmitter
{
    struct Point
    {
        double x, y, z;
    } a;
    Vec3 ab, ac, normal;
    double area, pmf, cdf;
    unsigned instance, primitive;
};

static_assert(sizeof(TriangleEmitter) == 96);
}
