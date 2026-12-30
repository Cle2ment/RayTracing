#pragma once

#ifdef PN_CUDA

#include "IRenderBackend.h"
#include "CUDASession.h"
#include "gpu/VkCUDAInterop.h"

#include <memory>

/// Viewport adapter. The CUDA session can also run without Vulkan.
class CUDABackend : public IRenderBackend
{
public:
    // ── Settings (public for ImGui binding — mirror Renderer::Settings) ──
#ifdef PN_OPTIX
    bool EnableDenoising = true;
#endif
    bool EnableInterop = true;

    CUDABackend() = default;
    ~CUDABackend() noexcept override;

    [[nodiscard]] bool IsValid() const noexcept { return !m_Failed && m_Session.IsValid(); }

    CUDABackend(const CUDABackend&) = delete;
    CUDABackend& operator=(const CUDABackend&) = delete;
    CUDABackend(CUDABackend&&) = delete;
    CUDABackend& operator=(CUDABackend&&) = delete;

    // ── IRenderBackend interface ──
    void OnResize(uint32_t width, uint32_t height) override;
    void Render(const Scene& scene, const Camera& camera, uint32_t* outputBuffer, uint32_t frameIndex,
                int maxBounces) override;

    [[nodiscard]] bool OutputDelivered() const override { return m_InteropOutputSubmitted && IsValid(); }

    /// Set destination VkImage for Vulkan-CUDA interop copy.
    /// Must be called after OnResize before Render; image retirement is deferred by Peanut.
    void SetDestinationImage(VkImage image) noexcept { m_DestinationImage = image; }

private:
    void FailInterop(const char* reason) noexcept;
    void SubmitInteropFrame(cudaStream_t stream);
    void ResetInterop() noexcept;

    CUDASession m_Session;
    std::unique_ptr<VkCUDAInterop> m_Interop;
    bool m_Failed = false;
    bool m_InteropOutputSubmitted = false;
    bool m_InteropLogged = false;
    // ── Interop destination (VkImage from Peanut::Image) ──
    VkImage m_DestinationImage = VK_NULL_HANDLE;
};

#endif // PN_CUDA
