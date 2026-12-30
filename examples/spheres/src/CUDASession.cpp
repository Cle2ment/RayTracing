#include "CUDASession.h"

#ifdef PN_CUDA

#include "Camera.h"
#include "Scene.h"

#include <cstddef>
#include <cstdio>
#include <type_traits>

CUDASession::CUDASession()
{
    m_CUDAState.reset(CUDARenderer_Create());
    if (m_CUDAState && !CUDARenderer_Init(m_CUDAState.get()))
        m_CUDAState.reset();
}

CUDASession::~CUDASession() noexcept
{
    if (m_FramePending)
        DrainAfterFailure();
}

void CUDASession::DrainAfterFailure() noexcept
{
    // A failed event can leave uploads running independently of the compute stream.
    if (m_CUDAState)
    {
        const auto err = cudaDeviceSynchronize();
        if (err != cudaSuccess)
            std::fprintf(stderr, "[CUDA] Failed to drain pending work: %s\n", cudaGetErrorString(err));
        m_FramePending = false;
    }
}

void CUDASession::SetExternalOutput(void* deviceBuffer) noexcept
{
    if (m_FramePending)
    {
        std::fprintf(stderr, "[CUDA] Cannot change output while a frame is pending\n");
        m_InputValid = false;
        return;
    }
    if (m_CUDAState)
        CUDARenderer_SetOutputBuffer(m_CUDAState.get(), deviceBuffer);
    m_ExternalOutput = deviceBuffer != nullptr;
}

cudaStream_t CUDASession::ComputeStream() const noexcept
{
    return static_cast<cudaStream_t>(CUDARenderer_GetComputeStream(m_CUDAState.get()));
}

void CUDASession::Sync()
{
    CUDARenderer_Sync(m_CUDAState.get());
    m_FramePending = !IsValid();
}

void CUDASession::OnResize(uint32_t width, uint32_t height)
{
    if (m_FramePending || m_ExternalOutput)
    {
        std::fprintf(stderr, "[CUDA] Resize requires an idle session with no external output\n");
        m_InputValid = false;
        return;
    }
    if (width == m_ImageWidth && height == m_ImageHeight)
        return;

    m_ImageWidth = width;
    m_ImageHeight = height;
    // The CUDA renderer uses a 32-bit pixel count and a 32-bit D2H byte count.
    const uint64_t pixelCount = static_cast<uint64_t>(width) * height;
    m_InputValid = pixelCount <= UINT32_MAX / sizeof(uint32_t) && pixelCount <= SIZE_MAX / sizeof(float4);
    if (!m_InputValid)
    {
        std::fprintf(stderr, "[CUDA] Viewport %ux%u exceeds supported buffer sizes\n", width, height);
        return;
    }
    if (!IsValid() || width == 0 || height == 0)
        return;
    CUDARenderer_OnResize(m_CUDAState.get(), width, height);
    if (!IsValid())
        return;

    m_LastRayDirectionsVersion = 0;
}

void CUDASession::UploadSceneToGPU(const Scene& scene)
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

    CUDARenderer_UploadScene(m_CUDAState.get(), m_GPUSpheres.data(), static_cast<uint32_t>(m_GPUSpheres.size()),
                             m_GPUMaterials.data(), static_cast<uint32_t>(m_GPUMaterials.size()));
}

void CUDASession::UploadSceneAndBVHIfChanged(const Scene& scene)
{
    UploadSceneToGPU(scene);
    if (!IsValid())
        return;
    m_LastScene = &scene;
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
        m_GPUBVHNodes[i].Count = bvhNodes[i].Count;
    }

    const auto& sphereIndices = m_BVH.SphereIndices();
    m_GPUSphereIndices = sphereIndices;

    CUDARenderer_UploadBVH(m_CUDAState.get(), m_GPUBVHNodes.data(), static_cast<uint32_t>(m_GPUBVHNodes.size()),
                           m_GPUSphereIndices.data(), static_cast<uint32_t>(m_GPUSphereIndices.size()));
}

void CUDASession::Render(const Scene& scene, const Camera& camera, uint32_t frameIndex, int maxBounces)
{
    if (!IsValid() || !m_ImageWidth || !m_ImageHeight)
        return;

    if (camera.GetRayDirections().size() != static_cast<size_t>(m_ImageWidth) * m_ImageHeight || frameIndex == 0 ||
        maxBounces <= 0 || m_FramePending)
    {
        std::fprintf(stderr, "[CUDA] Invalid frame inputs or previous frame still pending\n");
        m_InputValid = false;
        return;
    }

    m_FramePending = true;
    if (&scene != m_LastScene || scene.Version != m_LastSceneVersion)
        UploadSceneAndBVHIfChanged(scene);
    if (!IsValid())
        return;

    // Upload camera position
    const glm::vec3& camPos = camera.GetPosition();
    CUDARenderer_SetCameraPosition(m_CUDAState.get(), camPos.x, camPos.y, camPos.z);

    // Upload the camera's packed XYZ bytes directly. The caller retains
    // the directions until Readback or Sync completes.
    if (camera.GetRayDirectionsVersion() != m_LastRayDirectionsVersion)
    {
        static_assert(std::is_trivially_copyable_v<glm::vec3> && std::is_standard_layout_v<glm::vec3>);
        static_assert(sizeof(glm::vec3) == sizeof(float3) && offsetof(glm::vec3, x) == offsetof(float3, x) &&
                      offsetof(glm::vec3, y) == offsetof(float3, y) && offsetof(glm::vec3, z) == offsetof(float3, z));

        const auto& directions = camera.GetRayDirections();
        CUDARenderer_UploadRayDirections(m_CUDAState.get(), directions.data(),
                                         static_cast<uint32_t>(directions.size()));
        if (!IsValid())
            return;
        m_LastRayDirectionsVersion = camera.GetRayDirectionsVersion();
    }

    // Update settings
    CUDARenderer_SetSettings(m_CUDAState.get(), maxBounces);

    if (!IsValid())
        return;

    // Launch CUDA render kernel
    CUDARenderer_Render(m_CUDAState.get(), frameIndex);
    if (!IsValid())
        return;

#ifdef PN_OPTIX
    // Denoise pass: run OptiX on the averaged HDR buffer, then re-convert to RGBA
    if (EnableDenoising)
    {
        const auto stream = ComputeStream();
        m_Denoiser.Resize(m_ImageWidth, m_ImageHeight, stream);

        float4* d_denoiseBuf = reinterpret_cast<float4*>(CUDARenderer_GetDenoiseBuffer(m_CUDAState.get()));
        if (!d_denoiseBuf || !m_Denoiser.IsValid() ||
            !m_Denoiser.Denoise(d_denoiseBuf, d_denoiseBuf, m_ImageWidth, m_ImageHeight, stream))
        {
            std::fprintf(stderr, "[CUDA] Failed to prepare or submit denoising\n");
            m_InputValid = false;
            return;
        }
        CUDARenderer_ConvertDenoisedToRGBA(m_CUDAState.get(), stream);
    }
#endif
}

bool CUDASession::Readback(std::span<uint32_t> pixels)
{
    if (!IsValid() || !m_FramePending || m_ExternalOutput || pixels.empty() ||
        pixels.size() != static_cast<size_t>(m_ImageWidth) * m_ImageHeight)
        return false;

    CUDARenderer_GetOutput(m_CUDAState.get(), pixels.data(), static_cast<uint32_t>(pixels.size_bytes()));
    m_FramePending = !IsValid();
    return IsValid();
}

#endif // PN_CUDA
