#pragma once

#include "Materials.h"

#include <cmath>

#if defined(__CUDACC__)
#define RT_BSDF_HD __host__ __device__
#else
#define RT_BSDF_HD
#endif

namespace rt::bsdf
{
struct Evaluation
{
    Vec3 value; // BRDF, without cosine.
    float pdf;  // Unconditional solid-angle density; integrates to the acceptance probability.
};

namespace detail
{
inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr float kInvPi = 1.0f / kPi;
inline constexpr float kMinRoughness = 0.05f;

RT_BSDF_HD inline float Dot(Vec3 a, Vec3 b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
RT_BSDF_HD inline Vec3 Add(Vec3 a, Vec3 b)
{
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
RT_BSDF_HD inline Vec3 Scale(Vec3 a, float s)
{
    return {a.x * s, a.y * s, a.z * s};
}
RT_BSDF_HD inline Vec3 Cross(Vec3 a, Vec3 b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
RT_BSDF_HD inline Vec3 Unit(Vec3 a)
{
    const float len = ::sqrtf(Dot(a, a));
    return len > 0.0f ? Scale(a, 1.0f / len) : Vec3{};
}
RT_BSDF_HD inline Vec3 Product(Vec3 a, Vec3 b)
{
    return {a.x * b.x, a.y * b.y, a.z * b.z};
}
RT_BSDF_HD inline Vec3 Complement(Vec3 a)
{
    return {1.0f - a.x, 1.0f - a.y, 1.0f - a.z};
}
RT_BSDF_HD inline float Saturate(float x)
{
    return ::fminf(::fmaxf(x, 0.0f), 1.0f);
}
RT_BSDF_HD inline float Luminance(Vec3 a)
{
    return Dot(a, {0.2126f, 0.7152f, 0.0722f});
}

struct Lobes
{
    Vec3 f0, diffuse;
    float alpha;
};

RT_BSDF_HD inline Lobes MaterialLobes(const MaterialSample& m)
{
    const float metal = Saturate(m.metallic);
    const float dielectric = 0.04f * (1.0f - metal);
    const float rough = ::fmaxf(Saturate(m.roughness), kMinRoughness);
    return {Add({dielectric, dielectric, dielectric}, Scale(m.baseColor, metal)), Scale(m.baseColor, 1.0f - metal),
            rough * rough};
}

RT_BSDF_HD inline Vec3 Fresnel(Vec3 f0, float cosine)
{
    const float t = 1.0f - Saturate(cosine), t2 = t * t;
    return Add(f0, Scale(Complement(f0), t2 * t2 * t));
}

RT_BSDF_HD inline float SpecularProbability(const Lobes& l, Vec3 outgoingFresnel)
{
    const float diffuse = Luminance(Product(l.diffuse, Complement(outgoingFresnel)));
    if (diffuse <= 0.0f)
        return 1.0f;
    const float specular = Luminance(outgoingFresnel);
    return ::fminf(0.95f, ::fmaxf(0.05f, specular / (specular + diffuse)));
}

RT_BSDF_HD inline float Distribution(Vec3 n, Vec3 h, float a2)
{
    const float nh = Dot(n, h);
    const Vec3 sinH = Cross(n, h);
    // sin²(theta) + alpha² cos²(theta), without cancellation at a narrow peak.
    const float d = Dot(sinH, sinH) + a2 * nh * nh;
    return a2 * kInvPi / (d * d);
}

RT_BSDF_HD inline float SmithDenominator(float mu, float a2)
{
    // G1(mu) = 2 mu / this denominator; cancel mu analytically at grazing angles.
    return mu + ::sqrtf(a2 + (1.0f - a2) * mu * mu);
}

struct Frame
{
    Vec3 x, y;
};

RT_BSDF_HD inline Frame Basis(Vec3 n)
{
    const float s = n.z >= 0.0f ? 1.0f : -1.0f;
    const float a = -1.0f / (s + n.z), b = n.x * n.y * a;
    return {{1.0f + s * n.x * n.x * a, s * b, -s * n.x}, {b, s + n.y * n.y * a, -n.y}};
}

RT_BSDF_HD inline Vec3 VisibleNormal(Vec3 v, float alpha, float x, float y)
{
    const Vec3 stretched = Unit({alpha * v.x, alpha * v.y, v.z});
    const float xy = stretched.x * stretched.x + stretched.y * stretched.y;
    const Vec3 t = xy > 0.0f ? Scale({-stretched.y, stretched.x, 0.0f}, 1.0f / ::sqrtf(xy)) : Vec3{1.0f, 0.0f, 0.0f};
    const Vec3 b = Cross(stretched, t);
    // Warp the projected disk to the part visible from the stretched view.
    const float s = 0.5f * (1.0f + stretched.z);
    y = (1.0f - s) * ::sqrtf(::fmaxf(0.0f, 1.0f - x * x)) + s * y;
    const float z = ::sqrtf(::fmaxf(0.0f, 1.0f - x * x - y * y));
    const Vec3 h = Add(Add(Scale(t, x), Scale(b, y)), Scale(stretched, z));
    return Unit({alpha * h.x, alpha * h.y, ::fmaxf(0.0f, h.z)});
}
}

// n, wo and wi are unit vectors; wo and wi point away from the surface.
RT_BSDF_HD inline Evaluation Evaluate(const MaterialSample& m, Vec3 wo, Vec3 wi)
{
    using namespace detail;
    const float no = Saturate(Dot(m.normal, wo)), ni = Saturate(Dot(m.normal, wi));
    if (!(no > 0.0f && ni > 0.0f))
        return {};
    Vec3 sum = Add(wo, wi);
    float len2 = Dot(sum, sum);
    float halfCosScale = 0.5f;
    if (len2 < 0x1p-120f)
    {
        // Almost opposite grazing directions can underflow before normalization.
        sum = Scale(sum, 0x1p64f);
        len2 = Dot(sum, sum);
        halfCosScale *= 0x1p-64f;
    }
    const float len = ::sqrtf(len2);
    if (!(len > 0.0f))
        return {};
    const Vec3 h = Scale(sum, 1.0f / len);
    const auto l = MaterialLobes(m);
    const float a2 = l.alpha * l.alpha;
    const Vec3 fo = Fresnel(l.f0, no), fi = Fresnel(l.f0, ni);
    const float p = SpecularProbability(l, fo);
    const float d = Distribution(m.normal, h, a2);
    const float so = SmithDenominator(no, a2), si = SmithDenominator(ni, a2);
    const Vec3 specular = Scale(Fresnel(l.f0, halfCosScale * len), d / (so * si));
    // Diffuse light transmits through the specular interface on both sides.
    const Vec3 diffuse = Scale(Product(l.diffuse, Product(Complement(fo), Complement(fi))), kInvPi);
    return {Add(diffuse, specular), p * d / (2.0f * so) + (1.0f - p) * ni * kInvPi};
}

// Three independent variates in [0,1). A reflected VNDF sample below n is a null event:
// return zero without resampling; the PDF above is not conditioned on acceptance.
RT_BSDF_HD inline Vec3 Sample(const MaterialSample& m, Vec3 wo, float choice, float u, float v)
{
    using namespace detail;
    const Vec3 n = m.normal;
    const float no = Saturate(Dot(n, wo));
    if (!(no > 0.0f))
        return {};
    const auto l = MaterialLobes(m);
    const auto frame = Basis(n);
    const float r = ::sqrtf(u), phi = 2.0f * kPi * v;
    const float x = r * ::cosf(phi), y = r * ::sinf(phi);
    Vec3 local{x, y, ::sqrtf(1.0f - u)};
    if (choice < SpecularProbability(l, Fresnel(l.f0, no)))
    {
        const Vec3 view{Dot(frame.x, wo), Dot(frame.y, wo), no};
        const Vec3 h = VisibleNormal(view, l.alpha, x, y);
        const float vh = Dot(view, h);
        if (!(vh > 0.0f))
            return {};
        local = Add(Scale(h, 2.0f * vh), Scale(view, -1.0f));
    }
    if (!(local.z > 0.0f))
        return {};
    const Vec3 wi = Unit(Add(Add(Scale(frame.x, local.x), Scale(frame.y, local.y)), Scale(n, local.z)));
    return Dot(n, wi) > 0.0f ? wi : Vec3{};
}
}

#undef RT_BSDF_HD
