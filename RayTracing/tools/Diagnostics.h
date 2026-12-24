#pragma once

#include <cstdint>
#include <filesystem>

namespace Peanut::CLI
{
    void Diagnose(const std::filesystem::path& scene, const std::filesystem::path& output,
        unsigned width, unsigned height, uint64_t camera, const std::filesystem::path& ptx, bool materials);
}
