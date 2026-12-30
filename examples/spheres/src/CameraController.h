#pragma once

#include <glm/vec2.hpp>

class Camera;

class CameraController
{
public:
    bool OnUpdate(Camera& camera, float ts);

private:
    glm::vec2 m_LastMousePosition{0.0f};
};
