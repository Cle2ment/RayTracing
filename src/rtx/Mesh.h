#pragma once

#include "Probe.h"

#include <vector>

namespace rt
{
struct Mesh
{
    std::vector<Vec3> positions;
    std::vector<Triangle> triangles;
};
}
