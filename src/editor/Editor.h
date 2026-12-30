#pragma once

#include <chrono>
#include <filesystem>
#include <memory>
#include <vector>

namespace Peanut
{
class Application;
class Layer;
}

namespace studio
{
std::shared_ptr<Peanut::Layer> AttachEditor(Peanut::Application& app, const std::vector<std::filesystem::path>& files,
                                            std::chrono::steady_clock::time_point start, bool digest);
}
