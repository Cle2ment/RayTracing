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

private:
    PanelState& m_State;
    Actions& m_Actions;
    ImGuiID m_ActiveItem{};
};
}
