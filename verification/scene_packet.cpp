#include "../src/rtx/ScenePacket.h"

#include <iostream>
#include <stdexcept>

int main(int argc, char** argv)
{
    if (argc != 2)
        return 2;
    try
    {
        const auto scene = rt::LoadScene(argv[1]);
        const auto& mesh = scene.meshes.at(0);
        const auto& parts = scene.surfaces.at(0);
        const auto& mirror = scene.objects.at(1);
        if (scene.meshes.size() != 1 || scene.objects.size() != 2 || scene.materials.size() != 2 ||
            scene.images.size() != 2 || mesh.positions.size() != 6 || mesh.triangles.size() != 2 ||
            mesh.triangles.at(1).indices[0] != 3 || mesh.triangles.at(1).materialSlot != 1 || parts.size() != 2 ||
            parts.at(1).firstVertex != 3 || parts.at(0).normals.at(0).z != 1 ||
            parts.at(0).tangents.at(0) != rt::RGBA{1, 0, 0, 1} || parts.at(1).uvs.at(2) != rt::UV{0, 1} ||
            mirror.id != 3 || mirror.mesh != 0 || mirror.world != rt::Transform{-2, 0, 0, 5, 0, 3, 0, 2, 0, 0, 1, -2} ||
            scene.MaterialIndex(mirror, 0) != 0 || scene.MaterialIndex(mirror, 1) != 1 ||
            scene.materials.at(1).baseColor != rt::RGBA{0.25f, 0.5f, 0.75f, 1} ||
            scene.materials.at(0).textures[3].image != 1 || scene.images.at(0).pixels.at(0) != 128 ||
            scene.images.at(1).pixels.at(4) != 204)
            throw std::runtime_error("Instanced scene does not match reference");
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
    return 0;
}
