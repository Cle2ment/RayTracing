#pragma once

#include "TraceResources.h"

#include <filesystem>

namespace rt
{
struct LaunchParams;

namespace detail
{
class TracePipeline
{
public:
    explicit TracePipeline(const std::filesystem::path& file);
    TracePipeline(const TracePipeline&) = delete;
    TracePipeline& operator=(const TracePipeline&) = delete;

    [[nodiscard]] OptixDeviceContext Context() const { return m_Optix.context; }
    [[nodiscard]] size_t RecordBytes() const { return m_Records.capacity; }
    [[nodiscard]] double RecordUploadMs() const { return m_Records.uploadMs; }
    [[nodiscard]] size_t ParameterBytes() const { return m_Params.capacity; }

    // Returns only after the default stream has finished using the launch buffers.
    void Launch(const LaunchParams& launch, unsigned width, unsigned height);

private:
    struct Device
    {
        Device() = default;
        Device(const Device&) = delete;
        Device& operator=(const Device&) = delete;
        ~Device();

        void Init();

        CUdevice ordinal{};
        CUcontext context{};
        bool pushed = false;
    };

    struct OptixObjects
    {
        OptixObjects() = default;
        OptixObjects(const OptixObjects&) = delete;
        OptixObjects& operator=(const OptixObjects&) = delete;
        ~OptixObjects();

        OptixDeviceContext context{};
        OptixModule module{};
        OptixProgramGroup groups[3]{};
        OptixPipeline pipeline{};
    };

    // These owners are constructed before initialization can throw. Keep CUDA current
    // until both the launch buffers and all OptiX objects have been destroyed.
    Device m_Device;
    OptixObjects m_Optix;
    Buffer m_Records, m_Params;
    OptixShaderBindingTable m_Sbt{};
};
}
}
