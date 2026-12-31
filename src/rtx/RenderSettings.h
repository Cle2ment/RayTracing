#pragma once

#include <cstdint>

namespace rt
{
struct RenderSettings
{
    unsigned width = 1280, height = 720;
    unsigned samples = 64, seed = 0, bounces = 6, batchSamples = 64;
    uint64_t camera = 0; // Automatic framing.
    float intensity = 1, rotationDegrees = 0;
    bool aovs = false;
    bool operator==(const RenderSettings&) const = default;
};
}
