#pragma once

#include "ScenePacket.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace rt
{
    // The snapshot renderer and Studio must frame identical float transforms
    // in the same order. Keep these operations independent of GPU and GUI code.
    struct Bounds
    {
        static constexpr float kLimit = std::numeric_limits<float>::max();
        std::array<float, 3> low{kLimit, kLimit, kLimit}, high{-kLimit, -kLimit, -kLimit};
        bool operator==(const Bounds&) const = default;

        void Include(const Bounds& other)
        {
            for (unsigned i = 0; i < 3; ++i)
            {
                low[i] = std::min(low[i], other.low[i]);
                high[i] = std::max(high[i], other.high[i]);
            }
        }
    };

    inline Bounds MeshBounds(const Mesh& mesh)
    {
        Bounds box;
        for (const auto& [x, y, z] : mesh.positions)
        {
            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
                throw std::invalid_argument("Non-finite mesh position");
            box.Include({{x, y, z}, {x, y, z}});
        }
        return box;
    }

    // The extrema of the eight transformed corners along one axis. The
    // translation is rebased first to retain small extents in distant scenes.
    inline std::pair<float, float> WorldInterval(const Bounds& local, const Transform& world,
                                                unsigned row, float anchor)
    {
        float low = world[4 * row + 3] - anchor, high = low;
        for (unsigned column = 0; column < 3; ++column)
        {
            const float coefficient = world[4 * row + column];
            const float a = coefficient * local.low[column];
            const float b = coefficient * local.high[column];
            low += std::min(a, b);
            high += std::max(a, b);
        }
        return {low, high};
    }

    inline Bounds WorldBounds(const Bounds& local, const Transform& world,
                              const std::array<float, 3>& anchor = {})
    {
        Bounds box;
        for (unsigned row = 0; row < 3; ++row)
        {
            const auto [low, high] = WorldInterval(local, world, row, anchor[row]);
            if (!std::isfinite(low) || !std::isfinite(high))
                throw std::out_of_range("Non-finite world bounds");
            box.low[row] = low;
            box.high[row] = high;
        }
        return box;
    }
}
