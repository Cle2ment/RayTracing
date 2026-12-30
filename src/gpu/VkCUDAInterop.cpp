#ifndef VK_USE_PLATFORM_WIN32_KHR
#define VK_USE_PLATFORM_WIN32_KHR
#endif
#include "VkCUDAInterop.h"
#include "Peanut/Application.h"
#include "Peanut/Image.h"
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <stdexcept>
#include <string>

using rt::display::BufferState;
using rt::display::Event;
using rt::display::Next;

namespace
{
BufferState Require(BufferState state, Event event)
{
    const auto next = Next(state, event);
    if (next == BufferState::Invalid)
        throw std::logic_error("Out-of-order CUDA/Vulkan buffer handoff");
    return next;
}

constexpr auto kHandleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
constexpr auto kSemaphoreHandleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT;
constexpr auto kBufferUsage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;

void CheckVulkan(VkResult result, const char* operation)
{
    if (result != VK_SUCCESS)
        throw std::runtime_error(std::string(operation) + " failed (VkResult " + std::to_string(result) + ")");
}

void CheckCUDA(cudaError_t result, const char* operation)
{
    if (result != cudaSuccess)
        throw std::runtime_error(std::string(operation) + " failed: " + cudaGetErrorString(result));
}

void CheckCUDAExternalImport(cudaError_t result, const char* operation)
{
    if (result == cudaSuccess)
        return;

    // These errors can be local to the import/mapping rather than a broken CUDA context.
    const bool recoverable =
        result == cudaErrorInvalidValue || result == cudaErrorInvalidResourceHandle || result == cudaErrorNotSupported;
    auto threadError = cudaPeekAtLastError();
    if (recoverable)
    {
        // Only consume the known import/mapping error, never an unrelated pending error.
        if (threadError == result)
            threadError = cudaGetLastError();
        if (threadError == cudaSuccess || threadError == result)
            throw VkCUDAInterop::Unavailable(std::string(operation) + " failed: " + cudaGetErrorString(result));
    }

    throw std::runtime_error(std::string(operation) + " failed: " + cudaGetErrorString(result) +
                             "; CUDA thread status: " + cudaGetErrorString(threadError));
}

void CloseExportedHandle(HANDLE handle) noexcept
{
    // Neither opaque Win32 import transfers ownership of the handle to CUDA.
    if (!CloseHandle(handle))
        std::fprintf(stderr, "[Interop] CloseHandle failed: %lu\n", GetLastError());
}

VkDeviceSize GetBufferSize(uint32_t width, uint32_t height)
{
    const VkDeviceSize pixelCount = static_cast<VkDeviceSize>(width) * height;
    if (pixelCount == 0 || pixelCount > (std::numeric_limits<VkDeviceSize>::max)() / sizeof(uint32_t))
        throw std::runtime_error("Invalid RGBA buffer dimensions");
    return pixelCount * sizeof(uint32_t);
}

void CheckInteropSupport(VkPhysicalDevice physicalDevice)
{
    VkPhysicalDeviceExternalBufferInfo bufferInfo = {};
    bufferInfo.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO;
    bufferInfo.usage = kBufferUsage;
    bufferInfo.handleType = kHandleType;

    VkExternalBufferProperties bufferProps = {};
    bufferProps.sType = VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES;
    vkGetPhysicalDeviceExternalBufferProperties(physicalDevice, &bufferInfo, &bufferProps);
    const auto& memoryProps = bufferProps.externalMemoryProperties;
    if (!(memoryProps.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT) ||
        !(memoryProps.compatibleHandleTypes & kHandleType))
        throw VkCUDAInterop::Unavailable("Vulkan does not support exporting a TRANSFER_SRC buffer as OPAQUE_WIN32");

    VkPhysicalDeviceExternalSemaphoreInfo semaphoreInfo = {};
    semaphoreInfo.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO;
    semaphoreInfo.handleType = kSemaphoreHandleType;
    VkExternalSemaphoreProperties semaphoreProps = {};
    semaphoreProps.sType = VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES;
    vkGetPhysicalDeviceExternalSemaphoreProperties(physicalDevice, &semaphoreInfo, &semaphoreProps);
    if (!(semaphoreProps.externalSemaphoreFeatures & VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT) ||
        !(semaphoreProps.compatibleHandleTypes & kSemaphoreHandleType))
        throw VkCUDAInterop::Unavailable("Vulkan does not support exporting binary OPAQUE_WIN32 semaphores");

    VkPhysicalDeviceIDProperties idProps = {};
    idProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES;
    VkPhysicalDeviceProperties2 physicalProps = {};
    physicalProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    physicalProps.pNext = &idProps;
    vkGetPhysicalDeviceProperties2(physicalDevice, &physicalProps);

    int cudaDevice = 0;
    CheckCUDA(cudaGetDevice(&cudaDevice), "cudaGetDevice");
    cudaDeviceProp cudaProps = {};
    CheckCUDA(cudaGetDeviceProperties(&cudaProps, cudaDevice), "cudaGetDeviceProperties");
    static_assert(sizeof(cudaProps.uuid.bytes) == VK_UUID_SIZE);
    if (std::memcmp(idProps.deviceUUID, cudaProps.uuid.bytes, VK_UUID_SIZE) != 0)
        throw VkCUDAInterop::Unavailable(std::string("Device UUID mismatch: Vulkan ") +
                                         physicalProps.properties.deviceName + ", CUDA " + cudaProps.name);
}

uint32_t FindMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags properties)
{
    VkPhysicalDeviceMemoryProperties memProps;
    vkGetPhysicalDeviceMemoryProperties(Peanut::Application::GetPhysicalDevice(), &memProps);
    for (uint32_t i = 0; i < memProps.memoryTypeCount; i++)
        if ((typeFilter & (1u << i)) && (memProps.memoryTypes[i].propertyFlags & properties) == properties)
            return i;
    throw VkCUDAInterop::Unavailable("No suitable Vulkan memory type for the interop buffer");
}
}

VkCUDAInterop::VkCUDAInterop(uint32_t width, uint32_t height)
    : m_Width(width), m_Height(height), m_Size(GetBufferSize(width, height))
{
    CheckInteropSupport(Peanut::Application::GetPhysicalDevice());
    try
    {
        CreateSharedSemaphores();
        ExportToCUDA(CreateVulkanBuffer());
        CreateSubmissionResources();

        // Start with the buffer owned by EXTERNAL and exactly one free signal.
        BeginCommands();
        RecordOwnershipTransfer(false);
        SubmitCommands(VK_NULL_HANDLE);
    }
    catch (const std::exception& error)
    {
        if (!Release())
            throw std::runtime_error(std::string(error.what()) + "; CUDA interop cleanup failed");
        throw;
    }
    catch (...)
    {
        Release();
        throw;
    }
}

VkCUDAInterop::~VkCUDAInterop() noexcept
{
    Release();
}

bool VkCUDAInterop::Release() noexcept
{
    // Cancellation between the CUDA wait and the completion of its signal:
    // never reuse the slot or destroy imports until the work has drained.
    if (m_BufferState == BufferState::Writing || m_BufferState == BufferState::Signaled)
    {
        const auto result = cudaDeviceSynchronize();
        if (result != cudaSuccess)
        {
            std::fprintf(stderr, "[Interop] Cannot retire shared buffer; retaining handles: %s\n",
                         cudaGetErrorString(result));
            return false;
        }
        m_BufferState = Next(m_BufferState, Event::Drain);
    }
    const auto waitResult = WaitForSubmission();
    if (waitResult != VK_SUCCESS)
        std::fprintf(stderr, "[Interop] Waiting for Vulkan submission during cleanup failed: VkResult %d\n",
                     static_cast<int>(waitResult));

    // Capture handles, not this. A later same-queue fence (or device-idle
    // shutdown) must retire both sides of a pending submission together.
    auto destroy = [device = Peanut::Application::GetDevice(), pool = m_CommandPool, fence = m_Fence, ready = m_Ready,
                    free = m_Free, buffer = m_Buffer, memory = m_Memory, mapped = m_CUDADevPtr,
                    imported = m_CUDAExtMem]() noexcept
    {
        bool ok = true;
        for (const auto semaphore : {ready.cuda, free.cuda})
        {
            if (!semaphore)
                continue;
            const auto err = cudaDestroyExternalSemaphore(semaphore);
            if (err != cudaSuccess)
            {
                std::fprintf(stderr, "[Interop] cudaDestroyExternalSemaphore failed: %s\n", cudaGetErrorString(err));
                ok = false;
            }
        }
        if (mapped)
        {
            const auto err = cudaFree(mapped);
            if (err != cudaSuccess)
            {
                std::fprintf(stderr, "[Interop] cudaFree mapped buffer failed: %s\n", cudaGetErrorString(err));
                return false;
            }
        }
        if (imported)
        {
            const auto err = cudaDestroyExternalMemory(imported);
            if (err != cudaSuccess)
            {
                std::fprintf(stderr, "[Interop] cudaDestroyExternalMemory failed: %s\n", cudaGetErrorString(err));
                ok = false;
            }
        }
        if (pool)
            vkDestroyCommandPool(device, pool, nullptr);
        if (fence)
            vkDestroyFence(device, fence, nullptr);
        if (ok)
        {
            if (ready.vulkan)
                vkDestroySemaphore(device, ready.vulkan, nullptr);
            if (free.vulkan)
                vkDestroySemaphore(device, free.vulkan, nullptr);
            if (buffer)
                vkDestroyBuffer(device, buffer, nullptr);
            if (memory)
                vkFreeMemory(device, memory, nullptr);
        }
        return ok;
    };

    // Device loss is terminal, not a successful fence or permission to write.
    if (waitResult == VK_ERROR_DEVICE_LOST)
        return destroy();
    if (m_BufferState == BufferState::Pending)
    {
        try
        {
            Peanut::Application::SubmitResourceFree([destroy] { destroy(); });
            return true;
        }
        catch (...)
        {
            std::fprintf(stderr, "[Interop] Could not defer destruction; retaining pending handles\n");
            return false;
        }
    }
    if (Next(m_BufferState, Event::Destroy) != BufferState::Destroyed)
    {
        std::fprintf(stderr, "[Interop] Unsafe destruction rejected\n");
        return false;
    }
    if (!destroy())
        return false;
    m_BufferState = BufferState::Destroyed;
    return true;
}

VkDeviceSize VkCUDAInterop::CreateVulkanBuffer()
{
    VkDevice device = Peanut::Application::GetDevice();

    VkExternalMemoryBufferCreateInfo extInfo = {};
    extInfo.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO;
    extInfo.handleTypes = kHandleType;

    VkBufferCreateInfo bufferInfo = {};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.pNext = &extInfo;
    bufferInfo.size = m_Size;
    bufferInfo.usage = kBufferUsage;

    VkBuffer buffer = VK_NULL_HANDLE;
    CheckVulkan(vkCreateBuffer(device, &bufferInfo, nullptr, &buffer), "vkCreateBuffer");
    m_Buffer = buffer;

    VkMemoryRequirements memReq;
    vkGetBufferMemoryRequirements(device, m_Buffer, &memReq);

    VkMemoryDedicatedAllocateInfo dedicatedInfo = {};
    dedicatedInfo.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
    dedicatedInfo.buffer = m_Buffer;

    VkExportMemoryAllocateInfo exportInfo = {};
    exportInfo.sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO;
    exportInfo.handleTypes = kHandleType;
    dedicatedInfo.pNext = &exportInfo;

    VkMemoryAllocateInfo allocInfo = {};
    allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocInfo.pNext = &dedicatedInfo;
    allocInfo.allocationSize = memReq.size;
    allocInfo.memoryTypeIndex = FindMemoryType(memReq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

    VkDeviceMemory memory = VK_NULL_HANDLE;
    CheckVulkan(vkAllocateMemory(device, &allocInfo, nullptr, &memory), "vkAllocateMemory");
    m_Memory = memory;

    CheckVulkan(vkBindBufferMemory(device, m_Buffer, m_Memory, 0), "vkBindBufferMemory");
    return memReq.size;
}

void VkCUDAInterop::ExportToCUDA(VkDeviceSize allocationSize)
{
    VkDevice device = Peanut::Application::GetDevice();

    auto vkGetMemoryWin32HandleKHR =
        reinterpret_cast<PFN_vkGetMemoryWin32HandleKHR>(vkGetDeviceProcAddr(device, "vkGetMemoryWin32HandleKHR"));
    if (!vkGetMemoryWin32HandleKHR)
        throw VkCUDAInterop::Unavailable("vkGetMemoryWin32HandleKHR not available");

    VkMemoryGetWin32HandleInfoKHR handleInfo = {};
    handleInfo.sType = VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR;
    handleInfo.memory = m_Memory;
    handleInfo.handleType = kHandleType;

    HANDLE handle = nullptr;
    CheckVulkan(vkGetMemoryWin32HandleKHR(device, &handleInfo, &handle), "vkGetMemoryWin32HandleKHR");

    cudaExternalMemoryHandleDesc extMemDesc = {};
    extMemDesc.type = cudaExternalMemoryHandleTypeOpaqueWin32;
    extMemDesc.handle.win32.handle = handle;
    extMemDesc.size = allocationSize;
    extMemDesc.flags = cudaExternalMemoryDedicated;

    cudaExternalMemory_t externalMemory = nullptr;
    const auto importResult = cudaImportExternalMemory(&externalMemory, &extMemDesc);
    CloseExportedHandle(handle);
    CheckCUDAExternalImport(importResult, "cudaImportExternalMemory");
    m_CUDAExtMem = externalMemory;

    cudaExternalMemoryBufferDesc bufDesc = {};
    bufDesc.size = m_Size;

    void* mappedBuffer = nullptr;
    CheckCUDAExternalImport(cudaExternalMemoryGetMappedBuffer(&mappedBuffer, m_CUDAExtMem, &bufDesc),
                            "cudaExternalMemoryGetMappedBuffer");
    m_CUDADevPtr = mappedBuffer;
}

void VkCUDAInterop::CreateSharedSemaphores()
{
    const VkDevice device = Peanut::Application::GetDevice();
    const auto getHandle =
        reinterpret_cast<PFN_vkGetSemaphoreWin32HandleKHR>(vkGetDeviceProcAddr(device, "vkGetSemaphoreWin32HandleKHR"));
    if (!getHandle)
        throw VkCUDAInterop::Unavailable("VK_KHR_external_semaphore_win32 is not enabled");

    const auto create = [device, getHandle](SharedSemaphore& semaphore)
    {
        VkExportSemaphoreCreateInfo exportInfo = {};
        exportInfo.sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO;
        exportInfo.handleTypes = kSemaphoreHandleType;

        VkSemaphoreCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        info.pNext = &exportInfo;
        // Default semaphore type without VkSemaphoreTypeCreateInfo is binary.
        VkSemaphore vkSemaphore = VK_NULL_HANDLE;
        CheckVulkan(vkCreateSemaphore(device, &info, nullptr, &vkSemaphore), "vkCreateSemaphore");
        semaphore.vulkan = vkSemaphore;

        VkSemaphoreGetWin32HandleInfoKHR handleInfo = {};
        handleInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_WIN32_HANDLE_INFO_KHR;
        handleInfo.semaphore = semaphore.vulkan;
        handleInfo.handleType = kSemaphoreHandleType;
        HANDLE handle = nullptr;
        CheckVulkan(getHandle(device, &handleInfo, &handle), "vkGetSemaphoreWin32HandleKHR");

        cudaExternalSemaphoreHandleDesc desc = {};
        desc.type = cudaExternalSemaphoreHandleTypeOpaqueWin32;
        desc.handle.win32.handle = handle;
        cudaExternalSemaphore_t cudaSemaphore = nullptr;
        const auto importResult = cudaImportExternalSemaphore(&cudaSemaphore, &desc);
        CloseExportedHandle(handle);
        CheckCUDAExternalImport(importResult, "cudaImportExternalSemaphore");
        semaphore.cuda = cudaSemaphore;
    };
    create(m_Free);
    create(m_Ready);
}

void VkCUDAInterop::CreateSubmissionResources()
{
    const VkDevice device = Peanut::Application::GetDevice();
    VkCommandPoolCreateInfo poolInfo = {};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.queueFamilyIndex = Peanut::Application::GetQueueFamily();
    VkCommandPool pool = VK_NULL_HANDLE;
    CheckVulkan(vkCreateCommandPool(device, &poolInfo, nullptr, &pool), "vkCreateCommandPool");
    m_CommandPool = pool;

    VkCommandBufferAllocateInfo allocInfo = {};
    allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool = m_CommandPool;
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = 1;
    CheckVulkan(vkAllocateCommandBuffers(device, &allocInfo, &m_CommandBuffer), "vkAllocateCommandBuffers");

    VkFenceCreateInfo fenceInfo = {};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    VkFence fence = VK_NULL_HANDLE;
    CheckVulkan(vkCreateFence(device, &fenceInfo, nullptr, &fence), "vkCreateFence");
    m_Fence = fence;
}

VkResult VkCUDAInterop::WaitForSubmission() noexcept
{
    if (m_BufferState != BufferState::Pending)
        return VK_SUCCESS;

    const auto result = vkWaitForFences(Peanut::Application::GetDevice(), 1, &m_Fence, VK_TRUE, UINT64_MAX);
    if (result == VK_SUCCESS)
        m_BufferState = Next(m_BufferState, Event::Fence);
    return result;
}

void VkCUDAInterop::BeginCommands()
{
    CheckVulkan(vkResetCommandPool(Peanut::Application::GetDevice(), m_CommandPool, 0), "vkResetCommandPool");
    VkCommandBufferBeginInfo begin = {};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    CheckVulkan(vkBeginCommandBuffer(m_CommandBuffer, &begin), "vkBeginCommandBuffer");
}

void VkCUDAInterop::RecordOwnershipTransfer(bool acquire)
{
    const uint32_t graphics = Peanut::Application::GetQueueFamily();
    VkBufferMemoryBarrier2 barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
    barrier.srcStageMask = acquire ? VK_PIPELINE_STAGE_2_NONE : VK_PIPELINE_STAGE_2_COPY_BIT;
    barrier.srcAccessMask = acquire ? VK_ACCESS_2_NONE : VK_ACCESS_2_TRANSFER_READ_BIT;
    barrier.dstStageMask = acquire ? VK_PIPELINE_STAGE_2_COPY_BIT : VK_PIPELINE_STAGE_2_NONE;
    barrier.dstAccessMask = acquire ? VK_ACCESS_2_TRANSFER_READ_BIT : VK_ACCESS_2_NONE;
    barrier.srcQueueFamilyIndex = acquire ? VK_QUEUE_FAMILY_EXTERNAL : graphics;
    barrier.dstQueueFamilyIndex = acquire ? graphics : VK_QUEUE_FAMILY_EXTERNAL;
    barrier.buffer = m_Buffer;
    barrier.size = VK_WHOLE_SIZE;

    VkDependencyInfo dependency = {};
    dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dependency.bufferMemoryBarrierCount = 1;
    dependency.pBufferMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(m_CommandBuffer, &dependency);
}

void VkCUDAInterop::SubmitCommands(VkSemaphore wait)
{
    const auto next = Require(m_BufferState, wait ? Event::Copy : Event::Release);
    CheckVulkan(vkEndCommandBuffer(m_CommandBuffer), "vkEndCommandBuffer");
    CheckVulkan(vkResetFences(Peanut::Application::GetDevice(), 1, &m_Fence), "vkResetFences");

    VkSemaphoreSubmitInfo waitInfo = {};
    waitInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    waitInfo.semaphore = wait;
    waitInfo.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkSemaphoreSubmitInfo signalInfo = {};
    signalInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    signalInfo.semaphore = m_Free.vulkan;
    signalInfo.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkCommandBufferSubmitInfo commandInfo = {};
    commandInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    commandInfo.commandBuffer = m_CommandBuffer;
    commandInfo.deviceMask = 1; // Peanut creates a single-device logical device.
    VkSubmitInfo2 submit = {};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submit.waitSemaphoreInfoCount = wait ? 1 : 0;
    submit.pWaitSemaphoreInfos = wait ? &waitInfo : nullptr;
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &commandInfo;
    submit.signalSemaphoreInfoCount = 1;
    submit.pSignalSemaphoreInfos = &signalInfo;
    CheckVulkan(vkQueueSubmit2(Peanut::Application::GetQueue(), 1, &submit, m_Fence), "vkQueueSubmit2");
    m_BufferState = next;
}

void VkCUDAInterop::WaitBeforeCUDAWrite(cudaStream_t stream)
{
    // Keep at most one submission in flight. Do not enqueue a CUDA wait unless
    // Vulkan has successfully released the buffer and signaled free.
    CheckVulkan(WaitForSubmission(), "vkWaitForFences");
    const auto next = Require(m_BufferState, Event::Acquire);
    cudaExternalSemaphoreWaitParams params = {};
    CheckCUDA(cudaWaitExternalSemaphoresAsync(&m_Free.cuda, &params, 1, stream), "cudaWaitExternalSemaphoresAsync");
    m_BufferState = next;
}

void VkCUDAInterop::SignalCUDAReady(cudaStream_t stream)
{
    const auto next = Require(m_BufferState, Event::Signal);
    cudaExternalSemaphoreSignalParams params = {};
    CheckCUDA(cudaSignalExternalSemaphoresAsync(&m_Ready.cuda, &params, 1, stream),
              "cudaSignalExternalSemaphoresAsync");
    m_BufferState = next;
}

void VkCUDAInterop::ConfirmCUDAReady()
{
    m_BufferState = Require(m_BufferState, Event::Sync);
}

void VkCUDAInterop::SubmitUpload(VkImage destination)
{
    Require(m_BufferState, Event::Copy); // Reject before resetting a possibly pending command pool.
    if (!destination)
        throw std::runtime_error("Missing Vulkan destination image");
    BeginCommands();
    RecordOwnershipTransfer(true);
    Peanut::Image::RecordUpload(m_CommandBuffer, m_Buffer, destination, m_Width, m_Height);
    RecordOwnershipTransfer(false);
    SubmitCommands(m_Ready.vulkan);
}
