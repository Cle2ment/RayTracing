#include "../src/rtx/EnvironmentMap.h"

#include <array>
#include <cmath>
#include <exception>
#include <iostream>
#include <stdexcept>

int main(int argc, char** argv)
{
    if (argc != 2)
        return 2;
    try
    {
        const auto map = rt::LoadEnvironment(argv[1]);
        if (map.width != 8 || map.height != 4 || map.texels.size() != 32)
            throw std::runtime_error("Expected an 8x4 single-bright-texel environment");

        // Reconstruct the exact probability of every outcome from the two
        // branches of every alias column, independently of the stored PDF.
        std::array<double, 32> mass{};
        for (unsigned i = 0; i < mass.size(); ++i)
        {
            const auto& cell = map.texels[i];
            const double keep = cell.threshold;
            if (!(keep >= 0 && keep <= 1) || cell.alias >= mass.size())
                throw std::runtime_error("Invalid alias column");
            mass[i] += keep / mass.size();
            mass[cell.alias] += (1 - keep) / mass.size();
        }

        // The HDR fixture has one bright texel at (2,1); the equatorial row boundaries
        // have cosines +/-sqrt(1/2) and the poles are +/-1.
        const double pi = std::acos(-1.0);
        const double equator = std::sqrt(0.5) * pi / 4;
        const double pole = pi / 4 - equator;
        const double bright = 0.2126 * 8 + 0.7152 * 4 + 0.0722 * 2;
        const double integral = pi + (bright - 0.25) * equator;
        for (unsigned i = 0; i < mass.size(); ++i)
        {
            const auto& cell = map.texels[i];
            const auto c = cell.radiance;
            const bool hot = i == 10;
            if (c.x != (hot ? 8 : 0.25) || c.y != (hot ? 4 : 0.25) || c.z != (hot ? 2 : 0.25))
                throw std::runtime_error("Incorrect RGBE decode or orientation");
            const double area = i < 8 || i >= 24 ? pole : equator;
            const double pdf = (1023 * (hot ? bright : 0.25) / integral + 1 / (4 * pi)) / 1024;
            if (!(std::abs(cell.pdf - pdf) < 1e-7 && std::abs(mass[i] - pdf * area) < 1e-7))
                throw std::runtime_error("Alias probabilities or solid-angle density disagree");
        }
        std::cout << "HDR bright texel: 32 radiances, solid-angle PDFs and alias masses passed\n";
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
