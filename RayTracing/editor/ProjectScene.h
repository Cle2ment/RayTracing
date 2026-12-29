#pragma once

#include "Project.h"
#include "../tools/View.h"

namespace studio
{
    struct Changes
    {
        bool instances{}, materials{}, lights{};
    };

    // Retain the import framing unless a copy operation established a new
    // composition. Transform edits do not move the camera.
    class ProjectScene
    {
    public:
        ProjectScene(rt::ScenePacket source, const std::array<float, 3>& anchor);
        struct Prepared
        {
            rt::View view;
            Changes dirty;
        };
        Prepared Prepare(const ProjectSettings& settings, SceneEdits edits, const FrameBounds& framing);
        const rt::ScenePacket& Packet() const { return m_Packet; }
        std::uint64_t Camera() const { return m_Camera; }

    private:
        rt::ScenePacket m_Packet;
        glm::vec3 m_HomeAnchor{};
        std::uint64_t m_Camera{};
    };
}
