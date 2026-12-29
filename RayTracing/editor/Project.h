#pragma once

#include "Workspace.h"
#include "../tools/Offline.h"

#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <vector>

namespace studio
{
    using Digest = std::array<std::uint8_t, 32>;

    struct Dependency
    {
        std::filesystem::path relative; // Empty only for the primary file.
        Digest digest{};
        bool operator==(const Dependency&) const = default;
    };

    struct Asset
    {
        std::filesystem::path file;
        std::vector<Dependency> files;
        bool bundled{};
        bool operator==(const Asset&) const = default;
    };

    struct Sources
    {
        Asset scene, sky;
        std::filesystem::path project;
        std::optional<Digest> revision;
        bool relinked{};
    };

    struct ProjectSettings
    {
        rt::RenderSettings render;
        float yaw{}, pitch{}, zoom = 1, exposure{};
        // Navigation is independent of undoable edits to the automatic layout.
        std::optional<FrameBounds> orbitBase{};
        void TrackOrbit(const FrameBounds& layout)
        {
            if (yaw == 0 && pitch == 0 && zoom == 1)
                orbitBase.reset();
            else if (!orbitBase)
                orbitBase = layout;
        }
        bool operator==(const ProjectSettings&) const = default;
    };

    // A retry may select a new file, or authorize exactly the bytes just inspected.
    struct Relink
    {
        Asset scene, sky;
        std::optional<Digest> revision; // Approval only applies to the project that raised the prompt.
    };

    struct ResourceIssue : std::runtime_error
    {
        bool environment;
        Digest revision;
        Asset observed; // An empty manifest means missing or unreadable, not approved.
        ResourceIssue(bool sky, const Digest& revision, Asset asset, const std::string& message);
    };

    struct Project
    {
        Sources sources;
        ProjectSettings settings;
        Workspace workspace;
        rt::ScenePacket packet; // Still in imported coordinates, before applying edits.
        std::shared_ptr<const rt::EnvironmentMap> sky;
    };

    bool IsProject(const std::filesystem::path& file);
    Project OpenProject(const std::filesystem::path& file, const Relink& retry = {});
    Sources SaveProject(const std::filesystem::path& file, const Sources& sources,
                        const Workspace& workspace, const ProjectSettings& settings);

    rt::ScenePacket LoadModel(Asset& source);
    std::shared_ptr<const rt::EnvironmentMap> LoadSky(Asset& source);
}
