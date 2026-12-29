#include "ProjectScene.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <utility>

namespace studio
{
namespace
{
    rt::View Orbit(rt::View view, const ProjectSettings& settings)
    {
        if (!std::isfinite(settings.yaw) || !std::isfinite(settings.pitch)
            || !std::isfinite(settings.zoom) || settings.zoom <= 0)
            throw std::invalid_argument("Invalid orbit parameters");
        if (settings.yaw != 0 || settings.pitch != 0)
        {
            const float yaw = settings.yaw * std::numbers::pi_v<float> / 180;
            const float pitch = settings.pitch * std::numbers::pi_v<float> / 180;
            const float s = std::sin(yaw), c = std::cos(yaw);
            const float t = std::sin(pitch), u = std::cos(pitch);
            view.right = {c, 0, -s};
            view.up = {-s * t, u, -c * t};
            view.forward = {-s * u, -t, -c * u};
            // Preserve the auto-frame radius at the first pixel of motion.
            // Adding a fixed margin only while dragging made the depth AOV jump.
            const float distance = view.origin.z - view.pivot.z;
            view.origin = view.pivot - view.forward * distance;
        }
        view.halfWidth /= settings.zoom;
        view.halfHeight /= settings.zoom;
        return view;
    }

    bool Emits(const rt::Material& m)
    {
        return m.emissive.x > 0 || m.emissive.y > 0 || m.emissive.z > 0;
    }

    bool SameEmission(const rt::Material& a, const rt::Material& b)
    {
        return a.emissive.x == b.emissive.x && a.emissive.y == b.emissive.y
            && a.emissive.z == b.emissive.z && a.doubleSided == b.doubleSided;
    }

    // Mesh data stays immutable across edits. Slot assignments are per instance.
    Changes Apply(rt::ScenePacket& packet, glm::vec3 anchor, std::vector<rt::Object> objects,
                  std::vector<rt::Material> materials)
    {
        Changes dirty;
        dirty.instances = objects.size() != packet.objects.size();
        dirty.materials = materials.size() != packet.materials.size();
        const bool emissive = std::ranges::any_of(materials, Emits) || std::ranges::any_of(packet.materials, Emits);
        // Undo may remove an emissive copy even if all surviving instances match.
        dirty.lights = emissive && objects.size() < packet.objects.size();
        for (size_t i = 0; i < objects.size(); ++i)
        {
            auto& obj = objects[i];
            obj.world[3] -= anchor.x;
            obj.world[7] -= anchor.y;
            obj.world[11] -= anchor.z;
            if (!std::isfinite(obj.world[3]) || !std::isfinite(obj.world[7]) || !std::isfinite(obj.world[11]))
                throw std::invalid_argument("Instance outside the scene coordinate range");
            const auto* old = i < packet.objects.size() ? &packet.objects[i] : nullptr;
            const bool moved = !old || old->world != obj.world || old->mesh != obj.mesh || old->id != obj.id;
            const bool reassigned = old && old->overrides != obj.overrides;
            dirty.instances |= moved;
            dirty.materials |= reassigned;
            // A coalesced undo + duplicate can reuse this ID on another mesh.
            // Its slot numbers need not exist on the old mesh (or vice versa).
            dirty.lights |= emissive && old && old->mesh != obj.mesh;
            if (emissive && !dirty.lights && (moved || reassigned))
            {
                // A transform matters to the light distribution only for an emitter.
                for (unsigned slot = 0; slot < packet.surfaces.at(obj.mesh).size(); ++slot)
                {
                    const auto before = old ? packet.MaterialIndex(*old, slot) : rt::kNone;
                    const auto after = packet.MaterialIndex(obj, slot);
                    const rt::Material unlit{};
                    const auto& a = before == rt::kNone ? unlit : packet.materials.at(before);
                    const auto& b = after == rt::kNone ? unlit : materials.at(after);
                    if ((Emits(a) || Emits(b)) && (moved || !SameEmission(a, b)))
                    {
                        dirty.lights = true;
                        break;
                    }
                }
            }
        }
        for (size_t i = 0; i < std::min(materials.size(), packet.materials.size()); ++i)
        {
            const auto& a = packet.materials[i];
            const auto& b = materials[i];
            // Undo + a new branch can reuse a material index for a different
            // textured slot, even before the intervening render was dispatched.
            const bool rebound = !std::ranges::equal(a.textures, b.textures, [](auto x, auto y) {
                return x.image == y.image && x.mag == y.mag && x.minFilter == y.minFilter
                    && x.wrapS == y.wrapS && x.wrapT == y.wrapT;
            });
            dirty.lights |= !SameEmission(a, b) || (rebound && (Emits(a) || Emits(b)));
            dirty.materials |= rebound;
            dirty.materials |= a.baseColor != b.baseColor || a.metallic != b.metallic || a.roughness != b.roughness
                || a.normalScale != b.normalScale || a.occlusionStrength != b.occlusionStrength
                || a.alphaCutoff != b.alphaCutoff || a.alphaMode != b.alphaMode || !SameEmission(a, b);
        }
        packet.objects = std::move(objects);
        packet.materials = std::move(materials);
        return dirty;
    }
}

ProjectScene::ProjectScene(rt::ScenePacket source, const std::array<float, 3>& anchor)
    : m_Packet(std::move(source)), m_HomeAnchor(anchor[0], anchor[1], anchor[2])
{
    if (m_Packet.objects.empty())
        throw std::runtime_error("The scene has no mesh instances");
    rt::RebaseScene(m_Packet, m_HomeAnchor);
}

ProjectScene::Prepared ProjectScene::Prepare(const ProjectSettings& settings, SceneEdits edits,
                                             const FrameBounds& framing)
{
    const auto& options = settings.render;
    rt::ValidateResolution(options.width, options.height);
    const float aspect = static_cast<float>(options.width) / static_cast<float>(options.height);
    auto view = options.camera ? rt::SelectView(m_Packet, aspect, options.camera)
                               : Orbit(rt::FrameView(settings.orbitBase.value_or(framing), aspect), settings);
    const auto anchor = options.camera ? view.origin : m_HomeAnchor;
    if (options.camera)
        view.origin = glm::vec3(0);
    Changes dirty;
    if (!edits.objects.empty())
    {
        dirty = Apply(m_Packet, anchor, std::move(edits.objects), std::move(edits.materials));
        m_Camera = options.camera;
    }
    else if (options.camera != m_Camera)
        throw std::logic_error("Camera switch requires absolute instance transforms");
    return {view, dirty};
}
}
