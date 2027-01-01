#pragma once

#include "EditorEdits.h"
#include "EditorState.h"

namespace studio
{
// Frontend-only handles; neither participates in document or preview state.
struct PanelState
{
    EditorState& model;
    EditorEdits& edits;
    void* texture{};
    const void* context{};
};

void Style();
Actions Draw(PanelState& state);
}
