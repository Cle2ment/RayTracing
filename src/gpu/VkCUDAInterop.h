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

    void* GetCUDADevicePtr() const noexcept { return m_CUDADevPtr; }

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

    VkDeviceSize CreateVulkanBuffer();
    void ExportToCUDA(VkDeviceSize allocationSize);
    void CreateSharedSemaphores();
    void CreateSubmissionResources();
    void BeginCommands();
    void RecordOwnershipTransfer(bool acquire);
    void SubmitCommands(VkSemaphore wait);
    // CUDA work referencing this object must be drained by the caller.
    bool Release() noexcept;

    uint32_t m_Width, m_Height;
    VkDeviceSize m_Size;

    VkBuffer       m_Buffer = VK_NULL_HANDLE;
    VkDeviceMemory m_Memory = VK_NULL_HANDLE;

    cudaExternalMemory_t m_CUDAExtMem = nullptr;
    void*                m_CUDADevPtr = nullptr;

    SharedSemaphore m_Free;  // Vulkan signals; CUDA waits before writing.
    SharedSemaphore m_Ready; // CUDA signals; Vulkan waits before copying.
    VkCommandPool m_CommandPool = VK_NULL_HANDLE;
    VkCommandBuffer m_CommandBuffer = VK_NULL_HANDLE;
    VkFence m_Fence = VK_NULL_HANDLE;
    rt::display::BufferState m_BufferState = rt::display::BufferState::Initial;
};
