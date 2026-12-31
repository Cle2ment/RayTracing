#include "CPUBackend.h"

#include "PathTracerCore.h"
#include "Constants.h"

#include <algorithm>
#include <execution>
#include <numeric>

#ifdef PN_SPHERE_ZIG
#include <intrin.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

// Mirrors TraceData in PathTracer.zig. Each worker borrows the same scene
// and writes only [begin, end) in the four output planes.
struct TraceData
{
    float camPosX, camPosY, camPosZ;
    const float *rayDirX, *rayDirY, *rayDirZ;
    const float *sphPosX, *sphPosY, *sphPosZ, *sphRadius;
    const int32_t* sphMatIdx;
    const float *matAlbedoR, *matAlbedoG, *matAlbedoB, *matRoughness, *matMetallic;
    const float *matEmissionR, *matEmissionG, *matEmissionB, *matEmissionPower;
    float *outputR, *outputG, *outputB, *outputA;
    const float *bvhMinX, *bvhMinY, *bvhMinZ, *bvhMaxX, *bvhMaxY, *bvhMaxZ;
    const int32_t *bvhLeftFirst, *bvhCount, *bvhSphereIndices;
    uint32_t frameIndex;
    int32_t maxBounces;
};
static_assert(sizeof(TraceData) == 264 && offsetof(TraceData, rayDirX) == 16 && offsetof(TraceData, outputR) == 152 &&
              offsetof(TraceData, frameIndex) == 256);
extern "C" void peanut_trace_pixels(const TraceData* data, uint32_t begin, uint32_t end);
#endif

bool CPUBackend::SupportsSimd() noexcept
{
#ifdef PN_SPHERE_ZIG
    static const bool supported = []
    {
        int regs[4];
        __cpuid(regs, 1);
        constexpr int kFma = 1 << 12;
        return (regs[2] & kFma) && ::IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE);
    }();
    return supported;
#else
    return false;
#endif
}

// ──────────────────────────────────────────────
// OnResize
// ──────────────────────────────────────────────

void CPUBackend::OnResize(uint32_t width, uint32_t height)
{
    if (width == m_Width && height == m_Height)
        return;

    m_Width = width;
    m_Height = height;
    const size_t pixelCount = static_cast<size_t>(width) * height;
    m_AccumulationData.resize(pixelCount);
#ifdef PN_SPHERE_ZIG
    if (SupportsSimd() && pixelCount <= UINT32_MAX)
    {
        m_OutputR.resize(pixelCount);
        m_OutputG.resize(pixelCount);
        m_OutputB.resize(pixelCount);
        m_OutputA.resize(pixelCount);
    }
#endif
    m_Rows.resize(height);
    std::ranges::iota(m_Rows, 0u);
}

// ──────────────────────────────────────────────
// Render
// ──────────────────────────────────────────────

void CPUBackend::Render(const Scene& scene, const Camera& camera, uint32_t* outputBuffer, uint32_t frameIndex,
                        int maxBounces)
{
    m_ActiveCamera = &camera;
    m_MaxBounces = maxBounces;
    m_AccumFrameIndex = frameIndex;
    // Revisions are local to a scene. Never pass an empty or stale BVH to the packet kernel.
    if (m_ActiveScene != &scene || scene.Version != m_LastBvhSceneVersion || m_BVH.IsEmpty() != scene.Spheres.empty())
    {
        m_BVH.Build(scene);
#ifdef PN_SPHERE_ZIG
        if (SupportsSimd())
            PackSimdScene(scene);
#endif
        m_ActiveScene = &scene;
        m_LastBvhSceneVersion = scene.Version;
    }

#ifdef PN_SPHERE_ZIG
    if (SupportsSimd() && !m_BVH.IsEmpty() && !m_AccumulationData.empty() && m_AccumulationData.size() <= UINT32_MAX)
    {
        if (m_LastRayDirectionsVersion != camera.GetRayDirectionsVersion())
            PackSimdDirections(camera);
        RenderSimd(camera, outputBuffer);
        return;
    }
#endif
    RenderCPUFallback(outputBuffer);
}

uint32_t CPUBackend::AccumulatePixel(size_t index, const glm::vec4& sample)
{
    auto& sum = m_AccumulationData[index];
    if (m_AccumFrameIndex == 1)
        sum = sample;
    else
        sum += sample;

    const auto average = sum / static_cast<float>(m_AccumFrameIndex);
    return PathTracerCore::ConvertToRGBA(glm::clamp(average, glm::vec4(0.0f), glm::vec4(1.0f)));
}

#ifdef PN_SPHERE_ZIG
void CPUBackend::PackSimdDirections(const Camera& camera)
{
    const auto& directions = camera.GetRayDirections();
    m_RayDirX.resize(directions.size());
    m_RayDirY.resize(directions.size());
    m_RayDirZ.resize(directions.size());
    for (size_t i = 0; i < directions.size(); ++i)
    {
        m_RayDirX[i] = directions[i].x;
        m_RayDirY[i] = directions[i].y;
        m_RayDirZ[i] = directions[i].z;
    }
    m_LastRayDirectionsVersion = camera.GetRayDirectionsVersion();
}

void CPUBackend::PackSimdScene(const Scene& scene)
{
    const uint32_t sphereCount = static_cast<uint32_t>(scene.Spheres.size());
    m_SphPosX.resize(sphereCount);
    m_SphPosY.resize(sphereCount);
    m_SphPosZ.resize(sphereCount);
    m_SphRadius.resize(sphereCount);
    m_SphMatIdx.resize(sphereCount);
    for (uint32_t i = 0; i < sphereCount; i++)
    {
        const auto& s = scene.Spheres[i];
        m_SphPosX[i] = s.Position.x;
        m_SphPosY[i] = s.Position.y;
        m_SphPosZ[i] = s.Position.z;
        m_SphRadius[i] = s.Radius;
        m_SphMatIdx[i] = s.MaterialIndex;
    }

    // ── Pack materials (SoA layout) ──
    const uint32_t matCount = static_cast<uint32_t>(scene.Materials.size());
    m_MatAlbedoR.resize(matCount);
    m_MatAlbedoG.resize(matCount);
    m_MatAlbedoB.resize(matCount);
    m_MatRoughness.resize(matCount);
    m_MatMetallic.resize(matCount);
    m_MatEmissionR.resize(matCount);
    m_MatEmissionG.resize(matCount);
    m_MatEmissionB.resize(matCount);
    m_MatEmissionPower.resize(matCount);
    for (uint32_t i = 0; i < matCount; i++)
    {
        const auto& m = scene.Materials[i];
        m_MatAlbedoR[i] = m.Albedo.x;
        m_MatAlbedoG[i] = m.Albedo.y;
        m_MatAlbedoB[i] = m.Albedo.z;
        m_MatRoughness[i] = m.Roughness;
        m_MatMetallic[i] = m.Metallic;
        m_MatEmissionR[i] = m.EmissionColor.x;
        m_MatEmissionG[i] = m.EmissionColor.y;
        m_MatEmissionB[i] = m.EmissionColor.z;
        m_MatEmissionPower[i] = m.EmissionPower;
    }

    // ── Pack BVH (SoA layout) ──
    {
        const auto& bvhNodes = m_BVH.Nodes();
        const auto& bvhSpIndices = m_BVH.SphereIndices();
        const size_t bvhCount = bvhNodes.size();

        m_BvhMinX.resize(bvhCount);
        m_BvhMinY.resize(bvhCount);
        m_BvhMinZ.resize(bvhCount);
        m_BvhMaxX.resize(bvhCount);
        m_BvhMaxY.resize(bvhCount);
        m_BvhMaxZ.resize(bvhCount);
        m_BvhLeftFirst.resize(bvhCount);
        m_BvhCount.resize(bvhCount);
        for (size_t i = 0; i < bvhCount; i++)
        {
            const auto& node = bvhNodes[i];
            m_BvhMinX[i] = node.Bounds.Min.x;
            m_BvhMinY[i] = node.Bounds.Min.y;
            m_BvhMinZ[i] = node.Bounds.Min.z;
            m_BvhMaxX[i] = node.Bounds.Max.x;
            m_BvhMaxY[i] = node.Bounds.Max.y;
            m_BvhMaxZ[i] = node.Bounds.Max.z;
            m_BvhLeftFirst[i] = node.LeftFirst;
            m_BvhCount[i] = node.Count;
        }

        m_BvhSphereIndices.assign(bvhSpIndices.begin(), bvhSpIndices.end());
    }
}

void CPUBackend::RenderSimd(const Camera& camera, uint32_t* outputBuffer)
{
    const auto& camPos = camera.GetPosition();
    const TraceData data{
        .camPosX = camPos.x,
        .camPosY = camPos.y,
        .camPosZ = camPos.z,
        .rayDirX = m_RayDirX.data(),
        .rayDirY = m_RayDirY.data(),
        .rayDirZ = m_RayDirZ.data(),
        .sphPosX = m_SphPosX.data(),
        .sphPosY = m_SphPosY.data(),
        .sphPosZ = m_SphPosZ.data(),
        .sphRadius = m_SphRadius.data(),
        .sphMatIdx = m_SphMatIdx.data(),
        .matAlbedoR = m_MatAlbedoR.data(),
        .matAlbedoG = m_MatAlbedoG.data(),
        .matAlbedoB = m_MatAlbedoB.data(),
        .matRoughness = m_MatRoughness.data(),
        .matMetallic = m_MatMetallic.data(),
        .matEmissionR = m_MatEmissionR.data(),
        .matEmissionG = m_MatEmissionG.data(),
        .matEmissionB = m_MatEmissionB.data(),
        .matEmissionPower = m_MatEmissionPower.data(),
        .outputR = m_OutputR.data(),
        .outputG = m_OutputG.data(),
        .outputB = m_OutputB.data(),
        .outputA = m_OutputA.data(),
        .bvhMinX = m_BvhMinX.data(),
        .bvhMinY = m_BvhMinY.data(),
        .bvhMinZ = m_BvhMinZ.data(),
        .bvhMaxX = m_BvhMaxX.data(),
        .bvhMaxY = m_BvhMaxY.data(),
        .bvhMaxZ = m_BvhMaxZ.data(),
        .bvhLeftFirst = m_BvhLeftFirst.data(),
        .bvhCount = m_BvhCount.data(),
        .bvhSphereIndices = m_BvhSphereIndices.data(),
        .frameIndex = m_AccumFrameIndex,
        .maxBounces = m_MaxBounces,
    };

    std::for_each(std::execution::par, m_Rows.begin(), m_Rows.end(),
                  [this, &data, outputBuffer](uint32_t y)
                  {
                      const uint32_t begin = y * m_Width;
                      const uint32_t end = begin + m_Width;
                      peanut_trace_pixels(&data, begin, end);
                      for (uint32_t i = begin; i < end; ++i)
                      {
                          const glm::vec4 sample(m_OutputR[i], m_OutputG[i], m_OutputB[i], m_OutputA[i]);
                          outputBuffer[i] = AccumulatePixel(i, sample);
                      }
                  });
}
#endif

void CPUBackend::RenderCPUFallback(uint32_t* outputBuffer)
{
    std::for_each(std::execution::par, m_Rows.begin(), m_Rows.end(),
                  [this, outputBuffer](uint32_t y)
                  {
                      const size_t row = static_cast<size_t>(y) * m_Width;
                      for (uint32_t x = 0; x < m_Width; ++x)
                          outputBuffer[row + x] = AccumulatePixel(row + x, PerPixel(x, y));
                  });
}

// ──────────────────────────────────────────────
// PerPixel / TraceRay / ClosestHit / Miss
// ──────────────────────────────────────────────

glm::vec4 CPUBackend::PerPixel(uint32_t x, uint32_t y) const
{
    Ray ray;
    const size_t idx = static_cast<size_t>(y) * static_cast<size_t>(m_Width) + static_cast<size_t>(x);
    ray.Origin = m_ActiveCamera->GetPosition();
    ray.Direction = m_ActiveCamera->GetRayDirections()[idx];

    glm::vec3 light(0.0f);
    glm::vec3 contribution(1.0f);

    uint32_t seed = static_cast<uint32_t>(idx);
    seed *= m_AccumFrameIndex;

    int bounces = m_MaxBounces;
    for (int i = 0; i < bounces; i++)
    {
        seed += i;

        auto [HitDistance, WorldPosition, WorldNormal, ObjectIndex] = TraceRay(ray);
        if (HitDistance < 0.0f)
        {
            // Miss — terminate path (no sky/environment light)
            break;
        }

        const auto& [Position, Radius, MaterialIndex] = m_ActiveScene->Spheres[ObjectIndex];
        const Material& material = m_ActiveScene->Materials[MaterialIndex];

        // Emission is attenuated by throughput-so-far (all previous surface BRDFs),
        // but NOT by this surface's albedo (emission is a separate material property).
        // This order matches the GPU path (CUDARenderer.cuh:193-200) and the
        // path tracing integral: Le * ∏(previous BSDFs)
        light += contribution * material.GetEmission();

        // Russian roulette: probabilistically terminate low-contribution paths (after 3 guaranteed bounces)
        if (i > 2)
        {
            // Use luminance (BT.709) for survival probability: fairer than max(channel)
            const float p = kLuminanceR * contribution.r + kLuminanceG * contribution.g + kLuminanceB * contribution.b;
            if (p < kRussianRouletteThreshold || (p < 1.0f && PathTracerCore::RandomFloat(seed) > p))
                break;
            contribution /= p;
        }

        ray.Origin = WorldPosition + WorldNormal * kSelfIntersectionEpsilon;

        // ── GGX Microfacet BRDF ──
        const glm::vec3 w_o = -ray.Direction;
        const glm::vec3 F0 = glm::mix(glm::vec3(0.04f), material.Albedo, material.Metallic);
        const float rough = glm::max(material.Roughness, kRoughnessMin);
        const float a = rough * rough;

        // Build ONB from surface normal (Duff et al. 2017)
        glm::vec3 u, v, w;
        PathTracerCore::BuildONB(WorldNormal, u, v, w);

        // Transform wo to local frame where n = (0,0,1)
        float localWoX = glm::dot(u, w_o);
        float localWoY = glm::dot(v, w_o);
        float localWoZ = glm::dot(w, w_o);

        const float r1 = PathTracerCore::RandomFloat(seed), r2 = PathTracerCore::RandomFloat(seed);
        const glm::vec3 localH = PathTracerCore::SampleGGX_VNDF(glm::vec3(localWoX, localWoY, localWoZ), a, r1, r2);
        const float NdotH = glm::max(localH.z, kNdotMin);
        float WoDotH = localWoX * localH.x + localWoY * localH.y + localWoZ * localH.z;

        // Reflect in local frame: wi = 2*(wo·H)*H - wo
        const glm::vec3 localWi(2.0f * WoDotH * localH.x - localWoX, 2.0f * WoDotH * localH.y - localWoY,
                                2.0f * WoDotH * localH.z - localWoZ);
        const float NdotL = glm::max(localWi.z, kNdotMin);
        const float NdotV = glm::max(localWoZ, kNdotMin);

        // Transform wi back to world
        const glm::vec3 wi = u * localWi.x + v * localWi.y + w * localWi.z;

        const float D = PathTracerCore::GGX_D(NdotH, a);
        const float G1_v = PathTracerCore::GGX_G1(NdotV, a);
        const float G = G1_v * PathTracerCore::GGX_G1(NdotL, a);
        const glm::vec3 F = PathTracerCore::FresnelSchlick(WoDotH, F0);

        const glm::vec3 specBRDF = D * G * F / (4.0f * NdotL * NdotV + kSpecDenominatorEps);
        const glm::vec3 kD = (glm::vec3(1.0f) - F) * (1.0f - material.Metallic);
        const glm::vec3 diffBRDF = kD * material.Albedo / kPi;

        // VNDF-correct PDF includes G1 for zero-variance at grazing angles
        const float pdf = glm::max(G1_v * D / (4.0f * NdotV + kSpecDenominatorEps), kNdotMin);

        const glm::vec3 bsdf = (specBRDF + diffBRDF) * NdotL;
        contribution *= bsdf / pdf;

        ray.Direction = glm::normalize(wi);
    }
    return {light, 1.0f};
}

CPUBackend::HitPayLoad CPUBackend::TraceRay(const Ray& ray) const
{
    if (m_BVH.IsEmpty())
        return Miss(ray);

    const auto [hitDistance, closestSphere] =
        m_BVH.Trace(ray,
                    [this](const Ray& r, int sphereIndex) -> std::pair<float, int>
                    {
                        const auto& [Position, Radius, MaterialIndex] = m_ActiveScene->Spheres[sphereIndex];
                        (void)MaterialIndex;

                        const glm::vec3 origin = r.Origin - Position;

                        const float a = glm::dot(r.Direction, r.Direction);
                        const float b = 2.0f * glm::dot(origin, r.Direction);
                        const float c = glm::dot(origin, origin) - Radius * Radius;

                        const float discriminant = b * b - 4.0f * a * c;
                        if (discriminant < 0.0f)
                            return {-1.0f, -1};

                        const float closestT = (-b - glm::sqrt(discriminant)) / (2.0f * a);
                        if (closestT > 0.0f)
                            return {closestT, sphereIndex};
                        return {-1.0f, -1};
                    });

    if (closestSphere < 0)
        return Miss(ray);

    return ClosestHit(ray, hitDistance, closestSphere);
}

CPUBackend::HitPayLoad CPUBackend::ClosestHit(const Ray& ray, const float hitDistance,
                                              const int objectIndex) const noexcept
{
    CPUBackend::HitPayLoad payload;
    payload.HitDistance = hitDistance;
    payload.ObjectIndex = objectIndex;

    const auto& [Position, Radius, MaterialIndex] = m_ActiveScene->Spheres[objectIndex];

    const glm::vec3 origin = ray.Origin - Position;
    payload.WorldPosition = origin + ray.Direction * hitDistance;
    payload.WorldNormal = glm::normalize(payload.WorldPosition);

    payload.WorldPosition += Position;

    return payload;
}

CPUBackend::HitPayLoad CPUBackend::Miss(const Ray& ray) noexcept
{
    CPUBackend::HitPayLoad payload;
    payload.HitDistance = -1.0f;
    return payload;
}
