#include "Diagnostics.h"
#include "../rtx/ImageOutput.h"
#include "../rtx/Offline.h"
#include "../rtx/SceneTrace.h"
#include "../rtx/View.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <span>
#include <stdexcept>
#include <vector>

namespace Peanut::CLI
{
namespace
{
using glm::vec3;

vec3 Vector(rt::Vec3 v)
{
    return {v.x, v.y, v.z};
}

unsigned Texel(float u, unsigned wrap, unsigned size)
{
    if (wrap == 33071)
        u = std::clamp(u, 0.0f, 1.0f);
    else if (wrap == 33648)
        u = 1.0f - std::abs(std::fmod(std::abs(u), 2.0f) - 1.0f);
    else
        u -= std::floor(u);
    return std::min(size - 1, static_cast<unsigned>(u * static_cast<float>(size)));
}

float Decode(float c)
{
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

// Diagnostic reference: nearest texel at mip 0, no lighting or alpha masking.
vec3 Albedo(const rt::ScenePacket& scene, const rt::SurfaceHit& surface)
{
    if (surface.material == rt::kNone)
        return vec3(1);
    const auto& material = scene.materials[surface.material];
    vec3 color(material.baseColor[0], material.baseColor[1], material.baseColor[2]);
    const auto& slot = material.textures[0];
    if (slot.image != rt::kNone)
    {
        const auto& image = scene.images[slot.image];
        const auto x = Texel(surface.uv[0], slot.wrapS, image.width);
        const auto y = Texel(surface.uv[1], slot.wrapT, image.height);
        const auto* pixel = image.pixels.data() + (y * image.width + x) * (image.bits / 2);
        for (int i = 0; i < 3; ++i)
        {
            const float c = image.bits == 8 ? pixel[i] / 255.0f : (pixel[2 * i] + 256 * pixel[2 * i + 1]) / 65535.0f;
            color[i] *= Decode(c);
        }
    }
    return {Encode(color.x), Encode(color.y), Encode(color.z)};
}

RGB Label(unsigned index)
{
    // Odd multiplier gives distinct nonblack labels below 2^24 - 1.
    const unsigned code = (index + 1) * 0x9e3779u;
    return {static_cast<unsigned char>(code >> 16), static_cast<unsigned char>(code >> 8),
            static_cast<unsigned char>(code)};
}

enum Channel
{
    Geometric,
    Shading,
    Coordinates,
    Depth,
    Materials,
    Objects,
    BaseColor,
    Barycentric,
    Orm,
    Emission,
    Alpha,
    Count
};
constexpr std::array<const char*, Count> kFiles = {"geometric.png", "normal.png",   "uv.png",     "depth.png",
                                                   "material.png",  "instance.png", "albedo.png", "barycentric.png",
                                                   "orm.png",       "emissive.png", "alpha.png"};

struct Images
{
    std::array<std::vector<RGB>, Count> channels;
    std::vector<float> depths;
    float nearest = std::numeric_limits<float>::max(), farthest = 0;
    size_t hits = 0;

    Images(size_t count, bool materials) : depths(count, -1)
    {
        for (size_t i = 0; i < (materials ? Count : Orm); ++i)
            channels[i].resize(count);
    }

    void Store(size_t i, const rt::ScenePacket& scene, const rt::ProbeHit& hit, float depth,
               const rt::MaterialSample* sample)
    {
        const auto surface = rt::ResolveHit(scene, hit);
        channels[Geometric][i] = Color(0.5f * Vector(hit.worldNormal) + 0.5f);
        channels[Shading][i] = Color(0.5f * Vector(sample ? sample->normal : surface.shadingNormal) + 0.5f);
        if (surface.hasUV)
            channels[Coordinates][i] = Color({surface.uv[0], surface.uv[1], 0});
        channels[Materials][i] = surface.material == rt::kNone ? RGB{255, 255, 255} : Label(surface.material);
        channels[Objects][i] = Label(hit.instanceId);
        if (sample)
        {
            const auto expected = surface.material == rt::kNone ? scene.materials.size() : surface.material;
            if (sample->material != expected)
                throw std::runtime_error("GPU and CPU material indices disagree");
            const auto srgb = [](rt::Vec3 v) { return Color({Encode(v.x), Encode(v.y), Encode(v.z)}); };
            channels[BaseColor][i] = srgb(sample->baseColor);
            channels[Orm][i] = Color({sample->occlusion, sample->roughness, sample->metallic});
            channels[Emission][i] = srgb(sample->emissive);
            channels[Alpha][i] = Color(vec3(sample->alpha));
        }
        else
            channels[BaseColor][i] = Color(Albedo(scene, surface));
        channels[Barycentric][i] = Color(Vector(hit.barycentrics));
        depths[i] = depth;
        nearest = std::min(nearest, depth);
        farthest = std::max(farthest, depth);
        ++hits;
    }

    void Write(const std::filesystem::path& output, unsigned width, unsigned height)
    {
        for (size_t i = 0; i < depths.size(); ++i)
        {
            if (depths[i] < 0)
                continue;
            const float t = nearest == farthest ? 0 : (depths[i] - nearest) / (farthest - nearest);
            channels[Depth][i] = Color(vec3(1.0f - t * (254.0f / 255.0f)));
        }
        if (!std::filesystem::create_directories(output))
            throw std::runtime_error("Expected a new output directory");
        for (size_t i = 0; i < Count; ++i)
            if (!channels[i].empty())
                Save(output / kFiles[i], width, height, channels[i]);
    }
};

void ValidateOutput(const std::filesystem::path& output, unsigned width, unsigned height)
{
    rt::ValidateResolution(width, height);
    if (std::filesystem::exists(output))
        throw std::invalid_argument("Output directory already exists");
}

// PFM is the linear test oracle. The display transform never touches its values.
void SaveLighting(const std::filesystem::path& output, unsigned width, unsigned height,
                  const std::vector<rt::Vec3>& pixels)
{
    static_assert(std::endian::native == std::endian::little && sizeof(rt::Vec3) == 12);
    if (!std::filesystem::create_directories(output))
        throw std::runtime_error("Expected a new output directory");
    std::ofstream stream(output / "linear.pfm", std::ios::binary | std::ios::noreplace);
    stream << "PF\n" << width << ' ' << height << "\n-1.0\n";
    for (unsigned y = height; y > 0; --y)
    {
        const auto* row = pixels.data() + size_t(y - 1) * width;
        stream.write(reinterpret_cast<const char*>(row), sizeof(rt::Vec3) * width);
    }
    stream.close();
    if (!stream)
        throw std::runtime_error("Cannot write linear.pfm");
    SavePreview(output / "preview.png", width, height, pixels);
}
}

void RenderLighting(const std::filesystem::path& sceneFile, const std::filesystem::path& hdr,
                    const std::filesystem::path& output, unsigned width, unsigned height, unsigned samples,
                    unsigned seed, unsigned bounces, unsigned batchSamples, uint64_t camera,
                    const std::filesystem::path& ptx)
{
    ValidateOutput(output, width, height);
    const rt::RenderSettings settings{width, height, samples, seed, bounces, batchSamples, camera};
    const auto frame = rt::RenderOffline(sceneFile, hdr, ptx, settings);
    SaveLighting(output, width, height, frame.beauty);
    std::cout << (bounces ? "Path: " : "Environment: ") << width << 'x' << height << ", spp=" << samples
              << ", seed=" << seed << '\n';
}

void Diagnose(const std::filesystem::path& sceneFile, const std::filesystem::path& output, unsigned width,
              unsigned height, uint64_t camera, const std::filesystem::path& ptx, bool materials)
{
    ValidateOutput(output, width, height);
    const auto scene = rt::LoadScene(sceneFile);
    const auto view = rt::SelectView(scene, static_cast<float>(width) / static_cast<float>(height), camera);
    rt::TraceSession session(scene, ptx, materials);
    Images images(size_t(width) * height, materials);
    std::vector<rt::MaterialSample> samples;
    // Bound temporary GPU storage independently of full image size.
    const unsigned rows = 262144u / width;
    std::vector<rt::ProbeRay> rays;
    for (unsigned y = 0; y < height; y += rows)
    {
        const auto count = std::min(rows, height - y);
        rays.resize(size_t(count) * width);
        CameraRays(view, width, height, y * width, rays);
        if (materials)
            samples.resize(rays.size());
        const auto hits = session.Trace(rays, width, count, false, samples);
        for (size_t i = 0; i < hits.size(); ++i)
        {
            const auto& hit = hits[i];
            if (!hit.hit)
                continue;
            const float depth = hit.t + view.nearClip;
            if (!std::isfinite(depth))
                throw std::runtime_error("Invalid depth");
            if (!view.farClip || depth <= view.farClip)
                images.Store(size_t(y) * width + i, scene, hit, depth, materials ? &samples[i] : nullptr);
        }
    }
    if (!images.hits)
        throw std::runtime_error("No visible surfaces; check camera and clipping planes");
    images.Write(output, width, height);
    std::cout << "Diagnostics: " << width << 'x' << height << ", hits=" << images.hits << ", depth=[" << images.nearest
              << ',' << images.farthest << "]\n";
}
}
