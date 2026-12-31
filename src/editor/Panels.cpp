#include "Panels.h"
#include "PanelsInspector.h"
#include "PanelsInternal.h"
#include "../project/History.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string_view>

namespace studio::panels
{
namespace
{
constexpr auto kPad = ImGuiChildFlags_AlwaysUseWindowPadding;
}

ImVec4 Color(ImU32 color)
{
    return ImGui::ColorConvertU32ToFloat4(color);
}

ImVec2 Offset(ImVec2 point, float x, float y)
{
    return {point.x + x, point.y + y};
}

void DrawLabel(ImVec2 pos, std::string_view text, float width, ImU32 color)
{
    if (text.empty() || width <= 0)
        return;
    const auto* begin = text.data();
    const auto* end = begin + text.size();
    if (ImGui::CalcTextSize(begin, end).x <= width)
    {
        ImGui::GetWindowDrawList()->AddText(pos, color, begin, end);
        return;
    }
    const float dots = ImGui::CalcTextSize("...").x;
    if (width < dots)
        return;
    const char* remaining = begin;
    const auto fit = ImGui::GetFont()->CalcTextSizeA(ImGui::GetFontSize(), width - dots, 0, begin, end, &remaining);
    auto* draw = ImGui::GetWindowDrawList();
    if (remaining != begin)
        draw->AddText(pos, color, begin, remaining);
    draw->AddText(Offset(pos, fit.x, 0), color, "...");
}

void Line(std::string_view text, ImU32 color)
{
    const auto limit = ImGui::GetContentRegionAvail().x;
    const auto pos = ImGui::GetCursorScreenPos();
    ImGui::Dummy({std::max(0.0f, limit), ImGui::GetTextLineHeight()});
    DrawLabel(pos, text, limit, color);
    if (!text.empty() && ImGui::IsItemHovered() &&
        ImGui::CalcTextSize(text.data(), text.data() + text.size()).x > limit)
        ImGui::SetTooltip("%.*s", static_cast<int>(text.size()), text.data());
}

bool Panel(const char* id, ImVec2 size, ImU32 color, ImVec2 padding, ImGuiWindowFlags flags)
{
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Color(color));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, padding);
    const bool visible = ImGui::BeginChild(id, size, kPad, flags);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    return visible;
}

// The studio mark is an asymmetric iris, echoed at the center of the empty viewport.
void Iris(const Metrics& ui, ImVec2 center, float radius, ImU32 color)
{
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddQuad(Offset(center, 0, -radius), Offset(center, radius, 0), Offset(center, 0, radius),
                  Offset(center, -radius, 0), color, 1.3f * ui.dpi);
    draw->AddLine(Offset(center, -radius * .48f, radius * .48f), Offset(center, radius * .55f, -radius * .55f), color,
                  1.3f * ui.dpi);
    draw->AddCircleFilled(center, radius * .16f, color, 8);
}

void Title(const Metrics& ui, const char* title, std::string_view detail)
{
    ui.PushFont(17);
    ImGui::TextUnformatted(title);
    ImGui::PopFont();
    if (!detail.empty())
    {
        ui.PushFont(12);
        Line(detail);
        ImGui::PopFont();
    }
}

bool Segment(const char* label, bool active, float width)
{
    if (active)
    {
        ImGui::PushStyleColor(ImGuiCol_Button, Color(kAccent));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Color(IM_COL32(216, 248, 236, 255)));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, Color(kAccent));
        ImGui::PushStyleColor(ImGuiCol_Text, Color(kInk));
    }
    const bool pressed = ImGui::Button(label, {width, 0});
    if (active)
        ImGui::PopStyleColor(4);
    return pressed;
}
}

namespace studio
{
namespace
{
using namespace panels;

constexpr ImU32 kShell = IM_COL32(23, 26, 29, 255);
constexpr ImU32 kField = IM_COL32(43, 49, 54, 255);
constexpr ImU32 kHover = IM_COL32(55, 65, 69, 255);
constexpr ImU32 kRule = IM_COL32(55, 62, 67, 255);
constexpr ImU32 kError = IM_COL32(255, 187, 165, 255);
constexpr ImU32 kErrorBg = IM_COL32(60, 39, 37, 255);

struct ScopedSizing
{
    explicit ScopedSizing(const Metrics& ui)
    {
        Push(ImGuiStyleVar_WindowPadding, ui.Px(12, 10));
        Push(ImGuiStyleVar_FramePadding, ui.Px(8, 5));
        Push(ImGuiStyleVar_ItemSpacing, ui.Px(1, 1));
        Push(ImGuiStyleVar_ItemInnerSpacing, ui.Px(5, 4));
        Push(ImGuiStyleVar_ScrollbarSize, ui.Px(8));
        Push(ImGuiStyleVar_ScrollbarPadding, ui.Px(1));
        Push(ImGuiStyleVar_ScrollbarRounding, ui.Px(4));
        Push(ImGuiStyleVar_GrabMinSize, ui.Px(12));
        Push(ImGuiStyleVar_GrabRounding, ui.Px(2));
        Push(ImGuiStyleVar_FrameRounding, ui.Px(3));
        Push(ImGuiStyleVar_PopupRounding, ui.Px(4));
        Push(ImGuiStyleVar_WindowRounding, 0.0f);
        Push(ImGuiStyleVar_ChildRounding, 0.0f);
        Push(ImGuiStyleVar_WindowBorderSize, 0.0f);
        Push(ImGuiStyleVar_ChildBorderSize, 0.0f);
        Push(ImGuiStyleVar_PopupBorderSize, ui.Px(1));
        Push(ImGuiStyleVar_FrameBorderSize, 0.0f);
        Push(ImGuiStyleVar_ImageBorderSize, 0.0f);
    }

    ~ScopedSizing() { ImGui::PopStyleVar(count); }

    ScopedSizing(const ScopedSizing&) = delete;
    ScopedSizing& operator=(const ScopedSizing&) = delete;

private:
    template <class T> void Push(ImGuiStyleVar var, const T& value)
    {
        ImGui::PushStyleVar(var, value);
        ++count;
    }

    int count{};
};

struct CommandState
{
    bool open{}, save{}, saveAs{}, undo{}, redo{};
};

CommandState Commands(const PanelState& state)
{
    const bool editable = state.scene && !state.loading;
    const bool save = editable && state.canSave;
    return {!state.loading, save && (state.dirty || state.projectName.empty()), save,
            editable && state.history && state.history->CanUndo(),
            editable && state.history && state.history->CanRedo()};
}

bool CommandButton(const char* label, bool enabled, const char* hint)
{
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::Button(label);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", hint);
    return pressed;
}

void ProjectLabel(const Metrics& ui, const PanelState& state)
{
    const float available = ImGui::GetContentRegionAvail().x;
    const float mark = state.dirty ? ui.Px(12) : 0;
    if (available <= mark)
        return;
    const char* name =
        state.projectName.empty() ? (state.scene ? "Untitled project" : "No project open") : state.projectName.c_str();
    const float textWidth = std::min(available - mark, ImGui::CalcTextSize(name).x);
    const float height = ImGui::GetFrameHeight();
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + available - textWidth - mark);
    const auto pos = ImGui::GetCursorScreenPos();
    ImGui::Dummy({textWidth + mark, height});
    const auto start = Offset(pos, 0, height * .5f);
    if (state.dirty)
        ImGui::GetWindowDrawList()->AddCircleFilled(Offset(start, ui.Px(3), 0), ui.Px(3), kBusy, 12);
    DrawLabel(Offset(start, mark, -ImGui::GetTextLineHeight() * .5f), name, textWidth, state.scene ? kText : kMuted);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip) && ImGui::BeginTooltip())
    {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ui.Px(360));
        ImGui::TextUnformatted(name);
        ImGui::PopTextWrapPos();
        if (state.dirty)
            ImGui::TextColored(Color(kBusy), "Unsaved changes");
        ImGui::EndTooltip();
    }
}

void CompactCommands(const CommandState& enabled, Actions& actions, float gap)
{
    if (ImGui::Button("File"))
        ImGui::OpenPopup("File commands");
    if (ImGui::BeginPopup("File commands"))
    {
        actions.openScene |= ImGui::MenuItem("Open scene", nullptr, false, enabled.open);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
            ImGui::SetTooltip("%s", kOpenSceneHint);
        actions.openEnvironment |= ImGui::MenuItem("Open HDR", nullptr, false, enabled.open);
        ImGui::Separator();
        actions.save |= ImGui::MenuItem("Save", "Ctrl+S", false, enabled.save);
        actions.saveAs |= ImGui::MenuItem("Save As", "Ctrl+Shift+S", false, enabled.saveAs);
        ImGui::EndPopup();
    }
    ImGui::SameLine(0, gap);
    if (ImGui::Button("Edit"))
        ImGui::OpenPopup("Edit commands");
    if (ImGui::BeginPopup("Edit commands"))
    {
        actions.undo |= ImGui::MenuItem("Undo", "Ctrl+Z", false, enabled.undo);
        actions.redo |= ImGui::MenuItem("Redo", "Ctrl+Y", false, enabled.redo);
        ImGui::EndPopup();
    }
}

void TopBar(const Metrics& ui, const PanelState& state, float height, Actions& actions)
{
    if (Panel("Toolbar", {0, height}, kPanel, ui.Px(12, 8), kFixed))
    {
        const auto enabled = Commands(state);
        const float width = ImGui::GetContentRegionAvail().x;
        const float gap = ui.Px(6);
        const float groupGap = ui.Px(14);
        const bool wide = width >= ui.Px(740);
        if (width >= ui.Px(225))
        {
            const auto pos = ImGui::GetCursorScreenPos();
            const auto line = ImGui::GetFrameHeight();
            ImGui::Dummy({ui.Px(22), line});
            Iris(ui, Offset(pos, ui.Px(9), line * .5f), ui.Px(8), kAccent);
            ImGui::SameLine(0, ui.Px(3));
            if (wide)
            {
                ui.PushFont(17);
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted("Peanut Studio");
                ImGui::PopFont();
                ImGui::SameLine(0, groupGap);
            }
        }

        if (wide)
        {
            actions.openScene |= CommandButton("Open scene", enabled.open, kOpenSceneHint);
            ImGui::SameLine(0, gap);
            actions.openEnvironment |=
                CommandButton("Open HDR", enabled.open, "Load an HDR environment for scene lighting");
            ImGui::SameLine(0, groupGap);
            actions.save |= CommandButton("Save", enabled.save, "Save project (Ctrl+S)");
            ImGui::SameLine(0, gap);
            actions.saveAs |= CommandButton("Save As", enabled.saveAs, "Save to a new project file (Ctrl+Shift+S)");
            ImGui::SameLine(0, groupGap);
            actions.undo |= CommandButton("Undo", enabled.undo, "Undo (Ctrl+Z)");
            ImGui::SameLine(0, gap);
            actions.redo |= CommandButton("Redo", enabled.redo, "Redo (Ctrl+Y or Ctrl+Shift+Z)");
        }
        else
            CompactCommands(enabled, actions, gap);

        ImGui::SameLine(0, groupGap);
        ProjectLabel(ui, state);
    }
    ImGui::EndChild();
}

void ProjectShortcuts(const PanelState& state, Actions& actions)
{
    if (state.loading || ImGui::GetIO().WantTextInput || ImGui::IsAnyItemActive() ||
        ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) || actions.openScene ||
        actions.openEnvironment || actions.save || actions.saveAs || actions.undo || actions.redo)
        return;
    const auto enabled = Commands(state);
    if (enabled.save)
        actions.save = ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S);
    if (enabled.saveAs)
        actions.saveAs = ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_S);
    if (enabled.undo)
        actions.undo = ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Z);
    if (enabled.redo)
    {
        actions.redo = ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Y);
        actions.redo |= ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z);
    }
}

void ErrorBar(const Metrics& ui, const std::string& error, float height, Actions& actions)
{
    const auto padding = ui.Px(12, 6);
    if (Panel("Problem", {0, height}, kErrorBg, padding, kFixed))
    {
        const float viewportWidth = ImGui::GetContentRegionAvail().x;
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(Color(kError), "Action failed");
        ImGui::SameLine();
        const float dismissWidth = ImGui::CalcTextSize("Dismiss").x + ImGui::GetStyle().FramePadding.x * 2;
        ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), padding.x + viewportWidth - dismissWidth));
        actions.dismiss |= ImGui::Button("Dismiss");
        if (Panel("Error details", {0, 0}, kErrorBg, {0, 0}))
        {
            ImGui::PushTextWrapPos(0);
            ImGui::TextUnformatted(error.c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::EndChild();
    }
    ImGui::EndChild();
}

void StatusBar(const Metrics& ui, const PanelState& state, float height)
{
    if (Panel("Status", {0, height}, kShell, ui.Px(12, 5), kFixed))
    {
        ui.PushFont(12);
        const auto pos = ImGui::GetCursorScreenPos();
        const float width = ImGui::GetContentRegionAvail().x;
        const auto indicator =
            !state.error.empty() ? kError : (state.busy ? kBusy : (state.texture ? kAccent : kMuted));
        ImGui::GetWindowDrawList()->AddCircleFilled(Offset(pos, ui.Px(4), ImGui::GetFontSize() * .5f), ui.Px(3),
                                                    indicator, 12);
        const std::string_view status =
            !state.error.empty()
                ? "Action failed"
                : (!state.status.empty()
                       ? std::string_view(state.status)
                       : (state.busy
                              ? "Working..."
                              : (state.texture ? "Preview ready" : (state.scene ? "Scene open" : "No scene open"))));
        char dimensions[48]{};
        if (state.texture && state.width && state.height && width > ui.Px(220))
            std::snprintf(dimensions, sizeof(dimensions), "%u x %u px", state.width, state.height);
        const float labelWidth = ImGui::CalcTextSize(dimensions).x;
        const float inset = ui.Px(14);
        DrawLabel(Offset(pos, inset, 0), status, width - inset - (labelWidth ? labelWidth + inset : 0), kMuted);
        DrawLabel(Offset(pos, width - labelWidth, 0), dimensions, labelWidth + 1, kMuted);
        ImGui::PopFont();
    }
    ImGui::EndChild();
}
}

void Style()
{
    auto& c = ImGui::GetStyle().Colors;
    c[ImGuiCol_Text] = Color(kText);
    c[ImGuiCol_TextDisabled] = Color(kMuted);
    c[ImGuiCol_WindowBg] = Color(kShell);
    c[ImGuiCol_ChildBg] = Color(kPanel);
    c[ImGuiCol_PopupBg] = Color(kPanel);
    c[ImGuiCol_Border] = Color(kRule);
    c[ImGuiCol_FrameBg] = Color(kField);
    c[ImGuiCol_FrameBgHovered] = Color(kHover);
    c[ImGuiCol_FrameBgActive] = Color(kHover);
    c[ImGuiCol_ScrollbarBg] = Color(kPanel);
    c[ImGuiCol_ScrollbarGrab] = Color(kRule);
    c[ImGuiCol_ScrollbarGrabHovered] = c[ImGuiCol_ScrollbarGrabActive] = Color(kMuted);
    c[ImGuiCol_CheckMark] = Color(kAccent);
    c[ImGuiCol_SliderGrab] = c[ImGuiCol_SliderGrabActive] = Color(kAccent);
    c[ImGuiCol_Button] = Color(kField);
    c[ImGuiCol_ButtonHovered] = Color(kHover);
    c[ImGuiCol_ButtonActive] = Color(IM_COL32(74, 93, 90, 255));
    c[ImGuiCol_Header] = Color(IM_COL32(54, 79, 72, 255));
    c[ImGuiCol_HeaderHovered] = c[ImGuiCol_HeaderActive] = Color(kHover);
    c[ImGuiCol_Separator] = Color(kRule);
    c[ImGuiCol_SeparatorHovered] = c[ImGuiCol_SeparatorActive] = Color(kMuted);
    c[ImGuiCol_TextSelectedBg] = Color(IM_COL32(89, 129, 117, 255));
    c[ImGuiCol_TextLink] = c[ImGuiCol_InputTextCursor] = c[ImGuiCol_NavCursor] = Color(kAccent);
}

Actions Draw(PanelState& state)
{
    Actions actions;
    HistoryFrame history(state, actions);
    const auto* viewport = ImGui::GetMainViewport();
    // Use GLFW's monitor DPI as reported by ImGui, not the framebuffer resolution.
    const float dpi = viewport->DpiScale;
    const Metrics ui{std::isfinite(dpi) && dpi > 0 ? dpi : 1.0f};
    const ScopedSizing sizing(ui);
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::SetNextWindowViewport(viewport->ID);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    const bool visible =
        ImGui::Begin("Peanut Studio###PeanutStudioEditor", nullptr,
                     kFixed | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
                         ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking);
    ImGui::PopStyleVar();
    if (visible)
    {
        ui.PushFont(14);
        const auto size = ImGui::GetContentRegionAvail();
        const float header = ImGui::GetFrameHeight() + ui.Px(18);
        const float footer = ImGui::GetTextLineHeight() + ui.Px(10);
        TopBar(ui, state, header, actions);
        if (!state.error.empty())
        {
            const float errorHeight = std::clamp(size.y * .20f, ui.Px(62), ui.Px(110));
            ErrorBar(ui, state.error, errorHeight, actions);
        }

        const float gap = ui.Px(1);
        const bool wide = size.x >= ui.Px(870);
        auto* storage = ImGui::GetStateStorage();
        const auto tabKey = ImGui::GetID("Compact panel");
        int tab = storage->GetInt(tabKey, 1);
        if (!wide && Panel("Compact navigation", {0, header - ui.Px(7)}, kPanel, ui.Px(8, 5), kFixed))
        {
            constexpr std::array labels{"Scene", "Viewport", "Inspector"};
            const float available = ImGui::GetContentRegionAvail().x - 2 * gap;
            const std::array textWidths{ImGui::CalcTextSize(labels[0]).x, ImGui::CalcTextSize(labels[1]).x,
                                        ImGui::CalcTextSize(labels[2]).x};
            const float spare = (available - textWidths[0] - textWidths[1] - textWidths[2]) / 3;
            const float evenWidth = std::floor(available / 3);
            const auto maxText = *std::ranges::max_element(textWidths);
            const auto framePadding = ImGui::GetStyle().FramePadding;
            const bool evenTabs = evenWidth >= maxText + 2 * framePadding.x;
            if (!evenTabs)
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                                    ImVec2(std::clamp(std::floor(spare) * .5f, 0.0f, framePadding.x), framePadding.y));
            for (std::size_t i = 0; i < labels.size(); ++i)
            {
                if (i)
                    ImGui::SameLine(0, gap);
                const float width = evenTabs ? evenWidth : std::max(1.0f, std::floor(textWidths[i] + spare));
                const int index = static_cast<int>(i);
                if (Segment(labels[i], tab == index, width))
                    tab = index;
            }
            if (!evenTabs)
                ImGui::PopStyleVar();
            storage->SetInt(tabKey, tab);
        }
        if (!wide)
            ImGui::EndChild();

        const auto pad = ui.Px(12, 10);
        const auto panelSpacing = ui.Px(6, 5);
        const float height = std::max(1.0f, ImGui::GetContentRegionAvail().y - footer - panelSpacing.y);
        if (wide)
        {
            const float left = std::clamp(std::floor(size.x * .19f), ui.Px(184), ui.Px(264));
            const float right = std::clamp(std::floor(size.x * .22f), ui.Px(245), ui.Px(330));
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, panelSpacing);
            if (Panel("Outliner", {left, height}, kPanel, pad, kFixed))
                Outliner(ui, state);
            ImGui::EndChild();
            ImGui::SameLine(0, gap);
            if (Panel("Viewport", {size.x - left - right - 2 * gap, height}, kPanel, pad, kFixed))
                Viewport(ui, state, actions);
            ImGui::EndChild();
            ImGui::SameLine(0, gap);
            if (Panel("Inspector", {right, height}, kPanel, pad, kFixed))
                Inspector(ui, state, actions, history);
            ImGui::EndChild();
            ImGui::PopStyleVar();
        }
        else
        {
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, panelSpacing);
            if (tab == 0)
            {
                if (Panel("Outliner", {0, height}, kPanel, pad, kFixed))
                    Outliner(ui, state);
            }
            else if (tab == 2)
            {
                if (Panel("Inspector", {0, height}, kPanel, pad, kFixed))
                    Inspector(ui, state, actions, history);
            }
            else if (Panel("Viewport", {0, height}, kPanel, pad, kFixed))
                Viewport(ui, state, actions);
            ImGui::EndChild();
            ImGui::PopStyleVar();
        }
        StatusBar(ui, state, footer);
        ProjectShortcuts(state, actions);
        ImGui::PopFont();
    }
    ImGui::End();
    return actions;
}
}
