#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace rt
{
struct Material;
}

namespace studio
{
struct Actions;
struct EditorState;
class History;
struct Instance;
struct Workspace;

class EditorEdits
{
public:
    using GestureToken = std::uint64_t;
    struct Gesture
    {
        GestureToken token{};
        bool active{}, dragging{};
    };

    EditorEdits(EditorState& state, History& history) noexcept;
    EditorEdits(const EditorEdits&) = delete;
    EditorEdits& operator=(const EditorEdits&) = delete;

    void Bind(Workspace* workspace) noexcept;
    void Select(std::uint64_t id);
    void SelectSlot(unsigned slot);

    void BeginFrame() noexcept;
    // Zero means no Inspector control remained active (including loss of focus).
    void EndFrame(GestureToken active, const Actions& actions) noexcept;
    void EndGesture() noexcept;
    void ApplyHistory(Actions& actions) noexcept;

    bool Rename(std::string name, Gesture gesture, Actions& actions);
    bool Duplicate(Actions& actions);
    bool SetPosition(const std::array<float, 3>& position, Gesture gesture, Actions& actions);
    bool SetRotation(const std::array<float, 3>& rotation, Gesture gesture, Actions& actions);
    bool SetScale(float scale, Gesture gesture, Actions& actions);
    bool SetMaterial(const rt::Material& material, Gesture gesture, Actions& actions);

private:
    Workspace* Editable() noexcept;
    Instance* Selected() noexcept;
    template <class Write> bool Apply(Gesture gesture, bool affectsScene, Actions& actions, Write write);

    EditorState& m_State;
    History& m_History;
    Workspace* m_Workspace{};
    std::uint64_t m_Document{};
    GestureToken m_Gesture{};
    bool m_GestureAffectsScene{};
};
}
