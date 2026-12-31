#include "../src/rtx/EnvironmentMap.h"
#include "../src/rtx/Rgbe.h"

#include <array>
#include <bit>
#include <cmath>
#include <exception>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

static void CheckRow(const std::vector<std::uint8_t>& row)
{
    const auto width = static_cast<std::uint32_t>(row.size() / 4);
    const rt::EnvironmentTexel sentinel{{-1, -2, -3}, -0.f, 5, 0xfedcba98};
    std::vector<rt::EnvironmentTexel> output(width + 2, sentinel);
    // Hand a valid pointer to every backend even when the row is empty.
    const std::uint8_t empty = 0;
    rt::detail::DecodeRgbeRow(width ? row.data() : &empty, width, output.data() + 1);
#if defined(PN_RGBE_ASM)
    for (auto limit : {rt::detail::RgbeLimit::Scalar, rt::detail::RgbeLimit::Avx2})
    {
        std::vector<rt::EnvironmentTexel> limited(width + 2, sentinel);
        rt::detail::DecodeRgbeRowLimited(width ? row.data() : &empty, width, limited.data() + 1, limit);
        for (unsigned i = 0; i < output.size(); ++i)
        {
            using Words = std::array<std::uint32_t, 6>;
            if (std::bit_cast<Words>(output[i]) != std::bit_cast<Words>(limited[i]))
                throw std::runtime_error("RGBE fallback mismatch");
        }
    }
#endif
    const auto bits = [](float v) { return std::bit_cast<std::uint32_t>(v); };
    for (unsigned i = 0; i < output.size(); ++i)
    {
        const auto& t = output[i];
        if (bits(t.pdf) != bits(sentinel.pdf) || bits(t.threshold) != bits(sentinel.threshold) ||
            t.alias != sentinel.alias)
            throw std::runtime_error("RGBE overwrote sampling fields");
        const auto c = t.radiance;
        if (i == 0 || i == width + 1)
        {
            if (c.x != sentinel.radiance.x || c.y != sentinel.radiance.y || c.z != sentinel.radiance.z)
                throw std::runtime_error("RGBE wrote outside scanline");
            continue;
        }
        const auto x = i - 1;
        const int e = row[3 * width + x];
        const auto expected = [e, bits](std::uint8_t v)
        { return bits(e ? float(std::ldexp(double(v), e - 136)) : 0.f); };
        if (bits(c.x) != expected(row[x]) || bits(c.y) != expected(row[width + x]) ||
            bits(c.z) != expected(row[2 * width + x]))
            throw std::runtime_error("RGBE scanline mismatch at width " + std::to_string(width) + ", pixel " +
                                     std::to_string(x));
    }
}

static void CheckRows()
{
    // Exhaust every (mantissa, exponent) pair in each channel against the scalar C++ oracle.
    std::vector<std::uint8_t> row(4 * 256);
    for (unsigned e = 0; e < 256; ++e)
    {
        for (unsigned x = 0; x < 256; ++x)
        {
            row[x] = static_cast<std::uint8_t>(x);
            row[256 + x] = static_cast<std::uint8_t>(255 - x);
            row[512 + x] = static_cast<std::uint8_t>(x * 17);
            row[768 + x] = static_cast<std::uint8_t>(e);
        }
        CheckRow(row);
    }

    std::mt19937 random(0x504e5247);
    const auto checkWidth = [&](unsigned width)
    {
        row.resize(4 * width);
        for (auto& byte : row)
            byte = static_cast<std::uint8_t>(random());
        CheckRow(row);
    };
    for (unsigned width = 0; width <= 65; ++width)
        checkWidth(width);
    for (unsigned width : {127u, 128u, 129u, 255u, 257u, 16383u, 16384u})
        checkWidth(width);
    for (unsigned i = 0; i < 64; ++i)
        checkWidth(66 + static_cast<unsigned>(random()) % (16384 - 65));
    std::cout << "RGBE " << rt::detail::RgbeBackend()
              << ": all mantissa/exponent pairs, random widths and output guards passed\n";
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
