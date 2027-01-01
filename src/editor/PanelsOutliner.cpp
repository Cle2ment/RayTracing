#include "PanelsInternal.h"
#include "../project/Workspace.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace studio::panels
{
namespace
{
constexpr std::size_t kNoRow = std::numeric_limits<std::size_t>::max();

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

void SceneTree(const Metrics& ui, const Workspace& scene, std::uint64_t document, bool locked, EditorEdits& edits)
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
                        edits.Select(row.id);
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
}

void Outliner(const Metrics& ui, PanelState& panels)
{
    const auto& state = panels.model;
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
        SceneTree(ui, *state.scene, state.document, state.loading, panels.edits);
    ImGui::EndChild();
}
}
