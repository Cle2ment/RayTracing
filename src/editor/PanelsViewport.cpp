#include "PanelsInternal.h"
#include "ViewportInput.h"
#include "../project/Workspace.h"

#include <algorithm>
#include <initializer_list>

namespace studio::panels
{
namespace
{
void Centered(const Metrics& ui, std::string_view text, ImVec2 from, ImVec2 size, float y, ImU32 color)
{
    const auto w = ImGui::CalcTextSize(text.data(), text.data() + text.size()).x;
    const auto edge = ui.Px(8);
    const auto x = std::max(edge, (size.x - w) * .5f);
    DrawLabel(Offset(from, x, y), text, size.x - x - edge, color);
}

void EmptyCanvas(const Metrics& ui, const PanelState& state, Actions& actions, ImVec2 pos, ImVec2 size)
{
    auto* draw = ImGui::GetWindowDrawList();
    // Low-contrast guides mark the empty stage without implying scene geometry.
    const auto center = Offset(pos, size.x * .5f, size.y * .5f);
    const float halfWidth = std::min(size.x * .32f, size.y * .43f);
    const float halfHeight = halfWidth * .75f;
    if (size.y >= ui.Px(240) && size.x >= ui.Px(275))
    {
        const ImU32 guides = IM_COL32(49, 58, 61, 255);
        for (float x : {-1.0f, 1.0f})
            for (float y : {-1.0f, 1.0f})
            {
                const auto corner = Offset(center, x * halfWidth, y * halfHeight);
                draw->AddLine(corner, Offset(corner, -x * ui.Px(15), 0), guides, ui.dpi);
                draw->AddLine(corner, Offset(corner, 0, -y * ui.Px(15)), guides, ui.dpi);
            }
    }

    const bool waiting = state.loading || state.busy;
    const bool empty = !state.scene && !waiting;
    const bool icon = size.y >= ui.Px(145);
    const bool help = size.y >= ui.Px(103);
    const bool button = size.y >= ui.Px(76) && size.x >= ui.Px(125) && empty;
    if (size.y < ui.Px(22))
        return;
    const float band = ui.Px((icon ? 36 : 0) + (help ? 22 : 0) + (button ? 34 : 0) + 23.0f);
    float y = std::max(ui.Px(2), (size.y - band) * .5f);
    if (icon)
    {
        Iris(ui, Offset(center, 0, y + ui.Px(11) - size.y * .5f), ui.Px(13), waiting ? kBusy : kAccent);
        y += ui.Px(36);
    }
    ui.PushFont(20);
    const char* emptyTitle = ImGui::CalcTextSize("Open a project or scene").x <= size.x - ui.Px(16)
                                 ? "Open a project or scene"
                                 : "Open a file";
    Centered(ui,
             state.loading ? "Opening file"
                           : (state.busy ? "Preparing preview" : (state.scene ? "No preview yet" : emptyTitle)),
             pos, size, y, kText);
    ImGui::PopFont();
    y += ui.Px(25);
    if (help)
    {
        const char* drop = ImGui::CalcTextSize("Drop a .peanut, .glb or .gltf file here").x <= size.x - ui.Px(16)
                               ? "Drop a .peanut, .glb or .gltf file here"
                               : "Drop .peanut/.glb/.gltf";
        Centered(ui,
                 waiting ? "The preview will appear here."
                         : (state.scene
                                ? (state.error.empty() ? "The rendered scene appears here." : "Check the error above.")
                                : drop),
                 pos, size, y, kMuted);
        y += ui.Px(22);
    }
    if (button)
    {
        const float width = ImGui::CalcTextSize("Open scene").x + ui.Px(30);
        ImGui::SetCursorScreenPos(Offset(pos, (size.x - width) * .5f, y));
        actions.openScene |= Segment("Open scene", true, width);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
            ImGui::SetTooltip("%s", kOpenSceneHint);
    }
}

void Preview(const Metrics& ui, PanelState& state, Actions& actions)
{
    const auto pos = ImGui::GetCursorScreenPos();
    const auto size = ImGui::GetContentRegionAvail();
    if (size.x < 1 || size.y < 1)
        return;

    const bool image = state.texture && state.width && state.height;
    const auto frame = viewport::FitImage({pos.x, pos.y, size.x, size.y}, state.width, state.height);

    if (!state.loading && (state.scene || image))
    {
        ImGui::InvisibleButton("##Preview input", size,
                               ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
        const auto& io = ImGui::GetIO();
        const bool hover = ImGui::IsItemHovered();
        if (image && state.pickable && hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            if (const auto pixel = viewport::PickPixel(frame, io.MousePos.x, io.MousePos.y, state.width, state.height))
            {
                actions.pickX = pixel->x;
                actions.pickY = pixel->y;
            }
        }
        if (viewport::CanNavigate(state.scene != nullptr, state.camera))
        {
            const viewport::ViewInput before{state.yaw, state.pitch, state.zoom};
            constexpr auto button = ImGuiMouseButton_Right;
            auto after = viewport::OrbitDrag(before, io.MouseDelta.x, io.MouseDelta.y,
                                             ImGui::IsItemActive() && ImGui::IsMouseDragging(button, 0.0f),
                                             ImGui::IsMouseClicked(button));
            if (hover)
                after = viewport::ZoomWheel(after, io.MouseWheel);
            if (after != before)
            {
                state.yaw = after.yaw;
                state.pitch = after.pitch;
                state.zoom = after.zoom;
                actions.render = actions.motion = true;
            }
        }
    }
    if (image)
    {
        ImGui::SetCursorScreenPos({frame.x, frame.y});
        const auto texture = static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(state.texture));
        ImGui::Image(texture, {frame.width, frame.height}, {0, 0}, {1, 1});
    }
    else
        EmptyCanvas(ui, state, actions, pos, size);
}
}

std::string CameraName(const PanelState& state)
{
    if (state.camera != 0 && state.scene)
        for (std::size_t i = 0; i < state.scene->cameras.size(); ++i)
            if (state.scene->cameras[i].id == state.camera)
                return "Camera " + std::to_string(i + 1);
    return "Auto frame";
}

void Viewport(const Metrics& ui, PanelState& state, Actions& actions)
{
    Title(ui, "RTX Viewport", state.scene ? CameraName(state) : "Preview");
    const float available = ImGui::GetContentRegionAvail().y;
    if (available < 1)
        return;
    const bool showNavigation = state.scene && available >= ui.Px(78);
    ui.PushFont(12);
    const float nav = showNavigation ? ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemSpacing.y : 0.0f;
    ImGui::PopFont();
    if (Panel("Canvas", {0, -nav}, kCanvas, {0, 0}, kFixed))
        Preview(ui, state, actions);
    ImGui::EndChild();
    if (showNavigation && !state.loading)
    {
        ui.PushFont(12);
        const bool wide = ImGui::GetContentRegionAvail().x >= ui.Px(370);
        if (state.camera == 0)
            Line(state.pickable && wide ? "Click to select   /   Right-drag to orbit   /   Scroll to zoom"
                                        : "Right-drag to orbit   /   Scroll to zoom");
        else
            Line(state.pickable && wide ? "Click to select   /   Switch to Auto frame to navigate"
                                        : "Switch to Auto frame to navigate");
        ImGui::PopFont();
    }
}
}
