#include "VkCUDAInterop.h"
#include "Peanut/Application.h"
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>

namespace
{
constexpr auto kHandleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
constexpr auto kBufferUsage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;

void CheckVulkan(VkResult result, const char* operation)
{
    if (result != VK_SUCCESS)
        throw std::runtime_error(std::string(operation) + " failed (VkResult "
            + std::to_string(result) + ")");
}

void CheckCUDA(cudaError_t result, const char* operation)
{
    if (result != cudaSuccess)
        throw std::runtime_error(std::string(operation) + " failed: " + cudaGetErrorString(result));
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
    if (!(memoryProps.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT)
        || !(memoryProps.compatibleHandleTypes & kHandleType))
        throw std::runtime_error("Vulkan does not support exporting a TRANSFER_SRC buffer as OPAQUE_WIN32");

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
        throw std::runtime_error(std::string("Device UUID mismatch: Vulkan ")
            + physicalProps.properties.deviceName + ", CUDA " + cudaProps.name);
}

uint32_t FindMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags properties)
{
    VkPhysicalDeviceMemoryProperties memProps;
    vkGetPhysicalDeviceMemoryProperties(Peanut::Application::GetPhysicalDevice(), &memProps);
    for (uint32_t i = 0; i < memProps.memoryTypeCount; i++)
        if ((typeFilter & (1u << i)) &&
            (memProps.memoryTypes[i].propertyFlags & properties) == properties)
            return i;
    throw std::runtime_error("No suitable Vulkan memory type for the interop buffer");
}
}

VkCUDAInterop::VkCUDAInterop(uint32_t width, uint32_t height)
    : m_Width(width), m_Height(height), m_Size(GetBufferSize(width, height))
{
    CheckInteropSupport(Peanut::Application::GetPhysicalDevice());
    try {
        ExportToCUDA(CreateVulkanBuffer());
    } catch (...) {
        Release();
        throw;
    }
}

VkCUDAInterop::~VkCUDAInterop() noexcept
{
    Release();
}

void VkCUDAInterop::Release() noexcept
{
    if (m_CUDADevPtr)
    {
        const auto err = cudaFree(m_CUDADevPtr);
        if (err != cudaSuccess)
            std::fprintf(stderr, "[Interop] cudaFree mapped buffer failed: %s\n", cudaGetErrorString(err));
        m_CUDADevPtr = nullptr;
    }
    if (m_CUDAExtMem)
    {
        const auto err = cudaDestroyExternalMemory(m_CUDAExtMem);
        if (err != cudaSuccess)
            std::fprintf(stderr, "[Interop] cudaDestroyExternalMemory failed: %s\n", cudaGetErrorString(err));
        m_CUDAExtMem = nullptr;
    }

    const VkDevice device = Peanut::Application::GetDevice();
    if (m_Buffer)
    {
        vkDestroyBuffer(device, m_Buffer, nullptr);
        m_Buffer = VK_NULL_HANDLE;
    }
    if (m_Memory)
    {
        vkFreeMemory(device, m_Memory, nullptr);
        m_Memory = VK_NULL_HANDLE;
    }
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
    allocInfo.memoryTypeIndex = FindMemoryType(memReq.memoryTypeBits,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

    VkDeviceMemory memory = VK_NULL_HANDLE;
    CheckVulkan(vkAllocateMemory(device, &allocInfo, nullptr, &memory), "vkAllocateMemory");
    m_Memory = memory;

    CheckVulkan(vkBindBufferMemory(device, m_Buffer, m_Memory, 0), "vkBindBufferMemory");
    return memReq.size;
}

void VkCUDAInterop::ExportToCUDA(VkDeviceSize allocationSize)
{
    VkDevice device = Peanut::Application::GetDevice();

    auto vkGetMemoryWin32HandleKHR = reinterpret_cast<PFN_vkGetMemoryWin32HandleKHR>(
        vkGetDeviceProcAddr(device, "vkGetMemoryWin32HandleKHR"));
    if (!vkGetMemoryWin32HandleKHR)
        throw std::runtime_error("vkGetMemoryWin32HandleKHR not available");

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
    // CUDA does not take ownership of an opaque Win32 handle, even on success.
    if (!CloseHandle(handle))
        std::fprintf(stderr, "[Interop] CloseHandle failed: %lu\n", GetLastError());
    CheckCUDA(importResult, "cudaImportExternalMemory");
    m_CUDAExtMem = externalMemory;

    cudaExternalMemoryBufferDesc bufDesc = {};
    bufDesc.size = m_Size;

    void* mappedBuffer = nullptr;
    CheckCUDA(cudaExternalMemoryGetMappedBuffer(&mappedBuffer, m_CUDAExtMem, &bufDesc),
        "cudaExternalMemoryGetMappedBuffer");
    m_CUDADevPtr = mappedBuffer;
}

void VkCUDAInterop::SyncCUDAComplete(cudaStream_t stream) noexcept
{
    cudaError_t err = cudaStreamSynchronize(stream);
    if (err != cudaSuccess)
        std::fprintf(stderr, "[Interop] cudaStreamSynchronize failed: %s\n", cudaGetErrorString(err));
}
