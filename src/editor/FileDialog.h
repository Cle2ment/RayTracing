#pragma once

#include <filesystem>

namespace studio
{
enum class FileDialog
{
    Open,
    Source,
    Environment,
    Save
};
std::filesystem::path ChooseFile(FileDialog mode);
}
