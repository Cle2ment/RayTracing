#pragma once

#include "InteropProtocol.h"
#include <vulkan/vulkan.h>
#include <cuda_runtime.h>
#include <cstdint>
#include <stdexcept>

class VkCUDAInterop
{
public:
    // Only capability and handle-compatibility failures permit readback.
    struct Unavailable : std::runtime_error
    {
        using std::runtime_error::runtime_error;
    };

    VkCUDAInterop(uint32_t width, uint32_t height);
    ~VkCUDAInterop() noexcept;

    VkCUDAInterop(const VkCUDAInterop&) = delete;
    VkCUDAInterop& operator=(const VkCUDAInterop&) = delete;

    void* GetCUDADevicePtr() const noexcept { return m_Resources.mapped; }

    // After signaling ready, the caller must synchronize CUDA successfully
    // before submitting the corresponding Vulkan wait.
    void WaitBeforeCUDAWrite(cudaStream_t stream);
    void SignalCUDAReady(cudaStream_t stream);
    void ConfirmCUDAReady(); // Only after successful compute-stream synchronization.
    void SubmitUpload(VkImage destination);
    [[nodiscard]] VkResult WaitForSubmission() noexcept;

private:
    struct SharedSemaphore
    {
        VkSemaphore vulkan = VK_NULL_HANDLE;
        cudaExternalSemaphore_t cuda = nullptr;
    };

    // Retire the imports and their Vulkan owners together. Pending submissions
    // may outlive the interop object, so the queue captures this bundle by value.
    struct Resources
    {
        VkDevice device;
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        cudaExternalMemory_t imported = nullptr;
        void* mapped = nullptr;
        SharedSemaphore free;  // Vulkan signals; CUDA waits before writing.
        SharedSemaphore ready; // CUDA signals; Vulkan waits before copying.
        VkCommandPool pool = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;

        void CreateSharedSemaphores();
        VkDeviceSize CreateVulkanBuffer(VkPhysicalDevice physicalDevice, VkDeviceSize size);
        void ExportToCUDA(VkDeviceSize size, VkDeviceSize allocationSize);
        bool Destroy() const noexcept;
    };

    void CreateSubmissionResources();
    void BeginCommands();
    void RecordOwnershipTransfer(bool acquire);
    void SubmitCommands(VkSemaphore wait);
    bool Release() noexcept;

    uint32_t m_Width, m_Height;
    Resources m_Resources;
    VkQueue m_Queue;
    uint32_t m_QueueFamily;
    VkCommandBuffer m_CommandBuffer = VK_NULL_HANDLE;
    rt::display::BufferState m_BufferState = rt::display::BufferState::Initial;
};
