#include "Renderer.h"

#ifdef PN_CUDA
#include "CUDABackend.h"
#include <cstdio>
#include "Peanut/Application.h"
#endif


#include "CPUBackend.h"

#include <memory>

// ──────────────────────────────────────────────
// Factory: create the appropriate backend.
// MOD-02b: CPU fallback when GPU backend becomes invalid.
// ──────────────────────────────────────────────
static std::unique_ptr<IRenderBackend> CreateBackend()
{
#ifdef PN_CUDA
	auto gpuBackend = std::make_unique<CUDABackend>();
	if (gpuBackend->IsValid())
		return gpuBackend;
	// GPU init failed — fall back to CPU (MOD-02b)
#endif
	return std::make_unique<CPUBackend>();
}

// ──────────────────────────────────────────────
// Constructor / Destructor
// ──────────────────────────────────────────────

Renderer::Renderer()
	: m_Backend(CreateBackend())
{
}

Renderer::~Renderer() noexcept = default;

// ──────────────────────────────────────────────
// OnResize
// ──────────────────────────────────────────────

void Renderer::OnResize(uint32_t width, uint32_t height)
{
	if (!m_FinalImage || m_FinalImage->GetWidth() != width || m_FinalImage->GetHeight() != height)
	{
		m_FinalImage = std::make_shared<Peanut::Image>(width, height, Peanut::ImageFormat::RGBA);
		ResetFrameIndex();
	}

	m_ImageData.resize(static_cast<size_t>(width) * static_cast<size_t>(height));

	m_Backend->OnResize(width, height);

#ifdef PN_CUDA
	// Set interop destination image (for zero-copy Vulkan output)
	auto* cudaBackend = dynamic_cast<CUDABackend*>(m_Backend.get());
	if (cudaBackend)
		cudaBackend->SetDestinationImage(m_FinalImage->GetImage());
#endif
}

// ──────────────────────────────────────────────
// Render — dispatches to backend, handles output
// ──────────────────────────────────────────────

void Renderer::Render(const Scene& scene, const Camera& camera)
{
	m_ActiveScene = &scene;
	m_ActiveCamera = &camera;

	if (m_ImageData.empty())
		return;

#ifdef PN_CUDA
	auto* gpu = dynamic_cast<CUDABackend*>(m_Backend.get());
	if (gpu)
	{
		gpu->EnableInterop = m_Settings.EnableInterop;
#ifdef PN_OPTIX
		gpu->EnableDenoising = m_Settings.EnableDenoising;
#endif
	}
#endif
	m_Backend->Render(scene, camera, m_ImageData.data(), m_FrameIndex, m_Settings.MaxBounces);

#ifdef PN_CUDA
	// Reflect unavailable interop in the UI instead of retrying a failed import every frame.
	m_Settings.EnableInterop = gpu && gpu->IsValid() && gpu->EnableInterop;
	// Discard the failed GPU frame. CPU accumulation must start with its own first sample.
	if (gpu && !gpu->IsValid())
	{
		std::fprintf(stderr, "[Renderer] CUDA failed; switching to CPU rendering\n");
		m_Backend = std::make_unique<CPUBackend>();
		m_Backend->OnResize(m_FinalImage->GetWidth(), m_FinalImage->GetHeight());
		ResetFrameIndex();
		m_Backend->Render(scene, camera, m_ImageData.data(), m_FrameIndex, m_Settings.MaxBounces);
	}
#endif

	// Output delivery: if the backend didn't handle it (e.g. zero-copy interop),
	// copy the RGBA buffer to the final image.
	if (!m_Backend->OutputDelivered())
		m_FinalImage->SetData(m_ImageData.data());

	if (m_Settings.Accumulate)
		m_FrameIndex++;
	else
		m_FrameIndex = 1;
}

// ──────────────────────────────────────────────
// MarkRayDirsDirty — delegated to backend
// ──────────────────────────────────────────────

void Renderer::MarkRayDirsDirty()
{
	m_Backend->InvalidateRayDirs();
}
