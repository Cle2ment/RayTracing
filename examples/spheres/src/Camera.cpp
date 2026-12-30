#include "Camera.h"

#include <atomic>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

namespace
{
constexpr glm::vec3 kUpDirection{0.0f, 1.0f, 0.0f};
}

Camera::Camera(const float verticalFOV, const float nearClip, const float farClip)
    : m_VerticalFOV(verticalFOV), m_NearClip(nearClip), m_FarClip(farClip)
{
    m_ForwardDirection = glm::vec3(0, 0, -1);
    m_Position = glm::vec3(0, 0, 6);
    RecalculateView();
}

bool Camera::ApplyMotion(glm::vec3 movement, glm::vec2 rotation)
{
    const bool rotated = rotation != glm::vec2(0.0f);
    if (!rotated && movement == glm::vec3(0.0f))
        return false;

    const glm::vec3 right = glm::cross(m_ForwardDirection, kUpDirection);
    m_Position += m_ForwardDirection * movement.z;
    m_Position += right * movement.x;
    m_Position += kUpDirection * movement.y;

    if (rotated)
    {
        const auto pitch = glm::angleAxis(-rotation.y, right);
        const auto yaw = glm::angleAxis(-rotation.x, kUpDirection);
        m_ForwardDirection = glm::normalize(pitch * yaw) * m_ForwardDirection;
    }

    RecalculateView();
    // Directions have w = 0: translating the camera only changes the ray origin.
    if (rotated)
        RecalculateRayDirections();
    return true;
}

void Camera::OnResize(const uint32_t width, const uint32_t height)
{
    if (width == m_ViewportWidth && height == m_ViewportHeight)
        return;

    m_ViewportWidth = width;
    m_ViewportHeight = height;

    RecalculateProjection();
    RecalculateRayDirections();
}

void Camera::RecalculateProjection()
{
    m_Projection = glm::perspectiveFov(glm::radians(m_VerticalFOV), static_cast<float>(m_ViewportWidth),
                                       static_cast<float>(m_ViewportHeight), m_NearClip, m_FarClip);
    m_InverseProjection = glm::inverse(m_Projection);
}

void Camera::RecalculateView()
{
    m_View = glm::lookAt(m_Position, m_Position + m_ForwardDirection, kUpDirection);

    m_InverseView = glm::inverse(m_View);
}

void Camera::RecalculateRayDirections()
{
    m_RayDirections.resize(static_cast<size_t>(m_ViewportWidth) * static_cast<size_t>(m_ViewportHeight));

    for (uint32_t y = 0; y < m_ViewportHeight; y++)
    {
        for (uint32_t x = 0; x < m_ViewportWidth; x++)
        {
            glm::vec2 coordinate = {(static_cast<float>(x) + 0.5f) / static_cast<float>(m_ViewportWidth),
                                    (static_cast<float>(y) + 0.5f) / static_cast<float>(m_ViewportHeight)};
            coordinate = coordinate * 2.0f - 1.0f; // -1 -> 1

            glm::vec4 target = m_InverseProjection * glm::vec4(coordinate.x, coordinate.y, 1, 1);
            const auto rayDirection =
                glm::vec3(m_InverseView * glm::vec4(glm::normalize(glm::vec3(target) / target.w), 0));
            // World space

            m_RayDirections[x + y * m_ViewportWidth] = rayDirection;
        }
    }

    // Versions must also distinguish different cameras rendered by the same backend.
    static std::atomic<uint64_t> nextVersion{1};
    m_RayDirectionsVersion = nextVersion.fetch_add(1, std::memory_order_relaxed);
}
