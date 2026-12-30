#pragma once

#include "Materials.h"
#include <optix.h>
#include <cstddef>

namespace rt
{
inline constexpr unsigned kOpaque = 0, kMask = 1;
inline constexpr unsigned kNearest = 9728, kRepeat = 10497, kMirroredRepeat = 33648;

__device__ inline float Dot(Vec3 a, Vec3 b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

__device__ inline Vec3 Cross(Vec3 a, Vec3 b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

__device__ inline Vec3 Scale(Vec3 a, float s)
{
    return {a.x * s, a.y * s, a.z * s};
}
__device__ inline Vec3 Sub(Vec3 a, Vec3 b)
{
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
__device__ inline Vec3 Add(Vec3 a, Vec3 b)
{
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
__device__ inline float3 ToFloat3(Vec3 a)
{
    return make_float3(a.x, a.y, a.z);
}
__device__ inline Vec3 ToVec3(float3 a)
{
    return {a.x, a.y, a.z};
}

__device__ inline Vec3 Unit(Vec3 a, Vec3 fallback = {})
{
    const float squared = Dot(a, a);
    if (squared > 0.0f && isfinite(squared))
        return Scale(a, rsqrtf(squared));
    const float largest = fmaxf(fabsf(a.x), fmaxf(fabsf(a.y), fabsf(a.z)));
    if (!(largest > 0.0f) || !isfinite(a.x) || !isfinite(a.y) || !isfinite(a.z))
        return fallback;
    a = {a.x / largest, a.y / largest, a.z / largest};
    return Scale(a, rsqrtf(Dot(a, a)));
}

__device__ inline Vec3 Interpolate(Vec3 a, Vec3 b, Vec3 c, Vec3 w)
{
    return Add(Add(Scale(a, w.x), Scale(b, w.y)), Scale(c, w.z));
}

__device__ inline unsigned ResolveMaterial(const MaterialTable& table, const MaterialInstance& instance, unsigned slot)
{
    unsigned lo = 0, hi = instance.overrideCount;
    while (lo < hi)
    {
        const unsigned mid = lo + (hi - lo) / 2;
        const auto& entry = table.overrides[static_cast<size_t>(instance.overrides) + mid];
        if (entry.slot == slot)
            return entry.material;
        if (entry.slot < slot)
            lo = mid + 1;
        else
            hi = mid;
    }
    return table.slots[static_cast<size_t>(instance.slots) + slot];
}

__device__ inline float2 InterpolateUV(const VertexAttributes& a, const VertexAttributes& b, const VertexAttributes& c,
                                       Vec3 w)
{
    return make_float2(a.u * w.x + b.u * w.y + c.u * w.z, a.v * w.x + b.v * w.y + c.v * w.z);
}

__device__ inline float WrapCoordinate(float uv, unsigned wrap)
{
    if (!isfinite(uv))
        return 0.0f;
    if (wrap == kRepeat)
        return fmodf(uv, 1.0f);
    if (wrap == kMirroredRepeat)
        return fmodf(uv, 2.0f);
    return fminf(fmaxf(uv, 0.0f), 1.0f);
}

__device__ inline int WrapTexel(int i, int size, unsigned wrap)
{
    if (wrap != kRepeat && wrap != kMirroredRepeat)
        return i < 0 ? 0 : (i >= size ? size - 1 : i);
    // Address integer texels, so mirrored nearest also picks the correct side of exact edges.
    const int period = wrap == kMirroredRepeat ? 2 * size : size;
    if (i < 0 || i >= period)
    {
        i %= period;
        if (i < 0)
            i += period;
    }
    return i < size ? i : period - 1 - i;
}

__device__ inline float DecodeSrgb(float c)
{
    return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
}

__device__ inline float4 ReadTexel(const TextureView& tex, int x, int y, bool srgb)
{
    x = WrapTexel(x, static_cast<int>(tex.width), tex.wrapS);
    y = WrapTexel(y, static_cast<int>(tex.height), tex.wrapT);
    auto c = tex2D<float4>(tex.handle, x + 0.5f, y + 0.5f);
    if (srgb)
        c = make_float4(DecodeSrgb(c.x), DecodeSrgb(c.y), DecodeSrgb(c.z), c.w);
    return c;
}

__device__ inline float4 Mix(float4 a, float4 b, float t)
{
    return make_float4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t);
}

__device__ inline bool HasTexture(const TextureView& tex)
{
    return tex.handle && tex.width && tex.height;
}

__device__ inline float4 SampleTexture(const TextureView& tex, float2 uv, bool srgb = false)
{
    if (!HasTexture(tex))
        return make_float4(1, 1, 1, 1);
    const float x = WrapCoordinate(uv.x, tex.wrapS) * tex.width;
    const float y = WrapCoordinate(uv.y, tex.wrapT) * tex.height;
    if (tex.mag == kNearest)
        return ReadTexel(tex, static_cast<int>(floorf(x)), static_cast<int>(floorf(y)), srgb);
    const float i = floorf(x - 0.5f), j = floorf(y - 0.5f);
    const int ix = static_cast<int>(i), iy = static_cast<int>(j);
    const float fx = x - 0.5f - i, fy = y - 0.5f - j;
    return Mix(Mix(ReadTexel(tex, ix, iy, srgb), ReadTexel(tex, ix + 1, iy, srgb), fx),
               Mix(ReadTexel(tex, ix, iy + 1, srgb), ReadTexel(tex, ix + 1, iy + 1, srgb), fx), fy);
}

__device__ inline Vec3 SampleNormal(const DeviceMaterial& material, const MaterialInstance& instance,
                                    const VertexAttributes& a, const VertexAttributes& b, const VertexAttributes& c,
                                    Vec3 w, float2 uv, Vec3 e1, Vec3 e2, Vec3 winding)
{
    const float handedness = instance.handedness < 0.0f ? -1.0f : 1.0f;
    const Vec3 objectNormal = Unit(Interpolate(a.normal, b.normal, c.normal, w), Unit(Cross(e1, e2)));
    const Vec3 n =
        Unit(ToVec3(optixTransformNormalFromObjectToWorldSpace(ToFloat3(objectNormal))), Scale(winding, handedness));
    Vec3 normal = n;
    if (HasTexture(material.textures[3]))
    {
        Vec3 tangent = Unit(Interpolate(a.tangent, b.tangent, c.tangent, w));
        float sign = a.sign * w.x + b.sign * w.y + c.sign * w.z < 0.0f ? -1.0f : 1.0f;
        if (Dot(tangent, tangent) == 0.0f)
        {
            const float du1 = b.u - a.u, dv1 = b.v - a.v;
            const float du2 = c.u - a.u, dv2 = c.v - a.v;
            const float det = du1 * dv2 - du2 * dv1;
            if (det != 0.0f && isfinite(det))
            {
                const float dir = det < 0.0f ? -1.0f : 1.0f;
                tangent = Unit(Scale(Sub(Scale(e1, dv2), Scale(e2, dv1)), dir));
                const Vec3 bitangent = Unit(Scale(Sub(Scale(e2, du1), Scale(e1, du2)), dir));
                sign = Dot(Cross(objectNormal, tangent), bitangent) < 0.0f ? -1.0f : 1.0f;
            }
        }
        const Vec3 worldTangent = Unit(ToVec3(optixTransformVectorFromObjectToWorldSpace(ToFloat3(tangent))));
        const Vec3 axis = fabsf(n.z) < 0.9f ? Vec3{0, 0, 1} : Vec3{0, 1, 0};
        const Vec3 t = Unit(Cross(Cross(n, worldTangent), n), Unit(Cross(axis, n)));
        const Vec3 bitangent = Scale(Cross(n, t), sign * handedness);
        const auto map = SampleTexture(material.textures[3], uv);
        const Vec3 mapped = Unit({(2.0f * map.x - 1.0f) * material.normalScale,
                                  (2.0f * map.y - 1.0f) * material.normalScale, 2.0f * map.z - 1.0f});
        normal = Unit(Add(Add(Scale(t, mapped.x), Scale(bitangent, mapped.y)), Scale(n, mapped.z)), n);
    }
    return optixIsTriangleFrontFaceHit() ? normal : Scale(normal, -1.0f);
}

__device__ inline MaterialSample SampleMaterial(const DeviceMaterial& material, unsigned index, float2 uv, Vec3 normal)
{
    const auto base = SampleTexture(material.textures[0], uv, true);
    const auto mr = SampleTexture(material.textures[1], uv);
    const auto emit = SampleTexture(material.textures[2], uv, true);
    const float ao = SampleTexture(material.textures[4], uv).x;
    return {{material.baseColor.x * base.x, material.baseColor.y * base.y, material.baseColor.z * base.z},
            {material.emissive.x * emit.x, material.emissive.y * emit.y, material.emissive.z * emit.z},
            normal,
            material.alphaMode == kOpaque ? 1.0f : material.alpha * base.w,
            material.metallic * mr.z,
            material.roughness * mr.y,
            1.0f + material.occlusionStrength * (ao - 1.0f),
            index};
}
}
