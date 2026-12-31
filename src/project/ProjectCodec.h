#pragma once

#include "ProjectFiles.h"
#include "ProjectProtocol.h"

#include <utility>

namespace studio::project
{
struct Edit
{
    unsigned slot{};
    rt::RGBA base{};
    float metallic{}, roughness{};
    rt::Vec3 emission{};
};

struct SavedInstance
{
    std::string name;
    std::array<float, 3> position{}, rotation{};
    float scale{};
    unsigned slots{};
    std::vector<Edit> edits;
};

struct CameraOrigin
{
    std::uint64_t id{};
    std::array<float, 3> position{};
};

// Persisted state before it is reconciled with an imported scene.
struct Document
{
    unsigned version = kVersion;
    Asset model, sky;
    ProjectSettings settings;
    std::optional<std::array<float, 3>> anchor;
    std::optional<FrameBounds> framing;
    std::vector<CameraOrigin> cameras;
    std::uint64_t selected{};
    unsigned slot{};
    std::vector<std::pair<std::uint64_t, std::uint64_t>> nodes;
    std::vector<Identity> identities;
    std::vector<SavedInstance> instances;
};

Document DecodeProject(std::span<const std::uint8_t> bytes);
Bytes EncodeProject(Document& document);
}
