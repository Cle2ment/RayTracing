#include <catch2/catch_test_macros.hpp>

#include "BVH.h"
#include "CPUBackend.h"

TEST_CASE("BVH sorts subranges in place and discards old indices on rebuild", "[BVH]")
{
    Scene scene;
    for (int x : {5, 2, 4, 1, 3, 0})
        scene.Spheres.push_back({.Position = {static_cast<float>(x), 0.0f, 0.0f}});

    BVH bvh;
    bvh.Build(scene);
    const std::vector<int> expected{5, 3, 1, 4, 2, 0};
    REQUIRE(bvh.SphereIndices() == expected);
    REQUIRE(bvh.Nodes().size() == 7);

    // The ray only crosses the leaf containing the last sphere in scene order.
    const Ray ray{{0.0f, 0.0f, 6.0f}, {0.0f, 0.0f, -1.0f}};
    const auto [distance, index] =
        bvh.Trace(ray,
                  [&scene](const Ray& r, int i)
                  {
                      const auto& sphere = scene.Spheres[i];
                      const float t = sphere.Position.x == r.Origin.x ? r.Origin.z - sphere.Radius : -1.0f;
                      return std::pair{t, i};
                  });
    REQUIRE(index == 5);
    REQUIRE(distance == 5.5f);

    scene.Spheres.clear();
    bvh.Build(scene);
    REQUIRE(bvh.IsEmpty());
    REQUIRE(bvh.SphereIndices().empty());
}

TEST_CASE("CPU averages samples, resets and handles an empty BVH", "[CPU][BVH]")
{
    Scene scene;
    Camera camera(45.0f, 0.1f, 100.0f);
    camera.OnResize(1, 1);
    CPUBackend backend;
    backend.OnResize(1, 1);
    uint32_t pixel = 0;
    backend.Render(scene, camera, &pixel, 1, 1);
    REQUIRE(pixel == 0xff000000u);

    scene.Spheres.emplace_back();
    scene.Materials.push_back({.EmissionColor = {1.0f, 0.0f, 0.0f}, .EmissionPower = 1.0f});
    ++scene.Version;
    backend.Render(scene, camera, &pixel, 1, 1);
    REQUIRE(pixel == 0xff0000ffu);

    // Feed a black sample after red, then reset on the same black scene.
    scene.Spheres.clear();
    ++scene.Version;
    backend.Render(scene, camera, &pixel, 2, 1);
    REQUIRE(pixel == 0xff00007fu);
    backend.Render(scene, camera, &pixel, 1, 1);
    REQUIRE(pixel == 0xff000000u);
}

TEST_CASE("CPU traces mixed materials across complete packets and short row tails", "[CPU][BVH]")
{
    Camera camera(45.0f, 0.1f, 100.0f);
    CPUBackend backend;
    Scene scene;
    scene.Materials = {{.EmissionColor = {1, 0, 0}, .EmissionPower = 1},
                       {.EmissionColor = {0, 1, 0}, .EmissionPower = 1}};

    for (uint32_t width : {7u, 8u, 9u, 17u})
    {
        CAPTURE(width);
        camera.OnResize(width, 3);
        backend.OnResize(width, 3);
        const auto& directions = camera.GetRayDirections();
        scene.Spheres.clear();
        for (size_t i = 0; i < directions.size(); ++i)
        {
            if (i % 3 != 2)
                scene.Spheres.push_back({.Position = camera.GetPosition() + 4.0f * directions[i],
                                         .Radius = 0.05f,
                                         .MaterialIndex = static_cast<int>(i % 3)});
        }
        ++scene.Version;

        constexpr uint32_t kGuard = 0x12345678;
        constexpr uint32_t kColors[] = {0xff0000ff, 0xff00ff00, 0xff000000};
        std::vector<uint32_t> pixels(directions.size() + 2, kGuard);
        backend.Render(scene, camera, pixels.data() + 1, 1, 1);
        REQUIRE(pixels.front() == kGuard);
        REQUIRE(pixels.back() == kGuard);
        for (size_t i = 0; i < directions.size(); ++i)
            REQUIRE(pixels[i + 1] == kColors[i % 3]);
    }
}

TEST_CASE("CPU rebuilds the BVH and materials when scenes share a revision", "[CPU][BVH]")
{
    Camera camera(45.0f, 0.1f, 100.0f);
    camera.OnResize(1, 1);
    CPUBackend backend;
    backend.OnResize(1, 1);

    Scene empty;
    Scene red;
    red.Spheres.emplace_back();
    red.Materials.push_back({.EmissionColor = {1, 0, 0}, .EmissionPower = 1});
    Scene green = red;
    green.Materials[0].EmissionColor = {0, 1, 0};
    uint32_t pixel = 0;
    for (uint32_t version : {UINT32_MAX, 0u})
    {
        empty.Version = red.Version = green.Version = version;
        backend.Render(red, camera, &pixel, 1, 1);
        REQUIRE(pixel == 0xff0000ffu);
        backend.Render(empty, camera, &pixel, 1, 1);
        REQUIRE(pixel == 0xff000000u);
        backend.Render(red, camera, &pixel, 1, 1);
        REQUIRE(pixel == 0xff0000ffu);
        backend.Render(green, camera, &pixel, 1, 1);
        REQUIRE(pixel == 0xff00ff00u);
    }
}
