#pragma once

#include "../optix/SceneBounds.h"

#include <glm/vec3.hpp>

#include <cstdint>
#include <span>

namespace rt
{
    struct View
    {
        glm::vec3 origin{}, right{1, 0, 0}, up{0, 1, 0}, forward{0, 0, -1};
        float halfWidth{}, halfHeight{}, nearClip{}, farClip{};
        bool orthographic = true;
        glm::vec3 pivot{}; // Center of the automatic orbit view.

        ProbeRay Ray(float x, float y) const;
    };

    View FrameView(const Bounds& box, float aspect);
    void RebaseScene(ScenePacket& scene, glm::vec3 anchor);
    View SelectView(const ScenePacket& scene, float aspect, uint64_t camera);
    View PathView(ScenePacket& scene, float aspect, uint64_t camera);
    void CameraRays(const View& view, unsigned width, unsigned height, unsigned first, std::span<ProbeRay> rays);
    void ValidateResolution(unsigned width, unsigned height);
}
