#pragma once

#include "Environment.h"

#include <filesystem>
#include <vector>

namespace rt
{
struct EnvironmentMap
{
    unsigned width{}, height{};
    std::vector<EnvironmentTexel> texels;
};

[[nodiscard]] EnvironmentMap LoadEnvironment(const std::filesystem::path& path);
}
