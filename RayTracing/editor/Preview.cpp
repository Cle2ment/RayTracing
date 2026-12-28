#include "Preview.h"
#include "Import.h"

#include <chrono>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <utility>

namespace studio
{
namespace
{
    rt::View Orbit(rt::View view, const PreviewSettings& settings)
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
            const float distance = view.origin.z - view.pivot.z + view.halfWidth + view.halfHeight;
            view.origin = view.pivot - view.forward * distance;
        }
        view.halfWidth /= settings.zoom;
        view.halfHeight /= settings.zoom;
        return view;
    }

    rt::EnvironmentMap Neutral()
    {
        constexpr float pdf = 1.f / (4.f * std::numbers::pi_v<float>);
        return {1, 1, {{{0.6f, 0.6f, 0.6f}, pdf, 1, 0}}};
    }
}

void Preview::Load(std::filesystem::path scene, std::filesystem::path environment)
{
    if (scene.empty() && environment.empty())
        return;
    if (!scene.empty())
    {
        // An uncommitted scene and its environment are one replacement. Do not
        // carry that environment into a different scene if the pair is superseded.
        if (!m_OpenScene.empty())
            m_OpenSky.clear();
        m_OpenScene = std::move(scene);
        m_Requested.document = ++m_Next;
    }
    if (!environment.empty())
        m_OpenSky = std::move(environment);
    m_Requested.revision = ++m_Revision;
    m_Queued = true;
}

void Preview::Request()
{
    m_Dirty = true;
    m_Requested.revision = ++m_Revision;
    m_Queued = true;
}

void Preview::Start(PreviewSettings settings)
{
    m_Running = m_Requested;
    m_Queued = false;
    if (!m_OpenScene.empty())
    {
        settings.render.camera = 0;
        settings.yaw = settings.pitch = 0;
        settings.zoom = 1;
    }
    m_LaunchWidth = settings.render.width;
    m_LaunchHeight = settings.render.height;
    const bool edit = m_OpenScene.empty() && m_Document.has_value();
    auto objects = edit ? m_Document->Objects() : std::vector<rt::Object>{};
    auto materials = edit ? m_Document->materials : std::vector<rt::Material>{};
    m_Work = std::async(std::launch::async,
        [settings, scene = m_OpenScene, environment = m_OpenSky, storage = m_Storage, sky = m_Sky,
         objects = std::move(objects), materials = std::move(materials)]() mutable {
            Result out;
            if (!environment.empty())
                sky = std::make_shared<rt::EnvironmentMap>(rt::LoadEnvironment(environment));
            else if (!sky)
                sky = std::make_shared<rt::EnvironmentMap>(Neutral());
            out.sky = std::move(sky);

            const auto& options = settings.render;
            rt::ValidateResolution(options.width, options.height);
            const float aspect = static_cast<float>(options.width) / static_cast<float>(options.height);
            if (!scene.empty())
            {
                storage = std::make_shared<Storage>();
                auto& packet = storage->packet;
                packet = Import(scene);
                if (packet.objects.empty())
                    throw std::runtime_error("The scene has no mesh instances");
                out.replacement = Workspace::From(packet);
                const auto& first = packet.objects.front().world;
                storage->anchor = {first[3], first[7], first[11]};
                storage->home = rt::PathView(packet, aspect, 0);
            }
            else if (storage)
            {
                // Always restart from absolute transforms, never from the previous camera origin.
                storage->packet.objects = std::move(objects);
                storage->packet.materials = std::move(materials);
                if (!options.camera)
                    for (auto& obj : storage->packet.objects)
                    {
                        obj.world[3] -= storage->anchor.x;
                        obj.world[7] -= storage->anchor.y;
                        obj.world[11] -= storage->anchor.z;
                    }
            }
            if (storage)
            {
                const auto view = options.camera ? rt::PathView(storage->packet, aspect, options.camera)
                                                 : Orbit(storage->home, settings);
                out.frame = rt::RenderFrame(storage->packet, view, *out.sky,
                    BinaryDirectory() / "Probe.ptx", options);
                out.storage = std::move(storage);
            }
            return out;
        });
}

bool Preview::Update(const PreviewSettings& settings)
{
    using namespace std::chrono_literals;
    if (m_Work.valid() && m_Work.wait_for(0s) != std::future_status::ready)
        return false;
    try
    {
        if (m_Work.valid())
        {
            // Observe exceptions even from superseded jobs, but never publish an old result.
            auto result = m_Work.get();
            if (m_Running == m_Requested)
            {
                if (result.replacement)
                {
                    m_Document = std::move(result.replacement);
                    m_SceneFile = std::exchange(m_OpenScene, {});
                }
                if (!m_OpenSky.empty())
                    m_SkyFile = std::exchange(m_OpenSky, {});
                m_Storage = std::move(result.storage);
                m_Sky = std::move(result.sky);
                m_Frame = std::move(result.frame);
                m_Presented = m_Running;
                m_Width = m_LaunchWidth;
                m_Height = m_LaunchHeight;
                m_Dirty = false;
                return true;
            }
        }
        if (m_Queued)
            Start(settings);
    }
    catch (...)
    {
        if (m_Running == m_Requested)
        {
            const bool loading = !m_OpenScene.empty() || !m_OpenSky.empty();
            m_OpenScene.clear();
            m_OpenSky.clear();
            if (loading)
            {
                // Restore both fields together. A pending edit gets a fresh revision
                // even when the rejected document had a different revision history.
                m_Requested = m_Presented;
                if (m_Dirty && m_Document)
                    Request();
            }
            throw;
        }
    }
    return false;
}

uint64_t Preview::Pick(unsigned x, unsigned y) const
{
    if (!Pickable() || x >= m_Width || y >= m_Height)
        throw std::out_of_range("No current pixel to select");
    const auto& pixel = m_Frame.layers.at(static_cast<size_t>(y) * m_Width + x);
    return (uint64_t{pixel.objectHigh} << 32) | pixel.objectLow;
}
}
