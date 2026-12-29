#pragma once

#include <filesystem>
#include <span>
#include <string_view>

namespace Peanut { class Application; }

namespace studio::test
{
    void CheckDrop(Peanut::Application& app, std::span<const std::filesystem::path> files,
        std::string_view expectedDigest);
}
