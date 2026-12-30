#pragma once

#include "Scene.h"

[[nodiscard]] inline Scene CreateDefaultScene()
{
    const glm::vec3 orange{0.8f, 0.5f, 0.2f};

    return Scene{
        .Spheres =
            {
                {.Radius = 1.0f},
                {.Position = {2.0f, 0.0f, 0.0f}, .Radius = 1.0f, .MaterialIndex = 2},
                {.Position = {0.0f, -101.0f, 0.0f}, .Radius = 100.0f, .MaterialIndex = 1},
            },
        .Materials =
            {
                {.Albedo = {1.0f, 0.0f, 1.0f}, .Roughness = 0.2f},
                {.Albedo = {0.2f, 0.3f, 1.0f}, .Roughness = 0.1f},
                {.Albedo = orange, .Roughness = 0.1f, .EmissionColor = orange, .EmissionPower = 2.0f},
            },
        .Version = 1, // Trigger the initial GPU upload.
    };
}
