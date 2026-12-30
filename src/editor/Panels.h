#pragma once

#include <cstdint>
#include <string>

namespace studio
{
struct Workspace;
class History;

struct PanelState
{
    Workspace* scene{};
    std::string sceneName, environmentName, status, error;
    void* texture{};
    unsigned width{}, height{};
    bool busy{}, pickable{};
    float exposure{}, intensity = 1, rotation{}, yaw{}, pitch{}, zoom = 1;
    std::uint64_t camera{}, document{};
    int samples = 8, bounces = 4;
    bool denoise = false, interop = true;
    std::string projectName;
    bool dirty{}, loading{}, canSave{};
    History* history{};

    // Non-owning identity and gesture data kept between calls to Draw.
    struct HistoryGesture
    {
        const void* context{};
        History* history{};
        Workspace* workspace{};
        std::uint64_t document{};
        std::uint32_t item{};
        bool affectsScene{};
    } historyGesture;
};

struct Actions
{
    bool openScene{}, openEnvironment{}, render{}, display{}, dismiss{};
    int pickX = -1, pickY = -1;
    bool motion{};       // Live input changed the preview this frame.
    bool sceneChanged{}; // Workspace geometry or material data changed.
    bool save{}, saveAs{}, undo{}, redo{};
};

void Style();
Actions Draw(PanelState& state);
}
