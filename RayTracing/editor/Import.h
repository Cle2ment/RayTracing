#pragma once

#include "../optix/ScenePacket.h"

#include <filesystem>

namespace studio
{
	std::filesystem::path BinaryDirectory();
	std::filesystem::path ChooseFile(bool environment);
	rt::ScenePacket Import(const std::filesystem::path& source);
}
