#include "Workspace.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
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
		if (!Finite(instance.position) || !Finite(instance.rotation) || !Finite(instance.original)
			|| !std::isfinite(instance.scale) || instance.scale <= 0)
			throw std::invalid_argument("Instance transform must be finite with positive scale");

		DVec3 cos{}, sin{};
		for (unsigned axis = 0; axis < 3; ++axis)
		{
			const double angle = std::remainder(double(instance.rotation[axis]), 360.0)
				* (std::numbers::pi / 180.0);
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

Workspace Workspace::From(const rt::ScenePacket& packet)
{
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
	{
		auto& extent = workspace.m_Bounds.emplace_back().extent;
		if (mesh.positions.empty())
			continue;
		const auto& first = mesh.positions.front();
		DVec3 low{first.x, first.y, first.z}, high = low;
		for (const auto& [x, y, z] : mesh.positions)
		{
			const DVec3 point{x, y, z};
			for (unsigned axis = 0; axis < 3; ++axis)
			{
				low[axis] = std::min(low[axis], point[axis]);
				high[axis] = std::max(high[axis], point[axis]);
			}
		}
		for (unsigned axis = 0; axis < 3; ++axis)
			extent[axis] = high[axis] - low[axis];
	}

	std::unordered_map<uint64_t, const rt::SceneNode*> nodesById;
	nodesById.reserve(packet.nodes.size());
	for (const auto& node : packet.nodes)
		nodesById.emplace(node.id, &node);
	workspace.instances.reserve(packet.objects.size());
	for (const auto& object : packet.objects)
	{
		const auto& world = object.world;
		const auto node = nodesById.find(object.id);
		const auto name = node != nodesById.end() && !node->second->name.empty()
			? node->second->name : "Instance " + std::to_string(object.id);
		workspace.instances.push_back({object, name, world,
			{world[3], world[7], world[11]}});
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

void Workspace::Duplicate()
{
	const auto* source = Selected();
	if (!source)
		throw std::out_of_range("No selected instance");
	Instance copy = *source;
	const auto world = World(copy);
	const auto& local = m_Bounds.at(copy.object.mesh).extent;
	double size = 0;
	for (unsigned row = 0; row < 3; ++row)
	{
		double extent = 0;
		for (unsigned column = 0; column < 3; ++column)
			extent += std::abs(double(world[4 * row + column])) * local[column];
		size = std::max(size, extent);
	}
	const float x = copy.position[0];
	copy.position[0] = CheckedFloat(double(x) + (size > 0 ? 0.1 * size : 0.1));
	if (copy.position[0] == x)
		copy.position[0] = CheckedFloat(std::nextafter(x, std::numeric_limits<float>::infinity()));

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
	for (const auto& instance : instances)
	{
		auto& object = objects.emplace_back(instance.object);
		object.world = World(instance);
	}
	return objects;
}
}
