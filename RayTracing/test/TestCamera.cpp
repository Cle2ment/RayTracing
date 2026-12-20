#include <catch_amalgamated.hpp>

#include "Camera.h"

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
	REQUIRE(camera.ApplyMotion({ 1.0f, 0.0f, 2.0f }, {}));
	REQUIRE(camera.GetPosition() == glm::vec3(1.0f, 0.0f, 4.0f));
	REQUIRE(camera.GetRayDirectionsVersion() == version);
	REQUIRE(camera.GetRayDirections() == directions);

	REQUIRE(camera.ApplyMotion({}, { 0.2f, 0.1f }));
	const auto rotated = camera.GetRayDirectionsVersion();
	REQUIRE(rotated != version);
	REQUIRE(camera.GetRayDirections() != directions);
	REQUIRE(glm::distance(camera.GetRayDirections()[7], camera.GetDirection()) < 1e-5f);

	camera.OnResize(3, 5);
	REQUIRE(camera.GetRayDirectionsVersion() != rotated);
}
