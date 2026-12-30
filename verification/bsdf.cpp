#include "../src/rtx/Bsdf.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <string>

namespace
{
using rt::MaterialSample;
using rt::Vec3;
using rt::bsdf::Evaluate;
using rt::bsdf::Sample;
constexpr double kPi = std::numbers::pi;
constexpr unsigned kSamples = 1u << 18;
constexpr unsigned kGrid = 512;

void Require(bool pass, const std::string& message)
{
    if (!pass)
        throw std::runtime_error(message);
}

double Dot(Vec3 a, Vec3 b)
{
    return double(a.x) * b.x + double(a.y) * b.y + double(a.z) * b.z;
}

Vec3 Direction(double z, double phi)
{
    const double r = std::sqrt((1 - z) * (1 + z));
    return {float(r * std::cos(phi)), float(r * std::sin(phi)), float(z)};
}

MaterialSample Material(Vec3 color, float metal, float rough)
{
    MaterialSample m{};
    m.baseColor = color;
    m.normal = {0, 0, 1};
    m.metallic = metal;
    m.roughness = rough;
    return m;
}

std::array<float, 3> Channels(Vec3 c)
{
    return {c.x, c.y, c.z};
}

bool Valid(rt::bsdf::Evaluation e)
{
    for (const float c : Channels(e.value))
        if (!std::isfinite(c) || c < 0)
            return false;
    return std::isfinite(e.pdf) && e.pdf >= 0;
}

void CheckExtremes()
{
    const float last = std::nextafter(1.0f, 0.0f);
    const Vec3 front{0, 0, 1}, back{0, 0, -1};
    for (const float rough : {0.0f, 1.0f})
        for (const float metal : {0.0f, 1.0f})
            for (const float color : {0.0f, 1.0f})
            {
                const auto m = Material({color, color, color}, metal, rough);
                Require(Evaluate(m, front, back).pdf == 0 && Evaluate(m, back, front).value.x == 0,
                        "Below-surface evaluation must be zero");
                Require(Dot(Sample(m, back, 0, 0, 0), front) == 0, "Backside sample must be rejected");
                for (const Vec3 wo : {front, Vec3{1, 0, 1e-30f}, Direction(0.42, 2.0)})
                {
                    for (const Vec3 wi : {front, Vec3{-1, 0, 1e-30f}, Direction(0.27, 0.3)})
                    {
                        const auto a = Evaluate(m, wo, wi), b = Evaluate(m, wi, wo);
                        Require(Valid(a) && Valid(b) && a.pdf > 0, "Invalid extreme evaluation");
                        const auto ac = Channels(a.value), bc = Channels(b.value);
                        for (unsigned c = 0; c < 3; ++c)
                            Require(std::abs(ac[c] - bc[c]) <= 1e-6f * (1 + ac[c]), "BRDF is not reciprocal");
                    }
                    for (const float choice : {0.0f, last})
                        for (const float u : {0.0f, last})
                            for (const float v : {0.0f, last})
                            {
                                const Vec3 wi = Sample(m, wo, choice, u, v);
                                const double length2 = Dot(wi, wi);
                                Require(length2 == 0 || (wi.z > 0 && std::abs(length2 - 1) < 1e-5),
                                        "Extreme sample is neither null nor unit/outgoing");
                            }
                }
            }
    const auto sharp = Material({1, 1, 1}, 1, 0);
    auto floor = sharp;
    floor.roughness = 0.05f;
    Require(Evaluate(sharp, front, front).pdf == Evaluate(floor, front, front).pdf,
            "Zero roughness does not use the finite floor");
    auto rotated = Material({0.8f, 0.5f, 0.2f}, 0.4f, 0.5f);
    rotated.normal = Direction(-0.8, 2);
    for (const float choice : {0.0f, last})
    {
        const Vec3 wi = Sample(rotated, rotated.normal, choice, 0.1f, 0.7f);
        Require(Dot(rotated.normal, wi) > 0 && std::abs(Dot(wi, wi) - 1) < 1e-5 &&
                    Evaluate(rotated, rotated.normal, wi).pdf > 0,
                "World-space basis failed");
    }
}

struct Integral
{
    std::array<double, 3> rgb{};
    double mass{};

    void Add(Vec3 value, double weight)
    {
        rgb[0] += value.x * weight;
        rgb[1] += value.y * weight;
        rgb[2] += value.z * weight;
    }
};

// Deterministic quadrature from two independent parameterizations: uniform wi
// and full (not visible) GGX NDF half vectors. MIS for quadrature resolves both
// narrow highlights and broad diffuse tails without relying on Sample().
Integral Reference(const MaterialSample& m, Vec3 wo)
{
    const double rough = std::max(0.05, double(m.roughness));
    const double alpha2 = rough * rough * rough * rough;
    Integral result;
    const auto integrate = [&](Vec3 wi)
    {
        if (wi.z <= 0)
            return;
        const double hx = double(wo.x) + wi.x, hy = double(wo.y) + wi.y, hz = double(wo.z) + wi.z;
        const double hh = hx * hx + hy * hy + hz * hz;
        const double vh = (wo.x * hx + wo.y * hy + wo.z * hz) / std::sqrt(hh);
        const double q = (hx * hx + hy * hy + alpha2 * hz * hz) / hh;
        const double ndfPdf = (alpha2 / (kPi * q * q)) * (hz / std::sqrt(hh)) / (4 * vh);
        const double weight = 1 / ((0.5 / kPi + ndfPdf) * kGrid * kGrid);
        const auto e = Evaluate(m, wo, wi);
        if (!Valid(e))
            throw std::runtime_error("Invalid quadrature evaluation");
        result.Add(e.value, wi.z * weight);
        result.mass += e.pdf * weight;
    };
    for (unsigned i = 0; i < kGrid; ++i)
        for (unsigned j = 0; j < kGrid; ++j)
        {
            const double u = (i + 0.5) / kGrid, phi = 2 * kPi * (j + 0.5) / kGrid;
            integrate(Direction(u, phi));
            const Vec3 h = Direction(1 / std::sqrt(1 + alpha2 * u / (1 - u)), phi);
            const double k = 2 * Dot(wo, h);
            if (k > 0)
                integrate({float(k * h.x - wo.x), float(k * h.y - wo.y), float(k * h.z - wo.z)});
        }
    return result;
}

float Halton(unsigned n, unsigned base)
{
    double fraction = 1.0, x = 0;
    while (n)
    {
        fraction /= base;
        x += (n % base) * fraction;
        n /= base;
    }
    return float(x);
}

Integral Estimate(const MaterialSample& m, Vec3 wo)
{
    Integral result;
    for (unsigned i = 1; i <= kSamples; ++i)
    {
        const Vec3 wi = Sample(m, wo, Halton(i, 2), Halton(i, 3), Halton(i, 5));
        const double length2 = Dot(wi, wi);
        if (length2 == 0)
            continue; // Rejection contributes zero, not a resample.
        const auto e = Evaluate(m, wo, wi);
        if (!(wi.z > 0 && std::abs(length2 - 1) < 1e-5 && Valid(e) && e.pdf > 0))
            throw std::runtime_error("Sample returned an invalid direction or PDF");
        result.Add(e.value, wi.z / (double(e.pdf) * kSamples));
        result.mass += 1.0 / kSamples;
    }
    return result;
}

void CheckIntegrals()
{
    struct Case
    {
        const char* name;
        Vec3 base;
        float metal, rough, mu;
    };
    constexpr Vec3 white{1, 1, 1};
    constexpr Case cases[]{
        {"white dielectric smooth/grazing", white, 0, 0, 0.07f},
        {"white dielectric rough/grazing", white, 0, 0.72f, 0.07f},
        {"white metal smooth/normal", white, 1, 0, 1},
        {"white metal rough/normal", white, 1, 1, 1},
        {"tinted mix", {0.7f, 0.32f, 0.08f}, 0.35f, 0.62f, 0.41f},
        {"tinted metal grazing", {0.8f, 0.33f, 0.04f}, 1, 0.48f, 0.12f},
    };
    std::cout << std::fixed << std::setprecision(6);
    for (const auto& c : cases)
    {
        const auto m = Material(c.base, c.metal, c.rough);
        const Vec3 wo = Direction(c.mu, 0.0);
        const auto ref = Reference(m, wo), mc = Estimate(m, wo);
        std::cout << c.name << ": quadrature RGB=(" << ref.rgb[0] << ',' << ref.rgb[1] << ',' << ref.rgb[2]
                  << "), sampled RGB=(" << mc.rgb[0] << ',' << mc.rgb[1] << ',' << mc.rgb[2]
                  << "), PDF mass=" << ref.mass << ", rejected=" << 1 - mc.mass << '\n';
        for (unsigned i = 0; i < 3; ++i)
        {
            Require(ref.rgb[i] >= 0 && ref.rgb[i] <= 1.002, std::string(c.name) + ": failed white furnace");
            Require(std::abs(mc.rgb[i] - ref.rgb[i]) < 0.004, std::string(c.name) + ": BSDF integrals disagree");
        }
        Require(std::abs(ref.mass - mc.mass) < 0.004, std::string(c.name) + ": PDF mass + rejection != 1");
        if (c.metal == 1 && c.rough == 1 && c.mu == 1)
        {
            Require(std::abs(ref.mass - 0.5) < 0.001 && std::abs(mc.mass - 0.5) < 0.001,
                    "GGX alpha=1 normal view must reject half its VNDF samples");
            Require(std::abs(ref.rgb[0] - (1 - std::log(2.0))) < 0.001, "Analytic furnace reference mismatch");
        }
    }
}
}

int main()
{
    try
    {
        CheckExtremes();
        CheckIntegrals();
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
