#pragma once

#include "../optix/Probe.h"

#include <glm/vec3.hpp>

#include <array>
#include <filesystem>
#include <span>

namespace Peanut::CLI
{
    using RGB = std::array<unsigned char, 3>;
    float Encode(float c);
    RGB Color(glm::vec3 v);
    RGB PreviewColor(rt::Vec3 c, double gain);
    void Save(const std::filesystem::path& file, unsigned width, unsigned height, std::span<const RGB> pixels);
    void SavePreview(const std::filesystem::path& file, unsigned width, unsigned height,
        std::span<const rt::Vec3> pixels, float exposure = 0);
}
