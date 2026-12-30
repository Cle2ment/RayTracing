#include "../src/rtx/ScenePacket.h"
#include "../src/rtx/TriangleLights.h"

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace
{
void Check(bool ok, const char* message)
{
    if (!ok)
        throw std::runtime_error(message);
}

bool Near(double a, double b, double tolerance = 1e-12)
{
    return std::abs(a - b) <= tolerance;
}

bool Near(rt::Vec3 a, rt::Vec3 b)
{
    return Near(a.x, b.x, 1e-6) && Near(a.y, b.y, 1e-6) && Near(a.z, b.z, 1e-6);
}

void CheckLights()
{
    rt::ScenePacket scene;
    scene.meshes = {{{{1, 2, 3}, {2, 2, 3}, {1, 3, 4}},
                     {{{0, 1, 2}, 1}, {{0, 1, 2}, 0}, {{0, 2, 1}, 1}, {{0, 1, 2}, 2}, {{0, 0, 0}, 0}}}};
    scene.surfaces.resize(1);
    scene.surfaces[0].resize(3);
    scene.surfaces[0][0].material = 0;
    scene.surfaces[0][1].material = 1;
    scene.materials.resize(4);
    scene.materials[0].emissive = {1, 0, 0};
    auto& masked = scene.materials[2];
    masked.emissive = {0, 1, 0};
    masked.doubleSided = 1;
    masked.alphaMode = 1;
    masked.alphaCutoff = 0.5f;
    masked.baseColor[3] = 0;
    masked.textures[2].image = 0;
    scene.images.push_back({1, 1, 8, {0, 0, 0, 255}});
    scene.materials[3].emissive = {0, 0, 1e-30f};
    const rt::Transform world{2, 0, 0, 5, 0, 3, 0, 7, 0, 0, 4, 11};
    auto mirror = world;
    mirror[0] = -2;
    scene.objects = {{42, 0, world, {}}, {3, 0, mirror, {{0, 1}, {1, 2}, {2, 3}}}, {11, 0, world, {{0, 1}}}};

    const auto lights = rt::BuildTriangleLights(scene);
    Check(lights.size() == 4, "Candidate count/overrides or degenerate triangle");
    const auto a = lights[0].a, mirrored = lights[1].a;
    Check(a.x == 7 && a.y == 13 && a.z == 23 && Near(lights[0].ab, {2, 0, 0}) && Near(lights[0].ac, {0, 3, 4}),
          "World anchor and edges");
    Check(mirrored.x == 3 && mirrored.y == 13 && mirrored.z == 23 && Near(lights[1].ab, {-2, 0, 0}) &&
              Near(lights[1].ac, {0, 3, 4}),
          "Mirrored world anchor and edges");
    Check(Near(lights[0].normal, {0, -0.8f, 0.6f}) && Near(lights[1].normal, lights[0].normal) &&
              Near(lights[2].normal, {0, 0.8f, -0.6f}),
          "World front-face normals");

    const unsigned primitives[]{1, 0, 2, 3};
    const double weights[]{5 * 0.2126, 10 * 0.7152, 10 * 0.7152, 5 * 0.0722 * 1e-30};
    const double sum = weights[0] + weights[1] + weights[2] + weights[3];
    constexpr double mix = 1.0 / 1024;
    double cdf = 0;
    for (unsigned i = 0; i < lights.size(); ++i)
    {
        const auto& light = lights[i];
        Check(light.instance == unsigned(i != 0) && light.primitive == primitives[i], "Dense key order");
        Check(Near(light.area, 5), "World-space area");
        const double pmf = (1 - mix) * weights[i] / sum + mix / 4;
        cdf += pmf;
        const double bins = light.pmf * rt::kLightBins;
        Check(bins == std::round(bins), "Discrete selector mass");
        Check(light.pmf > 0 && Near(light.pmf, pmf) && Near(light.cdf, cdf), "PMF or CDF");
    }
    Check(lights.back().cdf == 1, "CDF must end at one");
    scene.objects.erase(scene.objects.begin(), scene.objects.begin() + 2);
    Check(rt::BuildTriangleLights(scene).empty(), "No effective emissive slots");
}

void CheckBudget()
{
    rt::ScenePacket scene;
    scene.meshes = {{{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}, std::vector<rt::Triangle>(2048, {{0, 1, 2}, 0})}};
    scene.surfaces.resize(1);
    scene.surfaces[0].resize(1);
    scene.surfaces[0][0].material = 0;
    scene.materials.resize(1);
    scene.materials[0].emissive = {1, 0, 0};
    scene.objects.resize(513);
    for (std::size_t i = 0; i < scene.objects.size(); ++i)
        scene.objects[i] = {i + 1, 0, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}, {}};
    bool rejected = false;
    try
    {
        (void)rt::BuildTriangleLights(scene);
    }
    catch (const std::runtime_error& e)
    {
        rejected = std::string_view(e.what()).find("candidate budget exceeded") != std::string_view::npos;
    }
    Check(rejected, "Shared-mesh emitter candidate budget");
    scene.materials[0].emissive = {};
    Check(rt::BuildTriangleLights(scene).empty(), "Shared non-emissive mesh should not exhaust budget");
}
}

int main()
{
    try
    {
        CheckLights();
        CheckBudget();
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
    return 0;
}
