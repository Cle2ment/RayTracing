#include "../../src/editor/EditorEdits.h"
#include "../../src/editor/EditorState.h"
#include "../../src/editor/ViewportInput.h"
#include "../../src/project/History.h"
#include "../../src/project/Workspace.h"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace
{
constexpr auto kFirst = std::numeric_limits<uint64_t>::max();
constexpr rt::Transform kWorld{-2, 1, 0, 5, 0, 3, 0, 6, 0, 0, 4, 7};

void Check(bool pass, const char* message)
{
    if (!pass)
        throw std::runtime_error(message);
}

template <class Error> void Throws(auto action, const char* message)
{
    try
    {
        action();
    }
    catch (const Error&)
    {
        return;
    }
    throw std::runtime_error(message);
}

rt::ScenePacket Scene()
{
    rt::ScenePacket packet;
    packet.meshes.resize(1);
    packet.meshes[0].positions = {{-2, -1, 0}, {2, 1, 1}};
    packet.surfaces.resize(1);
    packet.surfaces[0].resize(3);
    packet.surfaces[0][0].material = 0;
    packet.surfaces[0][2].material = 0;
    packet.materials.resize(2);
    packet.materials[0].roughness = 0.5f;
    packet.materials[1].roughness = 0.75f;
    packet.materials[1].textures[0] = {0, 10497, 33648, 9729, 9987};
    packet.images.resize(1);
    packet.objects = {{kFirst, 0, kWorld, {{0, 1}}}, {2, 0, kWorld, {{0, 1}}}};
    packet.cameras = {{1, kWorld, true, 2, 3, 0.5f, 40}};
    return packet;
}

void CheckTransform()
{
    auto workspace = studio::Workspace::From(Scene());
    Check(workspace.selected == kFirst && workspace.slot == 0, "First object not selected");
    auto* instance = workspace.Selected();
    Check(instance && instance->name == "Instance " + std::to_string(kFirst), "Bad fallback name");
    Check(instance->sourceId == kFirst && workspace.instances[1].sourceId == 2, "Wrong imported source IDs");
    Check(instance->position == std::array<float, 3>{5, 6, 7}, "Bad initial position");
    Check(workspace.Objects().front().world == kWorld, "Imported transform changed");
    instance->position = {10, 20, 30};
    instance->rotation = {90, 90, 90};
    instance->scale = 2;
    const auto world = workspace.Objects().front().world;
    const rt::Transform expected{0, 0, 8, 10, 0, 6, 0, 20, 4, -2, 0, 30};
    for (std::size_t i = 0; i < world.size(); ++i)
        Check(std::abs(world[i] - expected[i]) < 1e-5f, "Wrong Euler order or original basis");
    Check(instance->object.world == kWorld && instance->original == kWorld, "Export modified editor state");
}

void CheckOverrideBudget()
{
    studio::OverrideBudget budget;
    // One large imported map inherited by 100 instances reaches the limit.
    for (unsigned i = 0; i < 100; ++i)
        budget.Charge(10'000);
    budget.Charge(0);
    Throws<std::length_error>([&] { budget.Charge(1); }, "Extra slot exceeded the override budget");
    Throws<std::length_error>([&] { budget.Charge(std::numeric_limits<std::size_t>::max()); },
                              "Overflow bypassed the override budget");
}

void CheckDuplicateSpacing()
{
    auto scene = Scene();
    // Under the mirrored shear the local spans (4,2,1) project to width 10.
    // A neighbouring instance already occupies the first candidate position.
    scene.objects[1].world[3] = 16;
    auto workspace = studio::Workspace::From(scene);
    workspace.Duplicate();
    Check(workspace.Selected()->position[0] == 27, "Duplicate intersects its neighbour");
    workspace.Select(kFirst);
    workspace.Duplicate();
    Check(workspace.Selected()->position[0] == 38, "Repeated copies intersect");
    workspace.Select(kFirst);
    workspace.Selected()->rotation[2] = 90;
    workspace.Selected()->scale = 2;
    workspace.Selected()->position = {100, 6, 7};
    workspace.Duplicate();
    Check(workspace.Selected()->position[0] > 112 && workspace.Selected()->position[0] < 115,
          "Placement ignored rotation or scale");

    auto narrow = Scene();
    narrow.meshes[0].positions = {{0, -1, 0}, {0, 1, 0}};
    narrow.objects.front().world[1] = 0;
    narrow.objects.pop_back();
    auto flat = studio::Workspace::From(narrow);
    flat.Duplicate();
    Check(flat.Selected()->position[0] > 5, "A zero-width mesh was copied in place");

    // At 2^24 the next representable float is two metres away. Searching
    // with ideal (double) positions must not miss the first rounded copy.
    auto distant = Scene();
    distant.objects.resize(1);
    distant.objects[0].world = {1, 0, 0, 16'777'216, 0, 1, 0, 0, 0, 0, 1, 0};
    distant.meshes[0].positions = {{0, 0, 0}, {0.5f, 0.5f, 0}};
    auto far = studio::Workspace::From(distant);
    far.Duplicate();
    const float first = far.Selected()->position[0];
    far.Select(kFirst);
    far.Duplicate();
    Check(first == 16'777'218 && far.Selected()->position[0] == 16'777'220,
          "Float rounding placed both copies in the same interval");
    far.Selected()->position[0] = std::numeric_limits<float>::max();
    const auto selected = far.selected;
    const auto framing = far.framing;
    Throws<std::out_of_range>([&] { far.Duplicate(); }, "Unrepresentable copy was accepted");
    Check(far.selected == selected && far.instances.size() == 3 && far.framing == framing,
          "Failed copy changed selection, framing or instance count");

    // The anchor and selected object's absolute translation can have very
    // different ULPs. Check the actual rebased intervals, not just X.
    auto offset = distant.objects.front();
    offset.id = 2;
    offset.world[3] = 0;
    distant.objects.push_back(offset);
    distant.meshes[0].positions = {{0, 0, 0}, {1, 1, 0}};
    auto rebased = studio::Workspace::From(distant);
    const auto mesh = rt::MeshBounds(distant.meshes.front());
    float right = rt::WorldBounds(mesh, offset.world, rebased.anchor).high[0];
    for (unsigned i = 0; i < 2; ++i)
    {
        rebased.Select(offset.id);
        rebased.Duplicate();
        const auto box = rt::WorldBounds(mesh, rebased.Objects().back().world, rebased.anchor);
        Check(box.low[0] > right && rebased.Selected()->position[0] < 6,
              "Rebased copy overlapped or skipped the first open space");
        right = box.high[0];
    }

    // The intermediate sum x + M rounds to a multiple of two before
    // subtracting M. Advancing the translation by one ULP is insufficient.
    constexpr float m = 16'777'216;
    auto cancelled = Scene();
    cancelled.objects.resize(1);
    cancelled.objects.front().world = {1, -1, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0};
    cancelled.meshes[0].positions = {{m, m, 0}, {m + 2, m, 0}, {m, m, 1}};
    auto shifted = studio::Workspace::From(cancelled);
    const auto local = rt::MeshBounds(cancelled.meshes.front());
    shifted.Duplicate();
    const auto copy = rt::WorldBounds(local, shifted.Objects().back().world, shifted.anchor);
    Check(copy.low[0] == 4 && shifted.Selected()->position[0] <= 4,
          "Cancellation prevented placement in the first representable gap");
}

void CheckMaterialsAndDuplicate()
{
    const auto packet = Scene();
    auto workspace = studio::Workspace::From(packet);
    Check(workspace.slots[0] == std::vector<unsigned>{0, rt::kNone, 0}, "Bad slot defaults");
    auto material = workspace.Material();
    Check(material.roughness == 0.75f, "Imported override was ignored");
    material.roughness = 0.25f;
    material.textures[0] = {};
    Check(workspace.Material().roughness == 0.75f, "Material is not a pure value");
    workspace.SetMaterial(material);
    Check(workspace.ImportedMaterials() == 2 && workspace.materials.size() == 3 &&
              workspace.materials[1].roughness == 0.75f,
          "Imported material count or factors changed");
    const auto binding = workspace.Material().textures[0];
    Check(binding.image == 0 && binding.wrapS == 10497 && binding.wrapT == 33648 && binding.mag == 9729 &&
              binding.minFilter == 9987,
          "Texture binding was lost");

    workspace.Duplicate();
    const auto duplicate = workspace.selected;
    Check(duplicate == 3 && workspace.instances.size() == 3, "ID collides or wraps");
    Check(workspace.nodes.empty(), "Duplicate fabricated V1 nodes");
    auto objects = workspace.Objects();
    Check(objects.front().world == kWorld && objects.back().world[3] == 16 && objects.back().world[7] == 6 &&
              objects.back().world[11] == 7,
          "Wrong bounds-relative offset");
    Check(objects.back().mesh == objects.front().mesh && workspace.slots.size() == 1, "Mesh was not shared");
    Check(objects.back().overrides == objects.front().overrides && workspace.materials.size() == 3,
          "Duplicate did not share existing override until edit");

    const auto edits = workspace.ExportEdits();
    Check(edits.materials.size() == 4 && edits.objects.front().overrides.at(0) == 2 &&
              edits.objects.back().overrides.at(0) == 3,
          "Render snapshot did not expand the shared edit");
    Check(edits.materials[2].roughness == 0.25f && edits.materials[3].roughness == 0.25f,
          "Render snapshot changed shared material factors");
    Check(edits.objects.back().world == objects.back().world && workspace.Selected()->object.overrides.at(0) == 2 &&
              workspace.materials.size() == 3,
          "Render snapshot changed the transform or editor sharing");

    material.roughness = 0.4f;
    workspace.SetMaterial(material);
    for (unsigned i = 0; i < 20; ++i)
    {
        material.roughness = 0.4f + static_cast<float>(i) * 0.01f;
        workspace.SetMaterial(material);
    }
    Check(workspace.materials.size() == 4 && workspace.Material().roughness == material.roughness,
          "Repeated edits appended extra override slots");
    const auto duplicateRoughness = material.roughness;
    workspace.Select(kFirst);
    Check(workspace.Material().roughness == 0.25f, "Copy's material edit changed original");
    material.roughness = 0.125f;
    workspace.SetMaterial(material);
    Check(workspace.materials.size() == 4, "Exclusive override was not reused");
    workspace.Select(duplicate);
    Check(workspace.Material().roughness == duplicateRoughness, "Original's edit changed copy");
    workspace.Select(2);
    Check(workspace.Material().roughness == 0.75f, "Original shared material was changed");

    workspace.Select(kFirst);
    workspace.slot = 1;
    material = workspace.Material();
    Check(material.metallic == 1 && material.roughness == 1 && material.textures[0].image == rt::kNone,
          "Wrong implicit material");
    material.roughness = 0.2f;
    workspace.SetMaterial(material);
    Check(workspace.Material().roughness == 0.2f && workspace.slots[0][1] == rt::kNone,
          "Implicit slot did not get a local override");
    Check(workspace.cameras.size() == 1, "Camera was lost");
    const auto& camera = workspace.cameras.front();
    Check(camera.id == 1 && camera.world == kWorld && camera.orthographic && camera.x == 2 && camera.y == 3 &&
              camera.nearClip == 0.5f && camera.farClip == 40,
          "Camera was modified");
}

void CheckExportEdits()
{
    const auto packet = Scene();
    auto workspace = studio::Workspace::From(packet);
    workspace.slot = 2;
    auto material = workspace.Material();
    material.roughness = 0.25f;
    workspace.SetMaterial(material);
    workspace.slot = 0;
    material = workspace.Material();
    material.roughness = 0.125f;
    workspace.SetMaterial(material);
    workspace.Duplicate();

    const auto edits = workspace.ExportEdits();
    Check(edits.materials.size() == 6, "Render export expanded unedited slots");
    Check(edits.objects[0].overrides.at(0) == 2 && edits.objects[0].overrides.at(2) == 3 &&
              edits.objects[2].overrides.at(0) == 4 && edits.objects[2].overrides.at(2) == 5,
          "Render indices followed edit or ID order rather than instance and slot order");
    Check(edits.materials[0].roughness == 0.5f && edits.materials[1].roughness == 0.75f &&
              edits.objects[1].overrides == packet.objects[1].overrides &&
              workspace.slots[0] == std::vector<unsigned>{0, rt::kNone, 0},
          "Render export changed imported materials, overrides or slot defaults");
    for (const auto& object : edits.objects)
        Check(!object.overrides.contains(1), "Render export replaced the implicit default");
    for (const auto index : {2, 4})
    {
        const auto& edited = edits.materials[index];
        const auto& binding = edited.textures[0];
        Check(edited.roughness == 0.125f && binding.image == 0 && binding.wrapS == 10497 && binding.wrapT == 33648 &&
                  binding.mag == 9729 && binding.minFilter == 9987,
              "Render export changed edited factors or texture binding");
    }
    Check(edits.materials[3].roughness == 0.25f && edits.materials[5].roughness == 0.25f &&
              workspace.Selected()->object.overrides.at(0) == 3 && workspace.Selected()->object.overrides.at(2) == 2,
          "Render export changed reverse-order edits in the editor");
}

void CheckHierarchy()
{
    auto packet = Scene();
    packet.nodes = {{1, 0, "Camera"}, {3, 0, "Group"}, {kFirst, 3, "Tree"}, {2, kFirst, ""}};
    auto workspace = studio::Workspace::From(packet);
    Check(workspace.instances.size() == 2 && workspace.Selected()->name == "Tree" &&
              workspace.instances[1].name == "Instance 2",
          "Bad hierarchy names");
    workspace.Select(3);
    Check(!workspace.Selected(), "Group is editable");
    workspace.Select(kFirst);
    workspace.Duplicate();
    Check(workspace.selected == 4 && workspace.nodes.size() == 5, "Duplicate collides with group ID");
    const auto& node = workspace.nodes.back();
    Check(node.id == 4 && node.parent == 3 && node.name == workspace.Selected()->name,
          "Duplicate is not a same-parent sibling");
    Check(workspace.nodes[3].parent == kFirst, "Original child was reparented");
    Check(workspace.Selected()->sourceId == kFirst, "Duplicate lost original source ID");
    workspace.Duplicate();
    Check(workspace.selected == 5 && workspace.Selected()->sourceId == kFirst, "Copy of a copy lost source ID");
}

void CheckHistoryGroupsAndSave()
{
    auto workspace = studio::Workspace::From(Scene());
    studio::History history;
    Check(!history.Dirty() && !history.CanUndo() && !history.CanRedo(), "New history is not clean");
    Check(!history.Undo(workspace) && !history.Redo(workspace), "Empty history was traversable");

    history.Before(workspace, 7);
    workspace.Selected()->position[0] = 10;
    history.Before(workspace, 7);
    workspace.Selected()->rotation[1] = 20;
    history.MarkSaved();
    Check(!history.Dirty(), "Save point was not clean");

    history.Before(workspace, 7);
    workspace.Selected()->scale = 2;
    Check(history.Dirty(), "Edit after save was not dirty");
    Check(history.Undo(workspace) && !history.Dirty() && workspace.Selected()->scale == 1 &&
              workspace.Selected()->position[0] == 10 && workspace.Selected()->rotation[1] == 20,
          "Edit after save merged into the saved group");
    Check(history.Undo(workspace) && history.Dirty() && !history.CanUndo() && workspace.Selected()->position[0] == 5 &&
              workspace.Selected()->rotation[1] == 0,
          "Continuous group did not undo as one operation");
    Check(history.Redo(workspace) && !history.Dirty() && workspace.Selected()->rotation[1] == 20,
          "Redo did not land on the save point");
    Check(history.Redo(workspace) && history.Dirty() && workspace.Selected()->scale == 2 && !history.CanRedo(),
          "Redo did not restore transform");

    history.Before(workspace, 7);
    workspace.Selected()->scale = 3;
    history.EndGroup();
    history.Before(workspace, 7);
    workspace.Selected()->scale = 4;
    Check(history.Undo(workspace) && workspace.Selected()->scale == 3, "EndGroup did not split same group ID");
    history.Reset();
    Check(!history.Dirty() && !history.CanUndo() && !history.CanRedo() && workspace.Selected()->scale == 3,
          "Reset did not accept the current state as baseline");
}

void CheckHistorySceneImpact()
{
    auto workspace = studio::Workspace::From(Scene());
    studio::History history;
    Check(!history.UndoAffectsScene() && !history.RedoAffectsScene(), "Unavailable step affected the scene");

    history.Before(workspace, 7, false);
    workspace.Selected()->name = "First rename";
    Check(history.CanUndo() && !history.UndoAffectsScene(), "Rename was marked as a scene edit");
    history.Before(workspace, 7);
    workspace.Selected()->scale = 2;
    Check(history.UndoAffectsScene(), "Merged scene edit did not promote the group");
    history.Before(workspace, 7, false);
    workspace.Selected()->name = "Saved";
    Check(history.UndoAffectsScene(), "Merged rename erased the group's scene impact");
    history.MarkSaved();

    history.Before(workspace, 7, false);
    workspace.Selected()->name = "After save";
    history.Before(workspace, 7, false);
    workspace.Selected()->name = "Rename only";
    Check(!history.UndoAffectsScene() && history.Undo(workspace) && !history.Dirty() &&
              workspace.Selected()->name == "Saved",
          "Saved group's impact leaked into the next group");
    Check(history.UndoAffectsScene() && history.CanRedo() && !history.RedoAffectsScene(),
          "Undo and redo exposed the wrong steps' impact");
    Check(history.Redo(workspace) && workspace.Selected()->name == "Rename only" && !history.UndoAffectsScene() &&
              !history.RedoAffectsScene(),
          "Rename impact changed across redo");
    Check(history.Undo(workspace) && history.Undo(workspace) && !history.UndoAffectsScene() &&
              history.RedoAffectsScene() && workspace.Selected()->scale == 1,
          "Mixed group redo lost its impact");

    history.Before(workspace, 0, false);
    workspace.Selected()->name = "Cancelled branch";
    Check(!history.RedoAffectsScene(), "Hidden redo branch still reported scene impact");
    history.Cancel(workspace);
    Check(history.RedoAffectsScene(), "Cancel did not restore the old redo impact");
    history.Before(workspace, 0, false);
    workspace.Selected()->name = "New branch";
    history.EndGroup();
    Check(!history.CanRedo() && !history.RedoAffectsScene() && !history.UndoAffectsScene() && history.Undo(workspace) &&
              history.CanRedo() && !history.RedoAffectsScene(),
          "New rename branch inherited the discarded branch's scene impact");
}

void CheckHistoryWorkspace()
{
    auto packet = Scene();
    packet.nodes = {{1, 0, "Camera"}, {3, 0, "Group"}, {kFirst, 3, "Tree"}, {2, kFirst, ""}};
    auto workspace = studio::Workspace::From(packet);
    studio::History history;
    workspace.slot = 2;
    history.Before(workspace);
    workspace.Duplicate();
    const auto duplicate = workspace.selected;

    history.Before(workspace);
    workspace.Selected()->name = workspace.nodes.back().name = "Sapling";
    auto value = workspace.Material();
    value.roughness = 0.25f;
    workspace.SetMaterial(value);
    history.MarkSaved();

    Check(history.Undo(workspace) && workspace.selected == duplicate && workspace.slot == 0 &&
              workspace.Selected()->name == "Instance 4" && workspace.nodes.back().name != "Sapling" &&
              workspace.Material().roughness == 0.75f && workspace.materials.size() == 2,
          "Undo did not restore rename or material");
    Check(history.Undo(workspace) && workspace.selected == kFirst && workspace.slot == 2 &&
              workspace.instances.size() == 2 && workspace.nodes.size() == 4 && !history.CanUndo(),
          "Undo did not restore pre-duplicate selection, slot, or hierarchy");
    Check(history.Redo(workspace) && workspace.selected == duplicate && workspace.slot == 0 &&
              workspace.nodes.back().parent == 3 && workspace.Selected()->sourceId == kFirst,
          "Redo did not restore duplicate identity or hierarchy");
    Check(history.Redo(workspace) && !history.Dirty() && workspace.Selected()->name == "Sapling" &&
              workspace.nodes.back().name == "Sapling" && workspace.Material().roughness == 0.25f &&
              workspace.Material().textures[0].image == 0,
          "Redo did not restore edited copy");
    workspace.Select(kFirst);
    Check(workspace.Material().roughness == 0.75f, "History coupled original and copy materials");

    Check(history.Undo(workspace), "Failed to leave saved branch");
    history.Before(workspace);
    workspace.Selected()->name = "Other";
    Check(history.Dirty() && !history.CanRedo(), "New branch reused saved revision or exposed old redo");
    history.EndGroup();
    Check(!history.Redo(workspace) && history.Undo(workspace) && history.Dirty() && history.Redo(workspace) &&
              history.Dirty() && workspace.Selected()->name == "Other",
          "Discarded saved branch remained reachable or appeared clean");
}

void CheckHistoryCancel()
{
    auto workspace = studio::Workspace::From(Scene());
    studio::History history;
    history.Before(workspace);
    workspace.Selected()->scale = 2;
    Check(history.Undo(workspace) && history.CanRedo() && !history.Dirty(), "Expected redo branch");

    history.Before(workspace, 9);
    workspace.Selected()->name = "Changed";
    history.Before(workspace, 9);
    workspace.Selected()->scale = 0;
    Throws<std::invalid_argument>([&] { workspace.Duplicate(); }, "Invalid transform duplicated");
    history.Cancel(workspace);
    Check(!history.Dirty() && !history.CanUndo() && history.CanRedo() &&
              workspace.Selected()->name == "Instance " + std::to_string(kFirst) && workspace.Selected()->scale == 1 &&
              workspace.instances.size() == 2,
          "Failed write did not roll back the whole group and preserve redo");
    history.Cancel(workspace);
    Check(history.Redo(workspace) && workspace.Selected()->scale == 2, "Cancel discarded prior redo");
    history.MarkSaved();
    history.Cancel(workspace);
    Check(!history.Dirty() && history.CanUndo() && workspace.Selected()->scale == 2,
          "Cancel affected a committed step");
}

void CheckHistoryCapacity()
{
    studio::Workspace workspace;
    studio::History history;
    for (std::size_t i = 1; i <= studio::History::kCapacity; ++i)
    {
        history.Before(workspace);
        workspace.slot = static_cast<unsigned>(i);
    }
    history.EndGroup();
    history.Before(workspace);
    workspace.slot = 0;
    history.Cancel(workspace);
    Check(workspace.slot == studio::History::kCapacity, "Cancel failed at capacity");
    for (std::size_t i = studio::History::kCapacity; i > 0; --i)
        Check(history.Undo(workspace) && workspace.slot == i - 1, "Cancel evicted oldest step");
    Check(!history.CanUndo() && !history.Dirty(), "Oldest retained step should be clean");

    history.Reset();
    for (std::size_t i = 1; i <= studio::History::kCapacity + 2; ++i)
    {
        history.Before(workspace);
        workspace.slot = static_cast<unsigned>(i);
    }
    for (std::size_t i = studio::History::kCapacity + 2; i > 2; --i)
        Check(history.Undo(workspace) && workspace.slot == i - 1, "Wrong bounded undo order");
    Check(!history.CanUndo() && history.Dirty(), "History exceeded capacity or reused evicted save revision");
    for (std::size_t i = 3; i <= studio::History::kCapacity + 2; ++i)
        Check(history.Redo(workspace) && workspace.slot == i, "Wrong bounded redo order");
    Check(!history.CanRedo(), "History exceeded redo capacity");
}

studio::Actions TraverseHistory(studio::EditorEdits& edits, bool undo, bool motion = false)
{
    studio::Actions actions;
    actions.undo = undo;
    actions.redo = !undo;
    actions.motion = motion;
    edits.ApplyHistory(actions);
    return actions;
}

void CheckEditorCommands()
{
    studio::EditorState state;
    studio::History history;
    studio::EditorEdits edits(state, history);
    auto workspace = studio::Workspace::From(Scene());
    edits.Bind(&workspace);
    Check(state.scene == &workspace && state.scene->Selected()->object.id == kFirst, "Editor did not bind scene");
    edits.SelectSlot(2);
    edits.SelectSlot(3);
    Check(workspace.slot == 2, "Editor selected an invalid material slot");
    edits.Select(2);
    Check(workspace.selected == 2 && workspace.slot == 0 && !history.Dirty(), "Selection changed history or slot");
    edits.Select(0);
    studio::Actions actions;
    Check(!edits.Duplicate(actions) && !actions.render && !history.CanUndo(), "Unselected object was edited");
    edits.Select(kFirst);

    const auto oldName = workspace.Selected()->name;
    Check(edits.Rename("A", {11, true}, actions), "Editor rejected rename");
    edits.EndFrame(11, actions);
    Check(edits.Rename("A tree", {11, false}, actions), "Editor dropped final rename input");
    edits.EndFrame(0, actions);
    Check(!actions.render && !actions.motion && !actions.sceneChanged, "Rename invalidated the preview");
    const auto undoName = TraverseHistory(edits, true);
    Check(workspace.Selected()->name == oldName && !history.CanUndo() && !undoName.render && !undoName.sceneChanged,
          "Rename was not one preview-free step");
    const auto redoName = TraverseHistory(edits, false);
    Check(workspace.Selected()->name == "A tree" && !redoName.render && !redoName.sceneChanged,
          "Redo rename changed the preview");

    constexpr studio::EditorEdits::Gesture move{17, true, true};
    Check(edits.SetPosition({12, 6, 7}, move, actions), "Editor did not begin the position gesture");
    edits.EndFrame(move.token, actions);
    actions = {};
    edits.EndFrame(move.token, actions); // Holding the field without changes must keep the group open.
    Check(edits.SetPosition({14, 6, 7}, move, actions) && workspace.Selected()->position[0] == 14 && actions.render &&
              actions.motion && actions.sceneChanged,
          "Live transform did not update the workspace and request motion");
    edits.EndFrame(0, actions);
    const auto undoMove = TraverseHistory(edits, true, true);
    Check(workspace.Selected()->position[0] == 5 && undoMove.render && undoMove.sceneChanged && !undoMove.motion,
          "Undo position did not restore the group with a full render");
    const auto redoMove = TraverseHistory(edits, false);
    Check(workspace.Selected()->position[0] == 14 && redoMove.render && redoMove.sceneChanged,
          "Redo position did not restore the group");

    actions = {};
    Check(edits.SetRotation({0, 90, 0}, {}, actions) && workspace.Selected()->rotation[1] == 90 &&
              edits.SetScale(2, {}, actions) && workspace.Selected()->scale == 2 && actions.render &&
              actions.sceneChanged && !actions.motion,
          "Atomic transforms did not request a full render");
    edits.SelectSlot(2);
    actions = {};
    Check(edits.Duplicate(actions) && workspace.selected != kFirst && workspace.Selected()->sourceId == kFirst &&
              workspace.slot == 0 && actions.render && actions.sceneChanged && !actions.motion,
          "Duplicate did not select the copy and mark a scene change");
    const auto copy = workspace.selected;
    auto material = workspace.Material();
    material.roughness = .25f;
    actions = {};
    Check(edits.SetMaterial(material, {19, true, true}, actions) && workspace.Material().roughness == .25f &&
              workspace.Material().textures[0].image == 0 && actions.render && actions.sceneChanged && actions.motion,
          "Material command lost texture or render flags");
    Check(TraverseHistory(edits, true).render && workspace.selected == copy && workspace.Material().roughness == .75f,
          "Undo material did not restore copy factors");
    Check(TraverseHistory(edits, true).render && workspace.selected == kFirst && workspace.slot == 2,
          "Undo duplicate did not restore selection and slot");
}

void CheckEditorGestureBoundaries()
{
    auto workspace = studio::Workspace::From(Scene());
    studio::EditorState state;
    studio::History history;
    studio::EditorEdits edits(state, history);
    edits.Bind(&workspace);
    constexpr studio::EditorEdits::Gesture drag{5, true, true};
    studio::Actions actions;
    Check(edits.SetScale(2, drag, actions), "Scale gesture did not start");
    edits.EndFrame(drag.token, actions);
    actions = {};
    actions.save = true;
    edits.EndFrame(drag.token, actions);
    actions = {};
    Check(edits.SetScale(3, drag, actions), "Scale gesture did not restart after save");
    edits.EndFrame(0, actions); // Edited item no longer visible or focused.
    actions = {};
    Check(edits.SetScale(4, drag, actions), "Scale gesture did not restart after focus loss");
    state.loading = true;
    edits.BeginFrame();
    edits.Select(2);
    edits.SelectSlot(1);
    const auto lockedUndo = TraverseHistory(edits, true);
    const auto lockedRedo = TraverseHistory(edits, false);
    actions = {};
    Check(!edits.Rename("Locked", drag, actions) && !edits.Duplicate(actions) && !edits.SetScale(5, drag, actions) &&
              !actions.render && !lockedUndo.render && !lockedRedo.render && workspace.selected == kFirst &&
              workspace.slot == 0 && workspace.Selected()->scale == 4,
          "Locked editor accepted a command");
    state.loading = false;
    Check(edits.SetScale(5, drag, actions), "Scale gesture did not restart after unlock");
    ++state.document;
    edits.Bind(&workspace); // A replacement can reuse the prior workspace address.
    Check(edits.SetScale(6, drag, actions), "Scale gesture did not restart after bind");
    for (int scale = 5; scale >= 1; --scale)
    {
        const auto undo = TraverseHistory(edits, true);
        Check(undo.render && workspace.Selected()->scale == scale, "A gesture crossed a frame or document boundary");
    }
    edits.Bind(nullptr);
    Check(!state.scene && !edits.SetScale(3, drag, actions), "Editor still wrote after unbinding");
}

void CheckEditorRollback()
{
    auto workspace = studio::Workspace::From(Scene());
    studio::EditorState state;
    studio::History history;
    studio::EditorEdits edits(state, history);
    edits.Bind(&workspace);

    studio::Actions actions;
    Check(edits.SetScale(2, {}, actions) && TraverseHistory(edits, true).render && history.CanRedo(),
          "Expected a redo branch before failed edit");
    constexpr studio::EditorEdits::Gesture drag{5, true, true};
    Check(edits.SetScale(3, drag, actions), "Scale drag failed before rollback");
    edits.EndFrame(drag.token, actions);
    actions = {};
    actions.motion = true;
    Check(!edits.SetScale(0, drag, actions) && !state.error.empty() && workspace.Selected()->scale == 1 &&
              !history.Dirty() && !history.CanUndo() && history.CanRedo() && actions.render && actions.sceneChanged &&
              !actions.motion,
          "Failed drag did not roll back the whole group and request a full render");
    Check(TraverseHistory(edits, false).render && workspace.Selected()->scale == 2, "Failed drag discarded redo");

    Check(edits.SetPosition({std::numeric_limits<float>::max(), 6, 7}, {}, actions), "Could not set far position");
    const auto framing = workspace.framing;
    state.error.clear();
    actions = {};
    Check(!edits.Duplicate(actions) && !state.error.empty() && !actions.render && !actions.sceneChanged &&
              workspace.instances.size() == 2 && workspace.framing == framing && workspace.selected == kFirst,
          "Workspace exception escaped or changed a previously committed value");
    Check(TraverseHistory(edits, true).render && workspace.Selected()->position[0] == 5,
          "Failed duplicate left an undo step");
}

void CheckViewportOrbit()
{
    using namespace studio::viewport;
    const ViewInput home;
    const auto right = OrbitDrag(home, 25, 0, true, false);
    const auto left = OrbitDrag(home, -25, 0, true, false);
    const auto down = OrbitDrag(home, 0, 25, true, false);
    const auto up = OrbitDrag(home, 0, -25, true, false);
    Check(right.yaw < 0 && right.pitch == 0, "Dragging right must pull the foreground right");
    Check(left.yaw > 0 && left.pitch == 0, "Dragging left must pull the foreground left");
    Check(down.pitch > 0 && down.yaw == 0, "Dragging down must pull the foreground down");
    Check(up.pitch < 0 && up.yaw == 0, "Dragging up must pull the foreground up");
    Check(std::abs(right.yaw + 8) < 1e-4f && std::abs(down.pitch - 8) < 1e-4f && right.zoom == home.zoom &&
              down.zoom == home.zoom,
          "Orbit changed sensitivity or zoom");

    Check(OrbitDrag(right, 600, -400, true, true) == right, "First press consumed stale mouse movement");
    Check(OrbitDrag(right, 600, -400, false, false) == right, "Uncaptured movement orbited the view");
    Check(OrbitDrag(right, 0, 0, true, false) == right, "Stationary held button orbited the view");

    const auto lowYaw = OrbitDrag({-179, 0, 1}, 10, 0, true, false);
    const auto highYaw = OrbitDrag({179, 0, 1}, -10, 0, true, false);
    Check(std::abs(lowYaw.yaw - 177.8f) < 1e-3f && std::abs(highYaw.yaw + 177.8f) < 1e-3f,
          "Yaw did not wrap both ways");
    const auto highPitch = OrbitDrag({15, 88, 1}, 0, 10, true, false);
    const auto lowPitch = OrbitDrag({15, -88, 1}, 0, -10, true, false);
    Check(highPitch == ViewInput{15, 89, 1} && lowPitch == ViewInput{15, -89, 1}, "Pitch exceeded its limits");
    Check(OrbitDrag(highPitch, 0, 1, true, false) == highPitch, "Drag at the pitch limit changed the view");
    Check(OrbitDrag(lowPitch, 0, 10, true, false).pitch > lowPitch.pitch, "Cannot drag back from the pitch limit");

    Check(home == ViewInput{0, 0, 1}, "Reset view defaults changed");
    Check(CanNavigate(true, 0) && !CanNavigate(false, 0) && !CanNavigate(true, kFirst),
          "Navigation is not restricted to an open scene's auto-frame camera");
    const auto closer = ZoomWheel(right, 1);
    const auto farther = ZoomWheel(right, -1);
    Check(closer.zoom > right.zoom && farther.zoom < right.zoom, "Scroll zoom direction is reversed");
    Check(closer.yaw == right.yaw && farther.pitch == right.pitch && ZoomWheel(right, 0) == right,
          "Scroll changed orientation or moved on a zero step");
    Check(std::abs(ZoomWheel(closer, -1).zoom - right.zoom) < 1e-5f, "Opposite scroll steps did not cancel");
    Check(ZoomWheel(home, 100).zoom == 10 && ZoomWheel(home, -100).zoom == .1f, "Scroll exceeded zoom limits");

    // Replay 81 integer pointer updates per leg, as in the window round trip.
    auto motion = home;
    const auto drag = [&](int dx, int dy)
    {
        for (int i = 1; i <= 81; ++i)
        {
            const int stepX = i * dx / 81 - (i - 1) * dx / 81;
            const int stepY = i * dy / 81 - (i - 1) * dy / 81;
            motion = OrbitDrag(motion, static_cast<float>(stepX), static_cast<float>(stepY), true, false);
        }
    };
    drag(138, 0);
    drag(-138, 0);
    drag(0, -111);
    drag(0, 111);
    Check(motion == home, "Segmented integer drag did not return exactly home");

    const auto nearWrap = OrbitDrag(home, 560, 0, true, false);
    const auto wrapped = OrbitDrag(nearWrap, 6, 0, true, false);
    Check(nearWrap.yaw < 0 && wrapped.yaw > 0 && OrbitDrag(wrapped, -6, 0, true, false) == nearWrap,
          "Wrapped drag did not return exactly");
    const auto offset = OrbitDrag(home, 17, -19, true, false);
    motion = offset;
    drag(138, -111);
    Check(OrbitDrag(motion, -138, 111, true, false) == offset,
          "Segmented drag did not restore the nonzero starting angle");

    Check(OrbitDrag(offset, 1125, 0, true, false) == offset && OrbitDrag(offset, -2250, 0, true, false) == offset,
          "Whole turns changed the view");
    const auto seam = OrbitDrag({100, 0, 1}, -250, 0, true, false);
    Check(seam.yaw == -180 && OrbitDrag({100, 0, 1}, 875, 0, true, false) == seam,
          "Equivalent drags disagreed at the yaw seam");
    Check(OrbitDrag(highPitch, 0, -1, true, false).pitch == 88.68f &&
              OrbitDrag(lowPitch, 0, 1, true, false).pitch == -88.68f,
          "Reversing at the pitch limit retained excess drag");
    const auto large = std::numeric_limits<float>::max();
    const auto extreme = OrbitDrag(offset, large, -large, true, false);
    Check(std::abs(extreme.yaw) <= 180 && extreme.pitch == -89 &&
              OrbitDrag(offset, 1, std::numeric_limits<float>::infinity(), true, false) == offset,
          "Extreme drag escaped the viewport limits");

    const ViewInput offGrid{.125f, -.125f, 1.25f};
    Check(OrbitDrag(offGrid, 25, 25, true, false) == ViewInput{-7.875f, 7.875f, 1.25f},
          "Integer drag quantized a non-grid view");
    Check(OrbitDrag(home, .125f, -.125f, true, false) == ViewInput{-.04f, -.04f, 1}, "Subpixel drag was quantized");
}

void CheckViewportPicking()
{
    using namespace studio::viewport;
    const auto wide = FitImage({10, 20, 1200, 600}, 800, 600);
    Check(wide.x == 210 && wide.y == 20 && wide.width == 800 && wide.height == 600, "Wide preview was stretched");
    Check(!PickPixel(wide, 209, 300, 800, 600) && !PickPixel(wide, 1010, 300, 800, 600),
          "Wide preview picked in a side bar");
    Check(PickPixel(wide, 210, 20, 800, 600) == Pixel{0, 0}, "Top-left pixel was not included");
    Check(PickPixel(wide, std::nextafter(1010.0f, 210.0f), std::nextafter(620.0f, 20.0f), 800, 600) == Pixel{799, 599},
          "Wide preview lost its last row or column");
    Check(!PickPixel(wide, 500, 620, 800, 600), "Exact bottom edge was included");

    const auto narrow = FitImage({-50, 100, 400, 500}, 800, 600);
    Check(narrow.x == -50 && narrow.y == 200 && narrow.width == 400 && narrow.height == 300,
          "Narrow preview was stretched");
    Check(!PickPixel(narrow, 100, 199, 800, 600) && !PickPixel(narrow, 100, 500, 800, 600),
          "Narrow preview picked in a top or bottom bar");
    Check(PickPixel(narrow, 150, 200, 800, 600) == Pixel{400, 0}, "Picking flipped the preview rows");
    Check(PickPixel(narrow, 150, 350, 800, 600) == Pixel{400, 300}, "Scaled picking missed the center");
    Check(PickPixel(narrow, 150, 350, 400, 300) == Pixel{200, 150}, "Picking ignored preview resolution");

    const auto column = FitImage({230, 64, 756, 592}, 1, 8192);
    Check(column.x == 608 && column.width == 1 && column.height == 592 &&
              PickPixel(column, 608, 360, 1, 8192) == Pixel{0, 4096} && !PickPixel(column, 609, 360, 1, 8192),
          "An extreme portrait must draw and pick the same physical column");
    const auto row = FitImage({20, 10, 800, 501}, 8192, 1);
    Check(row.y == 260 && row.height == 1 && row.width == 800 && PickPixel(row, 420, 260, 8192, 1) == Pixel{4096, 0} &&
              !PickPixel(row, 420, 259, 8192, 1),
          "An extreme landscape must draw and pick the same physical row");

    const auto fractional = FitImage({23.25f, 42.5f, 311, 431}, 800, 600);
    const float right = fractional.x + fractional.width;
    const float bottom = fractional.y + fractional.height;
    Check(!PickPixel(fractional, right, fractional.y, 800, 600) &&
              !PickPixel(fractional, fractional.x, bottom, 800, 600),
          "Fractional exclusive edges were included");
    Check(PickPixel(fractional, std::nextafter(right, fractional.x), std::nextafter(bottom, fractional.y), 800, 600) ==
              Pixel{799, 599},
          "Fractional last pixel was lost or overflowed");
    Check(!PickPixel(FitImage({0, 0, 0, 100}, 800, 600), 0, 0, 800, 600) && !PickPixel(wide, 210, 20, 0, 600),
          "Empty preview was pickable");
}

void CheckFailures()
{
    auto workspace = studio::Workspace::From(Scene());
    workspace.slot = 2;
    workspace.Select(99);
    Check(workspace.selected == 0 && workspace.slot == 0 && !workspace.Selected(), "Unknown selection was not cleared");
    Throws<std::out_of_range>([&] { workspace.Material(); }, "Read without selection succeeded");
    Throws<std::out_of_range>([&] { workspace.SetMaterial({}); }, "Edit without selection succeeded");
    Throws<std::out_of_range>([&] { workspace.Duplicate(); }, "Duplicate without selection succeeded");
    workspace.Select(kFirst);
    workspace.slot = 3;
    Throws<std::out_of_range>([&] { workspace.Material(); }, "Out-of-range material slot read");
    Throws<std::out_of_range>([&] { workspace.SetMaterial({}); }, "Out-of-range material slot write");
    workspace.slot = 0;
    auto& instance = *workspace.Selected();
    instance.object.overrides.at(0) = 99;
    Throws<std::out_of_range>([&] { workspace.Material(); }, "Out-of-range override ID read");
    Throws<std::out_of_range>([&] { workspace.ExportEdits(); }, "Out-of-range override ID exported");
    instance.object.overrides.at(0) = rt::kNone;
    Throws<std::out_of_range>([&] { workspace.ExportEdits(); }, "Implicit material ID used as an override");
    instance.object.overrides.at(0) = 1;
    instance.object.overrides.emplace(3, 1);
    Throws<std::out_of_range>([&] { workspace.ExportEdits(); }, "Out-of-range override slot exported");
    instance.scale = 0;
    Throws<std::invalid_argument>([&] { workspace.Objects(); }, "Zero scale exported");
    instance.scale = -1;
    Throws<std::invalid_argument>([&] { workspace.Objects(); }, "Negative scale exported");
    instance.scale = std::numeric_limits<float>::max();
    Throws<std::out_of_range>([&] { workspace.Objects(); }, "Overflowing transform exported");
    instance.scale = std::numeric_limits<float>::min();
    instance.original[0] = -std::numeric_limits<float>::min();
    Throws<std::out_of_range>([&] { workspace.Objects(); }, "Underflow silently removed mirroring");
    instance.scale = 1;
    instance.position[0] = std::numeric_limits<float>::quiet_NaN();
    Throws<std::invalid_argument>([&] { workspace.Objects(); }, "Non-finite position exported");
    instance.position[0] = 5;
    instance.rotation[1] = std::numeric_limits<float>::infinity();
    Throws<std::invalid_argument>([&] { workspace.Objects(); }, "Non-finite rotation exported");
}
}

int main()
{
    try
    {
        CheckTransform();
        CheckOverrideBudget();
        CheckDuplicateSpacing();
        CheckMaterialsAndDuplicate();
        CheckExportEdits();
        CheckHierarchy();
        CheckFailures();
        CheckHistoryGroupsAndSave();
        CheckHistorySceneImpact();
        CheckHistoryWorkspace();
        CheckHistoryCancel();
        CheckHistoryCapacity();
        CheckEditorCommands();
        CheckEditorGestureBoundaries();
        CheckEditorRollback();
        CheckViewportOrbit();
        CheckViewportPicking();
        std::cout << "Viewport input tests passed\n";
        std::cout << "Workspace tests passed\n";
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
