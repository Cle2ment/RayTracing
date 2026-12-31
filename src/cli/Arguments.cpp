#include "Arguments.h"

#include <charconv>
#include <cmath>
#include <set>
#include <stdexcept>
#include <string>

namespace Peanut::CLI
{
namespace
{
constexpr std::string_view kBatchFlag = "--batch-spp=";

template <typename T> T ReadInteger(std::string_view text, const char* field, bool allowZero)
{
    T value{};
    const auto end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, value);
    if (ec != std::errc{} || ptr != end || (!allowZero && value == 0))
        throw std::invalid_argument(std::string("invalid ") + field);
    return value;
}

float ReadFloat(std::string_view text, const char* field)
{
    float value{};
    const auto end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, value);
    if (ec != std::errc{} || ptr != end || !std::isfinite(value))
        throw std::invalid_argument(std::string("invalid ") + field);
    return value;
}

} // namespace

Command ParseCommand(std::span<const std::string_view> args)
{
    if (args.size() < 2)
        return Command::Usage;

    const auto command = args[1];
    if (command == "render")
    {
        if (args.size() < 3)
            throw std::invalid_argument(std::string(kRenderUsage));
        return args.size() == 3 && args[2] == "--help" ? Command::RenderHelp : Command::Render;
    }
    if (args.size() == 3 && (command == "trace" || command == "sample"))
        return command == "trace" ? Command::Trace : Command::Sample;
    if ((args.size() == 6 || args.size() == 7) && (command == "diagnose" || command == "materials"))
        return command == "diagnose" ? Command::Diagnose : Command::Materials;
    if (command == "environment" && (args.size() == 9 || args.size() == 10))
        return Command::Environment;
    if (command == "path")
    {
        const auto positional = args.size() - args.back().starts_with(kBatchFlag);
        if (positional == 10 || positional == 11)
            return Command::Path;
    }
    if (command == "--probe")
    {
        if (args.size() == 2)
            return Command::Probe;
        if (args.size() == 3 && args[2] == "--stress")
            return Command::ProbeStress;
        if (args.size() == 5 && args[2] == "--indices")
            return Command::ProbeIndices;
    }
    return Command::Usage;
}

RenderOptions ParseRenderOptions(std::span<const std::string_view> args, rt::RenderSettings settings, float exposure,
                                 bool project)
{
    RenderOptions result{settings, exposure, {}, {}, {}};
    result.settings.aovs = false;
    std::set<std::string_view> seen;
    for (size_t i = 0; i < args.size(); ++i)
    {
        const std::string_view key = args[i];
        if (!seen.insert(key).second)
            throw std::invalid_argument("Duplicate option: " + std::string(key));
        if (key == "--aovs")
        {
            result.settings.aovs = true;
            continue;
        }
        if (++i == args.size() || args[i].starts_with("--"))
            throw std::invalid_argument("Missing value for " + std::string(key));
        const std::string_view value = args[i];
        if (key == "--environment")
            result.environment = File(value);
        else if (key == "--output")
            result.output = File(value);
        else if (key == "--preview")
            result.preview = File(value);
        else if (key == "--width")
            result.settings.width = ReadUnsigned(value, "width");
        else if (key == "--height")
            result.settings.height = ReadUnsigned(value, "height");
        else if (key == "--samples")
            result.settings.samples = ReadUnsigned(value, "samples");
        else if (key == "--seed")
            result.settings.seed = ReadUnsigned(value, "seed", true);
        else if (key == "--bounces")
            result.settings.bounces = ReadUnsigned(value, "bounces");
        else if (key == "--batch-spp")
            result.settings.batchSamples = ReadUnsigned(value, "batch samples");
        else if (key == "--benchmark")
            result.warmFrames = ReadUnsigned(value, "benchmark");
        else if (key == "--camera")
            result.settings.camera = ReadCamera(value, project);
        else if (key == "--intensity")
            result.settings.intensity = ReadFloat(value, "intensity");
        else if (key == "--rotation")
            result.settings.rotationDegrees = ReadFloat(value, "rotation");
        else if (key == "--exposure")
            result.exposure = ReadFloat(value, "exposure");
        else
            throw std::invalid_argument("Unknown render option: " + std::string(key));
    }
    if (project && seen.contains("--environment"))
        throw std::invalid_argument("A project already defines its environment");
    if (project && result.output.empty())
        throw std::invalid_argument("render requires --output");
    if (!project && (result.environment.empty() || result.output.empty()))
        throw std::invalid_argument("render requires --environment and --output");
    if (std::abs(result.exposure) > 32 || (seen.contains("--exposure") && (!result.preview || result.preview->empty())))
        throw std::invalid_argument("--exposure requires --preview and EV in [-32,32]");
    return result;
}

LightingOptions ParseLightingOptions(std::span<const std::string_view> args, Command command)
{
    const bool path = command == Command::Path;
    const auto bounces = path ? ReadUnsigned(args[9], "bounces") : 0;
    const size_t cameraArg = path ? 10 : 9;
    const bool hasBatch = path && args.back().starts_with(kBatchFlag);
    const auto batch = hasBatch ? ReadUnsigned(args.back().substr(kBatchFlag.size()), "batch samples") : 64;
    const auto camera = args.size() - hasBatch > cameraArg ? ReadCamera(args[cameraArg]) : 0;
    return {bounces, batch, camera};
}

std::filesystem::path File(std::string_view text)
{
    const auto* begin = reinterpret_cast<const char8_t*>(text.data());
    return std::filesystem::path(begin, begin + text.size());
}

unsigned ReadUnsigned(std::string_view text, const char* field, bool allowZero)
{
    return ReadInteger<unsigned>(text, field, allowZero);
}

std::uint64_t ReadCamera(std::string_view text, bool allowZero)
{
    return ReadInteger<std::uint64_t>(text, "camera ID", allowZero);
}
} // namespace Peanut::CLI
