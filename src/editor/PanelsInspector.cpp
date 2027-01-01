#include "PanelsInspector.h"
#include "EditorEdits.h"
#include "PanelsInternal.h"
#include "ViewportInput.h"
#include "../project/Workspace.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>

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

    EditorEdits::Gesture Input() const { return {item, active, dragging}; }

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

HistoryFrame::HistoryFrame(PanelState& state, Actions& actions) : m_State(state), m_Actions(actions)
{
    const auto* context = ImGui::GetCurrentContext();
    if (state.context != context)
    {
        state.edits.EndGesture();
        state.context = context;
    }
    state.edits.BeginFrame();
}

HistoryFrame::~HistoryFrame()
{
    m_State.edits.EndFrame(m_ActiveItem, m_Actions);
}

void HistoryFrame::Watch(ValueEdit& edit, ImGuiID id)
{
    edit.item = id;
    // A text field can be immediately reactivated after Enter; finish the old
    // step after any final change reported in the same frame.
    edit.active = ImGui::IsItemActive() && !ImGui::IsItemDeactivated();
    if (edit.active)
        m_ActiveItem = id;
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

void IntField(const char* label, int& value, int min, int max)
{
    Line(label);
    ImGui::PushID(label);
    ImGui::SetNextItemWidth(-1);
    ImGui::DragInt("##value", &value, .25f, min, max, "%d", ImGuiSliderFlags_AlwaysClamp);
    ImGui::PopID();
}

void ObjectProperties(const Metrics& ui, PanelState& state, Actions& actions, HistoryFrame& history)
{
    const auto* scene = state.model.scene;
    const auto* instance = scene ? scene->Selected() : nullptr;
    if (!instance)
    {
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(Color(kMuted), scene ? "Select an object in the scene or viewport to edit it."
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
    if (rename.changed && !state.edits.Rename(std::move(name), rename.Input(), actions))
    {
        ImGui::PopID();
        return;
    }
    if (ImGui::Button("Duplicate", {-1, 0}))
    {
        state.edits.Duplicate(actions);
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
    if ((move.changed && !state.edits.SetPosition(position, move.Input(), actions)) ||
        (rotate.changed && !state.edits.SetRotation(rotation, rotate.Input(), actions)) ||
        (resize.changed && !state.edits.SetScale(scale, resize.Input(), actions)))
    {
        ImGui::PopID();
        return;
    }

    Section(ui, "Material");
    const auto mesh = instance->object.mesh;
    if (mesh >= scene->slots.size() || scene->slots[mesh].empty())
        Line("No material slots.");
    else
    {
        const auto& slots = scene->slots[mesh];
        Line("Material slot");
        ImGui::SetNextItemWidth(-1);
        const auto current = "Slot " + std::to_string(scene->slot + 1u);
        if (ImGui::BeginCombo("##slot", current.c_str()))
        {
            for (std::size_t i = 0; i < slots.size(); ++i)
            {
                const auto label = "Slot " + std::to_string(i + 1);
                const bool selected = i == scene->slot;
                if (ImGui::Selectable(label.c_str(), selected))
                    state.edits.SelectSlot(static_cast<unsigned>(i));
                if (selected)
                    ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }

        ImGui::PushID(static_cast<int>(scene->slot));
        const auto original = scene->Material();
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
        if (edit.changed)
            state.edits.SetMaterial(material, edit.Input(), actions);
        ImGui::PopID();
    }
    ImGui::PopID();
}

void SceneProperties(const Metrics& ui, PanelState& state, Actions& actions)
{
    auto& model = state.model;
    auto& sampling = model.sampling;
    auto& display = model.display;
    Section(ui, "Camera");
    Line("View");
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##Camera", CameraName(state).c_str()))
    {
        if (ImGui::Selectable("Auto frame", sampling.camera == 0) && sampling.camera != 0)
            sampling.camera = 0;
        if (sampling.camera == 0)
            ImGui::SetItemDefaultFocus();
        if (model.scene)
            for (std::size_t i = 0; i < model.scene->cameras.size(); ++i)
            {
                const auto& camera = model.scene->cameras[i];
                const auto label = "Camera " + std::to_string(i + 1) + (camera.orthographic ? " (orthographic)" : "");
                const bool selected = sampling.camera == camera.id;
                if (ImGui::Selectable(label.c_str(), selected) && !selected)
                    sampling.camera = camera.id;
                if (selected)
                    ImGui::SetItemDefaultFocus();
            }
        ImGui::EndCombo();
    }
    if (sampling.camera == 0)
    {
        const viewport::ViewInput home{};
        ImGui::BeginDisabled(!viewport::CanNavigate(model.scene != nullptr, sampling.camera) ||
                             viewport::ViewInput{sampling.yaw, sampling.pitch, sampling.zoom} == home);
        if (ImGui::Button("Reset view", {-1, 0}))
        {
            sampling.yaw = home.yaw;
            sampling.pitch = home.pitch;
            sampling.zoom = home.zoom;
        }
        ImGui::EndDisabled();
    }

    Section(ui, "Environment");
    Line(model.environmentName.empty() || model.environmentName == "Neutral" ? "Neutral environment"
                                                                             : model.environmentName);
    actions.motion |= FloatField("Intensity", sampling.intensity, .025f, 0, 16).dragging;
    actions.motion |= FloatField("Rotation (degrees)", sampling.rotation, .25f, -180, 180, "%.1f").dragging;

    Section(ui, "Render");
    FloatField("Exposure (EV)", display.exposure, .025f, -8, 8, "%+.2f");
    IntField("Samples per pixel", sampling.samples, 1, 64);
    IntField("Max bounces", sampling.bounces, 1, 12);

    Section(ui, "Display");
    ImGui::Checkbox("Denoise", &display.denoise);
    OptionHint(ui, "Denoises the full-resolution image when the view is still. Fast previews use the raw image.");

    const float labelWidth =
        ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize("CUDA/Vulkan interop").x;
    const bool fits = ImGui::GetContentRegionAvail().x >= labelWidth;
    ImGui::Checkbox(fits ? "CUDA/Vulkan interop###Interop" : "GPU interop###Interop", &display.interop);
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
    const auto id = std::to_string(state.model.document);
    ImGui::PushID(id.c_str());
    if (Panel(mode == 0 ? "Object properties" : "Scene properties", {0, 0}, kPanel, ui.Px(0, 4)))
    {
        ImGui::BeginDisabled(state.model.loading);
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
