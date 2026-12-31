#pragma once

#include "IRenderBackend.h"
#include "Camera.h"
#include "Ray.h"
#include "Scene.h"
#include "BVH.h"

#include <vector>
#include <cstdint>

#include <glm/glm.hpp>

class CPUBackend : public IRenderBackend
{
public:
    CPUBackend() = default;
    ~CPUBackend() override = default;

    [[nodiscard]] static bool SupportsSimd() noexcept;
    void OnResize(uint32_t width, uint32_t height) override;
    void Render(const Scene& scene, const Camera& camera, uint32_t* outputBuffer, uint32_t frameIndex,
                int maxBounces) override;

private:
    struct HitPayLoad
    {
        float HitDistance;
        glm::vec3 WorldPosition;
        glm::vec3 WorldNormal;

        int ObjectIndex;
    };

    [[nodiscard]] glm::vec4 PerPixel(uint32_t x, uint32_t y) const; // RayGen Shader
    [[nodiscard]] HitPayLoad TraceRay(const Ray& ray) const;
    [[nodiscard]] HitPayLoad ClosestHit(const Ray& ray, float hitDistance, int objectIndex) const noexcept;
    static HitPayLoad Miss(const Ray& ray) noexcept;

    [[nodiscard]] uint32_t AccumulatePixel(size_t index, const glm::vec4& sample);
    void RenderCPUFallback(uint32_t* outputBuffer);
#ifdef PN_SPHERE_ZIG
    void PackSimdScene(const Scene& scene);
    void PackSimdDirections(const Camera& camera);
    void RenderSimd(const Camera& camera, uint32_t* outputBuffer);
#endif

private:
    uint32_t m_Width = 0;
    uint32_t m_Height = 0;

    const Scene* m_ActiveScene = nullptr;
    const Camera* m_ActiveCamera = nullptr;

    int m_MaxBounces = 5;
    uint32_t m_AccumFrameIndex = 1;

    std::vector<uint32_t> m_Rows;
    std::vector<glm::vec4> m_AccumulationData;

    BVH m_BVH;
    uint32_t m_LastBvhSceneVersion = UINT32_MAX; // Rebuild BVH on scene change

#ifdef PN_SPHERE_ZIG
    uint64_t m_LastRayDirectionsVersion = 0;
    // SIMD SoA packing buffers (reused across frames to avoid reallocation)
    std::vector<float> m_RayDirX, m_RayDirY, m_RayDirZ;
    std::vector<float> m_SphPosX, m_SphPosY, m_SphPosZ;
    std::vector<float> m_SphRadius;
    std::vector<int32_t> m_SphMatIdx;
    std::vector<float> m_MatAlbedoR, m_MatAlbedoG, m_MatAlbedoB;
    std::vector<float> m_MatRoughness, m_MatMetallic;
    std::vector<float> m_MatEmissionR, m_MatEmissionG, m_MatEmissionB;
    std::vector<float> m_MatEmissionPower;
    std::vector<float> m_OutputR, m_OutputG, m_OutputB, m_OutputA;
    // BVH SoA packing buffers
    std::vector<float> m_BvhMinX, m_BvhMinY, m_BvhMinZ;
    std::vector<float> m_BvhMaxX, m_BvhMaxY, m_BvhMaxZ;
    std::vector<int32_t> m_BvhLeftFirst, m_BvhCount;
    std::vector<int32_t> m_BvhSphereIndices;
#endif
};
