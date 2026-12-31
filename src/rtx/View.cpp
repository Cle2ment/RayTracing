#include "View.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace rt
{
using glm::vec3;

void ValidateResolution(unsigned width, unsigned height)
{
    if (!width || !height || width > 8192 || height > 8192 || size_t(width) * height > 16'777'216)
        throw std::invalid_argument("Invalid render resolution");
}

namespace
{
rt::Vec3 Packed(vec3 v)
{
    return {v.x, v.y, v.z};
}
vec3 Column(const rt::Transform& m, unsigned i)
{
    return {m[i], m[i + 4], m[i + 8]};
}

void CheckFinite(vec3 v)
{
    if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z))
        throw std::runtime_error("Non-finite camera or world bounds");
}
}

ProbeRay View::Ray(float x, float y) const
{
    const vec3 offset = right * (x * halfWidth) + up * (y * halfHeight);
    const vec3 direction = orthographic ? forward : forward + offset;
    const vec3 start = origin + (orthographic ? offset : vec3(0)) + direction * nearClip;
    CheckFinite(start);
    CheckFinite(direction);
    return {Packed(start), Packed(direction)};
}

ProbeRay View::RayDelta(glm::vec3 step) const
{
    const vec3 direction = orthographic ? vec3(0) : step;
    const vec3 start = orthographic ? step : step * nearClip;
    CheckFinite(direction);
    CheckFinite(start);
    return {Packed(start), Packed(direction)};
}

static View FrameScene(const rt::ScenePacket& scene, float aspect)
{
    std::vector<Bounds> local;
    local.reserve(scene.meshes.size());
    for (const auto& mesh : scene.meshes)
        local.push_back(MeshBounds(mesh));
    Bounds world;
    for (const auto& object : scene.objects)
        world.Include(WorldBounds(local.at(object.mesh), object.world));
    return FrameView(world, aspect);
}

View FrameView(const Bounds& box, float aspect)
{
    const auto& [lo, hi] = box;
    const vec3 low{lo[0], lo[1], lo[2]}, high{hi[0], hi[1], hi[2]};
    CheckFinite(low);
    CheckFinite(high);
    const vec3 extent = high - low;
    const float size = std::max(extent.x / aspect, extent.y);
    if (!(size > 0) || !std::isfinite(size))
        throw std::runtime_error("Cannot frame degenerate scene");
    View view;
    view.pivot = low + 0.5f * extent;
    view.origin = view.pivot;
    view.origin.z = high.z + size;
    CheckFinite(view.origin);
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

void RebaseScene(rt::ScenePacket& scene, vec3 anchor)
{
    for (auto& obj : scene.objects)
    {
        auto& m = obj.world;
        m[3] -= anchor.x;
        m[7] -= anchor.y;
        m[11] -= anchor.z;
        CheckFinite(Column(m, 3));
    }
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
    RebaseScene(scene, anchor);
    if (!camera)
        return FrameScene(scene, aspect);
    view.origin = vec3(0);
    return view;
}

void CameraRays(const View& view, unsigned width, unsigned height, unsigned first, std::span<rt::ProbeRay> rays)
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
}
