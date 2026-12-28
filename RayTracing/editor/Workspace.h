#pragma once

#include "../optix/ScenePacket.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace studio
{
	struct Instance
	{
		rt::Object object;
		std::string name;
		rt::Transform original;
		// Absolute world translation, XYZ Euler angles in degrees, and a positive uniform scale.
		std::array<float, 3> position{}, rotation{};
		float scale = 1;
	};

	// Editable scene state. Meshes and images stay in the source packet.
	struct Workspace
	{
		std::vector<Instance> instances;
		std::vector<rt::Material> materials;
		std::vector<std::vector<unsigned>> slots; // Mesh-local defaults; rt::kNone means implicit material.
		std::vector<rt::Camera> cameras;
		std::vector<rt::SceneNode> nodes; // Hierarchy metadata; group nodes are not instances.
		uint64_t selected{};
		unsigned slot{};

		static Workspace From(const rt::ScenePacket& packet);
		// Null if unselected; pointers must be reacquired after Duplicate().
		Instance* Selected();
		void Select(uint64_t id);
		void Duplicate();
		rt::Material Material() const;
		// Edits material factors without changing existing texture bindings.
		void SetMaterial(const rt::Material& value);
		// Export with T * Rz * Ry * Rx * S * originalBasis; does not mutate instances.
		std::vector<rt::Object> Objects() const;

	private:
		struct Bounds
		{
			std::array<double, 3> extent{};
		};

		std::vector<Bounds> m_Bounds;
		std::size_t m_ImportedMaterials{};

		const Instance* Find(uint64_t id) const;
		unsigned MaterialIndex(const Instance& instance) const;
		bool CanEditInPlace(const Instance& instance, unsigned index) const;
	};
}
