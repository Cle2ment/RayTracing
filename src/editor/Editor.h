#pragma once

#include <chrono>
#include <filesystem>
#include <vector>

namespace Peanut
{
class Application;
class Layer;
}

namespace studio
{
// The application owns the layer and its window-bound resources until shutdown.
Peanut::Layer& AttachEditor(Peanut::Application& app, const std::vector<std::filesystem::path>& files,
                            std::chrono::steady_clock::time_point start, bool digest);
}
