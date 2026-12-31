#pragma once

#include "Panels.h"
#include "imgui.h"

#include <cmath>
#include <string_view>

namespace studio::panels
{
inline constexpr ImU32 kPanel = IM_COL32(32, 36, 40, 255);
inline constexpr ImU32 kCanvas = IM_COL32(15, 18, 21, 255);
inline constexpr ImU32 kText = IM_COL32(236, 241, 239, 255);
inline constexpr ImU32 kMuted = IM_COL32(165, 179, 182, 255);
inline constexpr ImU32 kAccent = IM_COL32(192, 235, 220, 255);
inline constexpr ImU32 kInk = IM_COL32(18, 41, 36, 255);
inline constexpr ImU32 kBusy = IM_COL32(241, 203, 145, 255);
inline constexpr auto kFixed = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
inline constexpr const char* kOpenSceneHint = "Open a .peanut project or a .glb or .gltf scene";

struct Metrics
{
    float dpi;

    float Px(float value) const { return std::round(value * dpi); }
    ImVec2 Px(float x, float y) const { return {Px(x), Px(y)}; }

    void PushFont(float size) const
    {
        // PushFont applies FontScaleDpi itself if the host has enabled it.
        ImGui::PushFont(nullptr, size * dpi / ImGui::GetStyle().FontScaleDpi);
    }
};

ImVec4 Color(ImU32 color);
ImVec2 Offset(ImVec2 point, float x, float y);
void DrawLabel(ImVec2 pos, std::string_view text, float width, ImU32 color);
void Line(std::string_view text, ImU32 color = kMuted);
bool Panel(const char* id, ImVec2 size, ImU32 color, ImVec2 padding, ImGuiWindowFlags flags = 0);
void Iris(const Metrics& ui, ImVec2 center, float radius, ImU32 color);
void Title(const Metrics& ui, const char* title, std::string_view detail = {});
bool Segment(const char* label, bool active, float width);

class HistoryFrame;

void Outliner(const Metrics& ui, PanelState& state);
void Inspector(const Metrics& ui, PanelState& state, Actions& actions, HistoryFrame& history);
void Viewport(const Metrics& ui, PanelState& state, Actions& actions);
std::string CameraName(const PanelState& state);
}
