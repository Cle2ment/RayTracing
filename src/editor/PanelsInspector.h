#pragma once

#include "Panels.h"
#include "imgui.h"

namespace studio::panels
{
struct ValueEdit;

class HistoryFrame
{
public:
    HistoryFrame(PanelState& state, Actions& actions);
    ~HistoryFrame();

    HistoryFrame(const HistoryFrame&) = delete;
    HistoryFrame& operator=(const HistoryFrame&) = delete;

    void Watch(ValueEdit& edit, ImGuiID id);
    template <class Edit> bool Apply(ValueEdit input, bool affectsScene, Edit&& write);

private:
    void End() noexcept;

    PanelState& m_State;
    Actions& m_Actions;
    PanelState::HistoryGesture& m_Group;
    bool m_Active{};
};
}
