#pragma once

#include "../optix/ScenePacket.h"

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

        ProbeRay Ray(float x, float y) const;
    };

    View SelectView(const ScenePacket& scene, float aspect, uint64_t camera);
    void CameraRays(const View& view, unsigned width, unsigned height, unsigned first, std::span<ProbeRay> rays);
    void ValidateResolution(unsigned width, unsigned height);
}
