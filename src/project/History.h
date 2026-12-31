#pragma once

#include "Workspace.h"

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <list>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace studio
{
// Workspace contains editable metadata and indices, never the source mesh or image data.
class History
{
public:
    static constexpr std::size_t kCapacity = 64;

    void Reset() noexcept
    {
        m_Undo.clear();
        m_Redo.clear();
        m_Current = m_Saved = m_Next = m_Group = 0;
        m_Editing = false;
    }

    // Call immediately before a write. If that write fails, Cancel restores the open step.
    void Before(const Workspace& workspace, uint64_t group = 0, bool affectsScene = true)
    {
        if (group && group == m_Group)
        {
            m_Undo.back().affectsScene |= affectsScene;
            return;
        }
        if (m_Next == std::numeric_limits<uint64_t>::max())
            throw std::overflow_error("No free history revision");

        // Capture first: a failed allocation must not commit an open step or erase redo.
        m_Undo.emplace_back(workspace, m_Current, affectsScene);
        if (m_Editing)
            m_Redo.clear();
        // Keep one extra snapshot until commit so Cancel can preserve the oldest step.
        if (m_Undo.size() > kCapacity + 1)
            m_Undo.pop_front();
        m_Current = ++m_Next;
        m_Group = group;
        m_Editing = true;
    }

    void EndGroup() noexcept
    {
        if (!m_Editing)
            return;
        m_Redo.clear();
        if (m_Undo.size() > kCapacity)
            m_Undo.pop_front();
        m_Group = 0;
        m_Editing = false;
    }

    // Roll back the entire open step, including all writes in a merged group.
    // Do not call if Before itself threw; in that case no history was changed.
    void Cancel(Workspace& workspace) noexcept
    {
        if (!m_Editing)
            return;
        Restore(workspace, m_Undo.back());
        m_Undo.pop_back();
        m_Group = 0;
        m_Editing = false;
    }

    bool Undo(Workspace& workspace) noexcept
    {
        if (!CanUndo())
            return false;
        EndGroup();
        Restore(workspace, m_Undo.back());
        m_Redo.splice(m_Redo.end(), m_Undo, std::prev(m_Undo.end()));
        return true;
    }

    bool Redo(Workspace& workspace) noexcept
    {
        if (!CanRedo())
            return false;
        Restore(workspace, m_Redo.back());
        m_Undo.splice(m_Undo.end(), m_Redo, std::prev(m_Redo.end()));
        return true;
    }

    bool CanUndo() const noexcept { return !m_Undo.empty(); }
    bool CanRedo() const noexcept { return !m_Editing && !m_Redo.empty(); }
    // Query the next step before traversing it; an unavailable step cannot affect the scene.
    bool UndoAffectsScene() const noexcept { return CanUndo() && m_Undo.back().affectsScene; }
    bool RedoAffectsScene() const noexcept { return CanRedo() && m_Redo.back().affectsScene; }
    bool Dirty() const noexcept { return m_Current != m_Saved; }

    // A save completes asynchronously. Only this history can issue a checkpoint;
    // a later edit must remain dirty when the earlier snapshot reaches disk.
    class Checkpoint
    {
        friend class History;
        explicit Checkpoint(uint64_t revision) : m_Revision(revision) {}
        uint64_t m_Revision;
    };

    Checkpoint BeginSave() noexcept
    {
        EndGroup();
        return Checkpoint(m_Current);
    }

    void MarkSaved(Checkpoint checkpoint) noexcept { m_Saved = checkpoint.m_Revision; }

    void MarkSaved() noexcept
    {
        EndGroup();
        m_Saved = m_Current;
    }

private:
    struct Entry
    {
        Workspace workspace;
        uint64_t revision;
        bool affectsScene;
    };

    static_assert(std::is_nothrow_swappable_v<Workspace>);

    void Restore(Workspace& workspace, Entry& entry) noexcept
    {
        std::swap(workspace, entry.workspace);
        std::swap(m_Current, entry.revision);
    }

    std::list<Entry> m_Undo, m_Redo;
    uint64_t m_Current{}, m_Saved{}, m_Next{}, m_Group{};
    bool m_Editing{};
};
}
