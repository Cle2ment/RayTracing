#pragma once

#include "Probe.h"

namespace rt
{
// Alias sampling chooses a texel by mass, then a direction uniformly
// in that texel's solid angle. pdf is a density per steradian.
struct EnvironmentTexel
{
    Vec3 radiance;
    float pdf, threshold;
    unsigned alias;
};

struct EnvironmentLaunch
{
    const EnvironmentTexel* texels;
    Vec3* output;
    unsigned width, height;
    unsigned samples, seed, firstPixel;
    float maxDistance; // Camera far plane relative to near plane, or 0 for infinity.
};

static_assert(sizeof(EnvironmentTexel) == 24 && sizeof(EnvironmentLaunch) == 40);
}
