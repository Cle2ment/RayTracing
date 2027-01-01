#include "CameraController.h"

#include "Camera.h"
#include "Peanut/Input/Input.h"

#include <WindowUI.h>

using namespace Peanut;

bool CameraController::OnUpdate(Camera& camera, float ts, const peanut_ui::Input& input, bool viewportHovered)
{
    constexpr float kMoveSpeed = 5.0f;
    constexpr float kMouseSensitivity = 0.002f;
    constexpr float kRotationSpeed = 0.3f;

    if (!input.focused || !input.right || input.right_released)
    {
        CancelCapture();
        return false;
    }

    if (!m_Captured)
    {
        // A button held while entering the viewport (or regaining focus) must not start a drag.
        if (!input.right_pressed || !viewportHovered || input.left)
            return false;

        Input::SetCursorMode(CursorMode::Locked);
        m_LastMousePosition = Input::GetMousePosition();
        m_Captured = true;
    }

    const glm::vec2 mousePos = Input::GetMousePosition();
    const glm::vec2 delta = (mousePos - m_LastMousePosition) * kMouseSensitivity;
    m_LastMousePosition = mousePos;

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

void CameraController::CancelCapture()
{
    if (!m_Captured)
        return;

    Input::SetCursorMode(CursorMode::Normal);
    m_Captured = false;
}
