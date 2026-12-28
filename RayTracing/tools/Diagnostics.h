#pragma once

#include <cstdint>
#include <filesystem>

namespace Peanut::CLI
{
    void RenderEnvironment(const std::filesystem::path& sceneFile, const std::filesystem::path& hdr,
        const std::filesystem::path& output, unsigned width, unsigned height, unsigned samples,
        unsigned seed, uint64_t camera, const std::filesystem::path& ptx);

    void Diagnose(const std::filesystem::path& scene, const std::filesystem::path& output,
        unsigned width, unsigned height, uint64_t camera, const std::filesystem::path& ptx, bool materials);
}
