#include "Panels.h"
#include "ViewportInput.h"
#include "../project/Workspace.h"
#include "../rtx/View.h"

#include <Peanut/Application.h>

#include <algorithm>
#include <stdexcept>
#include <string>

namespace studio
{
namespace
{
using namespace peanut_ui;

Studio Snapshot(const EditorState& state)
{
    Studio model{};
    model.document = state.document;
    model.scene = state.sceneName;
    model.environment = state.environmentName;
    model.project = state.projectName;
    model.status = state.status;
    model.error = rust::String::lossy(state.error);
    model.dirty = state.dirty;
    model.loaded = state.scene != nullptr;
    model.loading = state.loading;
    model.busy = state.busy;
    model.image_width = state.width;
    model.image_height = state.height;
    const auto enabled = state.Commands();
    model.can_save = enabled.save;
    model.can_save_as = enabled.saveAs;
    model.can_undo = enabled.undo;
    model.can_redo = enabled.redo;

    const auto& sampling = state.sampling;
    model.output_width = sampling.outputWidth;
    model.output_height = sampling.outputHeight;
    model.camera = sampling.camera;
    model.can_reset = viewport::CanNavigate(model.loaded, sampling.camera) &&
                      viewport::ViewInput{sampling.yaw, sampling.pitch, sampling.zoom} != viewport::ViewInput{};
    model.intensity = sampling.intensity;
    model.rotation = sampling.rotation;
    model.samples = sampling.samples;
    model.bounces = sampling.bounces;
    model.exposure = state.display.exposure;
    model.denoise = state.display.denoise;
    model.interop = state.display.interop;
    if (!state.scene)
        return model;

    const auto& scene = *state.scene;
    model.cameras.reserve(scene.cameras.size());
    for (const auto& camera : scene.cameras)
        model.cameras.push_back({camera.id, camera.orthographic != 0});
    const auto* instance = scene.Selected();
    if (!instance)
        return model;

    model.selected = instance->object.id;
    auto& editor = model.editor;
    editor.name = instance->name;
    editor.position = instance->position;
    editor.rotation = instance->rotation;
    editor.scale = instance->scale;
    const auto mesh = instance->object.mesh;
    if (mesh < scene.slots.size() && !scene.slots[mesh].empty())
    {
        editor.slots = static_cast<unsigned>(scene.slots[mesh].size());
        editor.slot = scene.slot;
        const auto material = scene.Material();
        std::copy_n(material.baseColor.begin(), 3, editor.base.begin());
        editor.emission = {material.emissive.x, material.emissive.y, material.emissive.z};
        editor.metallic = material.metallic;
        editor.roughness = material.roughness;
    }
    return model;
}

void EditObject(const Studio& model, const Commands& commands, const Workspace& scene, EditorEdits& edits,
                Actions& actions, Outliner& tree)
{
    if (commands.select && commands.select != scene.selected)
    {
        edits.Select(commands.select);
        return;
    }
    if (!model.selected || scene.selected != model.selected)
        return;
    if (commands.duplicate)
    {
        edits.Duplicate(actions);
        return;
    }
    const auto& editor = model.editor;
    if (editor.slot != scene.slot)
    {
        edits.SelectSlot(editor.slot);
        return;
    }

    const EditorEdits::Gesture gesture{commands.gesture, commands.active == commands.gesture, commands.motion};
    if (std::string_view(editor.name.data(), editor.name.size()) != scene.Selected()->name)
    {
        tree.InvalidateLabels();
        if (!edits.Rename(static_cast<std::string>(editor.name), gesture, actions))
            return;
    }
    if (!edits.SetPosition(editor.position, gesture, actions) ||
        !edits.SetRotation(editor.rotation, gesture, actions) || !edits.SetScale(editor.scale, gesture, actions) ||
        !editor.slots)
        return;

    // Keep the alpha, texture bindings and material metadata from the selected slot.
    auto material = scene.Material();
    if (std::equal(editor.base.begin(), editor.base.end(), material.baseColor.begin()) &&
        editor.emission == std::array{material.emissive.x, material.emissive.y, material.emissive.z} &&
        editor.metallic == material.metallic && editor.roughness == material.roughness)
        return;
    std::copy(editor.base.begin(), editor.base.end(), material.baseColor.begin());
    material.emissive = {editor.emission[0], editor.emission[1], editor.emission[2]};
    material.metallic = editor.metallic;
    material.roughness = editor.roughness;
    edits.SetMaterial(material, gesture, actions);
}

Actions ApplyCommands(const Studio& model, const Commands& commands, EditorState& state, EditorEdits& edits,
                      Outliner& tree)
{
    Actions actions;
    const auto enabled = state.Commands();
    actions.openScene = enabled.open && commands.open;
    actions.openEnvironment = enabled.open && commands.open_hdr;
    actions.save = enabled.save && commands.save;
    actions.saveAs = enabled.saveAs && commands.save_as;
    actions.undo = enabled.undo && commands.undo;
    actions.redo = enabled.redo && commands.redo;
    actions.dismiss = commands.dismiss;
    tree.Toggle(commands.toggle);
    if (state.loading)
        return actions;

    auto& sampling = state.sampling;
    if (model.output_width != sampling.outputWidth || model.output_height != sampling.outputHeight)
    {
        try
        {
            rt::ValidateResolution(model.output_width, model.output_height);
            sampling.outputWidth = model.output_width;
            sampling.outputHeight = model.output_height;
        }
        catch (const std::invalid_argument&)
        {
            state.error = "Output dimensions must each be 1 to 8192 px, with at most 16,777,216 pixels total.";
        }
    }
    sampling.camera = model.camera;
    sampling.intensity = model.intensity;
    sampling.rotation = model.rotation;
    sampling.samples = model.samples;
    sampling.bounces = model.bounces;
    state.display = {model.exposure, model.denoise, model.interop};
    if (commands.reset && viewport::CanNavigate(state.scene != nullptr, sampling.camera))
    {
        const viewport::ViewInput home{};
        sampling.yaw = home.yaw;
        sampling.pitch = home.pitch;
        sampling.zoom = home.zoom;
    }
    actions.render = commands.render;
    actions.motion = commands.motion;
    if (actions.undo || actions.redo)
        tree.InvalidateLabels();
    else if (state.scene)
        EditObject(model, commands, *state.scene, edits, actions, tree);
    return actions;
}
}

Actions Panels::Draw(EditorState& state, EditorEdits& edits, void* texture, const peanut_ui::Input& input)
{
    edits.BeginFrame();
    if (!input.width || !input.height)
    {
        m_Orbiting = false;
        edits.EndGesture();
        Actions actions;
        actions.released = true;
        return actions;
    }

    auto model = Snapshot(state);
    peanut_ui::Commands commands{};
    const auto canvas = m_UI.StudioFrame(model, m_Outliner.Rows(state), commands);
    const auto frame =
        viewport::FitImage({canvas.x, canvas.y, canvas.width, canvas.height}, state.frameWidth, state.frameHeight);
    const bool visible = texture && frame.width > 0 && frame.height > 0;
    if (visible)
        m_App.DrawImage(static_cast<VkDescriptorSet>(texture), frame.x, frame.y, frame.width, frame.height);
    m_UI.Overlay();

    auto actions = ApplyCommands(model, commands, state, edits, m_Outliner);
    const bool hover = input.focused && canvas.hovered && !state.loading;
    if (visible && state.pickable && hover && input.pressed)
    {
        if (const auto pixel = viewport::PickPixel(frame, input.x, input.y, state.width, state.height))
        {
            actions.pickX = pixel->x;
            actions.pickY = pixel->y;
        }
    }

    auto& view = state.sampling;
    const bool enabled = input.focused && !state.loading && canvas.width > 0 && canvas.height > 0 &&
                         viewport::CanNavigate(state.scene != nullptr, view.camera);
    if (input.right_pressed)
        m_Orbiting = hover;
    else if (m_Document != state.document)
        m_Orbiting = false;
    m_Document = state.document;
    m_Orbiting = m_Orbiting && enabled && input.right;
    const viewport::ViewInput before{view.yaw, view.pitch, view.zoom};
    auto after = viewport::OrbitDrag(before, input.dx, input.dy, m_Orbiting, input.right_pressed);
    if (enabled && hover)
        after = viewport::ZoomWheel(after, input.wheel);
    if (after != before)
    {
        view.yaw = after.yaw;
        view.pitch = after.pitch;
        view.zoom = after.zoom;
        actions.motion = true;
    }
    actions.released = input.released || input.right_released || !input.focused;
    edits.EndFrame(input.focused ? commands.active : 0, actions);
    return actions;
}
}
