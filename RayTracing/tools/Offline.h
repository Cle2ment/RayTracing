#pragma once

#include "../optix/Film.h"
#include "../optix/TraceSession.h"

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

    struct Benchmark
    {
        unsigned warmFrames{};
        TraceMetrics trace;
        double loadMs{}, setupMs{}, firstMs{};
        std::vector<double> framesMs;
    };

    struct Frame
    {
        std::vector<Vec3> beauty;
        std::vector<FilmAov> layers;
    };

    struct View;
    // Both the scene transforms and the view must be in the same coordinate frame.
    Frame RenderFrame(const ScenePacket& scene, const View& view, const EnvironmentMap& sky,
        const std::filesystem::path& ptx, const RenderSettings& options, Benchmark* benchmark = nullptr,
        void (*progress)(unsigned) = nullptr);

    // Zero bounces is reserved for the legacy direct environment reference.
    Frame RenderOffline(const std::filesystem::path& sceneFile, const std::filesystem::path& hdr,
        const std::filesystem::path& ptx, const RenderSettings& settings, Benchmark* benchmark = nullptr,
        void (*progress)(unsigned percent) = nullptr);
}
