#include "CUDABackend.h"

#ifdef PN_CUDA

#include <cstdio>
#include <exception>
#include <stdexcept>

CUDABackend::~CUDABackend() noexcept
{
    // A failed submission may leave CUDA using the borrowed buffer.
    if (!IsValid())
        m_Session.DrainAfterFailure();
    ResetInterop();
}

void CUDABackend::OnResize(uint32_t width, uint32_t height)
{
    if (width == m_Session.Width() && height == m_Session.Height())
        return;

    ResetInterop();
    if (IsValid())
        m_Session.OnResize(width, height);
}

void CUDABackend::Render(const Scene& scene, const Camera& camera, uint32_t* outputBuffer, uint32_t frameIndex,
                         int maxBounces)
{
    m_InteropOutputSubmitted = false;
    if (!IsValid())
        return;

    const uint32_t width = m_Session.Width();
    const uint32_t height = m_Session.Height();
    if (width == 0 || height == 0)
        return;

    // Sync interop toggle from settings (requires re-creation on enable)
    if (!EnableInterop)
        ResetInterop();
    else if (!m_Interop)
    {
        try
        {
            m_Interop = std::make_unique<VkCUDAInterop>(width, height);
            m_Session.SetExternalOutput(m_Interop->GetCUDADevicePtr());
        }
        catch (const VkCUDAInterop::Unavailable& error)
        {
            std::fprintf(stderr, "[Interop] Falling back to CUDA readback: %s\n", error.what());
            EnableInterop = false;
        }
        catch (const std::exception& error)
        {
            EnableInterop = false;
            FailInterop(error.what());
            return;
        }
    }
    if (!IsValid())
        return;

    const auto stream = m_Session.ComputeStream();
    if (m_Interop)
    {
        try
        {
            if (!stream)
                throw std::runtime_error("Missing CUDA compute stream");
            m_Interop->WaitBeforeCUDAWrite(stream);
        }
        catch (const std::exception& error)
        {
            FailInterop(error.what());
            return;
        }
    }

#ifdef PN_OPTIX
    m_Session.EnableDenoising = EnableDenoising;
#endif
    try
    {
        m_Session.Render(scene, camera, frameIndex, maxBounces);
    }
    catch (...)
    {
        // Uploads or an external semaphore wait may outlive a failed host allocation.
        // Drain them here, before unwinding can release the camera or shared buffer.
        m_Session.DrainAfterFailure();
        m_Failed = true;
        throw;
    }
    if (!IsValid())
        return;

    if (m_Interop)
    {
        try
        {
            SubmitInteropFrame(stream);
        }
        catch (const std::exception& error)
        {
            FailInterop(error.what());
        }
    }
    else if (!m_Session.Readback({outputBuffer, static_cast<size_t>(width) * height}))
    {
        std::fprintf(stderr, "[CUDA] Frame readback failed\n");
        m_Failed = true;
    }
}

void CUDABackend::ResetInterop() noexcept
{
    if (m_Interop)
    {
        // Successful frames already drained CUDA. The destructor drains all CUDA
        // streams before getting here on a failed frame.
        if (IsValid())
        {
            const auto result = m_Interop->WaitForSubmission();
            if (result != VK_SUCCESS)
            {
                std::fprintf(stderr, "[Interop] vkWaitForFences during reset failed: VkResult %d\n",
                             static_cast<int>(result));
                m_Failed = true;
            }
        }
        m_Session.SetExternalOutput(nullptr);
        m_Interop.reset();
    }
    m_InteropOutputSubmitted = false;
}

void CUDABackend::FailInterop(const char* reason) noexcept
{
    std::fprintf(stderr, "[Interop] Runtime failure; discarding CUDA frame: %s\n", reason);
    m_Failed = true;
}

void CUDABackend::SubmitInteropFrame(cudaStream_t stream)
{
    // All RGBA writes, including the optional post-denoise conversion, precede ready.
    m_Interop->SignalCUDAReady(stream);
    m_Session.Sync();
    if (!IsValid())
        return; // Never submit a Vulkan wait for a signal that may not have completed.

    m_Interop->ConfirmCUDAReady();
    m_Interop->SubmitUpload(m_DestinationImage);
    m_InteropOutputSubmitted = true;
    if (!m_InteropLogged)
    {
        std::fprintf(stderr, "[Interop] Enabled CUDA/Vulkan external-semaphore image upload\n");
        m_InteropLogged = true;
    }
}

#endif // PN_CUDA
