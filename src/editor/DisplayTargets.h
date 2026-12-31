#pragma once

#include <array>
#include <cstdint>

namespace studio
{
struct DisplayTargets
{
    std::array<std::uint64_t, 2> slots{};
    std::uint64_t capacity{}; // pixels per slot, zero for host-only rendering
};
}
