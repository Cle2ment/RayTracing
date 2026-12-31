#include "TriangleLights.h"

#include "ScenePacket.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <span>
#include <stdexcept>

namespace rt
{
namespace
{
// Bound both world-space triangle visits and the table (96 MiB), even for shared meshes.
constexpr std::size_t kMaxCandidates = 1u << 20;

struct SlotGroups
{
    std::vector<unsigned> offsets, primitives, emissiveDefaults;
};

SlotGroups GroupSlots(const Mesh& mesh, std::span<const Surface> surfaces, const auto& materialWeight)
{
    SlotGroups groups;
    groups.offsets.resize(surfaces.size() + 1);
    for (const auto& triangle : mesh.triangles)
        ++groups.offsets[triangle.materialSlot + 1];
    std::partial_sum(groups.offsets.begin(), groups.offsets.end(), groups.offsets.begin());
    for (unsigned slot = 0; slot < surfaces.size(); ++slot)
        if (groups.offsets[slot] != groups.offsets[slot + 1] && materialWeight(surfaces[slot].material) > 0)
            groups.emissiveDefaults.push_back(slot);

    auto next = groups.offsets;
    groups.primitives.resize(mesh.triangles.size());
    for (unsigned p = 0; p < mesh.triangles.size(); ++p)
        groups.primitives[next[mesh.triangles[p].materialSlot]++] = p;
    return groups;
}

void VisitLitSlots(const SlotGroups& groups, std::span<const Surface> surfaces, const Object& object,
                   const auto& materialWeight, const auto& visit)
{
    const auto emit = [&](unsigned slot, double weight)
    {
        const auto first = groups.offsets[slot], count = groups.offsets[slot + 1] - first;
        if (count && weight > 0)
            visit(std::span(groups.primitives).subspan(first, count), weight);
    };
    for (const auto slot : groups.emissiveDefaults)
        if (!object.overrides.contains(slot))
            emit(slot, materialWeight(surfaces[slot].material));
    for (const auto& [slot, material] : object.overrides)
        emit(slot, materialWeight(material));
}

using DVec3 = TriangleEmitter::Point;

DVec3 Cross(DVec3 a, DVec3 b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

DVec3 Difference(Vec3 a, Vec3 b)
{
    return {double(a.x) - b.x, double(a.y) - b.y, double(a.z) - b.z};
}

DVec3 TransformPoint(const Transform& m, DVec3 p, bool translate)
{
    const auto row = [&](unsigned i)
    { return m[i] * p.x + m[i + 1] * p.y + m[i + 2] * p.z + (translate ? m[i + 3] : 0); };
    return {row(0), row(4), row(8)};
}

Vec3 PackEdge(DVec3 edge)
{
    const auto [x, y, z] = edge;
    constexpr double limit = std::numeric_limits<float>::max();
    if (!(std::abs(x) <= limit && std::abs(y) <= limit && std::abs(z) <= limit))
        throw std::runtime_error("Triangle emitter edge outside world-space float range");
    return {float(x), float(y), float(z)};
}

bool Mirrored(const Transform& m)
{
    const auto [x, y, z] = Cross({m[4], m[5], m[6]}, {m[8], m[9], m[10]});
    return m[0] * x + m[1] * y + m[2] * z < 0;
}

void AddLights(std::vector<TriangleEmitter>& lights, const Mesh& mesh, const Transform& world, unsigned instance,
               double orientation, std::span<const unsigned> primitives, double weight)
{
    for (const auto p : primitives)
    {
        const auto& [ia, ib, ic] = mesh.triangles[p].indices;
        const auto a = mesh.positions[ia], b = mesh.positions[ib], c = mesh.positions[ic];
        // Transform edges directly so world translation cannot cancel small differences.
        const auto ab = TransformPoint(world, Difference(b, a), false);
        const auto ac = TransformPoint(world, Difference(c, a), false);
        const auto [x, y, z] = Cross(ab, ac);
        const double twiceArea = std::hypot(x, y, z);
        if (twiceArea == 0)
            continue;
        const double inv = orientation / twiceArea, area = twiceArea * 0.5;
        lights.push_back({TransformPoint(world, {a.x, a.y, a.z}, true),
                          PackEdge(ab),
                          PackEdge(ac),
                          {float(x * inv), float(y * inv), float(z * inv)},
                          area,
                          area * weight,
                          0,
                          instance,
                          p});
    }
}
}

std::vector<TriangleEmitter> BuildTriangleLights(const ScenePacket& scene)
{
    std::vector<double> weights;
    weights.reserve(scene.materials.size());
    for (const auto& m : scene.materials)
        weights.push_back((0.2126 * m.emissive.x + 0.7152 * m.emissive.y + 0.0722 * m.emissive.z) *
                          (m.doubleSided ? 2 : 1));
    if (scene.objects.empty() || std::none_of(weights.begin(), weights.end(), [](double w) { return w > 0; }))
        return {};
    const auto materialWeight = [&](unsigned material) { return material == kNone ? 0.0 : weights[material]; };

    std::vector<SlotGroups> groups;
    groups.reserve(scene.meshes.size());
    for (unsigned m = 0; m < scene.meshes.size(); ++m)
        groups.push_back(GroupSlots(scene.meshes[m], scene.surfaces[m], materialWeight));

    std::size_t candidates = 0;
    for (const auto& object : scene.objects)
        VisitLitSlots(groups[object.mesh], scene.surfaces[object.mesh], object, materialWeight,
                      [&](std::span<const unsigned> primitives, double)
                      {
                          if (primitives.size() > kMaxCandidates - candidates)
                              throw std::runtime_error("Triangle emitter candidate budget exceeded (1048576)");
                          candidates += primitives.size();
                      });
    if (!candidates)
        return {};

    std::vector<TriangleEmitter> lights;
    lights.reserve(candidates);
    for (unsigned i = 0; i < scene.objects.size(); ++i)
    {
        const auto& object = scene.objects[i];
        const auto mesh = object.mesh;
        const double orientation = Mirrored(object.world) ? -1 : 1;
        const auto first = lights.size();
        VisitLitSlots(groups[mesh], scene.surfaces[mesh], object, materialWeight,
                      [&](std::span<const unsigned> primitives, double weight)
                      { AddLights(lights, scene.meshes[mesh], object.world, i, orientation, primitives, weight); });
        std::sort(lights.begin() + first, lights.end(),
                  [](const auto& a, const auto& b) { return a.primitive < b.primitive; });
    }
    if (lights.empty())
        return lights;

    double total = 0;
    for (const auto& light : lights)
        total += light.pmf;
    // Until normalization, pmf holds the importance weight; CDF differences are the actual PMFs.
    constexpr double mix = 1.0 / 1024;
    double cumulative = 0, previous = 0;
    for (std::size_t i = 0; i < lights.size(); ++i)
    {
        auto& light = lights[i];
        cumulative += light.pmf;
        const double boundary = (1 - mix) * (cumulative / total) + mix * (double(i + 1) / lights.size());
        light.cdf = std::round(boundary * kLightBins) / kLightBins;
        light.pmf = light.cdf - previous;
        previous = light.cdf;
    }
    return lights;
}
}
