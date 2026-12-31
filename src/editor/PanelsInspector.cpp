#include "PanelsInspector.h"
#include "PanelsInternal.h"
#include "ViewportInput.h"
#include "../project/History.h"
#include "../project/Workspace.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <limits>

namespace studio::panels
{
namespace
{
bool DragMoved(ImGuiMouseButton button)
{
    const auto delta = ImGui::GetIO().MouseDelta;
    // MouseDelta can include movement that happened before the initial press.
    return ImGui::IsItemActive() && !ImGui::IsMouseClicked(button) && (delta.x != 0 || delta.y != 0) &&
           ImGui::IsMouseDragging(button, 0.0f);
}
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

HistoryFrame::HistoryFrame(PanelState& state, Actions& actions)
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

HistoryFrame::~HistoryFrame()
{
    if (!m_Active || m_Actions.openScene || m_Actions.openEnvironment || m_Actions.save || m_Actions.saveAs ||
        m_Actions.undo || m_Actions.redo)
        End();
}

void HistoryFrame::Watch(ValueEdit& edit, ImGuiID id)
{
    edit.item = id;
    // A text field can be immediately reactivated after Enter; finish the old
    // step after any final change reported in the same frame.
    edit.active = ImGui::IsItemActive() && !ImGui::IsItemDeactivated();
    if (m_Group.item == id)
        m_Active = edit.active;
}

template <class Edit> bool HistoryFrame::Apply(ValueEdit input, bool affectsScene, Edit&& write)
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

void HistoryFrame::End() noexcept
{
    if (m_Group.item && m_State.history)
        m_State.history->EndGroup();
    m_Group.item = 0;
    m_Group.affectsScene = false;
}

namespace
{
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
}
