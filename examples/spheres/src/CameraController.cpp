#include "CameraController.h"

#include "Camera.h"
#include "Peanut/Input/Input.h"

using namespace Peanut;

bool CameraController::OnUpdate(Camera& camera, float ts)
{
    constexpr float kMoveSpeed = 5.0f;
    constexpr float kMouseSensitivity = 0.002f;
    constexpr float kRotationSpeed = 0.3f;

    const glm::vec2 mousePos = Input::GetMousePosition();
    const glm::vec2 delta = (mousePos - m_LastMousePosition) * kMouseSensitivity;
    m_LastMousePosition = mousePos;

    if (!Input::IsMouseButtonDown(MouseButton::Right))
    {
        Input::SetCursorMode(CursorMode::Normal);
        return false;
    }

    Input::SetCursorMode(CursorMode::Locked);
    const glm::vec3 movement{Input::IsKeyDown(KeyCode::A)   ? -1.0f
                             : Input::IsKeyDown(KeyCode::D) ? 1.0f
                                                            : 0.0f,
                             Input::IsKeyDown(KeyCode::Q)   ? -1.0f
                             : Input::IsKeyDown(KeyCode::E) ? 1.0f
                                                            : 0.0f,
                             Input::IsKeyDown(KeyCode::W)   ? 1.0f
                             : Input::IsKeyDown(KeyCode::S) ? -1.0f
                                                            : 0.0f};
    return camera.ApplyMotion(movement * kMoveSpeed * ts, delta * kRotationSpeed);
}
