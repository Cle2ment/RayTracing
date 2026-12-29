#pragma once

#include <cstdint>

// ──────────────────────────────────────────────
// OptiX AI Denoiser — RAII Wrapper
// Requires OptiX SDK 7.0+ and PN_OPTIX define.
// When PN_OPTIX is not defined, stub methods do no work and report failure.
// ──────────────────────────────────────────────

#ifdef PN_OPTIX

#include <cuda.h>
#include <cuda_runtime.h>
#include <optix.h>

class OptiXDenoiser
{
public:
    OptiXDenoiser() = default;
    ~OptiXDenoiser() noexcept;

    OptiXDenoiser(const OptiXDenoiser&) = delete;
    OptiXDenoiser& operator=(const OptiXDenoiser&) = delete;

    // Initialize OptiX context + create denoiser for given resolution.
    // The caller's current CUDA context is borrowed and must outlive this object.
    // Initialize, Resize and Denoise must run serially on its owning host thread.
    // Returns true once setup completes.
    bool Initialize(uint32_t width, uint32_t height, cudaStream_t stream);

    // Reconfigure for new resolution (reallocates scratch buffers).
    // No-op if dimensions unchanged.
    void Resize(uint32_t width, uint32_t height, cudaStream_t stream);

    // Denoise input → output (in-place allowed).
    // d_input / d_output: device-side float4* HDR color buffers.
    // Returns true if work was queued. Keep buffers alive until the stream
    // drains even on failure, and consume the denoised output only on success.
    bool Denoise(float4* d_input, float4* d_output,
                 uint32_t width, uint32_t height,
                 cudaStream_t stream);

    bool IsValid() const noexcept { return m_valid; }

private:
    bool Cleanup(bool destroyContext = false) noexcept;

    CUcontext          m_cudaContext  = nullptr;
    OptixDeviceContext m_optixContext = nullptr;
    OptixDenoiser     m_denoiser     = nullptr;

    // GPU scratch buffers (allocated via cudaMalloc)
    void*   m_dStateBuffer   = nullptr;
    void*   m_dScratchBuffer = nullptr;
    float*  m_dHdrIntensity  = nullptr;

    OptixDenoiserSizes m_sizes   = {};
    uint32_t           m_width  = 0;
    uint32_t           m_height = 0;
    bool               m_valid  = false;
    bool               m_workPending = false;
    cudaStream_t       m_lastStream = nullptr;
};

#else  // !PN_OPTIX — Stub (types resolved via void* to avoid CUDA dependency)

class OptiXDenoiser
{
public:
    bool Initialize(uint32_t, uint32_t, void*) noexcept { return false; }
    void Resize(uint32_t, uint32_t, void*) noexcept {}
    bool Denoise(void*, void*, uint32_t, uint32_t, void*) noexcept { return false; }
    bool IsValid() const noexcept { return false; }
};

#endif // PN_OPTIX
