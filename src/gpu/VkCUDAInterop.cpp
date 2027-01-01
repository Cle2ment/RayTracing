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
#include <type_traits>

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

bool CheckCleanupCUDA(cudaError_t result, const char* operation) noexcept
{
    if (result == cudaSuccess)
        return true;
    std::fprintf(stderr, "[Interop] %s failed: %s\n", operation, cudaGetErrorString(result));
    return false;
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

uint32_t FindMemoryType(VkPhysicalDevice physicalDevice, uint32_t typeFilter, VkMemoryPropertyFlags properties)
{
    VkPhysicalDeviceMemoryProperties memProps;
    vkGetPhysicalDeviceMemoryProperties(physicalDevice, &memProps);
    for (uint32_t i = 0; i < memProps.memoryTypeCount; i++)
        if ((typeFilter & (1u << i)) && (memProps.memoryTypes[i].propertyFlags & properties) == properties)
            return i;
    throw VkCUDAInterop::Unavailable("No suitable Vulkan memory type for the interop buffer");
}
}

template <typename Handle>
bool VkCUDAInterop::ResourceAudit::Report(ResourceKind kind, ResourceEvent event, Handle handle) const noexcept
{
    if (!notify)
        return true;
    if constexpr (std::is_pointer_v<Handle>)
        return notify(context, kind, event, reinterpret_cast<std::uintptr_t>(handle));
    else
        return notify(context, kind, event, handle);
}

template <typename Handle, typename Destroy>
bool VkCUDAInterop::ResourceAudit::Release(ResourceKind kind, Handle handle, Destroy destroy) const noexcept
{
    if (!Report(kind, ResourceEvent::Releasing, handle))
        return false;
    if constexpr (std::is_void_v<decltype(destroy())>)
        destroy();
    else if (!destroy())
        return false;
    Report(kind, ResourceEvent::Released, handle);
    return true;
}

VkCUDAInterop::VkCUDAInterop(uint32_t width, uint32_t height) : VkCUDAInterop(width, height, {})
{
}

VkCUDAInterop::VkCUDAInterop(uint32_t width, uint32_t height, NativeCalls calls)
    : m_Width(width), m_Height(height), m_Calls(calls), m_Resources{Peanut::Application::GetDevice(), calls.audit},
      m_Queue(Peanut::Application::GetQueue()), m_QueueFamily(Peanut::Application::GetQueueFamily())
{
    const auto size = GetBufferSize(width, height);
    const auto physicalDevice = Peanut::Application::GetPhysicalDevice();
    CheckInteropSupport(physicalDevice);
    try
    {
        m_Resources.CreateSharedSemaphores();
        m_Resources.ExportToCUDA(size, m_Resources.CreateVulkanBuffer(physicalDevice, size));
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

    // Device loss is terminal, not a successful fence or permission to write.
    if (waitResult == VK_ERROR_DEVICE_LOST)
        return m_Resources.Destroy();
    if (m_BufferState == BufferState::Pending)
    {
        try
        {
            const auto destroy = [resources = m_Resources] { resources.Destroy(); };
            if (m_Calls.defer)
                m_Calls.defer(m_Calls.context, destroy);
            else
                Peanut::Application::SubmitResourceFree(destroy);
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
    if (!m_Resources.Destroy())
        return false;
    m_BufferState = BufferState::Destroyed;
    return true;
}

void VkCUDAInterop::Resources::CloseExportedHandle(void* handle) const noexcept
{
    // Neither opaque Win32 import transfers ownership of the handle to CUDA.
    audit.Release(ResourceKind::Win32Handle, handle,
                  [&]
                  {
                      if (CloseHandle(handle))
                          return true;
                      std::fprintf(stderr, "[Interop] CloseHandle failed: %lu\n", GetLastError());
                      return false;
                  });
}

bool VkCUDAInterop::Resources::Destroy() const noexcept
{
    bool ok = true;
    for (const auto semaphore : {ready.cuda, free.cuda})
    {
        if (semaphore)
            ok &= audit.Release(
                ResourceKind::CudaSemaphore, semaphore, [&]
                { return CheckCleanupCUDA(cudaDestroyExternalSemaphore(semaphore), "cudaDestroyExternalSemaphore"); });
    }
    if (mapped && !audit.Release(ResourceKind::Mapping, mapped,
                                 [&] { return CheckCleanupCUDA(cudaFree(mapped), "cudaFree mapped buffer"); }))
        return false;
    if (imported)
        ok &= audit.Release(
            ResourceKind::CudaMemory, imported,
            [&] { return CheckCleanupCUDA(cudaDestroyExternalMemory(imported), "cudaDestroyExternalMemory"); });
    if (pool)
        audit.Release(ResourceKind::CommandPool, pool, [&] { vkDestroyCommandPool(device, pool, nullptr); });
    if (fence)
        audit.Release(ResourceKind::Fence, fence, [&] { vkDestroyFence(device, fence, nullptr); });
    if (ok)
    {
        if (ready.vulkan)
            audit.Release(ResourceKind::VulkanSemaphore, ready.vulkan,
                          [&] { vkDestroySemaphore(device, ready.vulkan, nullptr); });
        if (free.vulkan)
            audit.Release(ResourceKind::VulkanSemaphore, free.vulkan,
                          [&] { vkDestroySemaphore(device, free.vulkan, nullptr); });
        if (buffer)
            audit.Release(ResourceKind::VulkanBuffer, buffer, [&] { vkDestroyBuffer(device, buffer, nullptr); });
        if (memory)
            audit.Release(ResourceKind::VulkanMemory, memory, [&] { vkFreeMemory(device, memory, nullptr); });
    }
    return ok;
}

VkDeviceSize VkCUDAInterop::Resources::CreateVulkanBuffer(VkPhysicalDevice physicalDevice, VkDeviceSize size)
{
    VkExternalMemoryBufferCreateInfo extInfo = {};
    extInfo.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO;
    extInfo.handleTypes = kHandleType;

    VkBufferCreateInfo bufferInfo = {};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.pNext = &extInfo;
    bufferInfo.size = size;
    bufferInfo.usage = kBufferUsage;

    VkBuffer created = VK_NULL_HANDLE;
    CheckVulkan(vkCreateBuffer(device, &bufferInfo, nullptr, &created), "vkCreateBuffer");
    buffer = created;
    audit.Report(ResourceKind::VulkanBuffer, ResourceEvent::Acquired, buffer);

    VkMemoryRequirements memReq;
    vkGetBufferMemoryRequirements(device, buffer, &memReq);

    VkMemoryDedicatedAllocateInfo dedicatedInfo = {};
    dedicatedInfo.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
    dedicatedInfo.buffer = buffer;

    VkExportMemoryAllocateInfo exportInfo = {};
    exportInfo.sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO;
    exportInfo.handleTypes = kHandleType;
    dedicatedInfo.pNext = &exportInfo;

    VkMemoryAllocateInfo allocInfo = {};
    allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocInfo.pNext = &dedicatedInfo;
    allocInfo.allocationSize = memReq.size;
    allocInfo.memoryTypeIndex =
        FindMemoryType(physicalDevice, memReq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

    VkDeviceMemory allocation = VK_NULL_HANDLE;
    CheckVulkan(vkAllocateMemory(device, &allocInfo, nullptr, &allocation), "vkAllocateMemory");
    memory = allocation;
    audit.Report(ResourceKind::VulkanMemory, ResourceEvent::Acquired, memory);

    CheckVulkan(vkBindBufferMemory(device, buffer, memory, 0), "vkBindBufferMemory");
    return memReq.size;
}

void VkCUDAInterop::Resources::ExportToCUDA(VkDeviceSize size, VkDeviceSize allocationSize)
{
    auto vkGetMemoryWin32HandleKHR =
        reinterpret_cast<PFN_vkGetMemoryWin32HandleKHR>(vkGetDeviceProcAddr(device, "vkGetMemoryWin32HandleKHR"));
    if (!vkGetMemoryWin32HandleKHR)
        throw VkCUDAInterop::Unavailable("vkGetMemoryWin32HandleKHR not available");

    VkMemoryGetWin32HandleInfoKHR handleInfo = {};
    handleInfo.sType = VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR;
    handleInfo.memory = memory;
    handleInfo.handleType = kHandleType;

    HANDLE handle = nullptr;
    CheckVulkan(vkGetMemoryWin32HandleKHR(device, &handleInfo, &handle), "vkGetMemoryWin32HandleKHR");
    audit.Report(ResourceKind::Win32Handle, ResourceEvent::Acquired, handle);

    cudaExternalMemoryHandleDesc extMemDesc = {};
    extMemDesc.type = cudaExternalMemoryHandleTypeOpaqueWin32;
    extMemDesc.handle.win32.handle = handle;
    extMemDesc.size = allocationSize;
    extMemDesc.flags = cudaExternalMemoryDedicated;

    cudaExternalMemory_t externalMemory = nullptr;
    const auto importResult = cudaImportExternalMemory(&externalMemory, &extMemDesc);
    CloseExportedHandle(handle);
    CheckCUDAExternalImport(importResult, "cudaImportExternalMemory");
    imported = externalMemory;
    audit.Report(ResourceKind::CudaMemory, ResourceEvent::Acquired, imported);

    cudaExternalMemoryBufferDesc bufDesc = {};
    bufDesc.size = size;

    void* mappedBuffer = nullptr;
    CheckCUDAExternalImport(cudaExternalMemoryGetMappedBuffer(&mappedBuffer, imported, &bufDesc),
                            "cudaExternalMemoryGetMappedBuffer");
    mapped = mappedBuffer;
    audit.Report(ResourceKind::Mapping, ResourceEvent::Acquired, mapped);
}

void VkCUDAInterop::Resources::CreateSharedSemaphores()
{
    const auto getHandle =
        reinterpret_cast<PFN_vkGetSemaphoreWin32HandleKHR>(vkGetDeviceProcAddr(device, "vkGetSemaphoreWin32HandleKHR"));
    if (!getHandle)
        throw VkCUDAInterop::Unavailable("VK_KHR_external_semaphore_win32 is not enabled");

    const auto create = [this, getHandle](SharedSemaphore& semaphore)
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
        audit.Report(ResourceKind::VulkanSemaphore, ResourceEvent::Acquired, semaphore.vulkan);

        VkSemaphoreGetWin32HandleInfoKHR handleInfo = {};
        handleInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_WIN32_HANDLE_INFO_KHR;
        handleInfo.semaphore = semaphore.vulkan;
        handleInfo.handleType = kSemaphoreHandleType;
        HANDLE handle = nullptr;
        CheckVulkan(getHandle(device, &handleInfo, &handle), "vkGetSemaphoreWin32HandleKHR");
        audit.Report(ResourceKind::Win32Handle, ResourceEvent::Acquired, handle);

        cudaExternalSemaphoreHandleDesc desc = {};
        desc.type = cudaExternalSemaphoreHandleTypeOpaqueWin32;
        desc.handle.win32.handle = handle;
        cudaExternalSemaphore_t cudaSemaphore = nullptr;
        const auto importResult = cudaImportExternalSemaphore(&cudaSemaphore, &desc);
        CloseExportedHandle(handle);
        CheckCUDAExternalImport(importResult, "cudaImportExternalSemaphore");
        semaphore.cuda = cudaSemaphore;
        audit.Report(ResourceKind::CudaSemaphore, ResourceEvent::Acquired, semaphore.cuda);
    };
    create(free);
    create(ready);
}

void VkCUDAInterop::CreateSubmissionResources()
{
    const VkDevice device = m_Resources.device;
    VkCommandPoolCreateInfo poolInfo = {};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.queueFamilyIndex = m_QueueFamily;
    VkCommandPool pool = VK_NULL_HANDLE;
    CheckVulkan(vkCreateCommandPool(device, &poolInfo, nullptr, &pool), "vkCreateCommandPool");
    m_Resources.pool = pool;
    m_Resources.audit.Report(ResourceKind::CommandPool, ResourceEvent::Acquired, pool);

    VkCommandBufferAllocateInfo allocInfo = {};
    allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool = m_Resources.pool;
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = 1;
    CheckVulkan(vkAllocateCommandBuffers(device, &allocInfo, &m_CommandBuffer), "vkAllocateCommandBuffers");

    VkFenceCreateInfo fenceInfo = {};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    VkFence fence = VK_NULL_HANDLE;
    CheckVulkan(vkCreateFence(device, &fenceInfo, nullptr, &fence), "vkCreateFence");
    m_Resources.fence = fence;
    m_Resources.audit.Report(ResourceKind::Fence, ResourceEvent::Acquired, fence);
}

VkResult VkCUDAInterop::WaitForSubmission() noexcept
{
    if (m_BufferState != BufferState::Pending)
        return VK_SUCCESS;

    const auto result = m_Calls.wait ? m_Calls.wait(m_Calls.context, m_Resources.device, m_Resources.fence)
                                     : vkWaitForFences(m_Resources.device, 1, &m_Resources.fence, VK_TRUE, UINT64_MAX);
    if (result == VK_SUCCESS)
        m_BufferState = Next(m_BufferState, Event::Fence);
    return result;
}

void VkCUDAInterop::BeginCommands()
{
    CheckVulkan(vkResetCommandPool(m_Resources.device, m_Resources.pool, 0), "vkResetCommandPool");
    VkCommandBufferBeginInfo begin = {};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    CheckVulkan(vkBeginCommandBuffer(m_CommandBuffer, &begin), "vkBeginCommandBuffer");
}

void VkCUDAInterop::RecordOwnershipTransfer(bool acquire)
{
    const uint32_t graphics = m_QueueFamily;
    VkBufferMemoryBarrier2 barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
    barrier.srcStageMask = acquire ? VK_PIPELINE_STAGE_2_NONE : VK_PIPELINE_STAGE_2_COPY_BIT;
    barrier.srcAccessMask = acquire ? VK_ACCESS_2_NONE : VK_ACCESS_2_TRANSFER_READ_BIT;
    barrier.dstStageMask = acquire ? VK_PIPELINE_STAGE_2_COPY_BIT : VK_PIPELINE_STAGE_2_NONE;
    barrier.dstAccessMask = acquire ? VK_ACCESS_2_TRANSFER_READ_BIT : VK_ACCESS_2_NONE;
    barrier.srcQueueFamilyIndex = acquire ? VK_QUEUE_FAMILY_EXTERNAL : graphics;
    barrier.dstQueueFamilyIndex = acquire ? graphics : VK_QUEUE_FAMILY_EXTERNAL;
    barrier.buffer = m_Resources.buffer;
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
    CheckVulkan(vkResetFences(m_Resources.device, 1, &m_Resources.fence), "vkResetFences");

    VkSemaphoreSubmitInfo waitInfo = {};
    waitInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    waitInfo.semaphore = wait;
    waitInfo.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkSemaphoreSubmitInfo signalInfo = {};
    signalInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    signalInfo.semaphore = m_Resources.free.vulkan;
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
    const auto result = m_Calls.submit
                            ? m_Calls.submit(m_Calls.context, m_Queue, submit, m_Resources.fence, m_Resources.mapped)
                            : vkQueueSubmit2(m_Queue, 1, &submit, m_Resources.fence);
    CheckVulkan(result, "vkQueueSubmit2");
    m_BufferState = next;
}

void VkCUDAInterop::WaitBeforeCUDAWrite(cudaStream_t stream)
{
    // Keep at most one submission in flight. Do not enqueue a CUDA wait unless
    // Vulkan has successfully released the buffer and signaled free.
    CheckVulkan(WaitForSubmission(), "vkWaitForFences");
    const auto next = Require(m_BufferState, Event::Acquire);
    cudaExternalSemaphoreWaitParams params = {};
    CheckCUDA(cudaWaitExternalSemaphoresAsync(&m_Resources.free.cuda, &params, 1, stream),
              "cudaWaitExternalSemaphoresAsync");
    m_BufferState = next;
}

void VkCUDAInterop::SignalCUDAReady(cudaStream_t stream)
{
    const auto next = Require(m_BufferState, Event::Signal);
    cudaExternalSemaphoreSignalParams params = {};
    CheckCUDA(cudaSignalExternalSemaphoresAsync(&m_Resources.ready.cuda, &params, 1, stream),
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
    Peanut::Image::RecordUpload(m_CommandBuffer, m_Resources.buffer, destination, m_Width, m_Height);
    RecordOwnershipTransfer(false);
    SubmitCommands(m_Resources.ready.vulkan);
}
