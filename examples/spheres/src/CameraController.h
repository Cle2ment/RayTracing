#pragma once

#include <glm/vec2.hpp>

class Camera;

namespace peanut_ui
{
struct Input;
}

class CameraController
{
public:
    bool OnUpdate(Camera& camera, float ts, const peanut_ui::Input& input, bool viewportHovered);
    void CancelCapture();

private:
    glm::vec2 m_LastMousePosition{0.0f};
    bool m_Captured = false;
};
