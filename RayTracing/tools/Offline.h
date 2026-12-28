#pragma once

#include "../optix/Film.h"

#include <cstdint>
#include <filesystem>
#include <vector>

namespace rt
{
    struct RenderSettings
    {
        unsigned width = 1280, height = 720;
        unsigned samples = 64, seed = 0, bounces = 6, batchSamples = 64;
        uint64_t camera = 0; // Automatic framing.
        float intensity = 1, rotationDegrees = 0;
        bool aovs = false;
    };

    struct Frame
    {
        std::vector<Vec3> beauty;
        std::vector<FilmAov> layers;
    };

    // Zero bounces is reserved for the legacy direct environment reference.
    Frame RenderOffline(const std::filesystem::path& sceneFile, const std::filesystem::path& hdr,
        const std::filesystem::path& ptx, const RenderSettings& settings,
        void (*progress)(unsigned percent) = nullptr);
}
