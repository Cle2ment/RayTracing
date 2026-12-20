#include "CUDABackend.h"

#ifdef PN_CUDA

#include "Scene.h"
#include "Camera.h"
#include "Constants.h"
#include "BVH.h"

#include <cstddef>
#include <cstdio>
#include <exception>
#include <stdexcept>
#include <type_traits>

// ──────────────────────────────────────────────
// Constructor / Destructor
// ──────────────────────────────────────────────

CUDABackend::CUDABackend()
{
	// CreateBackend checks IsValid() before the first viewport resize.
	m_CUDAState.reset(CUDARenderer_Create());
	if (m_CUDAState && !CUDARenderer_Init(m_CUDAState.get()))
		m_CUDAState.reset();
}

CUDABackend::~CUDABackend() noexcept
{
	// A failed event can leave uploads running independently of the compute stream.
	// Drain outstanding work before member destruction releases host and interop buffers.
	if (m_CUDAState && !IsValid())
	{
		const auto err = cudaDeviceSynchronize();
		if (err != cudaSuccess)
			std::fprintf(stderr, "[CUDA] Failed to drain pending work: %s\n", cudaGetErrorString(err));
	}
	ResetInterop();
}

// ──────────────────────────────────────────────
// OnResize — allocate device buffers + interop
// ──────────────────────────────────────────────

void CUDABackend::OnResize(uint32_t width, uint32_t height)
{
	// The application calls OnResize on every accumulated frame.
	if (width == m_ImageWidth && height == m_ImageHeight)
		return;

	m_ImageWidth = width;
	m_ImageHeight = height;
	// The CUDA renderer uses a 32-bit pixel count and a 32-bit D2H byte count.
	const uint64_t pixelCount = static_cast<uint64_t>(width) * height;
	m_ViewportSizeValid = pixelCount <= UINT32_MAX / sizeof(uint32_t)
		&& pixelCount <= SIZE_MAX / sizeof(float4);
	if (!m_ViewportSizeValid)
	{
		std::fprintf(stderr, "[CUDA] Viewport %ux%u exceeds supported buffer sizes\n", width, height);
		return;
	}
	if (!IsValid())
		return;

	// Render will create a new mapping on demand for the new size.
	ResetInterop();
	if (!IsValid() || width == 0 || height == 0)
		return;
	CUDARenderer_OnResize(m_CUDAState.get(), width, height);
	if (!IsValid())
		return;

	m_LastRayDirectionsVersion = 0;
}

// ──────────────────────────────────────────────
// UploadSceneToGPU — pack + cudaMemcpy host→device
// ──────────────────────────────────────────────

void CUDABackend::UploadSceneToGPU(const Scene& scene)
{
	// Pack Sphere data (glm::vec3 → float[3] for GPU compatibility)
	m_GPUSpheres.resize(scene.Spheres.size());
	for (size_t i = 0; i < scene.Spheres.size(); i++)
	{
		const auto& s = scene.Spheres[i];
		m_GPUSpheres[i].Position[0] = s.Position.x;
		m_GPUSpheres[i].Position[1] = s.Position.y;
		m_GPUSpheres[i].Position[2] = s.Position.z;
		m_GPUSpheres[i].Radius = s.Radius;
		m_GPUSpheres[i].MaterialIndex = s.MaterialIndex;
	}

	// Pack Material data
	m_GPUMaterials.resize(scene.Materials.size());
	for (size_t i = 0; i < scene.Materials.size(); i++)
	{
		const auto& m = scene.Materials[i];
		m_GPUMaterials[i].Albedo[0] = m.Albedo.x;
		m_GPUMaterials[i].Albedo[1] = m.Albedo.y;
		m_GPUMaterials[i].Albedo[2] = m.Albedo.z;
		m_GPUMaterials[i].Roughness = m.Roughness;
		m_GPUMaterials[i].Metallic = m.Metallic;
		m_GPUMaterials[i].EmissionColor[0] = m.EmissionColor.x;
		m_GPUMaterials[i].EmissionColor[1] = m.EmissionColor.y;
		m_GPUMaterials[i].EmissionColor[2] = m.EmissionColor.z;
		m_GPUMaterials[i].EmissionPower = m.EmissionPower;
	}

	CUDARenderer_UploadScene(
		m_CUDAState.get(),
		m_GPUSpheres.data(),
		static_cast<uint32_t>(m_GPUSpheres.size()),
		m_GPUMaterials.data(),
		static_cast<uint32_t>(m_GPUMaterials.size())
	);
}

// ──────────────────────────────────────────────
// Render — GPU path tracing + OptiX denoise + output
// ──────────────────────────────────────────────

void CUDABackend::Render(
	const Scene& scene,
	const Camera& camera,
	uint32_t* outputBuffer,
	uint32_t frameIndex,
	int maxBounces)
{
	m_InteropOutputSubmitted = false;
	if (!IsValid())
		return;

	const uint32_t width = m_ImageWidth;
	const uint32_t height = m_ImageHeight;
	if (width == 0 || height == 0) return;

	// Sync interop toggle from settings (requires re-creation on enable)
	if (!EnableInterop)
		ResetInterop();
	else if (!m_Interop)
	{
		try
		{
			m_Interop = std::make_unique<VkCUDAInterop>(width, height);
			CUDARenderer_SetOutputBuffer(m_CUDAState.get(), m_Interop->GetCUDADevicePtr());
		}
		catch (const VkCUDAInterop::UnrecoverableCUDAError& error)
		{
			EnableInterop = false;
			FailInterop(error.what());
			return;
		}
		catch (const std::exception& error)
		{
			std::fprintf(stderr, "[Interop] Falling back to CUDA readback: %s\n", error.what());
			EnableInterop = false;
		}
	}
	if (!IsValid())
		return;

	if (scene.Version != m_LastSceneVersion)
		UploadSceneAndBVHIfChanged(scene);
	if (!IsValid())
		return;

	// Upload camera position
	const glm::vec3& camPos = camera.GetPosition();
	CUDARenderer_SetCameraPosition(
		m_CUDAState.get(), camPos.x, camPos.y, camPos.z
	);

	// Upload the camera's packed XYZ bytes directly. Render synchronizes CUDA
	// before returning to the caller on both the interop and readback paths.
	if (camera.GetRayDirectionsVersion() != m_LastRayDirectionsVersion)
	{
		static_assert(std::is_trivially_copyable_v<glm::vec3> && std::is_standard_layout_v<glm::vec3>);
		static_assert(sizeof(glm::vec3) == sizeof(float3)
			&& offsetof(glm::vec3, x) == offsetof(float3, x)
			&& offsetof(glm::vec3, y) == offsetof(float3, y)
			&& offsetof(glm::vec3, z) == offsetof(float3, z));

		const auto& directions = camera.GetRayDirections();
		CUDARenderer_UploadRayDirections(m_CUDAState.get(), directions.data(),
			static_cast<uint32_t>(directions.size()));
		if (!IsValid())
			return;
		m_LastRayDirectionsVersion = camera.GetRayDirectionsVersion();
	}

	// Update settings
	CUDARenderer_SetSettings(
		m_CUDAState.get(),
		maxBounces
	);

	if (!IsValid())
		return;

	const auto stream = reinterpret_cast<cudaStream_t>(CUDARenderer_GetComputeStream(m_CUDAState.get()));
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

	// Launch CUDA render kernel
	CUDARenderer_Render(m_CUDAState.get(), frameIndex);
	if (!IsValid())
		return;

#ifdef PN_OPTIX
	// Denoise pass: run OptiX on the averaged HDR buffer, then re-convert to RGBA
	if (EnableDenoising)
	{
		m_Denoiser.Resize(width, height, stream);

		float4* d_denoiseBuf = reinterpret_cast<float4*>(CUDARenderer_GetDenoiseBuffer(m_CUDAState.get()));
		if (d_denoiseBuf && m_Denoiser.IsValid())
		{
			m_Denoiser.Denoise(d_denoiseBuf, d_denoiseBuf, width, height, stream);
			CUDARenderer_ConvertDenoisedToRGBA(m_CUDAState.get(), stream);
			if (!IsValid())
				return;
		}
	}
#endif

	// Download output image from GPU (skip D2H when interop writes directly to Vulkan)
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
	else
	{
		CUDARenderer_GetOutput(
			m_CUDAState.get(),
			outputBuffer,
			static_cast<uint32_t>(static_cast<uint64_t>(width) * height * sizeof(uint32_t))
		);
	}
}

void CUDABackend::UploadSceneAndBVHIfChanged(const Scene& scene)
{
	UploadSceneToGPU(scene);
	if (!IsValid())
		return;
	m_LastSceneVersion = scene.Version;

	// Rebuild BVH and upload to GPU
	m_BVH.Build(scene);
	const auto& bvhNodes = m_BVH.Nodes();

	m_GPUBVHNodes.resize(bvhNodes.size());
	for (size_t i = 0; i < bvhNodes.size(); i++)
	{
		m_GPUBVHNodes[i].BoundsMin[0] = bvhNodes[i].Bounds.Min.x;
		m_GPUBVHNodes[i].BoundsMin[1] = bvhNodes[i].Bounds.Min.y;
		m_GPUBVHNodes[i].BoundsMin[2] = bvhNodes[i].Bounds.Min.z;
		m_GPUBVHNodes[i].BoundsMax[0] = bvhNodes[i].Bounds.Max.x;
		m_GPUBVHNodes[i].BoundsMax[1] = bvhNodes[i].Bounds.Max.y;
		m_GPUBVHNodes[i].BoundsMax[2] = bvhNodes[i].Bounds.Max.z;
		m_GPUBVHNodes[i].LeftFirst = bvhNodes[i].LeftFirst;
		m_GPUBVHNodes[i].Count     = bvhNodes[i].Count;
	}

	const auto& sphereIndices = m_BVH.SphereIndices();
	m_GPUSphereIndices = sphereIndices;

	CUDARenderer_UploadBVH(
		m_CUDAState.get(),
		m_GPUBVHNodes.data(),
		static_cast<uint32_t>(m_GPUBVHNodes.size()),
		m_GPUSphereIndices.data(),
		static_cast<uint32_t>(m_GPUSphereIndices.size())
	);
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
				m_InteropFailed = true;
			}
		}
		CUDARenderer_SetOutputBuffer(m_CUDAState.get(), nullptr);
		m_Interop.reset();
	}
	m_InteropOutputSubmitted = false;
}

void CUDABackend::FailInterop(const char* reason) noexcept
{
	std::fprintf(stderr, "[Interop] Runtime failure; discarding CUDA frame: %s\n", reason);
	m_InteropFailed = true;
}

void CUDABackend::SubmitInteropFrame(cudaStream_t stream)
{
	// All RGBA writes, including the optional post-denoise conversion, precede ready.
	m_Interop->SignalCUDAReady(stream);
	CUDARenderer_Sync(m_CUDAState.get());
	if (!IsValid())
		return; // Never submit a Vulkan wait for a signal that may not have completed.

	m_Interop->SubmitUpload(m_DestinationImage);
	m_InteropOutputSubmitted = true;
	if (!m_InteropLogged)
	{
		std::fprintf(stderr, "[Interop] Enabled CUDA/Vulkan external-semaphore image upload\n");
		m_InteropLogged = true;
	}
}

#endif // PN_CUDA
