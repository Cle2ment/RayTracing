#include "EditorEdits.h"
#include "EditorState.h"
#include "../project/History.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <stdexcept>

namespace studio
{
namespace
{
void CheckFinite(const std::array<float, 3>& value)
{
    if (!std::ranges::all_of(value, [](float axis) { return std::isfinite(axis); }))
        throw std::invalid_argument("Instance transform must be finite");
}
}

EditorEdits::EditorEdits(EditorState& state, History& history) noexcept : m_State(state), m_History(history)
{
}

void EditorEdits::Bind(Workspace* workspace) noexcept
{
    EndGesture();
    m_Workspace = workspace;
    m_State.scene = workspace;
    m_Document = m_State.document;
}

void EditorEdits::BeginFrame() noexcept
{
    if (m_Document != m_State.document || m_State.loading)
        EndGesture();
    m_Document = m_State.document;
}

void EditorEdits::EndFrame(GestureToken active, const Actions& actions) noexcept
{
    BeginFrame();
    if (m_Gesture != active || actions.openScene || actions.openEnvironment || actions.save || actions.saveAs ||
        actions.undo || actions.redo)
        EndGesture();
}

void EditorEdits::EndGesture() noexcept
{
    if (m_Gesture)
        m_History.EndGroup();
    m_Gesture = 0;
    m_GestureAffectsScene = false;
}

Workspace* EditorEdits::Editable() noexcept
{
    BeginFrame();
    return m_State.loading ? nullptr : m_Workspace;
}

Instance* EditorEdits::Selected() noexcept
{
    auto* workspace = Editable();
    return workspace ? workspace->Selected() : nullptr;
}

void EditorEdits::Select(std::uint64_t id)
{
    if (auto* workspace = Editable())
    {
        EndGesture();
        workspace->Select(id);
    }
}

void EditorEdits::SelectSlot(unsigned slot)
{
    const auto* instance = Selected();
    if (!instance)
        return;
    const auto mesh = instance->object.mesh;
    if (mesh < m_Workspace->slots.size() && slot < m_Workspace->slots[mesh].size() && slot != m_Workspace->slot)
    {
        EndGesture();
        m_Workspace->slot = slot;
    }
}

void EditorEdits::ApplyHistory(Actions& actions) noexcept
{
    auto* workspace = Editable();
    if (!workspace || (!actions.undo && !actions.redo))
        return;
    EndGesture();
    const bool render = actions.undo ? m_History.UndoAffectsScene() : m_History.RedoAffectsScene();
    const bool changed = actions.undo ? m_History.Undo(*workspace) : m_History.Redo(*workspace);
    if (render && changed)
    {
        actions.motion = false;
        actions.render = actions.sceneChanged = true;
    }
}

template <class Write> bool EditorEdits::Apply(Gesture gesture, bool affectsScene, Actions& actions, Write write)
{
    // A deactivating widget can still report its final value in this frame.
    const auto token = gesture.active || m_Gesture == gesture.token ? gesture.token : 0;
    if (m_Gesture != token)
        EndGesture();
    bool armed = false;
    try
    {
        m_History.Before(*m_Workspace, token, affectsScene);
        armed = true;
        write();
        if (token)
        {
            m_Gesture = token;
            m_GestureAffectsScene |= affectsScene;
        }
        else
            m_History.EndGroup();
        if (affectsScene)
        {
            actions.render = actions.sceneChanged = true;
            actions.motion |= gesture.dragging;
        }
        return true;
    }
    catch (const std::exception& error)
    {
        if (armed)
        {
            m_History.Cancel(*m_Workspace);
            if (m_GestureAffectsScene)
            {
                // A prior value in this group may already have been rendered.
                actions.render = actions.sceneChanged = true;
                actions.motion = false;
            }
            EndGesture();
        }
        m_State.error = error.what();
        return false;
    }
}

bool EditorEdits::Rename(std::string name, Gesture gesture, Actions& actions)
{
    auto* instance = Selected();
    return instance && (instance->name == name || Apply(gesture, false, actions, [&] { instance->name.swap(name); }));
}

bool EditorEdits::Duplicate(Actions& actions)
{
    return Selected() && Apply({}, true, actions, [&] { m_Workspace->Duplicate(); });
}

bool EditorEdits::SetPosition(const std::array<float, 3>& position, Gesture gesture, Actions& actions)
{
    auto* instance = Selected();
    if (!instance || instance->position == position)
        return instance != nullptr;
    return Apply(gesture, true, actions,
                 [&]
                 {
                     CheckFinite(position);
                     instance->position = position;
                 });
}

bool EditorEdits::SetRotation(const std::array<float, 3>& rotation, Gesture gesture, Actions& actions)
{
    auto* instance = Selected();
    if (!instance || instance->rotation == rotation)
        return instance != nullptr;
    return Apply(gesture, true, actions,
                 [&]
                 {
                     CheckFinite(rotation);
                     instance->rotation = rotation;
                 });
}

bool EditorEdits::SetScale(float scale, Gesture gesture, Actions& actions)
{
    auto* instance = Selected();
    if (!instance || instance->scale == scale)
        return instance != nullptr;
    return Apply(gesture, true, actions,
                 [&]
                 {
                     if (!std::isfinite(scale) || scale <= 0)
                         throw std::invalid_argument("Instance scale must be finite and positive");
                     instance->scale = scale;
                 });
}

bool EditorEdits::SetMaterial(const rt::Material& material, Gesture gesture, Actions& actions)
{
    return Selected() && Apply(gesture, true, actions, [&] { m_Workspace->SetMaterial(material); });
}
}
