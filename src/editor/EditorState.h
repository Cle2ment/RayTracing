#pragma once

#include <cstdint>
#include <string>

namespace studio
{
struct Workspace;

struct CommandState
{
    bool open{}, save{}, saveAs{}, undo{}, redo{};
};

struct SamplingControls
{
    float intensity = 1, rotation{}, yaw{}, pitch{}, zoom = 1;
    std::uint64_t camera{};
    int samples = 8, bounces = 4;
    unsigned outputWidth = 800, outputHeight = 600;
    bool operator==(const SamplingControls&) const = default;
};

struct DisplayControls
{
    float exposure{};
    bool denoise = false, interop = true;
    bool operator==(const DisplayControls&) const = default;
};

// Borrowed scene data is read-only. Apply object changes through EditorEdits.
struct EditorState
{
    const Workspace* scene{};
    std::string sceneName, environmentName = "Neutral", status, error;
    unsigned width{}, height{};           // Pixels available for picking.
    unsigned frameWidth{}, frameHeight{}; // Composition of the published image, not a pending edit.
    bool busy{}, pickable{};
    SamplingControls sampling;
    DisplayControls display;
    std::uint64_t document{};
    std::string projectName;
    bool dirty{}, loading{}, canSave{};
    bool canUndo{}, canRedo{};

    bool HasImage() const { return width && height; }

    CommandState Commands() const
    {
        const bool editable = scene && !loading;
        const bool save = editable && canSave;
        return {!loading, save && (dirty || projectName.empty()), save, editable && canUndo, editable && canRedo};
    }
};

struct Actions
{
    bool openScene{}, openEnvironment{}, render{}, dismiss{};
    int pickX = -1, pickY = -1;
    bool released{};     // A navigation or editing gesture ended.
    bool motion{};       // Live input changed the preview this frame.
    bool sceneChanged{}; // Workspace geometry or material data changed.
    bool save{}, saveAs{}, undo{}, redo{};
};
}
