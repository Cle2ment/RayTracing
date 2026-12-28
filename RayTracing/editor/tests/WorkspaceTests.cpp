#include "../Workspace.h"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace
{
	constexpr auto kFirst = std::numeric_limits<uint64_t>::max();
	constexpr rt::Transform kWorld{-2, 1, 0, 5, 0, 3, 0, 6, 0, 0, 4, 7};

	void Check(bool pass, const char* message)
	{
		if (!pass)
			throw std::runtime_error(message);
	}

	template<class Error>
	void Throws(auto action, const char* message)
	{
		try
		{
			action();
		}
		catch (const Error&)
		{
			return;
		}
		throw std::runtime_error(message);
	}

	rt::ScenePacket Scene()
	{
		rt::ScenePacket packet;
		packet.meshes.resize(1);
		packet.meshes[0].positions = {{-2, -1, 0}, {2, 1, 1}};
		packet.surfaces.resize(1);
		packet.surfaces[0].resize(3);
		packet.surfaces[0][0].material = 0;
		packet.surfaces[0][2].material = 0;
		packet.materials.resize(2);
		packet.materials[0].roughness = 0.5f;
		packet.materials[1].roughness = 0.75f;
		packet.materials[1].textures[0] = {0, 10497, 33648, 9729, 9987};
		packet.images.resize(1);
		packet.objects = {{kFirst, 0, kWorld, {{0, 1}}}, {2, 0, kWorld, {{0, 1}}}};
		packet.cameras = {{1, kWorld, true, 2, 3, 0.5f, 40}};
		return packet;
	}

	void CheckTransform()
	{
		auto workspace = studio::Workspace::From(Scene());
		Check(workspace.selected == kFirst && workspace.slot == 0, "First object not selected");
		auto* instance = workspace.Selected();
		Check(instance && instance->name == "Instance " + std::to_string(kFirst), "Bad fallback name");
		Check(instance->position == std::array<float, 3>{5, 6, 7}, "Bad initial position");
		Check(workspace.Objects().front().world == kWorld, "Imported transform changed");
		instance->position = {10, 20, 30};
		instance->rotation = {90, 90, 90};
		instance->scale = 2;
		const auto world = workspace.Objects().front().world;
		const rt::Transform expected{0, 0, 8, 10, 0, 6, 0, 20, 4, -2, 0, 30};
		for (std::size_t i = 0; i < world.size(); ++i)
			Check(std::abs(world[i] - expected[i]) < 1e-5f, "Wrong Euler order or original basis");
		Check(instance->object.world == kWorld && instance->original == kWorld, "Export modified editor state");
	}

	void CheckMaterialsAndDuplicate()
	{
		const auto packet = Scene();
		auto workspace = studio::Workspace::From(packet);
		Check(workspace.slots[0] == std::vector<unsigned>{0, rt::kNone, 0}, "Bad slot defaults");
		auto material = workspace.Material();
		Check(material.roughness == 0.75f, "Imported override was ignored");
		material.roughness = 0.25f;
		material.textures[0] = {};
		Check(workspace.Material().roughness == 0.75f, "Material is not a pure value");
		workspace.SetMaterial(material);
		Check(workspace.materials.size() == 3 && workspace.materials[1].roughness == 0.75f,
			"Imported material was edited in place");
		const auto binding = workspace.Material().textures[0];
		Check(binding.image == 0 && binding.wrapS == 10497 && binding.wrapT == 33648
			&& binding.mag == 9729 && binding.minFilter == 9987, "Texture binding was lost");

		workspace.Duplicate();
		const auto duplicate = workspace.selected;
		Check(duplicate == 3 && workspace.instances.size() == 3, "ID collides or wraps");
		Check(workspace.nodes.empty(), "Duplicate fabricated V1 nodes");
		auto objects = workspace.Objects();
		Check(objects.front().world == kWorld && objects.back().world[3] == 6
			&& objects.back().world[7] == 6 && objects.back().world[11] == 7, "Wrong bounds-relative offset");
		Check(objects.back().mesh == objects.front().mesh && workspace.slots.size() == 1, "Mesh was not shared");
		Check(objects.back().overrides == objects.front().overrides && workspace.materials.size() == 3,
			"Duplicate did not share existing override until edit");

		material.roughness = 0.4f;
		workspace.SetMaterial(material);
		for (unsigned i = 0; i < 20; ++i)
		{
			material.roughness = 0.4f + static_cast<float>(i) * 0.01f;
			workspace.SetMaterial(material);
		}
		Check(workspace.materials.size() == 4 && workspace.Material().roughness == material.roughness,
			"Repeated edits appended extra override slots");
		const auto duplicateRoughness = material.roughness;
		workspace.Select(kFirst);
		Check(workspace.Material().roughness == 0.25f, "Copy's material edit changed original");
		material.roughness = 0.125f;
		workspace.SetMaterial(material);
		Check(workspace.materials.size() == 4, "Exclusive override was not reused");
		workspace.Select(duplicate);
		Check(workspace.Material().roughness == duplicateRoughness, "Original's edit changed copy");
		workspace.Select(2);
		Check(workspace.Material().roughness == 0.75f, "Original shared material was changed");

		workspace.Select(kFirst);
		workspace.slot = 1;
		material = workspace.Material();
		Check(material.metallic == 1 && material.roughness == 1 && material.textures[0].image == rt::kNone,
			"Wrong implicit material");
		material.roughness = 0.2f;
		workspace.SetMaterial(material);
		Check(workspace.Material().roughness == 0.2f && workspace.slots[0][1] == rt::kNone,
			"Implicit slot did not get a local override");
		Check(workspace.cameras.size() == 1, "Camera was lost");
		const auto& camera = workspace.cameras.front();
		Check(camera.id == 1 && camera.world == kWorld && camera.orthographic
			&& camera.x == 2 && camera.y == 3 && camera.nearClip == 0.5f && camera.farClip == 40,
			"Camera was modified");
	}

	void CheckHierarchy()
	{
		auto packet = Scene();
		packet.nodes = {{1, 0, "Camera"}, {3, 0, "Group"}, {kFirst, 3, "Tree"},
			{2, kFirst, ""}};
		auto workspace = studio::Workspace::From(packet);
		Check(workspace.instances.size() == 2 && workspace.Selected()->name == "Tree"
			&& workspace.instances[1].name == "Instance 2", "Bad hierarchy names");
		workspace.Select(3);
		Check(!workspace.Selected(), "Group is editable");
		workspace.Select(kFirst);
		workspace.Duplicate();
		Check(workspace.selected == 4 && workspace.nodes.size() == 5, "Duplicate collides with group ID");
		const auto& node = workspace.nodes.back();
		Check(node.id == 4 && node.parent == 3 && node.name == workspace.Selected()->name,
			"Duplicate is not a same-parent sibling");
		Check(workspace.nodes[3].parent == kFirst, "Original child was reparented");
	}

	void CheckFailures()
	{
		auto workspace = studio::Workspace::From(Scene());
		workspace.slot = 2;
		workspace.Select(99);
		Check(workspace.selected == 0 && workspace.slot == 0 && !workspace.Selected(),
			"Unknown selection was not cleared");
		Throws<std::out_of_range>([&] { workspace.Material(); }, "Read without selection succeeded");
		Throws<std::out_of_range>([&] { workspace.SetMaterial({}); }, "Edit without selection succeeded");
		Throws<std::out_of_range>([&] { workspace.Duplicate(); }, "Duplicate without selection succeeded");
		workspace.Select(kFirst);
		workspace.slot = 3;
		Throws<std::out_of_range>([&] { workspace.Material(); }, "Out-of-range material slot read");
		Throws<std::out_of_range>([&] { workspace.SetMaterial({}); }, "Out-of-range material slot write");
		workspace.slot = 0;
		auto& instance = *workspace.Selected();
		instance.object.overrides.at(0) = 99;
		Throws<std::out_of_range>([&] { workspace.Material(); }, "Out-of-range override ID read");
		instance.scale = 0;
		Throws<std::invalid_argument>([&] { workspace.Objects(); }, "Zero scale exported");
		instance.scale = -1;
		Throws<std::invalid_argument>([&] { workspace.Objects(); }, "Negative scale exported");
		instance.scale = std::numeric_limits<float>::max();
		Throws<std::out_of_range>([&] { workspace.Objects(); }, "Overflowing transform exported");
		instance.scale = std::numeric_limits<float>::min();
		instance.original[0] = -std::numeric_limits<float>::min();
		Throws<std::out_of_range>([&] { workspace.Objects(); }, "Underflow silently removed mirroring");
		instance.scale = 1;
		instance.position[0] = std::numeric_limits<float>::quiet_NaN();
		Throws<std::invalid_argument>([&] { workspace.Objects(); }, "Non-finite position exported");
		instance.position[0] = 5;
		instance.rotation[1] = std::numeric_limits<float>::infinity();
		Throws<std::invalid_argument>([&] { workspace.Objects(); }, "Non-finite rotation exported");
	}
}

int main()
{
	try
	{
		CheckTransform();
		CheckMaterialsAndDuplicate();
		CheckHierarchy();
		CheckFailures();
		std::cout << "Workspace tests passed\n";
	}
	catch (const std::exception& error)
	{
		std::cerr << error.what() << '\n';
		return 1;
	}
}
