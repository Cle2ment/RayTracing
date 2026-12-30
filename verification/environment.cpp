#include "../src/rtx/EnvironmentMap.h"
#include "../src/rtx/Rgbe.h"

#if defined(PN_RGBE_ISPC)
#include <Windows.h>
#endif

#include <array>
#include <cmath>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

static void CheckRows()
{
#if defined(PN_RGBE_ISPC)
    if (!IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE))
        throw std::runtime_error("ISPC verification requires AVX2; production would use scalar RGBE");
    constexpr auto backend = "ispc";
#elif defined(PN_RGBE_ZIG)
    constexpr auto backend = "zig";
#else
    constexpr auto backend = "cpp";
#endif
    for (unsigned width : {8u, 9u, 15u, 257u, 16384u})
    {
        std::vector<unsigned char> row(4 * width);
        const rt::EnvironmentTexel sentinel{{-1, -2, -3}, 4, 5, 6};
        std::vector<rt::EnvironmentTexel> output(width + 2, sentinel);
        for (unsigned x = 0; x < width; ++x)
        {
            row[x] = static_cast<unsigned char>(255 - x);
            row[width + x] = static_cast<unsigned char>(x * 17);
            row[2 * width + x] = 255;
            row[3 * width + x] = static_cast<unsigned char>(x);
        }
        rt::detail::DecodeRgbeRow(row.data(), width, output.data() + 1);
        for (unsigned i = 0; i < output.size(); ++i)
        {
            const auto& t = output[i];
            if (t.pdf != 4 || t.threshold != 5 || t.alias != 6)
                throw std::runtime_error("RGBE overwrote sampling fields");
            const auto c = t.radiance;
            if (i == 0 || i == width + 1)
            {
                if (c.x != -1 || c.y != -2 || c.z != -3)
                    throw std::runtime_error("RGBE wrote outside scanline");
                continue;
            }
            const auto x = i - 1;
            const int e = row[3 * width + x];
            const auto expected = [e](unsigned char v) { return e ? float(std::ldexp(double(v), e - 136)) : 0.f; };
            if (c.x != expected(row[x]) || c.y != expected(row[width + x]) || c.z != expected(row[2 * width + x]))
                throw std::runtime_error("RGBE scanline mismatch at width " + std::to_string(width) + ", pixel " +
                                         std::to_string(x));
        }
    }
    std::cout << "RGBE " << backend << ": all exponents, SIMD tails and output guards passed\n";
}

int main(int argc, char** argv)
{
    if (argc != 2)
        return 2;
    try
    {
        CheckRows();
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
