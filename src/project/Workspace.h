#pragma once

#include "../rtx/SceneBounds.h"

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
    uint64_t sourceId{}; // Original source-packet object, even for copies.
};

using FrameBounds = rt::Bounds;

// Limit expanded slot maps, not just the edits encoded in a project.
class OverrideBudget
{
public:
    static constexpr std::size_t kLimit = 1'000'000;
    void Charge(std::size_t count);

private:
    std::size_t m_Remaining = kLimit;
};

struct SceneEdits
{
    std::vector<rt::Object> objects;
    std::vector<rt::Material> materials;
};

// Editable scene state. Meshes and images stay in the source packet.
struct Workspace
{
    std::vector<Instance> instances;
    std::vector<rt::Material> materials;
    std::vector<std::vector<unsigned>> slots; // Mesh-local defaults; rt::kNone means implicit material.
    std::vector<rt::Camera> cameras;
    std::vector<rt::SceneNode> nodes; // Hierarchy metadata; group nodes are not instances.
    std::array<float, 3> anchor{};    // Absolute origin of the original import, not the relinked file.
    FrameBounds framing;              // Frozen until another copy is placed.
    uint64_t selected{};
    unsigned slot{};

    static Workspace From(const rt::ScenePacket& packet);
    // Null if unselected; pointers must be reacquired after Duplicate().
    Instance* Selected();
    const Instance* Selected() const { return Find(selected); }
    void Select(uint64_t id);
    void Duplicate();
    std::size_t ImportedMaterials() const { return m_ImportedMaterials; }
    rt::Material Material() const;
    // Edits material factors without changing existing texture bindings.
    void SetMaterial(const rt::Material& value);
    // Export with T * Rz * Ry * Rx * S * originalBasis; does not mutate instances.
    std::vector<rt::Object> Objects() const;
    // Render indices follow project restore order, independent of edit history.
    SceneEdits ExportEdits() const;

private:
    std::vector<FrameBounds> m_Bounds;
    std::size_t m_ImportedMaterials{};

    void CheckOverrideSpace(std::size_t extra) const;
    FrameBounds PlaceCopy(Instance& copy) const;
    const Instance* Find(uint64_t id) const;
    unsigned MaterialIndex(const Instance& instance) const;
    bool CanEditInPlace(const Instance& instance, unsigned index) const;
};
}
