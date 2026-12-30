#include "ImageOutput.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace Peanut::CLI
{
float Encode(float c)
{
    return c <= 0.0031308f ? 12.92f * c : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

RGB Color(glm::vec3 v)
{
    const auto byte = [](float f)
    { return static_cast<unsigned char>(std::lround(255.0f * std::clamp(f, 0.0f, 1.0f))); };
    return {byte(v.x), byte(v.y), byte(v.z)};
}

void Save(const std::filesystem::path& file, unsigned width, unsigned height, std::span<const RGB> pixels)
{
    static_assert(sizeof(RGB) == 3);
    std::ofstream stream(file, std::ios::binary | std::ios::noreplace);
    const auto write = [](void* ctx, void* data, int size)
    { static_cast<std::ofstream*>(ctx)->write(static_cast<const char*>(data), size); };
    if (!stream || !stbi_write_png_to_func(write, &stream, static_cast<int>(width), static_cast<int>(height), 3,
                                           pixels.data(), static_cast<int>(width * 3)))
        throw std::runtime_error("Cannot write " + file.string());
    stream.close();
    if (!stream)
        throw std::runtime_error("Incomplete output: " + file.string());
}

RGB PreviewColor(rt::Vec3 c, double gain)
{
    const auto display = [gain](float c)
    {
        if (gain == 1)
            return Encode(c / (1.0f + c));
        const double exposed = gain * c;
        return Encode(static_cast<float>(exposed / (1.0 + exposed)));
    };
    return Color({display(c.x), display(c.y), display(c.z)});
}

void SavePreview(const std::filesystem::path& file, unsigned width, unsigned height, std::span<const rt::Vec3> pixels,
                 float exposure)
{
    const double gain = std::exp2(static_cast<double>(exposure));
    std::vector<RGB> preview;
    preview.reserve(pixels.size());
    for (const auto& c : pixels)
        preview.push_back(PreviewColor(c, gain));
    Save(file, width, height, preview);
}
}
