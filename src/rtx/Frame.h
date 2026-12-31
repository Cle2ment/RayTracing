#pragma once

#include "Film.h"

#include <cstdint>
#include <vector>

namespace rt
{
struct Frame
{
    std::vector<Vec3> beauty;
    std::vector<FilmAov> layers;
    std::uint64_t deviceOutput{}; // Borrowed; the caller owns the linear slot.
};
}
