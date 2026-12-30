#include "Panels.h"
#include "../project/History.h"
#include "ViewportInput.h"
#include "../project/Workspace.h"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <exception>
#include <limits>
#include <map>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace studio
{
namespace
{
constexpr ImU32 kShell = IM_COL32(23, 26, 29, 255);
constexpr ImU32 kPanel = IM_COL32(32, 36, 40, 255);
constexpr ImU32 kCanvas = IM_COL32(15, 18, 21, 255);
constexpr ImU32 kField = IM_COL32(43, 49, 54, 255);
constexpr ImU32 kHover = IM_COL32(55, 65, 69, 255);
constexpr ImU32 kRule = IM_COL32(55, 62, 67, 255);
constexpr ImU32 kText = IM_COL32(236, 241, 239, 255);
constexpr ImU32 kMuted = IM_COL32(165, 179, 182, 255);
constexpr ImU32 kAccent = IM_COL32(192, 235, 220, 255);
constexpr ImU32 kInk = IM_COL32(18, 41, 36, 255);
constexpr ImU32 kError = IM_COL32(255, 187, 165, 255);
constexpr ImU32 kErrorBg = IM_COL32(60, 39, 37, 255);
constexpr ImU32 kBusy = IM_COL32(241, 203, 145, 255);

constexpr auto kFixed = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
constexpr auto kPad = ImGuiChildFlags_AlwaysUseWindowPadding;
constexpr std::size_t kNoRow = std::numeric_limits<std::size_t>::max();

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

void Line(std::string_view text, ImU32 color = kMuted)
{
    const auto limit = ImGui::GetContentRegionAvail().x;
    const auto pos = ImGui::GetCursorScreenPos();
    ImGui::Dummy({std::max(0.0f, limit), ImGui::GetTextLineHeight()});
    DrawLabel(pos, text, limit, color);
    if (!text.empty() && ImGui::IsItemHovered() &&
        ImGui::CalcTextSize(text.data(), text.data() + text.size()).x > limit)
        ImGui::SetTooltip("%.*s", static_cast<int>(text.size()), text.data());
}

bool Panel(const char* id, ImVec2 size, ImU32 color, ImVec2 padding, ImGuiWindowFlags flags = 0)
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

void Cube(const Metrics& ui, ImVec2 center, ImU32 color)
{
    auto* draw = ImGui::GetWindowDrawList();
    const auto point = [&](float x, float y) { return Offset(center, x * ui.dpi, y * ui.dpi); };
    const std::array corners{point(0, -6), point(5, -3), point(5, 3), point(0, 6), point(-5, 3), point(-5, -3)};
    draw->AddPolyline(corners.data(), static_cast<int>(corners.size()), color, ui.dpi, ImDrawFlags_Closed);
    draw->AddLine(center, corners[1], color, ui.dpi);
    draw->AddLine(center, corners[3], color, ui.dpi);
    draw->AddLine(center, corners[5], color, ui.dpi);
}

void Chevron(const Metrics& ui, ImVec2 center, bool open, ImU32 color)
{
    const auto point = [&](float x, float y) { return Offset(center, x * ui.dpi, y * ui.dpi); };
    const auto points = open ? std::array{point(-3, -2), point(0, 1), point(3, -2)}
                             : std::array{point(-1, -3), point(2, 0), point(-1, 3)};
    ImGui::GetWindowDrawList()->AddPolyline(points.data(), 3, color, 1.3f * ui.dpi);
}

void Title(const Metrics& ui, const char* title, std::string_view detail = {})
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

constexpr const char* kOpenSceneHint = "Open a .peanut project or a .glb or .gltf scene";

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

enum class RowKind
{
    Node,
    Mesh
};
struct TreeRow
{
    RowKind kind{};
    std::uint64_t id{};
    std::size_t node = kNoRow, instance = kNoRow, parent = kNoRow, depth = kNoRow;
    std::vector<std::size_t> children;
};

struct TreeIndex
{
    ImGuiContext* context{};
    const Workspace* workspace{};
    std::uint64_t document{}, selection{};
    std::size_t nodeCount{}, instanceCount{};
    std::vector<TreeRow> rows;
    std::vector<std::size_t> roots, visible;
    std::unordered_map<std::uint64_t, std::size_t> objects;
    std::unordered_set<std::uint64_t> nodeToggles, meshToggles;
    bool refresh{};

    auto& Toggles(const TreeRow& row) { return row.kind == RowKind::Mesh ? meshToggles : nodeToggles; }

    bool IsOpen(const TreeRow& row) { return (row.depth < 2) != Toggles(row).contains(row.id); }

    void Toggle(const TreeRow& row)
    {
        auto& toggles = Toggles(row);
        if (!toggles.erase(row.id))
            toggles.insert(row.id);
        refresh = true;
    }

    void AddObject(std::size_t row, const Instance& item, std::size_t instance)
    {
        rows[row].id = item.object.id;
        rows[row].instance = instance;
        objects.emplace(item.object.id, row);
    }

    void Build(const Workspace& scene)
    {
        rows.clear();
        roots.clear();
        objects.clear();
        rows.reserve(scene.nodes.size() + scene.instances.size());
        objects.reserve(scene.instances.size());

        if (scene.nodes.empty())
        {
            std::map<unsigned, std::vector<std::size_t>> meshes;
            for (std::size_t i = 0; i < scene.instances.size(); ++i)
                meshes[scene.instances[i].object.mesh].push_back(i);
            for (const auto& [mesh, instances] : meshes)
            {
                const auto root = rows.size();
                roots.push_back(root);
                rows.emplace_back();
                rows[root].kind = RowKind::Mesh;
                rows[root].id = mesh;
                rows[root].depth = 0;
                for (const auto instance : instances)
                {
                    const auto row = rows.size();
                    rows.emplace_back();
                    AddObject(row, scene.instances[instance], instance);
                    rows[row].parent = root;
                    rows[row].depth = 1;
                    rows[root].children.push_back(row);
                }
            }
        }
        else
        {
            std::unordered_map<std::uint64_t, std::size_t> nodes;
            nodes.reserve(scene.nodes.size());
            rows.resize(scene.nodes.size());
            for (std::size_t i = 0; i < scene.nodes.size(); ++i)
            {
                rows[i].id = scene.nodes[i].id;
                rows[i].node = i;
                nodes.emplace(rows[i].id, i);
            }
            for (std::size_t i = 0; i < scene.nodes.size(); ++i)
            {
                const auto parent = nodes.find(scene.nodes[i].parent);
                if (scene.nodes[i].parent != 0 && parent != nodes.end() && parent->second != i)
                    rows[parent->second].children.push_back(i);
                else
                    roots.push_back(i);
            }
            for (std::size_t i = 0; i < scene.instances.size(); ++i)
            {
                const auto found = nodes.find(scene.instances[i].object.id);
                if (found != nodes.end())
                    AddObject(found->second, scene.instances[i], i);
                else
                {
                    const auto row = rows.size();
                    rows.emplace_back();
                    AddObject(row, scene.instances[i], i);
                    roots.push_back(row);
                }
            }
            // Assign depths iteratively. Detach back edges so even malformed input
            // cannot loop in flattening or when revealing a picked object.
            std::vector<std::size_t> pending;
            const auto visit = [&](std::size_t root)
            {
                rows[root].depth = 0;
                pending.push_back(root);
                while (!pending.empty())
                {
                    const auto i = pending.back();
                    pending.pop_back();
                    auto& row = rows[i];
                    std::erase_if(row.children,
                                  [&](std::size_t child)
                                  {
                                      if (rows[child].depth != kNoRow)
                                          return true;
                                      rows[child].depth = row.depth + 1;
                                      rows[child].parent = i;
                                      pending.push_back(child);
                                      return false;
                                  });
                }
            };
            for (const auto root : roots)
                visit(root);
            for (std::size_t i = 0; i < rows.size(); ++i)
                if (rows[i].depth == kNoRow)
                {
                    roots.push_back(i);
                    visit(i);
                }
        }
        refresh = true;
    }

    bool Update(const Workspace& scene, std::uint64_t currentDocument)
    {
        const auto ctx = ImGui::GetCurrentContext();
        const bool newDocument = context != ctx || workspace != &scene || document != currentDocument;
        if (newDocument)
        {
            *this = {};
            context = ctx;
            workspace = &scene;
            document = currentDocument;
        }
        if (newDocument || nodeCount != scene.nodes.size() || instanceCount != scene.instances.size())
        {
            nodeCount = scene.nodes.size();
            instanceCount = scene.instances.size();
            Build(scene);
        }
        return newDocument;
    }

    std::size_t Reveal(std::uint64_t id)
    {
        selection = id;
        if (!id)
            return kNoRow;
        const auto found = objects.find(id);
        if (found == objects.end())
            return kNoRow;
        for (auto i = rows[found->second].parent; i != kNoRow; i = rows[i].parent)
            if (!IsOpen(rows[i]))
                Toggle(rows[i]);
        return found->second;
    }

    void Flatten()
    {
        if (!refresh)
            return;
        refresh = false;
        visible.clear();
        std::vector<std::size_t> pending(roots.rbegin(), roots.rend());
        while (!pending.empty())
        {
            const auto i = pending.back();
            pending.pop_back();
            visible.push_back(i);
            const auto& row = rows[i];
            if (IsOpen(row))
                pending.insert(pending.end(), row.children.rbegin(), row.children.rend());
        }
    }
};

void SceneTree(const Metrics& ui, Workspace& scene, std::uint64_t document, bool locked)
{
    static TreeIndex index;
    const bool newDocument = index.Update(scene, document);
    const auto reveal = scene.selected != index.selection ? index.Reveal(scene.selected) : kNoRow;
    index.Flatten();

    const float spacing = ImGui::GetStyle().ItemSpacing.y;
    const float height = std::floor(ImGui::GetFrameHeight());
    if (newDocument)
        ImGui::SetScrollY(0);
    if (reveal != kNoRow)
    {
        const auto target = std::ranges::find(index.visible, reveal);
        if (target != index.visible.end())
        {
            const auto y = static_cast<float>(target - index.visible.begin()) * (height + spacing);
            // Keep the scroll position when the newly selected row is already visible.
            if (y < ImGui::GetScrollY() || y + height > ImGui::GetScrollY() + ImGui::GetWindowHeight() - ui.Px(14))
                ImGui::SetScrollY(std::max(0.0f, y - ImGui::GetWindowHeight() * .35f));
        }
    }

    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(index.visible.size()), height + spacing);
    while (clipper.Step())
    {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
        {
            const auto& row = index.rows[index.visible[static_cast<std::size_t>(i)]];
            const auto id = std::to_string(row.id);
            ImGui::PushID(row.kind == RowKind::Mesh ? "mesh" : "node");
            ImGui::PushID(id.c_str());
            const bool instance = row.instance != kNoRow;
            const bool selected = instance && scene.selected == row.id;
            const auto start = ImGui::GetCursorPosX();
            const float indent = std::min(static_cast<float>(row.depth) * ui.Px(12),
                                          std::max(0.0f, ImGui::GetContentRegionAvail().x - ui.Px(120)));
            ImGui::SetCursorPosX(start + indent);
            const bool branch = !row.children.empty();
            const float caretWidth = ui.Px(18);
            if (branch && instance)
            {
                const auto pos = ImGui::GetCursorScreenPos();
                ImGui::PushStyleColor(ImGuiCol_Button, Color(kPanel));
                if (ImGui::Button("##expand", {caretWidth, height}))
                    index.Toggle(row);
                ImGui::PopStyleColor();
                Chevron(ui, Offset(pos, ui.Px(8), height * .5f), index.IsOpen(row), kMuted);
                ImGui::SameLine(0, 0);
            }

            const auto pos = ImGui::GetCursorScreenPos();
            const float width = ImGui::GetContentRegionAvail().x;
            if (selected)
            {
                ImGui::PushStyleColor(ImGuiCol_Header, Color(kAccent));
                ImGui::PushStyleColor(ImGuiCol_HeaderHovered, Color(kAccent));
                ImGui::PushStyleColor(ImGuiCol_HeaderActive, Color(kAccent));
            }
            ImGui::BeginDisabled(locked && instance);
            if (!instance && !branch)
                ImGui::Dummy({width, height});
            else if (ImGui::Selectable("##row", selected, 0, {width, height}))
            {
                if (instance)
                {
                    if (!selected)
                        scene.Select(row.id);
                    index.selection = scene.selected;
                }
                else
                    index.Toggle(row);
            }
            ImGui::EndDisabled();
            if (selected)
                ImGui::PopStyleColor(3);

            const auto center = Offset(pos, ui.Px(8), height * .5f);
            const auto color = selected ? kInk : kMuted;
            const float textStart = ui.Px(18);
            if (instance)
                Cube(ui, center, color);
            else if (branch)
                Chevron(ui, center, index.IsOpen(row), color);
            else
                ImGui::GetWindowDrawList()->AddCircleFilled(center, ui.Px(2), color, 8);

            std::string meshName;
            std::string_view name = "Unnamed node";
            if (row.kind == RowKind::Mesh)
            {
                meshName = "Mesh " + std::to_string(row.id + 1);
                name = meshName;
            }
            else if (instance)
            {
                const auto& label = scene.instances[row.instance].name;
                name = label.empty() ? "Unnamed object" : label.c_str();
            }
            else if (row.node != kNoRow && !scene.nodes[row.node].name.empty())
                name = scene.nodes[row.node].name;
            if (row.kind == RowKind::Mesh && width >= ui.Px(105))
            {
                const auto count = std::to_string(row.children.size());
                const auto countWidth = ImGui::CalcTextSize(count.c_str()).x;
                DrawLabel(Offset(pos, width - countWidth - ui.Px(5), (height - ImGui::GetFontSize()) * .5f), count,
                          countWidth + 1, kMuted);
                DrawLabel(Offset(pos, textStart, (height - ImGui::GetFontSize()) * .5f), name,
                          width - textStart - countWidth - ui.Px(12), kText);
            }
            else
                DrawLabel(Offset(pos, textStart, (height - ImGui::GetFontSize()) * .5f), name,
                          width - textStart - ui.Px(5), selected ? kInk : kText);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("%.*s", static_cast<int>(name.size()), name.data());
            ImGui::PopID();
            ImGui::PopID();
        }
    }
}

void Outliner(const Metrics& ui, PanelState& state)
{
    Title(ui, "Scene", state.sceneName.empty() ? (state.scene ? "Untitled scene" : "No scene open") : state.sceneName);
    ImGui::Separator();
    if (!state.scene)
    {
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(Color(kMuted), "Objects appear here when you open a project or scene.");
        ImGui::PopTextWrapPos();
        return;
    }
    if (state.scene->nodes.empty() && state.scene->instances.empty())
    {
        Line("This scene has no objects.");
        return;
    }
    ui.PushFont(12);
    const auto count = state.scene->instances.size();
    Line(std::to_string(count) + (count == 1 ? " object" : " objects"));
    ImGui::PopFont();

    if (Panel("Hierarchy", {0, 0}, kPanel, ui.Px(0, 1)))
        SceneTree(ui, *state.scene, state.document, state.loading);
    ImGui::EndChild();
}

void Section(const Metrics& ui, const char* label)
{
    ImGui::Spacing();
    ImGui::Separator();
    ui.PushFont(15);
    ImGui::TextUnformatted(label);
    ImGui::PopFont();
}

void OptionHint(const Metrics& ui, const char* text)
{
    ui.PushFont(12);
    ImGui::PushStyleColor(ImGuiCol_Text, Color(kMuted));
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

int ResizeName(ImGuiInputTextCallbackData* data)
{
    auto& value = *static_cast<std::string*>(data->UserData);
    value.resize(static_cast<std::size_t>(data->BufTextLen));
    data->Buf = value.data();
    return 0;
}

bool DragMoved(ImGuiMouseButton button)
{
    const auto delta = ImGui::GetIO().MouseDelta;
    // MouseDelta can include movement that happened before the initial press.
    return ImGui::IsItemActive() && !ImGui::IsMouseClicked(button) && (delta.x != 0 || delta.y != 0) &&
           ImGui::IsMouseDragging(button, 0.0f);
}

struct ValueEdit
{
    bool changed{}, dragging{};
    ImGuiID item{};
    bool active{};

    void Add(bool edited)
    {
        changed |= edited;
        dragging |= edited && DragMoved(ImGuiMouseButton_Left);
    }

    void Merge(ValueEdit other)
    {
        if (!other.changed)
            return;
        if (!changed)
            *this = other;
        else
        {
            dragging |= other.dragging;
            if (item != other.item)
            {
                item = 0;
                active = false;
            }
        }
    }
};

class HistoryFrame
{
public:
    HistoryFrame(PanelState& state, Actions& actions)
        : m_State(state), m_Actions(actions), m_Group(state.historyGesture)
    {
        const auto context = ImGui::GetCurrentContext();
        if (m_Group.context != context || m_Group.history != state.history || m_Group.workspace != state.scene ||
            m_Group.document != state.document)
        {
            // Close the old gesture only through the current, live History.
            if (m_Group.history == state.history)
                End();
            m_Group = {context, state.history, state.scene, state.document};
        }
        if (state.loading)
            End();
    }

    ~HistoryFrame()
    {
        if (!m_Active || m_Actions.openScene || m_Actions.openEnvironment || m_Actions.save || m_Actions.saveAs ||
            m_Actions.undo || m_Actions.redo)
            End();
    }

    HistoryFrame(const HistoryFrame&) = delete;
    HistoryFrame& operator=(const HistoryFrame&) = delete;

    void Watch(ValueEdit& edit, ImGuiID id)
    {
        edit.item = id;
        // A text field can be immediately reactivated after Enter; finish the old
        // step after any final change reported in the same frame.
        edit.active = ImGui::IsItemActive() && !ImGui::IsItemDeactivated();
        if (m_Group.item == id)
            m_Active = edit.active;
    }

    template <class Edit> bool Apply(ValueEdit input, bool affectsScene, Edit&& write)
    {
        if (!input.changed || m_State.loading || !m_State.scene)
            return false;
        const ImGuiID id = input.active || m_Group.item == input.item ? input.item : 0;
        if (m_Group.item != id)
            End();
        bool armed = false;
        try
        {
            if (m_State.history)
            {
                m_State.history->Before(*m_State.scene, id, affectsScene);
                armed = true;
            }
            write();
            if (armed && id)
            {
                m_Group.item = id;
                m_Group.affectsScene |= affectsScene;
                m_Active = input.active;
            }
            else if (armed)
                m_State.history->EndGroup();
            return true;
        }
        catch (const std::exception& error)
        {
            if (armed)
            {
                m_State.history->Cancel(*m_State.scene);
                if (m_Group.affectsScene)
                {
                    // Cancel rolls back every prior write in the active group.
                    m_Actions.render = m_Actions.sceneChanged = true;
                    m_Actions.motion = false;
                }
                m_Group.item = 0;
                m_Group.affectsScene = false;
            }
            m_State.error = error.what();
            return false;
        }
    }

private:
    void End() noexcept
    {
        if (m_Group.item && m_State.history)
            m_State.history->EndGroup();
        m_Group.item = 0;
        m_Group.affectsScene = false;
    }

    PanelState& m_State;
    Actions& m_Actions;
    PanelState::HistoryGesture& m_Group;
    bool m_Active{};
};

void RecordRender(Actions& actions, ValueEdit edit, bool sceneChanged = false)
{
    if (!edit.changed)
        return;
    actions.render = true;
    actions.motion |= edit.dragging;
    actions.sceneChanged |= sceneChanged;
}

ValueEdit AxisFields(const Metrics& ui, const char* label, std::array<float, 3>& values, float speed,
                     const std::array<const char*, 3>& formats, HistoryFrame& history)
{
    Line(label);
    ImGui::PushID(label);
    const float gap = ui.Px(4);
    const float width = ImGui::GetContentRegionAvail().x;
    const bool stacked = width < ui.Px(176);
    const float field = std::max(1.0f, stacked ? width : std::floor((width - gap * 2) / 3));
    ValueEdit edit;
    for (int i = 0; i < 3; ++i)
    {
        if (i && !stacked)
            ImGui::SameLine(0, gap);
        ImGui::PushID(i);
        ImGui::SetNextItemWidth(field);
        const auto axis = static_cast<std::size_t>(i);
        float value = values[axis];
        const auto id = ImGui::GetID("##axis");
        ValueEdit component;
        component.Add(ImGui::DragFloat("##axis", &value, speed, 0, 0, formats[axis]) && std::isfinite(value) &&
                      value != values[axis]);
        history.Watch(component, id);
        if (component.changed)
            values[axis] = value;
        edit.Merge(component);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%g  (Ctrl-click to type)", static_cast<double>(values[axis]));
        ImGui::PopID();
    }
    ImGui::PopID();
    return edit;
}

ValueEdit FloatField(const char* label, float& value, float speed, float min, float max, const char* format = "%.2f",
                     HistoryFrame* history = nullptr)
{
    Line(label);
    ImGui::PushID(label);
    ImGui::SetNextItemWidth(-1);
    float updated = value;
    ValueEdit edit;
    const auto id = ImGui::GetID("##value");
    edit.Add(ImGui::DragFloat("##value", &updated, speed, min, max, format, ImGuiSliderFlags_AlwaysClamp) &&
             std::isfinite(updated) && updated != value);
    if (history)
        history->Watch(edit, id);
    if (edit.changed)
        value = updated;
    ImGui::PopID();
    return edit;
}

bool IntField(const char* label, int& value, int min, int max)
{
    Line(label);
    ImGui::PushID(label);
    ImGui::SetNextItemWidth(-1);
    const bool changed = ImGui::DragInt("##value", &value, .25f, min, max, "%d", ImGuiSliderFlags_AlwaysClamp);
    ImGui::PopID();
    return changed;
}

void ObjectProperties(const Metrics& ui, PanelState& state, Actions& actions, HistoryFrame& history)
{
    auto* instance = state.scene ? state.scene->Selected() : nullptr;
    if (!instance)
    {
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(Color(kMuted), state.scene ? "Select an object in the scene or viewport to edit it."
                                                      : "Open a project or scene to edit objects.");
        ImGui::PopTextWrapPos();
        return;
    }

    ImGui::PushID(std::to_string(instance->object.id).c_str());
    Section(ui, "Instance");
    Line("Name");
    ImGui::SetNextItemWidth(-1);
    auto name = instance->name;
    const auto nameId = ImGui::GetID("##Name");
    ValueEdit rename;
    rename.changed = ImGui::InputTextWithHint("##Name", "Unnamed object", name.data(), name.capacity() + 1,
                                              ImGuiInputTextFlags_CallbackResize, ResizeName, &name) &&
                     name != instance->name;
    history.Watch(rename, nameId);
    if (rename.changed && !history.Apply(rename, false, [&] { instance->name.swap(name); }))
    {
        ImGui::PopID();
        return;
    }
    if (ImGui::Button("Duplicate", {-1, 0}))
    {
        RecordRender(actions, {history.Apply({true}, true, [&] { state.scene->Duplicate(); })}, true);
        ImGui::PopID();
        return;
    }

    Section(ui, "Transform");
    auto position = instance->position;
    const auto move = AxisFields(ui, "World position", position, .01f, {"X %.2f", "Y %.2f", "Z %.2f"}, history);
    auto rotation = instance->rotation;
    const auto rotate =
        AxisFields(ui, "World rotation (degrees)", rotation, .25f, {"X %.1f", "Y %.1f", "Z %.1f"}, history);
    auto scale = instance->scale;
    const auto resize =
        FloatField("Uniform scale", scale, .01f, .001f, std::numeric_limits<float>::max(), "%.3f", &history);
    const auto writeTransform = [&](ValueEdit edit, auto& target, const auto& candidate)
    {
        if (!edit.changed)
            return true;
        if (!history.Apply(edit, true, [&] { target = candidate; }))
            return false;
        RecordRender(actions, edit, true);
        return true;
    };
    if (!writeTransform(move, instance->position, position) || !writeTransform(rotate, instance->rotation, rotation) ||
        !writeTransform(resize, instance->scale, scale))
    {
        ImGui::PopID();
        return;
    }

    Section(ui, "Material");
    const auto mesh = instance->object.mesh;
    if (mesh >= state.scene->slots.size() || state.scene->slots[mesh].empty())
        Line("No material slots.");
    else
    {
        const auto& slots = state.scene->slots[mesh];
        Line("Material slot");
        ImGui::SetNextItemWidth(-1);
        const auto current = "Slot " + std::to_string(state.scene->slot + 1u);
        if (ImGui::BeginCombo("##slot", current.c_str()))
        {
            for (std::size_t i = 0; i < slots.size(); ++i)
            {
                const auto label = "Slot " + std::to_string(i + 1);
                const bool selected = i == state.scene->slot;
                if (ImGui::Selectable(label.c_str(), selected) && !state.loading)
                    state.scene->slot = static_cast<unsigned>(i);
                if (selected)
                    ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }

        ImGui::PushID(static_cast<int>(state.scene->slot));
        const auto original = state.scene->Material();
        auto material = original;
        const auto colorFormat = ImGuiColorEditFlags_Float |
                                 (ImGui::GetContentRegionAvail().x < ui.Px(200) ? ImGuiColorEditFlags_NoInputs : 0);
        Line("Base color");
        ImGui::SetNextItemWidth(-1);
        ValueEdit baseColor;
        const auto colorId = ImGui::GetID("##base");
        baseColor.Add(ImGui::ColorEdit3("##base", material.baseColor.data(), colorFormat));
        history.Watch(baseColor, colorId);
        if (baseColor.changed)
        {
            for (auto& value : material.baseColor)
                value = std::max(0.0f, value);
            baseColor.changed = material.baseColor != original.baseColor;
        }
        const auto metallic = FloatField("Metallic", material.metallic, .005f, 0, 1, "%.2f", &history);
        const auto roughness = FloatField("Roughness", material.roughness, .005f, 0, 1, "%.2f", &history);

        std::array emission{material.emissive.x, material.emissive.y, material.emissive.z};
        Line("Emission");
        ImGui::SetNextItemWidth(-1);
        ValueEdit emissive;
        const auto emissionId = ImGui::GetID("##emission");
        emissive.Add(ImGui::ColorEdit3("##emission", emission.data(),
                                       ImGuiColorEditFlags_HDR | colorFormat | ImGuiColorEditFlags_DisplayRGB));
        history.Watch(emissive, emissionId);
        if (emissive.changed)
        {
            material.emissive = {std::max(0.0f, emission[0]), std::max(0.0f, emission[1]), std::max(0.0f, emission[2])};
            emissive.changed = material.emissive.x != original.emissive.x ||
                               material.emissive.y != original.emissive.y || material.emissive.z != original.emissive.z;
        }
        ValueEdit edit;
        edit.Merge(baseColor);
        edit.Merge(metallic);
        edit.Merge(roughness);
        edit.Merge(emissive);
        if (history.Apply(edit, true, [&] { state.scene->SetMaterial(material); }))
            RecordRender(actions, edit, true);
        ImGui::PopID();
    }
    ImGui::PopID();
}

std::string CameraName(const PanelState& state)
{
    if (state.camera != 0 && state.scene)
        for (std::size_t i = 0; i < state.scene->cameras.size(); ++i)
            if (state.scene->cameras[i].id == state.camera)
                return "Camera " + std::to_string(i + 1);
    return "Auto frame";
}

void SceneProperties(const Metrics& ui, PanelState& state, Actions& actions)
{
    Section(ui, "Camera");
    Line("View");
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##Camera", CameraName(state).c_str()))
    {
        if (ImGui::Selectable("Auto frame", state.camera == 0) && state.camera != 0)
        {
            state.camera = 0;
            actions.render = true;
        }
        if (state.camera == 0)
            ImGui::SetItemDefaultFocus();
        if (state.scene)
            for (std::size_t i = 0; i < state.scene->cameras.size(); ++i)
            {
                const auto& camera = state.scene->cameras[i];
                const auto label = "Camera " + std::to_string(i + 1) + (camera.orthographic ? " (orthographic)" : "");
                const bool selected = state.camera == camera.id;
                if (ImGui::Selectable(label.c_str(), selected) && !selected)
                {
                    state.camera = camera.id;
                    actions.render = true;
                }
                if (selected)
                    ImGui::SetItemDefaultFocus();
            }
        ImGui::EndCombo();
    }
    if (state.camera == 0)
    {
        const viewport::ViewInput home{};
        ImGui::BeginDisabled(!viewport::CanNavigate(state.scene != nullptr, state.camera) ||
                             viewport::ViewInput{state.yaw, state.pitch, state.zoom} == home);
        if (ImGui::Button("Reset view", {-1, 0}))
        {
            state.yaw = home.yaw;
            state.pitch = home.pitch;
            state.zoom = home.zoom;
            actions.render = true;
        }
        ImGui::EndDisabled();
    }

    Section(ui, "Environment");
    Line(state.environmentName.empty() || state.environmentName == "Neutral" ? "Neutral environment"
                                                                             : state.environmentName);
    RecordRender(actions, FloatField("Intensity", state.intensity, .025f, 0, 16));
    RecordRender(actions, FloatField("Rotation (degrees)", state.rotation, .25f, -180, 180, "%.1f"));

    Section(ui, "Render");
    actions.display |= FloatField("Exposure (EV)", state.exposure, .025f, -8, 8, "%+.2f").changed;
    actions.render |= IntField("Samples per pixel", state.samples, 1, 64);
    actions.render |= IntField("Max bounces", state.bounces, 1, 12);

    Section(ui, "Display");
    actions.display |= ImGui::Checkbox("Denoise", &state.denoise);
    OptionHint(ui, "Denoises the full-resolution image when the view is still. Fast previews use the raw image.");

    const float labelWidth =
        ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize("CUDA/Vulkan interop").x;
    const bool fits = ImGui::GetContentRegionAvail().x >= labelWidth;
    actions.display |=
        ImGui::Checkbox(fits ? "CUDA/Vulkan interop###Interop" : "GPU interop###Interop", &state.interop);
    OptionHint(ui, "Shares the preview image directly between CUDA and Vulkan when supported.");
}

void Inspector(const Metrics& ui, PanelState& state, Actions& actions, HistoryFrame& history)
{
    Title(ui, "Inspector");
    ImGui::Separator();
    auto* storage = ImGui::GetStateStorage();
    const auto key = ImGui::GetID("Inspector mode");
    int mode = storage->GetInt(key);
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const float width = std::max(1.0f, std::floor((ImGui::GetContentRegionAvail().x - spacing) * .5f));
    if (Segment("Object", mode == 0, width))
        mode = 0;
    ImGui::SameLine();
    if (Segment("Scene", mode == 1, width))
        mode = 1;
    storage->SetInt(key, mode);
    const auto id = std::to_string(state.document);
    ImGui::PushID(id.c_str());
    if (Panel(mode == 0 ? "Object properties" : "Scene properties", {0, 0}, kPanel, ui.Px(0, 4)))
    {
        ImGui::BeginDisabled(state.loading);
        if (mode == 0)
            ObjectProperties(ui, state, actions, history);
        else
            SceneProperties(ui, state, actions);
        ImGui::EndDisabled();
    }
    ImGui::EndChild();
    ImGui::PopID();
}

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
                RecordRender(actions, {true, true});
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
