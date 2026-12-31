#include "EnvironmentMap.h"
#include "Rgbe.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <memory>
#include <numbers>
#include <stdexcept>
#include <string>
#include <string_view>

#if defined(PN_RGBE_ASM)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace rt
{
namespace
{
constexpr unsigned kMaxSide = 16384;
constexpr std::size_t kMaxTexels = 16777216;
constexpr auto kMaxFileBytes = 256ull << 20;
constexpr unsigned kMaxHeaderBytes = 64u << 10;
constexpr unsigned kMaxLineBytes = 4096;

void Require(bool valid, const char* error)
{
    if (!valid)
        throw std::runtime_error(error);
}

class Reader
{
    std::ifstream stream;
    std::uintmax_t remaining;
    unsigned headerBytes = 0;

public:
    explicit Reader(const std::filesystem::path& path) : remaining(std::filesystem::file_size(path))
    {
        Require(remaining <= kMaxFileBytes, "Oversized RGBE file");
        stream.open(path, std::ios::binary);
        Require(bool(stream), "Cannot open RGBE file");
    }

    auto Remaining() const { return remaining; }

    void Read(unsigned char* dst, std::size_t bytes)
    {
        Require(bytes <= remaining &&
                    bool(stream.read(reinterpret_cast<char*>(dst), static_cast<std::streamsize>(bytes))),
                "Truncated or unreadable RGBE file");
        remaining -= bytes;
    }

    std::string Line()
    {
        std::string line;
        for (;;)
        {
            Require(headerBytes < kMaxHeaderBytes, "RGBE header too large");
            ++headerBytes;
            unsigned char c;
            Read(&c, 1);
            if (c == '\n')
                break;
            Require(line.size() < kMaxLineBytes, "RGBE header line too long");
            line.push_back(static_cast<char>(c));
        }
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        Require(std::none_of(line.begin(), line.end(), [](unsigned char c) { return c < ' ' && c != '\t'; }),
                "Invalid control character in RGBE header");
        return line;
    }

    void Finish()
    {
        Require(remaining == 0 && stream.peek() == std::char_traits<char>::eof() && !stream.bad(),
                "Trailing or unreadable RGBE data");
    }
};

std::string_view Trim(std::string_view text)
{
    const auto first = text.find_first_not_of(" \t");
    if (first == std::string_view::npos)
        return {};
    return text.substr(first, text.find_last_not_of(" \t") - first + 1);
}

std::string_view Token(std::string_view& text)
{
    text = Trim(text);
    const auto end = text.find_first_of(" \t");
    const auto token = text.substr(0, end);
    text.remove_prefix(token.size());
    return token;
}

unsigned Dimension(std::string_view token)
{
    Require(!token.empty(), "Missing RGBE dimension");
    unsigned value = 0;
    const auto end = token.data() + token.size();
    const auto result = std::from_chars(token.data(), end, value);
    Require(result.ec == std::errc{} && result.ptr == end && value > 0 && value <= kMaxSide, "Invalid RGBE dimension");
    return value;
}

EnvironmentMap ReadHeader(Reader& in)
{
    auto line = in.Line();
    Require(line == "#?RADIANCE" || line == "#?RGBE", "Invalid RGBE signature");
    bool format = false;
    for (;;)
    {
        line = in.Line();
        const auto text = Trim(line);
        if (text.empty())
            break;
        if (text.starts_with("FORMAT="))
        {
            Require(!format && Trim(text.substr(7)) == "32-bit_rle_rgbe", "Unsupported RGBE format");
            format = true;
        }
    }
    Require(format, "Missing RGBE format");

    do
        line = in.Line();
    while (Trim(line).starts_with('#'));
    auto resolution = Trim(line);
    Require(Token(resolution) == "-Y", "Expected RGBE orientation -Y H +X W");
    const auto height = Dimension(Token(resolution));
    Require(Token(resolution) == "+X", "Expected RGBE orientation -Y H +X W");
    const auto width = Dimension(Token(resolution));
    Require(Trim(resolution).empty(), "Unexpected RGBE resolution fields");
    Require(std::size_t(width) * height <= kMaxTexels, "Too many RGBE texels");
    return {width, height, {}};
}

using RGBE = std::array<unsigned char, 4>;

bool RleMarker(const RGBE& pixel)
{
    return pixel[0] == 2 && pixel[1] == 2 && pixel[2] < 128;
}

Vec3 Decode(const RGBE& pixel)
{
    if (!pixel[3])
        return {};
    const double scale = std::ldexp(1.0, int(pixel[3]) - 136);
    return {float(pixel[0] * scale), float(pixel[1] * scale), float(pixel[2] * scale)};
}

void ReadChannel(Reader& in, unsigned char* channel, unsigned width)
{
    for (unsigned x = 0; x < width;)
    {
        std::array<unsigned char, 2> packet;
        in.Read(packet.data(), packet.size());
        const bool run = packet[0] > 128;
        const unsigned count = run ? packet[0] - 128 : packet[0];
        Require(count && count <= width - x, "Invalid RGBE RLE packet length");
        if (run)
            std::fill_n(channel + x, count, packet[1]);
        else
        {
            channel[x] = packet[1];
            if (count > 1)
                in.Read(channel + x + 1, count - 1);
        }
        x += count;
    }
}

void ReadPixels(Reader& in, EnvironmentMap& map)
{
    const auto width = map.width, height = map.height;
    const auto count = std::size_t(width) * height;
    RGBE prefix;
    in.Read(prefix.data(), prefix.size());
    const bool rle = width >= 8 && RleMarker(prefix);
    if (rle)
    {
        Require(unsigned(prefix[2]) * 256 + prefix[3] == width, "RGBE RLE width mismatch");
        // Even an all-run scanline needs its marker and at least one packet per channel.
        Require(in.Remaining() >= 12ull * height - 4, "Truncated RGBE RLE data");
    }
    else
        Require(in.Remaining() == 4 * (count - 1), "RGBE flat data size mismatch");

    map.texels.resize(count);
    std::vector<unsigned char> row(std::size_t(4) * width);
    for (unsigned y = 0; y < height; ++y)
    {
        auto* dst = map.texels.data() + std::size_t(y) * width;
        if (rle)
        {
            if (y)
                in.Read(prefix.data(), prefix.size());
            Require(RleMarker(prefix) && unsigned(prefix[2]) * 256 + prefix[3] == width,
                    "Invalid RGBE RLE scanline marker or width");
            for (unsigned c = 0; c < 4; ++c)
                ReadChannel(in, row.data() + c * width, width);
            detail::DecodeRgbeRow(row.data(), width, dst);
        }
        else
        {
            const unsigned start = y == 0 ? 4 : 0;
            if (start)
                std::copy(prefix.begin(), prefix.end(), row.begin());
            if (row.size() > start)
                in.Read(row.data() + start, row.size() - start);
            for (unsigned x = 0; x < width; ++x)
            {
                const auto* p = row.data() + 4 * x;
                Require(!(p[0] == 1 && p[1] == 1 && p[2] == 1), "Unsupported old RGBE repeat marker");
                dst[x].radiance = Decode({p[0], p[1], p[2], p[3]});
            }
        }
    }
    in.Finish();
}

double Luminance(Vec3 rgb)
{
    return 0.2126 * rgb.x + 0.7152 * rgb.y + 0.0722 * rgb.z;
}

void BuildAlias(EnvironmentMap& map)
{
    constexpr double pi = std::numbers::pi_v<double>;
    constexpr double uniformPdf = 1.0 / (4 * pi);
    constexpr double mix = 1.0 / 1024;
    const double deltaPhi = 2 * pi / map.width;
    const double deltaTheta = pi / map.height;
    const unsigned count = static_cast<unsigned>(map.texels.size());
    // Cache luminance in the buffer that will later hold the scaled probabilities.
    auto scaled = std::make_unique_for_overwrite<double[]>(count);
    std::vector<double> solidAngles(map.height);
    double total = 0, cosTheta = 1;
    for (unsigned y = 0, start = 0; y < map.height; ++y, start += map.width)
    {
        const double cosNext = y + 1 == map.height ? -1.0 : std::cos((y + 1) * deltaTheta);
        const double area = deltaPhi * (cosTheta - cosNext);
        solidAngles[y] = area;
        cosTheta = cosNext;
        double luminance = 0;
        for (unsigned x = 0; x < map.width; ++x)
        {
            const double value = Luminance(map.texels[start + x].radiance);
            scaled[start + x] = value;
            luminance += value;
        }
        total += luminance * area;
    }

    // While a texel is queued, reuse its alias field as the next index.
    unsigned small = count, large = count;
    const auto push = [&](unsigned& head, unsigned i)
    {
        map.texels[i].alias = head;
        head = i;
    };
    const auto pop = [&](unsigned& head)
    {
        const auto i = head;
        head = map.texels[i].alias;
        return i;
    };
    for (unsigned y = 0, start = 0; y < map.height; ++y, start += map.width)
    {
        const double area = solidAngles[y];
        const unsigned end = start + map.width;
        for (unsigned i = start; i < end; ++i)
        {
            // Mix densities first; multiplying by the texel's solid angle gives its mass.
            const double density = total > 0 ? (1 - mix) * scaled[i] / total + mix * uniformPdf : uniformPdf;
            map.texels[i].pdf = static_cast<float>(density);
            scaled[i] = density * area * count;
            push(scaled[i] < 1 ? small : large, i);
        }
    }
    while (small != count && large != count)
    {
        const auto s = pop(small), l = pop(large);
        map.texels[s].threshold = static_cast<float>(scaled[s]);
        map.texels[s].alias = l;
        scaled[l] -= 1 - scaled[s];
        push(scaled[l] < 1 ? small : large, l);
    }
    for (auto head : {small, large})
        while (head != count)
        {
            const auto i = pop(head);
            map.texels[i].threshold = 1;
            map.texels[i].alias = i;
        }
}
}

#if defined(PN_RGBE_ASM)
namespace
{
extern "C" void peanut_rgbe_avx2(const std::uint8_t*, std::uint32_t, EnvironmentTexel*);
extern "C" void peanut_rgbe_avx512(const std::uint8_t*, std::uint32_t, EnvironmentTexel*);

detail::RgbeLimit AvailableRgbe()
{
    // Windows reports support only when it can also preserve the extended register state.
    static const auto supported = []
    {
        if (!IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE))
            return detail::RgbeLimit::Scalar;
        return IsProcessorFeaturePresent(PF_AVX512F_INSTRUCTIONS_AVAILABLE) ? detail::RgbeLimit::Avx512
                                                                            : detail::RgbeLimit::Avx2;
    }();
    return supported;
}
}
#elif defined(PN_RGBE_ZIG)
extern "C" void peanut_decode_rgbe_zig(const std::uint8_t*, std::uint32_t, const double*, EnvironmentTexel*);
#endif

const char* detail::RgbeBackend()
{
#if defined(PN_RGBE_ASM)
    switch (AvailableRgbe())
    {
    case RgbeLimit::Avx512:
        return "asm-avx512";
    case RgbeLimit::Avx2:
        return "asm-avx2";
    default:
        return "asm-cpp";
    }
#elif defined(PN_RGBE_ZIG)
    return "zig";
#else
    return "cpp";
#endif
}

namespace
{
const auto& RgbeScales()
{
    // Double precision preserves the smallest RGBE scales before conversion to float.
    static const auto scales = []
    {
        std::array<double, 256> values{};
        for (int e = 1; e < 256; ++e)
            values[e] = std::ldexp(1.0, e - 136);
        return values;
    }();
    return scales;
}

#if !defined(PN_RGBE_ZIG)
void DecodeScalar(const std::uint8_t* row, unsigned width, EnvironmentTexel* output, unsigned start)
{
    const auto& scales = RgbeScales();
    for (unsigned x = start; x < width; ++x)
    {
        const double scale = scales[row[3 * width + x]];
        output[x].radiance = {float(row[x] * scale), float(row[width + x] * scale), float(row[2 * width + x] * scale)};
    }
}
#endif
}

#if defined(PN_RGBE_ASM)
void detail::DecodeRgbeRowLimited(const std::uint8_t* row, std::uint32_t width, EnvironmentTexel* output,
                                  RgbeLimit limit)
{
    const auto isa = std::min(limit, AvailableRgbe());
    // Assembly sees the original plane stride and handles only complete vectors.
    unsigned done = 0;
    if (isa == RgbeLimit::Avx512 && width >= 16)
    {
        peanut_rgbe_avx512(row, width, output);
        done = width & ~15u;
    }
    else if (isa >= RgbeLimit::Avx2 && width >= 8)
    {
        peanut_rgbe_avx2(row, width, output);
        done = width & ~7u;
    }
    if (done < width)
        DecodeScalar(row, width, output, done);
}
#endif

void detail::DecodeRgbeRow(const std::uint8_t* row, std::uint32_t width, EnvironmentTexel* output)
{
#if defined(PN_RGBE_ZIG)
    peanut_decode_rgbe_zig(row, width, RgbeScales().data(), output);
#elif defined(PN_RGBE_ASM)
    DecodeRgbeRowLimited(row, width, output, RgbeLimit::Avx512);
#else
    DecodeScalar(row, width, output, 0);
#endif
}

EnvironmentMap LoadEnvironment(const std::filesystem::path& path)
{
    Reader in(path);
    auto map = ReadHeader(in);
    ReadPixels(in, map);
    BuildAlias(map);
    return map;
}
}
