#include "../src/rtx/Rgbe.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <vector>

namespace
{
using rt::EnvironmentTexel;

using Words = std::array<std::uint32_t, 6>;

bool CheckMutation(unsigned width, unsigned source)
{
    // Start at RGB = (1,1,1). Changing one mantissa from 1 to 2 or one exponent
    // from 136 to 137 makes exactly the affected components equal to 2.
    std::vector<std::uint8_t> row(4 * width, 136);
    std::fill_n(row.begin(), 3 * width, 1);
    ++row[source];
    const EnvironmentTexel sentinel{{-1, -2, -3}, 3, 0.5f, 7};
    const auto guard = std::bit_cast<Words>(sentinel);
    const auto baseline = std::bit_cast<Words>(EnvironmentTexel{{1, 1, 1}, 3, 0.5f, 7});
    std::vector<EnvironmentTexel> texels(width + 2, sentinel);
    rt::detail::DecodeRgbeRow(row.data(), width, texels.data() + 1);
    if (std::bit_cast<Words>(texels.front()) != guard || std::bit_cast<Words>(texels.back()) != guard)
        return false;

    const char* separator = "";
    for (unsigned x = 0; x < width; ++x)
    {
        const auto words = std::bit_cast<Words>(texels[x + 1]);
        for (std::size_t slot = 0; slot < words.size(); ++slot)
        {
            if (words[slot] == baseline[slot])
                continue;
            if (words[slot] != std::bit_cast<std::uint32_t>(2.0f))
                return false;
            std::cout << separator << x * sizeof(EnvironmentTexel) + slot * sizeof(std::uint32_t);
            separator = " ";
        }
    }
    std::cout << '\n';
    return true;
}
}

int main()
{
    unsigned width, source;
    while (std::cin >> width >> source)
    {
        if (width < 8 || width > 16384 || source >= 4 * width || !CheckMutation(width, source))
        {
            std::cerr << "RGBE mutation failed at width " << width << ", source byte " << source << '\n';
            return 1;
        }
    }
    return std::cin.eof() ? 0 : 1;
}
