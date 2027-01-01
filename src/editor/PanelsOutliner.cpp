#include "Panels.h"
#include "../project/Workspace.h"

#include <algorithm>
#include <utility>
#include <limits>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace studio
{
namespace
{
constexpr std::size_t kNoRow = std::numeric_limits<std::size_t>::max();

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

}

struct Outliner::Index
{
    rust::Vec<peanut_ui::Row> labels;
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

    void Update(const Workspace& scene, std::uint64_t currentDocument)
    {
        const bool newDocument = workspace != &scene || document != currentDocument;
        if (newDocument)
        {
            *this = {};
            workspace = &scene;
            document = currentDocument;
        }
        if (newDocument || nodeCount != scene.nodes.size() || instanceCount != scene.instances.size())
        {
            nodeCount = scene.nodes.size();
            instanceCount = scene.instances.size();
            Build(scene);
        }
    }

    void Reveal(std::uint64_t id)
    {
        selection = id;
        if (!id)
            return;
        const auto found = objects.find(id);
        if (found == objects.end())
            return;
        for (auto i = rows[found->second].parent; i != kNoRow; i = rows[i].parent)
            if (!IsOpen(rows[i]))
                Toggle(rows[i]);
    }

    void Flatten()
    {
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

Outliner::Outliner() : m_Index(std::make_unique<Index>())
{
}
Outliner::~Outliner() = default;

rust::Vec<peanut_ui::Row>& Outliner::Rows(const EditorState& state)
{
    if (!state.scene)
    {
        *m_Index = {};
        return m_Index->labels;
    }
    const auto& scene = *state.scene;
    auto& index = *m_Index;
    index.Update(scene, state.document);
    if (scene.selected != index.selection)
        index.Reveal(scene.selected);
    if (index.refresh)
    {
        index.Flatten();
        index.labels.clear();
        index.labels.reserve(index.visible.size());
        for (const auto i : index.visible)
        {
            const auto& row = index.rows[i];
            peanut_ui::Row item{};
            item.id = row.id;
            item.depth = static_cast<std::uint32_t>(row.depth);
            item.object = row.instance != kNoRow;
            item.branch = !row.children.empty();
            item.expanded = index.IsOpen(row);
            if (row.kind == RowKind::Mesh)
                item.label = "Mesh " + std::to_string(row.id + 1) + " (" + std::to_string(row.children.size()) + ")";
            else if (item.object)
            {
                const auto& name = scene.instances[row.instance].name;
                item.label = name.empty() ? "Unnamed object" : name;
            }
            else
            {
                const auto& name = scene.nodes[row.node].name;
                item.label = name.empty() ? "Unnamed node" : name;
            }
            index.labels.push_back(std::move(item));
        }
    }
    return index.labels;
}

void Outliner::Toggle(std::uint64_t row)
{
    if (row && row <= m_Index->visible.size())
        m_Index->Toggle(m_Index->rows[m_Index->visible[row - 1]]);
}

void Outliner::InvalidateLabels()
{
    m_Index->refresh = true;
}
}
