#include "Workspace.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace studio
{
namespace
{
using DVec3 = std::array<double, 3>;

bool Finite(auto const& values)
{
    return std::ranges::all_of(values, [](float x) { return std::isfinite(x); });
}

float CheckedFloat(double value)
{
    constexpr double limit = std::numeric_limits<float>::max();
    if (!std::isfinite(value) || std::abs(value) > limit)
        throw std::out_of_range("Instance transform exceeds float range");
    return static_cast<float>(value);
}

double Determinant(const rt::Transform& world)
{
    const double a = world[0], b = world[1], c = world[2];
    const double d = world[4], e = world[5], f = world[6];
    const double g = world[8], h = world[9], i = world[10];
    return a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
}

rt::Transform World(const Instance& instance)
{
    if (!Finite(instance.position) || !Finite(instance.rotation) || !Finite(instance.original) ||
        !std::isfinite(instance.scale) || instance.scale <= 0)
        throw std::invalid_argument("Instance transform must be finite with positive scale");

    DVec3 cos{}, sin{};
    for (unsigned axis = 0; axis < 3; ++axis)
    {
        const double angle = std::remainder(double(instance.rotation[axis]), 360.0) * (std::numbers::pi / 180.0);
        cos[axis] = std::cos(angle);
        sin[axis] = std::sin(angle);
    }
    rt::Transform world{};
    for (unsigned column = 0; column < 3; ++column)
    {
        const double x = instance.original[column];
        const double y = instance.original[4 + column];
        const double z = instance.original[8 + column];
        const double y1 = cos[0] * y - sin[0] * z;
        const double z1 = sin[0] * y + cos[0] * z;
        const double x2 = cos[1] * x + sin[1] * z1;
        world[column] = CheckedFloat(instance.scale * (cos[2] * x2 - sin[2] * y1));
        world[4 + column] = CheckedFloat(instance.scale * (sin[2] * x2 + cos[2] * y1));
        world[8 + column] = CheckedFloat(instance.scale * (cos[1] * z1 - sin[1] * x));
    }
    for (unsigned row = 0; row < 3; ++row)
        world[4 * row + 3] = instance.position[row];
    // Positive scaling and rotation preserve handedness, unless float rounding loses rank.
    const double originalDet = Determinant(instance.original);
    if (originalDet * Determinant(world) <= 0 && originalDet != 0)
        throw std::out_of_range("Instance transform cannot preserve handedness");
    return world;
}

rt::Material ImplicitMaterial()
{
    // Match TraceSession's fallback when a surface has no authored material.
    rt::Material material{};
    material.metallic = material.roughness = 1;
    return material;
}
}

void OverrideBudget::Charge(std::size_t count)
{
    if (count > m_Remaining)
        throw std::length_error("Too many material overrides across all instances");
    m_Remaining -= count;
}

void Workspace::CheckOverrideSpace(std::size_t extra) const
{
    OverrideBudget budget;
    budget.Charge(extra);
    for (const auto& instance : instances)
        budget.Charge(instance.object.overrides.size());
}

Workspace Workspace::From(const rt::ScenePacket& packet)
{
    OverrideBudget budget;
    for (const auto& object : packet.objects)
        budget.Charge(object.overrides.size());
    Workspace workspace;
    workspace.materials = packet.materials;
    workspace.m_ImportedMaterials = workspace.materials.size();
    workspace.cameras = packet.cameras;
    workspace.nodes = packet.nodes;

    workspace.slots.reserve(packet.surfaces.size());
    for (const auto& surfaces : packet.surfaces)
    {
        auto& defaults = workspace.slots.emplace_back();
        defaults.reserve(surfaces.size());
        for (const auto& surface : surfaces)
            defaults.push_back(surface.material);
    }

    workspace.m_Bounds.reserve(packet.meshes.size());
    for (const auto& mesh : packet.meshes)
        workspace.m_Bounds.push_back(rt::MeshBounds(mesh));

    if (!packet.objects.empty())
    {
        const auto& first = packet.objects.front().world;
        workspace.anchor = {first[3], first[7], first[11]};
    }
    std::unordered_map<uint64_t, const rt::SceneNode*> nodesById;
    nodesById.reserve(packet.nodes.size());
    for (const auto& node : packet.nodes)
        nodesById.emplace(node.id, &node);
    workspace.instances.reserve(packet.objects.size());
    for (const auto& object : packet.objects)
    {
        const auto& world = object.world;
        workspace.framing.Include(rt::WorldBounds(workspace.m_Bounds.at(object.mesh), world, workspace.anchor));
        const auto node = nodesById.find(object.id);
        const auto name = node != nodesById.end() && !node->second->name.empty()
                              ? node->second->name
                              : "Instance " + std::to_string(object.id);
        workspace.instances.push_back({.object = object,
                                       .name = name,
                                       .original = world,
                                       .position = {world[3], world[7], world[11]},
                                       .sourceId = object.id});
    }
    if (!workspace.instances.empty())
        workspace.selected = workspace.instances.front().object.id;
    return workspace;
}

const Instance* Workspace::Find(uint64_t id) const
{
    if (id)
        for (const auto& instance : instances)
            if (instance.object.id == id)
                return &instance;
    return nullptr;
}

Instance* Workspace::Selected()
{
    return const_cast<Instance*>(Find(selected));
}

void Workspace::Select(uint64_t id)
{
    selected = Find(id) ? id : 0;
    slot = 0;
}

FrameBounds Workspace::PlaceCopy(Instance& copy) const
{
    const auto bounds = [&](const Instance& instance)
    { return rt::WorldBounds(m_Bounds.at(instance.object.mesh), World(instance), anchor); };
    const auto source = bounds(copy);
    auto scene = source;
    const double size = std::max({double(source.high[0]) - source.low[0], double(source.high[1]) - source.low[1],
                                  double(source.high[2]) - source.low[2]});
    const double gap = size > 0 ? 0.1 * size : 0.1;

    // Avoid objects on the same rows of the front view, even at another depth.
    std::vector<std::pair<float, float>> occupied;
    for (const auto& instance : instances)
    {
        const auto box = bounds(instance);
        scene.Include(box);
        if (box.high[1] >= source.low[1] && box.low[1] <= source.high[1] && box.high[0] > source.high[0])
            occupied.emplace_back(box.low[0], box.high[0]);
    }
    std::ranges::sort(occupied);

    // Quantize *before* testing the next interval. At large coordinates the
    // first representable position can be several object widths to the right.
    const double x = copy.position[0];
    const auto movePast = [&](float edge)
    {
        auto& position = copy.position[0];
        position = CheckedFloat(x + (double(edge) - source.low[0] + gap));
        auto box = bounds(copy);
        // Rounding at any intermediate sum (including a large cancelling
        // shear) can hide many successive translations. The actual left
        // edge is monotone in X. Search ordered float encodings in at most
        // 32 probes, then validate all axes at the first distinct position.
        if (box.low[0] <= edge)
        {
            const auto& local = m_Bounds.at(copy.object.mesh);
            auto world = World(copy);
            const auto magnitude = std::bit_cast<int32_t>(std::abs(position));
            auto lo = position < 0 ? -magnitude : magnitude;
            auto hi = std::bit_cast<int32_t>(std::numeric_limits<float>::max());
            const auto value = [](int32_t key)
            {
                const float absolute = std::bit_cast<float>(std::abs(key));
                return key < 0 ? -absolute : absolute;
            };
            while (lo + 1 < hi)
            {
                const auto mid = std::midpoint(lo, hi);
                world[3] = value(mid);
                if (rt::WorldInterval(local, world, 0, anchor[0]).first <= edge)
                    lo = mid;
                else
                    hi = mid;
            }
            position = value(hi);
            box = bounds(copy);
        }
        if (box.low[0] <= edge)
            throw std::out_of_range("Cannot place a distinct copy at this coordinate precision");
        return box;
    };
    auto candidate = movePast(source.high[0]);
    for (const auto& [lo, hi] : occupied)
    {
        if (lo > candidate.high[0] && lo >= candidate.high[0] + gap)
            break;
        if (candidate.low[0] <= hi || candidate.low[0] < hi + gap)
            candidate = movePast(hi);
    }
    scene.Include(candidate);
    return scene;
}

void Workspace::Duplicate()
{
    const auto* source = Selected();
    if (!source)
        throw std::out_of_range("No selected instance");
    CheckOverrideSpace(source->object.overrides.size());
    Instance copy = *source; // Keep sourceId while assigning a fresh object ID below.
    const auto layout = PlaceCopy(copy);

    std::unordered_set<uint64_t> used;
    used.reserve(instances.size() + cameras.size() + nodes.size());
    for (const auto& instance : instances)
        used.insert(instance.object.id);
    for (const auto& camera : cameras)
        used.insert(camera.id);
    for (const auto& node : nodes)
        used.insert(node.id);
    uint64_t id = 1;
    while (used.contains(id))
    {
        if (id == std::numeric_limits<uint64_t>::max())
            throw std::overflow_error("No free instance ID");
        ++id;
    }
    copy.object.id = id;
    copy.name = "Instance " + std::to_string(id);
    copy.object.world = World(copy);
    if (!nodes.empty())
    {
        const auto node = std::ranges::find(nodes, source->object.id, &rt::SceneNode::id);
        if (node == nodes.end())
            throw std::out_of_range("Selected instance has no scene node");
        nodes.push_back({id, node->parent, copy.name});
    }
    try
    {
        instances.push_back(std::move(copy));
    }
    catch (...)
    {
        if (!nodes.empty())
            nodes.pop_back();
        throw;
    }
    framing = layout;
    selected = id;
    slot = 0;
}

unsigned Workspace::MaterialIndex(const Instance& instance) const
{
    const auto& object = instance.object;
    const auto defaultIndex = slots.at(object.mesh).at(slot);
    const auto override = object.overrides.find(slot);
    return override == object.overrides.end() ? defaultIndex : override->second;
}

rt::Material Workspace::Material() const
{
    const auto* instance = Find(selected);
    if (!instance)
        throw std::out_of_range("No selected instance");
    const auto index = MaterialIndex(*instance);
    return index == rt::kNone ? ImplicitMaterial() : materials.at(index);
}

bool Workspace::CanEditInPlace(const Instance& instance, unsigned index) const
{
    if (index == rt::kNone || index < m_ImportedMaterials || !instance.object.overrides.contains(slot))
        return false;
    // Duplicate shares override IDs until either copy is edited.
    for (const auto& defaults : slots)
        if (std::ranges::find(defaults, index) != defaults.end())
            return false;
    for (const auto& other : instances)
        for (const auto& [key, value] : other.object.overrides)
            if (value == index && (&other != &instance || key != slot))
                return false;
    return true;
}

void Workspace::SetMaterial(const rt::Material& value)
{
    auto* instance = Selected();
    if (!instance)
        throw std::out_of_range("No selected instance");
    const auto index = MaterialIndex(*instance);
    auto updated = value;
    updated.textures = index == rt::kNone ? ImplicitMaterial().textures : materials.at(index).textures;
    if (CanEditInPlace(*instance, index))
    {
        materials[index] = updated;
        return;
    }
    if (materials.size() >= rt::kNone)
        throw std::overflow_error("No free material index");
    if (!instance->object.overrides.contains(slot))
        CheckOverrideSpace(1);
    const auto newIndex = static_cast<unsigned>(materials.size());
    materials.push_back(updated);
    try
    {
        instance->object.overrides.insert_or_assign(slot, newIndex);
    }
    catch (...)
    {
        materials.pop_back();
        throw;
    }
}

std::vector<rt::Object> Workspace::Objects() const
{
    std::vector<rt::Object> objects;
    objects.reserve(instances.size());
    OverrideBudget budget;
    for (const auto& instance : instances)
    {
        budget.Charge(instance.object.overrides.size());
        auto& object = objects.emplace_back(instance.object);
        object.world = World(instance);
    }
    return objects;
}

SceneEdits Workspace::ExportEdits() const
{
    SceneEdits edits{Objects(), {}};
    if (m_ImportedMaterials > materials.size())
        throw std::out_of_range("Imported material prefix is missing");

    std::size_t count = m_ImportedMaterials;
    for (const auto& object : edits.objects)
    {
        const auto slotCount = slots.at(object.mesh).size();
        for (const auto& [key, index] : object.overrides)
        {
            if (key >= slotCount || index == rt::kNone || index >= materials.size())
                throw std::out_of_range("Invalid material override");
            if (index >= m_ImportedMaterials)
                ++count;
        }
    }
    if (count > rt::kNone)
        throw std::overflow_error("No free material index");

    edits.materials.reserve(count);
    edits.materials.insert(edits.materials.end(), materials.begin(), materials.begin() + m_ImportedMaterials);
    // Restore assigns one index per edit in instance order and ascending slot order.
    for (auto& object : edits.objects)
        for (auto& [key, index] : object.overrides)
            if (index >= m_ImportedMaterials)
            {
                edits.materials.push_back(materials[index]);
                index = static_cast<unsigned>(edits.materials.size() - 1);
            }
    return edits;
}
}
