#include "ProjectSandbox.h"
#include "../../src/project/Project.h"
#include "../../src/project/ProjectScene.h"
#include "../../src/project/ProjectCodec.h"
#include "../../src/project/ProjectFiles.h"
#include "../../src/project/ProjectProtocol.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <string_view>

namespace
{
namespace fs = std::filesystem;
using namespace studio;
using project::Bytes;

void Check(bool value, const char* reason)
{
    if (!value)
        throw std::runtime_error(reason);
}

void Write(const fs::path& file, const Bytes& data)
{
    std::ofstream stream(file, std::ios::binary | std::ios::trunc);
    stream.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    stream.close();
    Check(bool(stream), "Cannot write fixture");
}

void Reject(auto operation, std::string_view message)
{
    try
    {
        operation();
    }
    catch (const std::exception& error)
    {
        if (std::string_view(error.what()).find(message) != std::string_view::npos)
            return;
        throw;
    }
    throw std::runtime_error("Expected rejection: " + std::string(message));
}

void Resign(Bytes& data)
{
    const auto digest = project::Hash(std::span(data).first(data.size() - Digest{}.size()));
    std::ranges::copy(digest, data.end() - static_cast<std::ptrdiff_t>(digest.size()));
}

void EarlierViews(const fs::path& file, const Project& opened)
{
    // Synthesize the two earlier encodings from a current non-default view.
    auto original = project::ReadFileBytes(file);
    constexpr auto digestSize = Digest{}.size();
    constexpr auto viewSize = 4 + 15 * sizeof(float); // tag, anchor, layout and orbit
    const auto tail = original.size() - digestSize - viewSize;
    Check(std::string_view(reinterpret_cast<const char*>(&original[tail]), 4) == "BOX2",
          "Missing camera coordinate system");
    const auto verify = [&](Bytes bytes, const FrameBounds& layout)
    {
        bytes.resize(bytes.size() + digestSize);
        Resign(bytes);
        Write(file, bytes);
        const auto old = OpenProject(file);
        Check(old.workspace.framing == layout && old.settings.orbitBase == layout &&
                  old.workspace.instances.back().position == opened.workspace.instances.back().position,
              "Earlier project was reframed or a saved copy was moved");
        return old;
    };
    Bytes old(original.begin(), original.begin() + static_cast<std::ptrdiff_t>(tail));
    verify(old, Workspace::From(opened.packet).framing);
    auto legacy = project::DecodeProject(project::ReadFileBytes(file));
    Reject([&] { project::EncodeProject(legacy); }, "Resolve legacy project framing");
    old.insert(old.end(), {'B', 'O', 'X', '1'});
    const auto box = std::span(original).subspan(tail + 16, 24);
    old.insert(old.end(), box.begin(), box.end());
    const auto box1 = verify(old, opened.workspace.framing);
    SaveProject(file, box1.sources, box1.workspace, box1.settings);
    Check(project::ReadFileBytes(file) == original, "Saving BOX1 did not restore the current encoding");
    auto truncated = original;
    truncated.pop_back();
    Resign(truncated);
    Write(file, truncated);
    Reject([&] { OpenProject(file); }, "Truncated");
    Write(file, original);
}

void RetryBlockedSave(const fs::path& file)
{
    const auto opened = OpenProject(file);
    const auto original = project::ReadFileBytes(file);
    auto edited = opened.settings;
    edited.zoom = 2;
    Check(edited != opened.settings, "Retry fixture must change the project");

    {
        // MSVC permits other readers but denies replacement while this file is open.
        std::ifstream reader(file, std::ios::binary);
        Check(reader.is_open(), "Cannot hold the project open");
        for (int attempt = 0; attempt < 8; ++attempt)
        {
            Reject([&] { SaveProject(file, opened.sources, opened.workspace, edited); },
                   "Cannot publish project: " + project::Utf8(file));
            Check(project::ReadFileBytes(file) == original, "Blocked save changed the original project");
            Check(!fs::exists(file.native() + L".lock"), "Blocked save leaked its writer lock");
            for (const auto& entry : fs::directory_iterator(file.parent_path()))
                Check(entry.path().extension() != L".tmp", "Blocked save leaked a temporary file");
        }
    }

    const auto saved = SaveProject(file, opened.sources, opened.workspace, edited);
    const auto reopened = OpenProject(file);
    Check(saved.revision != opened.sources.revision && reopened.sources.revision == saved.revision &&
              reopened.settings == edited,
          "Retry did not publish the edited project from the original revision");
}

void Failures(const fs::path& projectFile, const Project& opened)
{
    const auto original = project::ReadFileBytes(projectFile);
    auto changed = original;
    changed[8] = 77;
    Write(projectFile, changed);
    Reject([&] { OpenProject(projectFile); }, "version");
    Reject([&] { SaveProject(projectFile, opened.sources, opened.workspace, opened.settings); }, "changed on disk");
    Check(project::ReadFileBytes(projectFile) == changed, "Replaced a future version");
    changed = original;
    changed.back() ^= 1;
    Write(projectFile, changed);
    Reject([&] { OpenProject(projectFile); }, "checksum");
    changed = original;
    changed.resize(22);
    Write(projectFile, changed);
    Reject([&] { OpenProject(projectFile); }, "Truncated");
    changed = original;
    changed[16] = '.';
    changed[17] = '.';
    changed[18] = '/';
    Resign(changed);
    Write(projectFile, changed);
    Reject([&] { OpenProject(projectFile); }, "Unsafe");
    changed = original;
    const auto& copy = opened.workspace.instances.back();
    const auto identity = project::Encode({copy.object.id, copy.sourceId, opened.workspace.nodes.back().parent});
    auto at = std::ranges::search(changed, identity);
    Check(!at.empty(), "Encoded object identity not found in the saved project");
    std::fill_n(at.begin() + 8, 8, std::uint8_t{0});
    Resign(changed);
    Write(projectFile, changed);
    Reject([&] { OpenProject(projectFile); }, "identity");
    Write(projectFile, original);

    auto bad = opened.workspace;
    bad.instances.back().scale = 0;
    Reject([&] { SaveProject(projectFile, opened.sources, bad, opened.settings); }, "scale");
    auto settings = opened.settings;
    settings.render.bounces = 0;
    Reject([&] { SaveProject(projectFile, opened.sources, opened.workspace, settings); }, "settings");
    Check(project::ReadFileBytes(projectFile) == original, "Failed save changed the project");
    const auto lock = fs::path(projectFile.native() + L".lock");
    Write(lock, {1});
    Reject([&] { SaveProject(projectFile, opened.sources, opened.workspace, opened.settings); }, "lock");
    Check(project::ReadFileBytes(lock) == Bytes{1}, "Removed another writer's lock");
    fs::remove(lock);
    Check(project::ReadFileBytes(projectFile) == original, "Lost the project on writer contention");
    for (const auto* path : {"../outside", "/absolute", "C:stream", "a/./x", "x:ads", "x\\..\\y", "a//b"})
        Reject([&] { project::RelativePath(path); }, "");
}

void SkyManifest(const fs::path& root, const fs::path& hdr)
{
    Asset sky;
    sky.file = root / "environment.hdr";
    const auto bytes = project::ReadFileBytes(hdr);
    Write(sky.file, bytes);
    const auto loaded = LoadSky(sky);
    const auto manifest = sky.files;
    Check(manifest.size() == 1 && manifest.front().relative.empty() && manifest.front().digest == project::Hash(bytes),
          "Wrong HDR primary dependency digest");

    auto corrupt = bytes;
    corrupt.front() ^= 1;
    Write(sky.file, corrupt);
    Reject([&] { LoadSky(sky); }, "Invalid RGBE signature");
    Check(sky.files == manifest, "Failed HDR decode replaced the dependency manifest");
    Write(sky.file, bytes);
    const auto restored = LoadSky(sky);
    Check(restored->width == loaded->width && restored->height == loaded->height && sky.files == manifest,
          "Restored HDR could not be reloaded with its original manifest");

    sky.file.clear();
    const auto neutral = LoadSky(sky);
    Check(neutral->width == 1 && neutral->height == 1 && sky.files.empty(), "Neutral sky kept stale dependencies");
}

void CheckScenePreparation(const rt::ScenePacket& packet, const Workspace& workspace)
{
    ProjectScene scene(packet, workspace.anchor);
    ProjectSettings settings;
    settings.render.width = 640;
    settings.render.height = 480;
    const auto prepared = scene.Prepare(settings, workspace.ExportEdits(), workspace.framing);
    const auto& view = prepared.view;
    Check(view.orthographic && view.halfWidth > 0 && view.halfHeight > 0, "Invalid automatic framing");
    settings.zoom = 2;
    const auto zoomed = scene.Prepare(settings, {}, workspace.framing);
    Check(zoomed.view.halfWidth == view.halfWidth / 2 && !zoomed.dirty.instances && !zoomed.dirty.materials &&
              !zoomed.dirty.lights,
          "A camera-only edit invalidated scene data");
    settings.render.height = 0;
    Reject([&] { scene.Prepare(settings, {}, workspace.framing); }, "Invalid render resolution");
}

void Test(const fs::path& glb, const fs::path& hdr, const fs::path& packet)
{
    test::ProjectSandbox sandbox;
    SkyManifest(sandbox.root, hdr);
    const auto home = sandbox.root / L"工作 室";
    const auto moved = sandbox.root / L"移动 工程";
    const fs::path name = L"三维 模型.peanut";
    fs::create_directory(home);
    Sources sources;
    sources.scene.file = glb;
    sources.sky.file = hdr;
    const auto asset = LoadModel(sources.scene);
    LoadSky(sources.sky);
    auto doc = Workspace::From(asset);
    CheckScenePreparation(asset, doc);
    Check(doc.instances.size() == 2 && doc.nodes.size() == 3 && !asset.images.empty(), "Wrong GLB fixture");
    doc.Select(doc.instances[1].object.id);
    const auto sourceId = doc.selected;
    doc.Duplicate();
    auto& copy = *doc.Selected();
    copy.name = "新实例 🥜";
    copy.position[0] += 0.75f;
    copy.rotation = {5, -10, 15};
    copy.scale = 1.25f;
    doc.slot = 1;
    auto material = doc.Material();
    material.baseColor = {0.1f, 0.25f, 0.75f, 1};
    material.emissive = {2, 0.5f, 0};
    material.metallic = .1234567f;
    doc.SetMaterial(material);
    ProjectSettings settings{{160, 120, 3, 73, 5, 2, 0, 2.5f, -100, true}, 15, -21, 1.75f, 2};
    settings.TrackOrbit(doc.framing);
    const auto saved = SaveProject(home / name, sources, doc, settings);
    Check(saved.scene.file != glb && saved.sky.file != hdr, "Did not package source files");
    Reject([&] { SaveProject(home / name, sources, doc, settings); }, "overwrite");
    Check(project::ReadFileBytes(glb) == project::ReadFileBytes(saved.scene.file) &&
              project::ReadFileBytes(hdr) == project::ReadFileBytes(saved.sky.file),
          "Packaged bytes changed");
    fs::rename(home, moved);
    const auto file = moved / name;
    auto opened = OpenProject(file);
    auto& w = opened.workspace;
    Check(w.instances.size() == 3 && w.nodes.size() == 4 && w.nodes[3].parent == w.nodes[2].parent &&
              w.anchor == doc.anchor && w.framing == doc.framing && w.selected == doc.selected && w.slot == 1 &&
              w.Selected()->name == copy.name && w.Selected()->sourceId == sourceId &&
              w.Selected()->object.mesh == w.instances[1].object.mesh && opened.packet.meshes.size() == 1 &&
              w.Objects().back().world == doc.Objects().back().world && w.Material().baseColor == material.baseColor &&
              w.Material().metallic == material.metallic && w.Material().emissive.x == 2 &&
              w.Material().textures[0].image == material.textures[0].image && opened.settings == settings &&
              !opened.sources.relinked,
          "Project round-trip failed");
    const auto first = project::ReadFileBytes(file);
    auto second = SaveProject(file, opened.sources, w, settings);
    Check(first == project::ReadFileBytes(file) && second.scene == opened.sources.scene,
          "Repeated save changed the encoding or recopied the model");
    {
        project::SaveTransaction edit(file, opened.sources);
        edit.Bundle(opened.sources.scene, "model");
        edit.Bundle(opened.sources.sky, "sky");
        for (const auto& dependency : {opened.sources.scene.file, opened.sources.sky.file})
        {
            std::ofstream writer(dependency, std::ios::binary | std::ios::app);
            Check(!writer, "External writer could change a verified dependency before publication");
        }
    }
    const auto sibling = moved / "independent.peanut";
    fs::path staging;
    {
        project::SaveTransaction staged(sibling, opened.sources);
        const auto clone = staged.Bundle(opened.sources.scene, "model");
        staging = clone.file.parent_path().parent_path();
        std::ofstream writer(clone.file, std::ios::binary | std::ios::app);
        Check(!writer, "Newly copied dependency writable before publication");
    }
    Check(!fs::exists(staging), "Unpublished assets leaked after a cancelled save");
    const auto fork = SaveProject(sibling, opened.sources, w, settings);
    Check(fork.scene.file != opened.sources.scene.file && fork.sky.file != opened.sources.sky.file,
          "Save As left the new project dependent on the first project's bundle");
    RetryBlockedSave(sibling);
    EarlierViews(file, opened);
    Failures(file, opened);

    const auto model = opened.sources.scene.file;
    const auto sky = opened.sources.sky.file;
    fs::remove(model);
    Check(OpenProject(sibling).workspace.instances.size() == 3, "Save As lost its independent assets");
    Relink retry;
    retry.scene.file = glb;
    Reject([&] { OpenProject(file, retry); }, "changed on disk");
    try
    {
        OpenProject(file);
        throw std::runtime_error("Missing model accepted without a source");
    }
    catch (const ResourceIssue& issue)
    {
        Check(!issue.environment && issue.observed.files.empty() && issue.revision == opened.sources.revision,
              "Wrong project or source for the missing-model prompt");
        retry.revision = issue.revision;
    }
    Check(OpenProject(file, retry).sources.relinked, "Identical replacement was not accepted");
    auto modified = project::ReadFileBytes(sky);
    modified.back() ^= 1;
    Write(sky, modified);
    try
    {
        OpenProject(file, retry);
        throw std::runtime_error("Changed HDR accepted without consent");
    }
    catch (const ResourceIssue& issue)
    {
        Check(issue.environment && !issue.observed.files.empty(), "Cannot approve valid changed HDR");
        Check(issue.revision == retry.revision, "Approval prompt switched to a different project");
        retry.sky = issue.observed;
    }
    // Another writer publishes a valid revision while the confirmation is open.
    Write(file, project::ReadFileBytes(sibling));
    Reject([&] { OpenProject(file, retry); }, "changed on disk");
    Write(file, first);
    auto repaired = OpenProject(file, retry);
    Write(sky, project::ReadFileBytes(hdr));
    Reject([&] { OpenProject(file, retry); }, "content changed");
    modified.back() ^= 2;
    Write(sky, modified);
    Reject([&] { OpenProject(file, retry); }, "content changed");
    Reject([&] { SaveProject(file, repaired.sources, repaired.workspace, settings); }, "changed since import");
    Check(project::ReadFileBytes(file) == first, "Failed repair corrupted the project");
    modified.back() ^= 2;
    Write(sky, modified);
    SaveProject(file, repaired.sources, repaired.workspace, settings);
    Check(!OpenProject(file).sources.relinked, "Relink was not persisted");

    Sources plain;
    plain.scene.file = sandbox.root / "legacy.rayscene";
    const auto bytes = project::ReadFileBytes(packet);
    Write(plain.scene.file, bytes);
    auto v1 = Workspace::From(LoadModel(plain.scene));
    const auto manifest = plain.scene.files;
    Check(!v1.instances.empty() && manifest.size() == 1 && manifest.front().relative.empty() &&
              manifest.front().digest == project::Hash(bytes),
          "Wrong scene packet or primary dependency digest");
    auto corrupt = bytes;
    corrupt.front() ^= 1;
    Write(plain.scene.file, corrupt);
    Reject([&] { LoadModel(plain.scene); }, "Unsupported scene format");
    Check(plain.scene.files == manifest, "Failed scene decode replaced the dependency manifest");
    Write(plain.scene.file, bytes);
    Check(Workspace::From(LoadModel(plain.scene)).instances.size() == v1.instances.size() &&
              plain.scene.files == manifest,
          "Restored scene could not be reloaded with its original manifest");
    v1.Duplicate();
    const auto neutral = moved / "neutral.peanut";
    SaveProject(neutral, plain, v1, settings);
    const auto legacy = OpenProject(neutral);
    Check(legacy.workspace.nodes.empty() && legacy.workspace.instances.size() == v1.instances.size() &&
              legacy.sources.sky.file.empty() && legacy.sky->width == 1,
          "V1 or neutral sky failed");
}
}

int wmain(int argc, wchar_t** argv)
{
    try
    {
        Check(argc == 4, "Expected double_instance.glb environment.hdr double.rayscene");
        Test(argv[1], argv[2], argv[3]);
        std::cout
            << "Project: moved UTF-8 bundle, identity, materials, checksums, recovery and write rollback passed\n";
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "Project check: " << error.what() << '\n';
        return 1;
    }
}
