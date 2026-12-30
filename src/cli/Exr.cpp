#include "Exr.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <limits>
#include <ostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Peanut::CLI
{
namespace
{
static_assert(std::endian::native == std::endian::little && sizeof(unsigned) == 4 && sizeof(float) == 4 &&
              std::numeric_limits<float>::is_iec559);

enum class PixelType : std::int32_t
{
    UInt = 0,
    Float = 2
};

struct Channel
{
    std::string_view name;
    PixelType type;
    std::uint32_t (*sample)(const rt::Vec3&, const rt::FilmAov*);
};

template <float rt::Vec3::* Component, rt::Vec3 rt::FilmAov::* Layer = nullptr>
constexpr Channel Color(std::string_view name)
{
    if constexpr (Layer == nullptr)
    {
        return {name, PixelType::Float, [](const rt::Vec3& beauty, const rt::FilmAov*)
                { return std::bit_cast<std::uint32_t>(beauty.*Component); }};
    }
    else
    {
        return {name, PixelType::Float, [](const rt::Vec3&, const rt::FilmAov* aov)
                { return std::bit_cast<std::uint32_t>((aov->*Layer).*Component); }};
    }
}

template <PixelType Type, auto Field> constexpr Channel Scalar(std::string_view name)
{
    return {name, Type,
            [](const rt::Vec3&, const rt::FilmAov* aov) { return std::bit_cast<std::uint32_t>(aov->*Field); }};
}

using V = rt::Vec3;
using A = rt::FilmAov;
constexpr std::array kChannels{
    Color<&V::z>("B"),
    Color<&V::y>("G"),
    Color<&V::x>("R"),
    Scalar<PixelType::Float, &A::depth>("Z"),
    Color<&V::z, &A::albedo>("albedo.B"),
    Color<&V::y, &A::albedo>("albedo.G"),
    Color<&V::x, &A::albedo>("albedo.R"),
    Color<&V::z, &A::direct>("direct.B"),
    Color<&V::y, &A::direct>("direct.G"),
    Color<&V::x, &A::direct>("direct.R"),
    Color<&V::z, &A::emission>("emission.B"),
    Color<&V::y, &A::emission>("emission.G"),
    Color<&V::x, &A::emission>("emission.R"),
    Color<&V::z, &A::indirect>("indirect.B"),
    Color<&V::y, &A::indirect>("indirect.G"),
    Color<&V::x, &A::indirect>("indirect.R"),
    Scalar<PixelType::UInt, &A::material>("material.ID"),
    Color<&V::x, &A::normal>("normal.X"),
    Color<&V::y, &A::normal>("normal.Y"),
    Color<&V::z, &A::normal>("normal.Z"),
    Scalar<PixelType::UInt, &A::objectHigh>("object.high"),
    Scalar<PixelType::UInt, &A::objectLow>("object.low"),
};
static_assert(std::ranges::is_sorted(kChannels, {}, &Channel::name));

void WriteBytes(std::ostream& out, const void* data, std::size_t size)
{
    if (!out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size)))
        throw std::runtime_error("Cannot write EXR");
}

void WriteValue(std::ostream& out, auto value)
{
    WriteBytes(out, &value, sizeof(value));
}

void WriteName(std::ostream& out, std::string_view name)
{
    WriteBytes(out, name.data(), name.size());
    WriteValue(out, std::uint8_t{0});
}

void Attribute(std::ostream& out, std::string_view name, std::string_view type, std::int32_t size)
{
    WriteName(out, name);
    WriteName(out, type);
    WriteValue(out, size);
}

std::string MakeHeader(unsigned width, unsigned height, std::span<const Channel> channels)
{
    std::ostringstream out(std::ios::binary);
    WriteValue(out, std::uint32_t{20000630});
    WriteValue(out, std::uint32_t{2}); // Version 2, single-part scanline, no flags.
    std::int32_t channelBytes = 1;     // End of chlist.
    for (const auto& channel : channels)
        channelBytes += static_cast<std::int32_t>(channel.name.size()) + 1 + 16;
    Attribute(out, "channels", "chlist", channelBytes);
    for (const auto& channel : channels)
    {
        WriteName(out, channel.name);
        WriteValue(out, channel.type);
        WriteValue(out, std::uint32_t{0}); // pLinear and three reserved bytes.
        WriteValue(out, std::int32_t{1});  // xSampling
        WriteValue(out, std::int32_t{1});  // ySampling
    }
    WriteValue(out, std::uint8_t{0});
    Attribute(out, "compression", "compression", 1);
    WriteValue(out, std::uint8_t{0}); // NO_COMPRESSION
    for (const auto name : {"dataWindow", "displayWindow"})
    {
        Attribute(out, name, "box2i", 16);
        WriteValue(out, std::int32_t{0});
        WriteValue(out, std::int32_t{0});
        WriteValue(out, static_cast<std::int32_t>(width - 1));
        WriteValue(out, static_cast<std::int32_t>(height - 1));
    }
    Attribute(out, "lineOrder", "lineOrder", 1);
    WriteValue(out, std::uint8_t{0}); // INCREASING_Y
    Attribute(out, "pixelAspectRatio", "float", 4);
    WriteValue(out, 1.0f);
    Attribute(out, "screenWindowCenter", "v2f", 8);
    WriteValue(out, 0.0f);
    WriteValue(out, 0.0f);
    Attribute(out, "screenWindowWidth", "float", 4);
    WriteValue(out, 1.0f);
    WriteValue(out, std::uint8_t{0}); // End of header.
    return std::move(out).str();
}
}

void WriteExr(std::ostream& stream, unsigned width, unsigned height, std::span<const rt::Vec3> beauty,
              std::span<const rt::FilmAov> aovs)
{
    const auto channels = std::span<const Channel>(kChannels).first(aovs.empty() ? 3 : kChannels.size());
    const auto rowBytes = std::uint64_t{width} * channels.size() * sizeof(std::uint32_t);
    const auto pixels = std::uint64_t{width} * height;
    constexpr auto maxInt = std::numeric_limits<std::int32_t>::max();
    if (!width || !height || height > static_cast<unsigned>(maxInt) || rowBytes > maxInt || pixels != beauty.size() ||
        (!aovs.empty() && pixels != aovs.size()))
        throw std::invalid_argument("Invalid EXR dimensions or buffer size");

    const auto header = MakeHeader(width, height, channels);
    std::vector<std::uint32_t> plane(width);
    WriteBytes(stream, header.data(), header.size());
    const std::uint64_t firstBlock = header.size() + std::uint64_t{height} * sizeof(std::uint64_t);
    const std::uint64_t blockBytes = 8 + rowBytes; // Y and data-size fields, then all channel planes.
    for (unsigned y = 0; y < height; ++y)
        WriteValue(stream, firstBlock + y * blockBytes);

    for (unsigned y = 0; y < height; ++y)
    {
        WriteValue(stream, static_cast<std::int32_t>(y));
        WriteValue(stream, static_cast<std::int32_t>(rowBytes));
        const auto first = static_cast<std::size_t>(y) * width;
        const auto* aovRow = aovs.empty() ? nullptr : aovs.data() + first;
        for (const auto& channel : channels)
        {
            for (unsigned x = 0; x < width; ++x)
                plane[x] = channel.sample(beauty[first + x], aovRow ? aovRow + x : nullptr);
            WriteBytes(stream, plane.data(), plane.size() * sizeof(std::uint32_t));
        }
    }
}
}
