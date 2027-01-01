#pragma once

#include "Film.h"
#include "Materials.h"
#include "Mesh.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <vector>

namespace rt
{
struct ScenePacket;
struct EnvironmentMap;

// Retained TraceSession device payload capacities, not total VRAM usage.
// CUDA arrays count their texel payload; driver/OptiX overhead and caller-owned outputs are excluded.
struct TraceDeviceMemory
{
    size_t geometryBytes{}, gasBytes{}, iasBytes{};
    size_t materialBytes{}, textureBytes{}, environmentBytes{}, emitterBytes{};
    size_t pipelineBytes{}, frameBytes{}, workspaceBytes{};

    // Peak of scratch plus temporary instance descriptors in a single acceleration build.
    // These buffers are released after the build and are not part of ResidentBytes().
    size_t accelBuildTemporaryPeakBytes{};

    [[nodiscard]] size_t ResidentBytes() const
    {
        return geometryBytes + gasBytes + iasBytes + materialBytes + textureBytes + environmentBytes + emitterBytes +
               pipelineBytes + frameBytes + workspaceBytes;
    }
};

struct TraceMetrics
{
    double uploadMs{}, gasMs{}, iasMs{};
    size_t peakBytes{}; // Application-owned GPU payloads, excluding driver overhead.
    uint64_t rays{};
    uint64_t gasBuilds{}, iasBuilds{}, materialUploads{}, textureUploads{}, skyUploads{}, lightBuilds{};
    TraceDeviceMemory deviceMemory;
};

struct PathSettings
{
    unsigned bounces = 0; // Zero selects the direct HDR reference.
    unsigned batchSamples = 64;
    ProbeRay dx{}, dy{}; // One pixel step in camera ray space.
    float rotationDegrees{}, nearClip{};
    bool countRays{};
};

// One or more instances of the supplied meshes. Trace returns pixels in launch order.
// Create, trace and destroy on one thread; the session keeps its CUDA context current.
class TraceSession
{
public:
    TraceSession(const Mesh& mesh, std::span<const Instance> instances, const std::filesystem::path& ptxFile);
    TraceSession(std::span<const Mesh> meshes, std::span<const Instance> instances,
                 const std::filesystem::path& ptxFile);
    TraceSession(const ScenePacket& scene, const std::filesystem::path& ptxFile, bool materials);
    TraceSession(const ScenePacket& scene, const std::filesystem::path& ptxFile, const EnvironmentMap& map,
                 PathSettings settings = {});
    ~TraceSession();
    [[nodiscard]] TraceMetrics Metrics() const;

    // Path-only settings; ray counting is fixed at construction.
    void SetPath(PathSettings settings);
    void SetEnvironment(const EnvironmentMap& map);
    // The caller selects affected resources. Meshes, images and slot definitions stay fixed.
    // Destroy the session if an update throws.
    void UpdateScene(const ScenePacket& scene, bool instances, bool materials, bool lights);

    // Contiguous row-major pixels; the same seed and absolute index give the same sample sequence.
    // In path mode without ray counting, deviceOutput may point to a writable device tile of
    // rays.size() Vec3s in the session's CUDA context. The caller applies the tile offset,
    // keeps the allocation alive and prevents concurrent access until return. The tile must
    // not alias session storage. Empty output delegates color validation to the caller.
    void Illuminate(std::span<const ProbeRay> rays, std::span<Vec3> output, unsigned firstPixel, unsigned samples,
                    unsigned seed, float maxDistance, std::span<FilmAov> layers = {}, std::uint64_t deviceOutput = 0);

    // indicesOnly returns raygen indices in primitiveIndex, in column-major slot order.
    [[nodiscard]] std::vector<ProbeHit> Trace(std::span<const ProbeRay> rays, unsigned width, unsigned height,
                                              bool indicesOnly = false, std::span<MaterialSample> samples = {});

private:
    struct State;
    std::unique_ptr<State> m_State;
};
}
