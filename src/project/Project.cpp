#include "ProjectCodec.h"

#include <algorithm>
#include <map>
#include <set>
#include <utility>

namespace studio
{
namespace fs = std::filesystem;
namespace
{
using project::CameraOrigin;
using project::Document;
using project::Identity;

void Require(bool ok, const char* message)
{
    if (!ok)
        throw std::runtime_error(message);
}

std::vector<Identity> Identities(const Workspace& workspace)
{
    std::map<std::uint64_t, std::uint64_t> parents;
    for (const auto& node : workspace.nodes)
        Require(parents.emplace(node.id, node.parent).second, "Duplicate project node");
    std::vector<Identity> ids;
    ids.reserve(workspace.instances.size());
    for (const auto& instance : workspace.instances)
    {
        const auto id = instance.object.id;
        ids.push_back({id, instance.sourceId, parents.empty() ? 0 : parents.at(id)});
    }
    return ids;
}

void CheckSelection(const Workspace& workspace, std::uint64_t camera)
{
    if (camera)
        Require(std::ranges::find(workspace.cameras, camera, &rt::Camera::id) != workspace.cameras.end(),
                "The selected project camera no longer exists");
    if (!workspace.selected)
    {
        Require(!workspace.slot, "Material slot without a selection");
        return;
    }
    const auto found =
        std::ranges::find_if(workspace.instances, [&](const auto& i) { return i.object.id == workspace.selected; });
    Require(found != workspace.instances.end() && workspace.slot < workspace.slots.at(found->object.mesh).size(),
            "Invalid project selection or material slot");
}

Document Capture(const Workspace& workspace, const ProjectSettings& settings)
{
    CheckSelection(workspace, settings.render.camera);
    // Validate the derived world transforms as well as the scalar edits.
    (void)workspace.Objects();
    Document doc;
    doc.settings = settings;
    doc.anchor = workspace.anchor;
    doc.framing = workspace.framing;
    for (const auto& camera : workspace.cameras)
        doc.cameras.push_back({camera.id, {camera.world[3], camera.world[7], camera.world[11]}});
    std::ranges::sort(doc.cameras, {}, &CameraOrigin::id);
    doc.selected = workspace.selected;
    doc.slot = workspace.slot;
    for (const auto& node : workspace.nodes)
        doc.nodes.emplace_back(node.id, node.parent);
    doc.identities = Identities(workspace);
    const auto originals = std::ranges::find_if(doc.identities, [](auto id) { return id.id != id.source; });
    Require(project::Accept(doc.version, std::span(doc.identities.begin(), originals), doc.identities, true),
            "Inconsistent object identities");
    for (const auto& instance : workspace.instances)
    {
        auto& saved = doc.instances.emplace_back();
        saved.name = instance.name;
        saved.position = instance.position;
        saved.rotation = instance.rotation;
        saved.scale = instance.scale;
        saved.slots = static_cast<unsigned>(workspace.slots.at(instance.object.mesh).size());
        for (const auto& [slot, index] : instance.object.overrides)
        {
            if (index < workspace.ImportedMaterials())
                continue;
            const auto& m = workspace.materials.at(index);
            saved.edits.push_back({slot, m.baseColor, m.metallic, m.roughness, m.emissive});
        }
    }
    return doc;
}

void RestoreCameras(rt::ScenePacket& packet, const Document& doc, bool original)
{
    if (doc.cameras.empty() && original)
        return; // Older project: exact source bytes recover all camera positions.
    Require(doc.cameras.size() == packet.cameras.size(), "Incompatible project camera list");
    for (auto& camera : packet.cameras)
    {
        const auto saved = std::ranges::lower_bound(doc.cameras, camera.id, {}, &CameraOrigin::id);
        Require(saved != doc.cameras.end() && saved->id == camera.id, "Incompatible project camera ID");
        for (unsigned i = 0; i < 3; ++i)
            camera.world[4 * i + 3] = saved->position[i];
    }
}

Workspace Restore(const rt::ScenePacket& packet, const Document& doc, bool resourcesMatch)
{
    auto workspace = Workspace::From(packet);
    const auto originals = Identities(workspace);
    Require(project::Accept(doc.version, originals, doc.identities, resourcesMatch),
            "Incompatible asset: object identity, source or parent changed");
    std::map<std::uint64_t, std::size_t> byId;
    for (std::size_t i = 0; i < originals.size(); ++i)
        byId.emplace(originals[i].id, i);
    std::set<std::uint64_t> reserved;
    for (const auto& node : packet.nodes)
        reserved.insert(node.id);
    for (const auto& camera : packet.cameras)
        reserved.insert(camera.id);

    // Count the union of imported and edited slots before cloning even one
    // map. Many small copy records can reference the same large source.
    OverrideBudget budget;
    for (std::size_t i = 0; i < doc.instances.size(); ++i)
    {
        const auto& source = packet.objects.at(byId.at(doc.identities[i].source)).overrides;
        budget.Charge(source.size());
        for (const auto& edit : doc.instances[i].edits)
            if (!source.contains(edit.slot))
                budget.Charge(1);
    }

    // Resolve every copy against the unedited source, never against an
    // original which may itself have since acquired different overrides.
    auto imported = std::move(workspace.instances);
    workspace.instances.clear();
    workspace.instances.reserve(doc.instances.size());
    for (std::size_t i = 0; i < doc.instances.size(); ++i)
    {
        const auto& saved = doc.instances[i];
        const auto [id, source, parent] = doc.identities[i];
        auto& instance = workspace.instances.emplace_back(imported.at(byId.at(source)));
        if (id != source)
        {
            Require(!reserved.contains(id), "Copy ID conflicts with an imported node or camera");
            if (!packet.nodes.empty())
                workspace.nodes.push_back({id, parent, saved.name});
        }
        instance.object.id = id;
        instance.name = saved.name;
        instance.position = saved.position;
        instance.rotation = saved.rotation;
        instance.scale = saved.scale;
        Require(saved.slots == workspace.slots.at(instance.object.mesh).size(),
                "Incompatible asset: material slot count changed");
        for (const auto& edit : saved.edits)
        {
            const auto index = packet.MaterialIndex(instance.object, edit.slot);
            auto m = index == rt::kNone ? rt::Material{} : packet.materials.at(index);
            m.baseColor = edit.base;
            m.metallic = edit.metallic;
            m.roughness = edit.roughness;
            m.emissive = edit.emission;
            instance.object.overrides.insert_or_assign(edit.slot, static_cast<unsigned>(workspace.materials.size()));
            workspace.materials.push_back(m);
        }
    }
    Require(std::ranges::equal(workspace.nodes, doc.nodes, [](const auto& node, const auto& pair)
                               { return node.id == pair.first && node.parent == pair.second; }),
            "Incompatible project node hierarchy");
    if (doc.anchor)
        workspace.anchor = *doc.anchor;
    if (doc.framing)
        workspace.framing = *doc.framing;
    workspace.selected = doc.selected;
    workspace.slot = doc.slot;
    CheckSelection(workspace, doc.settings.render.camera);
    (void)workspace.Objects();
    return workspace;
}

bool Matches(const Asset& actual, const Asset& saved, const Asset& approved)
{
    // Once a user has explicitly approved replacement bytes, a second
    // change (even a return to the original bytes) requires a new decision.
    if (!approved.files.empty())
        return actual.file == approved.file && actual.files == approved.files;
    return actual.files == saved.files;
}

template <class Load>
auto Resolve(const fs::path& root, const Asset& saved, const Asset& retry, bool environment, const Digest& revision,
             Asset& actual, Load load)
{
    if (saved.file.empty())
        return load(actual);
    actual.file = retry.file.empty() ? root / saved.file : retry.file;
    actual.bundled = retry.file.empty();
    auto result = [&]
    {
        try
        {
            if (actual.bundled)
            {
                project::CheckPath(root, saved.file);
                for (const auto& dep : saved.files)
                    if (!dep.relative.empty())
                        project::CheckPath(root, saved.file.parent_path() / dep.relative);
            }
            return load(actual);
        }
        catch (const std::exception& error)
        {
            actual.files.clear();
            throw ResourceIssue(environment, revision, actual,
                                std::string("Cannot load project asset: ") + error.what());
        }
    }();
    if (!Matches(actual, saved, retry))
        throw ResourceIssue(environment, revision, actual, "Project asset content changed");
    return result;
}
}

Project OpenProject(const fs::path& file, const Relink& retry)
{
    Require(IsProject(file), "Expected a .peanut project");
    Project result;
    auto& sources = result.sources;
    sources.project = fs::absolute(file).lexically_normal();
    const auto root = sources.project.parent_path();
    const auto data = project::ReadFileBytes(sources.project);
    const auto doc = project::DecodeProject(data);
    sources.revision = project::Hash(data);
    if (retry.revision || !retry.scene.file.empty() || !retry.sky.file.empty())
        Require(retry.revision == sources.revision, "Project changed on disk during recovery. Open it again.");
    result.settings = doc.settings;
    result.packet = Resolve(root, doc.model, retry.scene, false, *sources.revision, sources.scene, LoadModel);
    const bool original = sources.scene.files == doc.model.files;
    Require(original || (doc.anchor && (!doc.cameras.empty() || result.packet.cameras.empty())),
            "Open this older project with the original model and save before replacing the model");
    RestoreCameras(result.packet, doc, original);
    result.sky = Resolve(root, doc.sky, retry.sky, true, *sources.revision, sources.sky, LoadSky);
    sources.relinked = !retry.scene.file.empty() || !retry.sky.file.empty();
    result.workspace = Restore(
        result.packet, doc, Matches(sources.scene, doc.model, retry.scene) && Matches(sources.sky, doc.sky, retry.sky));
    result.settings.TrackOrbit(result.workspace.framing);
    return result;
}

Sources SaveProject(const fs::path& file, const Sources& sources, const Workspace& workspace,
                    const ProjectSettings& settings)
{
    project::SaveTransaction transaction(file, sources);
    Document doc = Capture(workspace, settings);
    Sources saved;
    saved.project = transaction.File();
    const auto root = saved.project.parent_path();
    saved.scene = transaction.Bundle(sources.scene, "model");
    doc.model = saved.scene;
    doc.model.file = saved.scene.file.lexically_relative(root);
    if (!sources.sky.file.empty())
    {
        saved.sky = transaction.Bundle(sources.sky, "sky");
        doc.sky = saved.sky;
        doc.sky.file = saved.sky.file.lexically_relative(root);
    }
    const auto bytes = project::EncodeProject(doc);
    saved.revision = project::Hash(bytes);
    transaction.Publish(bytes);
    return saved;
}
}
