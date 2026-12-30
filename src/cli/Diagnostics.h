#pragma once

#include <cstdint>
#include <filesystem>

namespace Peanut::CLI
{
void RenderLighting(const std::filesystem::path& sceneFile, const std::filesystem::path& hdr,
                    const std::filesystem::path& output, unsigned width, unsigned height, unsigned samples,
                    unsigned seed, unsigned bounces, unsigned batchSamples, uint64_t camera,
                    const std::filesystem::path& ptx);

void Diagnose(const std::filesystem::path& scene, const std::filesystem::path& output, unsigned width, unsigned height,
              uint64_t camera, const std::filesystem::path& ptx, bool materials);
}
