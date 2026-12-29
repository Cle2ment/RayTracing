#pragma once

#include "../optix/EnvironmentMap.h"
#include "../optix/Film.h"
#include "../optix/TraceSession.h"

#include <cstdint>
#include <filesystem>
#include <stop_token>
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
        bool operator==(const RenderSettings&) const = default;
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
        std::uint64_t deviceOutput{};
    };

    struct View;
    PathSettings MakePathSettings(const View& view, const RenderSettings& options, bool countRays = false);

    // Returns a separate copy. Callers can reuse sky directly at unit intensity.
    EnvironmentMap ScaleEnvironment(const EnvironmentMap& sky, float intensity);

    // The session must be configured for this view and options. Cancellation returns an empty frame.
    // A nonzero deviceOutput replaces beauty with a caller-owned, full-frame Vec3 buffer in the
    // session's CUDA primary context. The buffer must stay valid through the call and may be
    // partially written if cancelled.
    Frame RenderPass(TraceSession& session, const View& view, const RenderSettings& options,
        std::stop_token stop = {}, std::uint64_t deviceOutput = 0);

    // Both the scene transforms and the view must be in the same coordinate frame.
    Frame RenderFrame(const ScenePacket& scene, const View& view, const EnvironmentMap& sky,
        const std::filesystem::path& ptx, const RenderSettings& options, Benchmark* benchmark = nullptr,
        void (*progress)(unsigned) = nullptr);

    // Zero bounces is reserved for the legacy direct environment reference.
    Frame RenderOffline(const std::filesystem::path& sceneFile, const std::filesystem::path& hdr,
        const std::filesystem::path& ptx, const RenderSettings& settings, Benchmark* benchmark = nullptr,
        void (*progress)(unsigned percent) = nullptr);
}
