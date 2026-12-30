#include <catch2/catch_test_macros.hpp>
#include <algorithm>

#include "CPUBackend.h"
#include "DefaultScene.h"

TEST_CASE("Ray directions change on rotation and resize, not translation", "[Camera]")
{
    Camera camera(45.0f, 0.1f, 100.0f);
    camera.OnResize(5, 3);
    const auto directions = camera.GetRayDirections();
    const auto version = camera.GetRayDirectionsVersion();
    REQUIRE(version != 0);
    REQUIRE(directions.size() == 15);
    REQUIRE(glm::distance(directions[7], camera.GetDirection()) < 1e-5f);

    camera.OnResize(5, 3);
    REQUIRE_FALSE(camera.ApplyMotion({}, {}));
    REQUIRE(camera.ApplyMotion({1.0f, 0.0f, 2.0f}, {}));
    REQUIRE(camera.GetPosition() == glm::vec3(1.0f, 0.0f, 4.0f));
    REQUIRE(camera.GetRayDirectionsVersion() == version);
    REQUIRE(camera.GetRayDirections() == directions);

    REQUIRE(camera.ApplyMotion({}, {0.2f, 0.1f}));
    const auto rotated = camera.GetRayDirectionsVersion();
    REQUIRE(rotated != version);
    REQUIRE(camera.GetRayDirections() != directions);
    REQUIRE(glm::distance(camera.GetRayDirections()[7], camera.GetDirection()) < 1e-5f);

    camera.OnResize(3, 5);
    REQUIRE(camera.GetRayDirectionsVersion() != rotated);
}

TEST_CASE("CPU frame reset refreshes cached camera and scene data", "[Camera][CPU]")
{
    Scene scene = CreateDefaultScene();
    Camera camera(45.0f, 0.1f, 100.0f);
    camera.OnResize(48, 32);
    CPUBackend backend;
    backend.OnResize(48, 32);
    std::vector<uint32_t> initial(48 * 32), pixels(initial.size());
    backend.Render(scene, camera, initial.data(), 1, 2);
    camera.ApplyMotion({1.0f, 0.0f, 0.0f}, {});
    backend.Render(scene, camera, pixels.data(), 1, 2);
    REQUIRE(pixels != initial);
    camera.ApplyMotion({-1.0f, 0.0f, 0.0f}, {});
    backend.Render(scene, camera, pixels.data(), 1, 2);
    REQUIRE(pixels == initial);

    Camera other(70.0f, 0.1f, 100.0f);
    other.OnResize(48, 32);
    REQUIRE(other.GetRayDirectionsVersion() != camera.GetRayDirectionsVersion());
    backend.Render(scene, other, pixels.data(), 1, 2);
    REQUIRE(pixels != initial);
    backend.Render(scene, camera, pixels.data(), 1, 2);
    REQUIRE(pixels == initial);

    scene.Materials[2].EmissionPower = 0.0f;
    ++scene.Version;
    backend.Render(scene, camera, pixels.data(), 1, 2);
    REQUIRE(pixels != initial);
    REQUIRE(std::ranges::all_of(pixels, [](uint32_t pixel) { return pixel == 0xff000000u; }));
}
