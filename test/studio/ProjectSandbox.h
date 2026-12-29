#pragma once

#include <filesystem>
#include <random>
#include <stdexcept>
#include <string>

namespace studio::test
{
    struct ProjectSandbox
    {
        std::filesystem::path root;

        ProjectSandbox()
        {
            root = std::filesystem::temp_directory_path() / ("peanut-project-" + std::to_string(std::random_device{}()));
            if (!std::filesystem::create_directory(root))
                throw std::runtime_error("Cannot reserve project test folder");
        }

        ~ProjectSandbox()
        {
            std::error_code ignored;
            std::filesystem::remove_all(root, ignored);
        }

        ProjectSandbox(const ProjectSandbox&) = delete;
        ProjectSandbox& operator=(const ProjectSandbox&) = delete;
    };
}
