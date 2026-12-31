#pragma once

#include "../rtx/RenderSettings.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string_view>

namespace Peanut::CLI
{
inline constexpr std::string_view kRenderUsage =
    "Usage: peanut render FILE.peanut --output NEW.exr [options]\n"
    "       peanut render FILE.rayscene --environment FILE.hdr --output NEW.exr\n"
    "       [--preview NEW.png] [--exposure EV] [--aovs] [--camera ID]\n"
    "       [--width W] [--height H] [--samples N] [--bounces N] [--seed N]\n"
    "       [--batch-spp N] [--intensity SCALE] [--rotation DEGREES] [--benchmark N]\n";

enum class Command
{
    Usage,
    RenderHelp,
    Render,
    Environment,
    Path,
    Diagnose,
    Materials,
    Trace,
    Sample,
    ProbeIndices,
    ProbeStress,
    Probe,
};

struct RenderOptions
{
    rt::RenderSettings settings;
    float exposure;
    std::filesystem::path environment, output;
    std::optional<std::filesystem::path> preview;
    unsigned warmFrames{};
};

struct LightingOptions
{
    unsigned bounces, batchSamples;
    std::uint64_t camera;
};

Command ParseCommand(std::span<const std::string_view> args);
RenderOptions ParseRenderOptions(std::span<const std::string_view> args, rt::RenderSettings settings, float exposure,
                                 bool project);
LightingOptions ParseLightingOptions(std::span<const std::string_view> args, Command command);
std::filesystem::path File(std::string_view text);
unsigned ReadUnsigned(std::string_view text, const char* field, bool allowZero = false);
std::uint64_t ReadCamera(std::string_view text, bool allowZero = false);
} // namespace Peanut::CLI
