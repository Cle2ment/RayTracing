#ifdef PN_OPTIX

#include "OptiXDenoiser.h"

#if !defined(PN_SHARED_OPTIX_TABLE) || !PN_SHARED_OPTIX_TABLE
#include <optix_function_table_definition.h>
#endif
#include <optix_stubs.h>

#include "MemoryUnits.h"

#include <algorithm>
#include <cstdio>
#include <limits>
#include <utility>

namespace
{
    bool Check(OptixResult result, const char* operation) noexcept
    {
        if (result == OPTIX_SUCCESS)
            return true;
        std::fprintf(stderr, "[OptiX] %s failed: %s (%d)\n",
                     operation, optixGetErrorString(result), static_cast<int>(result));
        return false;
    }

    bool Check(cudaError_t result, const char* operation) noexcept
    {
        if (result == cudaSuccess)
            return true;
        std::fprintf(stderr, "[OptiX] %s failed: %s (%d)\n",
                     operation, cudaGetErrorString(result), static_cast<int>(result));
        return false;
    }

    bool Check(CUresult result, const char* operation) noexcept
    {
        if (result == CUDA_SUCCESS)
            return true;
        std::fprintf(stderr, "[OptiX] %s failed (CUDA driver code %d)\n",
                     operation, static_cast<int>(result));
        return false;
    }

    bool OptixReady()
    {
#if defined(PN_SHARED_OPTIX_TABLE) && PN_SHARED_OPTIX_TABLE
        // Studio calls this only after TraceSession has initialized and
        // published its first RTX frame. Do not write the shared table.
        if (OPTIX_FUNCTION_TABLE_SYMBOL.optixDeviceContextCreate)
            return true;
        std::fprintf(stderr, "[OptiX] Shared function table is not initialized\n");
        return false;
#else
        static const OptixResult result = optixInit();
        return Check(result, "optixInit");
#endif
    }
}

OptiXDenoiser::~OptiXDenoiser() noexcept
{
    Cleanup(true);
}

bool OptiXDenoiser::Initialize(uint32_t width, uint32_t height, cudaStream_t stream)
{
    m_valid = false;
    if (width == 0 || height == 0 ||
        width > (std::numeric_limits<uint32_t>::max)() / sizeof(float4) ||
        !OptixReady())
        return false;

    CUcontext current = nullptr;
    if (!Check(cuCtxGetCurrent(&current), "cuCtxGetCurrent"))
        return false;
    if (!current || (m_cudaContext && current != m_cudaContext))
    {
        std::fprintf(stderr, "[OptiX] Initialize requires the caller's CUDA context\n");
        return false;
    }

    if (!Cleanup())
        return false;

    if (!m_optixContext)
    {
        OptixDeviceContext context = nullptr;
        OptixDeviceContextOptions options = {};
        if (!Check(optixDeviceContextCreate(current, &options, &context), "optixDeviceContextCreate"))
            return false;
        m_optixContext = context;
        m_cudaContext = current;
    }

    OptixDenoiserOptions opts = {};
    opts.denoiseAlpha = OPTIX_DENOISER_ALPHA_MODE_COPY;
    if (!Check(optixDenoiserCreate(m_optixContext, OPTIX_DENOISER_MODEL_KIND_HDR,
                                  &opts, &m_denoiser), "optixDenoiserCreate") ||
        !Check(optixDenoiserComputeMemoryResources(m_denoiser, width, height, &m_sizes),
               "optixDenoiserComputeMemoryResources"))
    {
        Cleanup();
        return false;
    }

    const auto scratchSize = (std::max)(m_sizes.withoutOverlapScratchSizeInBytes,
                                        m_sizes.computeIntensitySizeInBytes);
    if (m_sizes.stateSizeInBytes == 0 || scratchSize == 0)
    {
        std::fprintf(stderr, "[OptiX] Invalid denoiser resource sizes\n");
        Cleanup();
        return false;
    }

    if (!Check(cudaMalloc(&m_dStateBuffer, m_sizes.stateSizeInBytes), "cudaMalloc(denoiser state)") ||
        !Check(cudaMalloc(&m_dScratchBuffer, scratchSize), "cudaMalloc(denoiser scratch)") ||
        !Check(cudaMalloc(&m_dHdrIntensity, sizeof(float)), "cudaMalloc(HDR intensity)"))
    {
        Cleanup();
        return false;
    }

    // Treat setup as potentially in flight even if its submission reports an error.
    m_workPending = true;
    if (!Check(optixDenoiserSetup(
                   m_denoiser, reinterpret_cast<CUstream>(stream), width, height,
                   reinterpret_cast<CUdeviceptr>(m_dStateBuffer), m_sizes.stateSizeInBytes,
                   reinterpret_cast<CUdeviceptr>(m_dScratchBuffer), scratchSize),
               "optixDenoiserSetup") ||
        !Check(cudaStreamSynchronize(stream), "cudaStreamSynchronize(denoiser setup)"))
    {
        Cleanup();
        return false;
    }
    m_workPending = false;

    m_width = width;
    m_height = height;
    m_valid = true;

    std::printf("[OptiX] Denoiser ready (%ux%u, %.1f MB scratch)\n", width, height,
                static_cast<float>(scratchSize + m_sizes.stateSizeInBytes + sizeof(float)) /
                    static_cast<float>(kBytesPerMB));
    return true;
}

void OptiXDenoiser::Resize(uint32_t width, uint32_t height, cudaStream_t stream)
{
    if (width == m_width && height == m_height && m_valid)
        return;
    Initialize(width, height, stream);
}

bool OptiXDenoiser::Denoise(float4* d_input, float4* d_output,
                           uint32_t width, uint32_t height, cudaStream_t stream)
{
    if (!m_valid || !d_input || !d_output || width != m_width || height != m_height)
        return false;

    CUcontext current = nullptr;
    if (!Check(cuCtxGetCurrent(&current), "cuCtxGetCurrent") || current != m_cudaContext)
        return false;

    // Scratch and intensity storage are shared by all invocations. A single
    // stream already orders access; drain before using either from a new stream.
    if (m_workPending && stream != m_lastStream)
    {
        if (!Check(cuCtxSynchronize(), "cuCtxSynchronize(denoiser stream change)"))
        {
            m_valid = false;
            return false;
        }
        m_workPending = false;
    }

    OptixImage2D inputLayer = {};
    inputLayer.data               = reinterpret_cast<CUdeviceptr>(d_input);
    inputLayer.width              = width;
    inputLayer.height             = height;
    inputLayer.rowStrideInBytes   = static_cast<uint32_t>(width * sizeof(float4));
    inputLayer.pixelStrideInBytes = sizeof(float4);
    inputLayer.format             = OPTIX_PIXEL_FORMAT_FLOAT4;

    OptixImage2D outputLayer = inputLayer;
    outputLayer.data = reinterpret_cast<CUdeviceptr>(d_output);

    m_lastStream = stream;
    m_workPending = true;
    if (!Check(optixDenoiserComputeIntensity(
                   m_denoiser, reinterpret_cast<CUstream>(stream), &inputLayer,
                   reinterpret_cast<CUdeviceptr>(m_dHdrIntensity),
                   reinterpret_cast<CUdeviceptr>(m_dScratchBuffer),
                   m_sizes.computeIntensitySizeInBytes),
               "optixDenoiserComputeIntensity"))
    {
        m_valid = false;
        return false;
    }

    OptixDenoiserParams params = {};
    params.hdrIntensity = reinterpret_cast<CUdeviceptr>(m_dHdrIntensity);

    OptixDenoiserGuideLayer guideLayer = {};
    OptixDenoiserLayer layer = {};
    layer.input  = inputLayer;
    layer.output = outputLayer;

    m_valid = Check(optixDenoiserInvoke(
                        m_denoiser, reinterpret_cast<CUstream>(stream), &params,
                        reinterpret_cast<CUdeviceptr>(m_dStateBuffer), m_sizes.stateSizeInBytes,
                        &guideLayer, &layer, 1, 0, 0,
                        reinterpret_cast<CUdeviceptr>(m_dScratchBuffer),
                        m_sizes.withoutOverlapScratchSizeInBytes),
                    "optixDenoiserInvoke");
    return m_valid;
}

bool OptiXDenoiser::Cleanup(bool destroyContext) noexcept
{
    m_valid = false;
    if (!m_optixContext)
        return true;

    CUcontext current = nullptr;
    if (!Check(cuCtxGetCurrent(&current), "cuCtxGetCurrent(cleanup)"))
        return false;
    const bool pushed = current != m_cudaContext;
    if (pushed && !Check(cuCtxPushCurrent(m_cudaContext), "cuCtxPushCurrent(cleanup)"))
        return false;

    // Drain the owning context rather than relying on a borrowed stream handle
    // still being live. If draining fails, leave potentially in-use resources alone.
    bool ok = !m_workPending || Check(cuCtxSynchronize(), "cuCtxSynchronize(denoiser cleanup)");
    if (ok)
    {
        m_workPending = false;
        m_lastStream = nullptr;
        if (m_denoiser)
            ok &= Check(optixDenoiserDestroy(std::exchange(m_denoiser, nullptr)), "optixDenoiserDestroy");
        if (m_dHdrIntensity)
            ok &= Check(cudaFree(std::exchange(m_dHdrIntensity, nullptr)), "cudaFree(HDR intensity)");
        if (m_dScratchBuffer)
            ok &= Check(cudaFree(std::exchange(m_dScratchBuffer, nullptr)), "cudaFree(denoiser scratch)");
        if (m_dStateBuffer)
            ok &= Check(cudaFree(std::exchange(m_dStateBuffer, nullptr)), "cudaFree(denoiser state)");

        m_sizes = {};
        m_width = m_height = 0;
        if (destroyContext)
        {
            ok &= Check(optixDeviceContextDestroy(std::exchange(m_optixContext, nullptr)),
                        "optixDeviceContextDestroy");
            m_cudaContext = nullptr;
        }
    }

    if (pushed)
    {
        CUcontext popped = nullptr;
        ok &= Check(cuCtxPopCurrent(&popped), "cuCtxPopCurrent(cleanup)");
    }
    return ok;
}

#endif // PN_OPTIX
