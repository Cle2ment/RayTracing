#include "../src/rtx/ScenePacket.h"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace
{
int Twice(float value)
{
    const double scaled = 2.0 * value;
    if (!std::isfinite(scaled) || scaled != std::trunc(scaled) || scaled < std::numeric_limits<int>::min() ||
        scaled > std::numeric_limits<int>::max())
        throw std::runtime_error("Expected an exact half-integer translation");
    return static_cast<int>(scaled);
}
}

int main(int argc, char** argv)
{
    if (argc != 2)
        return 2;
    try
    {
        const auto scene = rt::LoadScene(argv[1]);
        std::cout << scene.objects.size() << ' ' << scene.meshes.size() << ' ' << scene.materials.size() << '\n';
        for (const auto& object : scene.objects)
            std::cout << object.id << ' ' << object.mesh << ' ' << scene.MaterialIndex(object, 0) << ' '
                      << Twice(object.world[3]) << ' ' << Twice(object.world[7]) << ' ' << Twice(object.world[11])
                      << '\n';
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
    return 0;
}
