#pragma once

#ifdef PN_CUDA

#include <cuda_runtime.h> // Use CUDA's float3 in CUDARenderer.h.
#include "CUDARenderer.h"
#include "BVH.h"

#ifdef PN_OPTIX
#include "gpu/OptiXDenoiser.h"
#endif

#include <memory>
#include <vector>
#include <cstdint>
#include <span>

struct Scene;
class Camera;

/// Owns CUDA computation and staging buffers, never a window or graphics device.
class CUDASession
{
public:
    CUDASession();
    ~CUDASession() noexcept;

    CUDASession(const CUDASession&) = delete;
    CUDASession& operator=(const CUDASession&) = delete;

    [[nodiscard]] bool IsValid() const noexcept
    {
        return m_InputValid && m_CUDAState && CUDARenderer_IsReady(m_CUDAState.get());
    }

    [[nodiscard]] uint32_t Width() const noexcept { return m_ImageWidth; }
    [[nodiscard]] uint32_t Height() const noexcept { return m_ImageHeight; }
    void OnResize(uint32_t width, uint32_t height);
    // Complete each frame with Readback or Sync before changing the inputs.
    void Render(const Scene& scene, const Camera& camera, uint32_t frameIndex, int maxBounces);
    [[nodiscard]] bool Readback(std::span<uint32_t> pixels);

    // Borrowed device output: the caller orders writes on the compute stream
    // and unbinds the buffer before resizing or releasing it.
    void SetExternalOutput(void* deviceBuffer) noexcept;
    [[nodiscard]] cudaStream_t ComputeStream() const noexcept;
    void Sync();
    void DrainAfterFailure() noexcept;

#ifdef PN_OPTIX
    bool EnableDenoising = false;
#endif

private:
    void UploadSceneToGPU(const Scene& scene);
    void UploadSceneAndBVHIfChanged(const Scene& scene);

    std::unique_ptr<CUDARenderState, CUDARenderStateDeleter> m_CUDAState;
    bool m_ExternalOutput = false;
    bool m_FramePending = false;

    std::vector<GPUPackedSphere> m_GPUSpheres;
    std::vector<GPUPackedMaterial> m_GPUMaterials;
    std::vector<GPUPackedBVHNode> m_GPUBVHNodes; // Packed BVH nodes for cudaMemcpy
    std::vector<int> m_GPUSphereIndices;         // Sorted sphere indices for leaf resolution

    // ── Dirty tracking ──
    const Scene* m_LastScene = nullptr;
    uint32_t m_LastSceneVersion = 0;
    uint64_t m_LastRayDirectionsVersion = 0;

    // ── BVH ──
    BVH m_BVH;

    // ── Viewport ──
    uint32_t m_ImageWidth = 0;
    uint32_t m_ImageHeight = 0;
    bool m_InputValid = true;

#ifdef PN_OPTIX
    OptiXDenoiser m_Denoiser;
#endif
};

#endif // PN_CUDA
