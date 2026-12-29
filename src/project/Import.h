#pragma once

#include "../rtx/ScenePacket.h"

#include <filesystem>
#include <vector>

namespace studio
{
	std::filesystem::path BinaryDirectory();
	struct Dependency;
	rt::ScenePacket Import(const std::filesystem::path& source, std::vector<Dependency>* manifest = nullptr);
}
