#include "Diagnostics.h"
#include "EnvironmentMap.h"
#include "SceneTrace.h"

#include <glm/glm.hpp>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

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
using RGB = std::array<unsigned char, 3>;

vec3 Vector(rt::Vec3 v) { return {v.x, v.y, v.z}; }
rt::Vec3 Packed(vec3 v) { return {v.x, v.y, v.z}; }
vec3 Column(const rt::Transform& m, unsigned i) { return {m[i], m[i + 4], m[i + 8]}; }

void CheckFinite(vec3 v)
{
    if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z))
        throw std::runtime_error("Non-finite camera or world bounds");
}

struct Bounds
{
    vec3 low{std::numeric_limits<float>::max()};
    vec3 high{-std::numeric_limits<float>::max()};

    void Add(vec3 p)
    {
        CheckFinite(p);
        low = glm::min(low, p);
        high = glm::max(high, p);
    }
};

struct View
{
    vec3 origin{}, right{1, 0, 0}, up{0, 1, 0}, forward{0, 0, -1};
    float halfWidth{}, halfHeight{}, nearClip{}, farClip{};
    bool orthographic = true;

    rt::ProbeRay Ray(float x, float y) const
    {
        const vec3 offset = right * (x * halfWidth) + up * (y * halfHeight);
        const vec3 direction = orthographic ? forward : forward + offset;
        const vec3 start = origin + (orthographic ? offset : vec3(0)) + direction * nearClip;
        CheckFinite(start);
        CheckFinite(direction);
        return {Packed(start), Packed(direction)};
    }
};

View FrameScene(const rt::ScenePacket& scene, float aspect)
{
    // Transform only the eight corners per instance, not the whole shared mesh.
    std::vector<Bounds> local(scene.meshes.size());
    for (size_t i = 0; i < local.size(); ++i)
        for (auto p : scene.meshes[i].positions)
            local[i].Add(Vector(p));

    Bounds world;
    for (const auto& obj : scene.objects)
    {
        const auto& box = local[obj.mesh];
        const auto& m = obj.world;
        for (unsigned i = 0; i < 8; ++i)
        {
            const float x = i & 1 ? box.high.x : box.low.x;
            const float y = i & 2 ? box.high.y : box.low.y;
            const float z = i & 4 ? box.high.z : box.low.z;
            world.Add(Column(m, 3) + x * Column(m, 0) + y * Column(m, 1) + z * Column(m, 2));
        }
    }
    const vec3 extent = world.high - world.low;
    const float size = std::max(extent.x / aspect, extent.y);
    if (!(size > 0) || !std::isfinite(size))
        throw std::runtime_error("Cannot frame degenerate scene");
    View view;
    view.origin = world.low + 0.5f * extent;
    view.origin.z = world.high.z + size;
    view.halfHeight = 0.55f * size;
    view.halfWidth = aspect * view.halfHeight;
    return view;
}

View SelectView(const rt::ScenePacket& scene, float aspect, uint64_t camera)
{
    if (!camera)
        return FrameScene(scene, aspect);
    for (const auto& c : scene.cameras)
    {
        if (c.id != camera)
            continue;
        View view;
        view.orthographic = c.orthographic;
        view.origin = Column(c.world, 3);
        view.forward = glm::normalize(-Column(c.world, 2));
        view.right = glm::normalize(glm::cross(view.forward, Column(c.world, 1)));
        view.up = glm::cross(view.right, view.forward);
        view.nearClip = c.nearClip;
        view.farClip = c.farClip;
        view.halfHeight = c.orthographic ? c.y : std::tan(c.x * 0.5f);
        view.halfWidth = c.orthographic ? c.x : view.halfHeight * (c.y > 0 ? c.y : aspect);
        return view;
    }
    throw std::invalid_argument("Camera object ID not present in scene");
}

// Keep the path launch near its camera so float ray origins retain subpixel
// jitter and a one-ULP shadow offset stays small relative to the geometry.
// For automatic framing, rebase before measuring bounds, not afterwards.
View PathView(rt::ScenePacket& scene, float aspect, uint64_t camera)
{
    View view;
    if (camera)
        view = SelectView(scene, aspect, camera);
    else if (scene.objects.empty())
        throw std::invalid_argument("Cannot frame empty scene");

    const vec3 anchor = camera ? view.origin : Column(scene.objects.front().world, 3);
    for (auto& obj : scene.objects)
    {
        auto& m = obj.world;
        m[3] -= anchor.x;
        m[7] -= anchor.y;
        m[11] -= anchor.z;
        CheckFinite(Column(m, 3));
    }
    if (!camera)
        return FrameScene(scene, aspect);
    view.origin = vec3(0);
    return view;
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

float Encode(float c)
{
    return c <= 0.0031308f ? 12.92f * c : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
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
            const float c = image.bits == 8 ? pixel[i] / 255.0f
                : (pixel[2*i] + 256 * pixel[2*i + 1]) / 65535.0f;
            color[i] *= Decode(c);
        }
    }
    return {Encode(color.x), Encode(color.y), Encode(color.z)};
}

RGB Color(vec3 v)
{
    const auto byte = [](float f) {
        return static_cast<unsigned char>(std::lround(255.0f * std::clamp(f, 0.0f, 1.0f)));
    };
    return {byte(v.x), byte(v.y), byte(v.z)};
}

RGB Label(unsigned index)
{
    // Odd multiplier gives distinct nonblack labels below 2^24 - 1.
    const unsigned code = (index + 1) * 0x9e3779u;
    return {static_cast<unsigned char>(code >> 16), static_cast<unsigned char>(code >> 8),
        static_cast<unsigned char>(code)};
}

void Save(const std::filesystem::path& file, unsigned width, unsigned height, const std::vector<RGB>& pixels)
{
    static_assert(sizeof(RGB) == 3);
    std::ofstream stream(file, std::ios::binary);
    const auto write = [](void* ctx, void* data, int size) {
        static_cast<std::ofstream*>(ctx)->write(static_cast<const char*>(data), size);
    };
    if (!stream || !stbi_write_png_to_func(write, &stream, static_cast<int>(width),
        static_cast<int>(height), 3, pixels.data(), static_cast<int>(width * 3)))
        throw std::runtime_error("Cannot write " + file.string());
    stream.close();
    if (!stream)
        throw std::runtime_error("Incomplete output: " + file.string());
}

enum Channel { Geometric, Shading, Coordinates, Depth, Materials, Objects, BaseColor, Barycentric, Orm, Emission, Alpha, Count };
constexpr std::array<const char*, Count> kFiles = {"geometric.png", "normal.png", "uv.png", "depth.png",
    "material.png", "instance.png", "albedo.png", "barycentric.png", "orm.png", "emissive.png", "alpha.png"};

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
    if (!width || !height || width > 8192 || height > 8192 || size_t(width) * height > 16'777'216)
        throw std::invalid_argument("Invalid diagnostic resolution");
    if (std::filesystem::exists(output))
        throw std::invalid_argument("Output directory already exists");
}

void CameraRays(const View& view, unsigned width, unsigned height, unsigned first,
                std::span<rt::ProbeRay> rays)
{
    for (auto& ray : rays)
    {
        const unsigned row = first / width;
        const float u = (2 * static_cast<float>(first % width) + 1) / static_cast<float>(width) - 1;
        const float v = 1 - (2 * static_cast<float>(row) + 1) / static_cast<float>(height);
        ray = view.Ray(u, v);
        ++first;
    }
}

// PFM is the linear test oracle. The display transform never touches its values.
void SaveLighting(const std::filesystem::path& output, unsigned width, unsigned height,
                  const std::vector<rt::Vec3>& pixels)
{
    static_assert(std::endian::native == std::endian::little && sizeof(rt::Vec3) == 12);
    if (!std::filesystem::create_directories(output))
        throw std::runtime_error("Expected a new output directory");
    std::ofstream stream(output / "linear.pfm", std::ios::binary);
    stream << "PF\n" << width << ' ' << height << "\n-1.0\n";
    for (unsigned y = height; y > 0; --y)
    {
        const auto* row = pixels.data() + size_t(y - 1) * width;
        stream.write(reinterpret_cast<const char*>(row), sizeof(rt::Vec3) * width);
    }
    stream.close();
    if (!stream)
        throw std::runtime_error("Cannot write linear.pfm");

    const auto display = [](float c) { return Encode(c / (1.0f + c)); };
    std::vector<RGB> preview;
    preview.reserve(pixels.size());
    for (const auto& c : pixels)
        preview.push_back(Color({display(c.x), display(c.y), display(c.z)}));
    Save(output / "preview.png", width, height, preview);
}
}

void RenderLighting(const std::filesystem::path& sceneFile, const std::filesystem::path& hdr,
    const std::filesystem::path& output, unsigned width, unsigned height, unsigned samples,
    unsigned seed, unsigned bounces, unsigned batchSamples, uint64_t camera, const std::filesystem::path& ptx)
{
    ValidateOutput(output, width, height);
    if (!samples || samples > 65536)
        throw std::invalid_argument("Environment samples must be in 1..65536");
    auto scene = rt::LoadScene(sceneFile);
    const float aspect = static_cast<float>(width) / static_cast<float>(height);
    const auto view = bounces ? PathView(scene, aspect, camera) : SelectView(scene, aspect, camera);
    const float farDistance = view.farClip ? view.farClip - view.nearClip : 0;
    const auto delta = [&](vec3 step) -> rt::ProbeRay {
        const vec3 direction = view.orthographic ? vec3(0) : step;
        const vec3 origin = view.orthographic ? step : step * view.nearClip;
        CheckFinite(direction);
        CheckFinite(origin);
        return {Packed(origin), Packed(direction)};
    };
    const rt::PathSettings settings{bounces, batchSamples,
        delta(view.right * (2 * view.halfWidth / static_cast<float>(width))),
        delta(view.up * (-2 * view.halfHeight / static_cast<float>(height)))};
    rt::TraceSession session(scene, ptx, rt::LoadEnvironment(hdr), settings);
    const unsigned count = width * height;
    std::vector<rt::Vec3> pixels(count);
    // Limit both live ray storage and the number of shadow rays in one launch.
    const unsigned work = bounces ? std::min(batchSamples, samples) * bounces : samples;
    const unsigned batch = std::min(262144u, 4'194'304u / work);
    std::vector<rt::ProbeRay> rays;
    for (unsigned first = 0; first < count; first += batch)
    {
        rays.resize(std::min(batch, count - first));
        CameraRays(view, width, height, first, rays);
        session.Illuminate(rays, std::span(pixels).subspan(first, rays.size()),
                           first, samples, seed, farDistance);
    }
    SaveLighting(output, width, height, pixels);
    std::cout << (bounces ? "Path: " : "Environment: ") << width << 'x' << height << ", spp=" << samples
              << ", seed=" << seed << '\n';
}

void Diagnose(const std::filesystem::path& sceneFile, const std::filesystem::path& output,
    unsigned width, unsigned height, uint64_t camera, const std::filesystem::path& ptx, bool materials)
{
    ValidateOutput(output, width, height);
    const auto scene = rt::LoadScene(sceneFile);
    const auto view = SelectView(scene, static_cast<float>(width) / static_cast<float>(height), camera);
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
    std::cout << "Diagnostics: " << width << 'x' << height << ", hits=" << images.hits
              << ", depth=[" << images.nearest << ',' << images.farthest << "]\n";
}
}
