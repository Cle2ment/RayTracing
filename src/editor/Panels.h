#pragma once

#include "EditorEdits.h"
#include "EditorState.h"

#include <WindowUI.h>

#include <memory>

namespace studio
{
// The tree cache belongs to one window, never to a process-global UI context.
class Outliner
{
public:
    Outliner();
    ~Outliner();

    rust::Vec<peanut_ui::Row>& Rows(const EditorState& state);
    void Toggle(std::uint64_t row);
    void InvalidateLabels();

private:
    struct Index;
    std::unique_ptr<Index> m_Index;
};

class Panels
{
public:
    explicit Panels(Peanut::Application& app) : m_App(app), m_UI(app) {}

    const peanut_ui::Input& Begin() { return m_UI.Begin(); }
    Actions Draw(EditorState& state, EditorEdits& edits, void* texture, const peanut_ui::Input& input);

private:
    Peanut::Application& m_App;
    peanut_ui::WindowUI m_UI;
    Outliner m_Outliner;
    bool m_Orbiting{};
    std::uint64_t m_Document{};
};
}
