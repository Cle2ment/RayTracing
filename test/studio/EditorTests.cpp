#include "../../src/project/History.h"
#include "../../src/project/Import.h"
#include "../../src/editor/Preview.h"
#include "../../src/editor/ViewportInput.h"
#include "../../src/rtx/TraceSession.h"
#include "../../src/rtx/ScenePacket.h"
#include "../../src/rtx/EnvironmentMap.h"
#include "../../src/rtx/Offline.h"

#include <cuda.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <span>
#include <stdexcept>
#include <thread>
#include <string>
#include <string_view>

namespace
{
void Check(bool valid, const char* message)
{
    if (!valid)
        throw std::runtime_error(message);
}

void TestPipelineRecovery()
{
    Check(cuInit(0) == CUDA_SUCCESS, "Cannot initialize CUDA for pipeline recovery");
    const auto currentContext = []
    {
        CUcontext context{};
        Check(cuCtxGetCurrent(&context) == CUDA_SUCCESS, "Cannot query the current CUDA context");
        return context;
    };
    Check(!currentContext(), "Pipeline recovery requires a clean CUDA context stack");

    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto directory = std::filesystem::temp_directory_path() / ("peanut-pipeline-" + std::to_string(stamp));
    const auto invalidPtx = directory / "invalid.ptx";
    Check(std::filesystem::create_directory(directory), "Cannot create pipeline test directory");
    struct Cleanup
    {
        const std::filesystem::path& ptx;
        const std::filesystem::path& directory;
        ~Cleanup()
        {
            std::error_code error;
            std::filesystem::remove(ptx, error);
            std::filesystem::remove(directory, error);
        }
    } cleanup{invalidPtx, directory};
    {
        std::ofstream file(invalidPtx);
        file << "not a valid PTX module\n";
        file.close();
        Check(static_cast<bool>(file), "Cannot write invalid PTX fixture");
    }

    const rt::Mesh mesh{{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}, {{{0, 1, 2}, 0}}};
    const rt::Instance instances[] = {{0, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}}};
    bool failedInModule = false;
    try
    {
        rt::TraceSession rejected(mesh, instances, invalidPtx);
    }
    catch (const std::runtime_error& error)
    {
        failedInModule = std::string_view(error.what()).starts_with("optixModuleCreate:");
    }
    Check(failedInModule, "Invalid PTX did not fail after acquiring the CUDA and OptiX contexts");
    Check(!currentContext(), "Failed pipeline creation left a CUDA context current");

    {
        rt::TraceSession session(mesh, instances, studio::BinaryDirectory() / "Probe.ptx");
        const rt::ProbeRay ray[] = {{{.25f, .25f, 1}, {0, 0, -1}}};
        const auto hits = session.Trace(ray, 1, 1);
        Check(hits.size() == 1 && hits.front().hit == 1, "Valid launch did not recover after an invalid PTX");
    }
    Check(!currentContext(), "Successful pipeline destruction left a CUDA context current");
}

void TestGeometryUpdates(const std::filesystem::path& hdr)
{
    // Only the first mesh is referenced at initialization. A duplicate can reuse
    // that GAS, but switching to the previously unused mesh needs a new session.
    const rt::Mesh mesh{{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}, {{{0, 1, 2}, 0}}};
    rt::ScenePacket scene;
    scene.meshes = {mesh, mesh};
    scene.surfaces = {{rt::Surface{}}, {rt::Surface{}}};
    scene.objects.push_back({1, 0, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}, {}});
    rt::TraceSession session(scene, studio::BinaryDirectory() / "Probe.ptx", rt::LoadEnvironment(hdr),
                             rt::PathSettings{.bounces = 1});
    const auto initial = session.Metrics();
    Check(initial.gasBuilds == 1 && initial.iasBuilds == 1, "Built an unreferenced mesh");

    auto copy = scene.objects.front();
    copy.id = (1ull << 32) + 1;
    copy.world[3] = 2;
    scene.objects.push_back(copy);
    session.UpdateScene(scene, true, false, false);
    const rt::ProbeRay rays[] = {{{.25f, .25f, 1}, {0, 0, -1}}, {{2.25f, .25f, 1}, {0, 0, -1}}};
    const auto hits = session.Trace(rays, 2, 1);
    Check(hits[0].hit && hits[0].instanceId == 0 && hits[1].hit && hits[1].instanceId == 1,
          "Duplicated geometry lost its transform or dense instance ID");
    rt::Vec3 colors[2]{};
    rt::FilmAov layers[2]{};
    session.Illuminate(rays, colors, 0, 1, 42, 0.f, layers);
    Check(layers[0].objectLow == 1 && layers[0].objectHigh == 0 && layers[1].objectLow == 1 &&
              layers[1].objectHigh == 1,
          "AOVs lost the high bits of a duplicated object's ID");
    const auto updated = session.Metrics();
    Check(updated.gasBuilds == 1 && updated.iasBuilds == 2 && initial.peakBytes > 0 &&
              updated.peakBytes >= initial.peakBytes,
          "Instance update rebuilt geometry or lost peak accounting");

    // Swapping the dense indices must keep each document ID at its world position.
    std::swap(scene.objects[0], scene.objects[1]);
    session.UpdateScene(scene, true, false, false);
    session.Illuminate(rays, colors, 0, 1, 42, 0.f, layers);
    Check(layers[0].objectLow == 1 && layers[0].objectHigh == 0 && layers[1].objectLow == 1 &&
              layers[1].objectHigh == 1,
          "Reordered instances retained stale AOV IDs");
    const auto reordered = session.Metrics();
    Check(reordered.gasBuilds == 1 && reordered.iasBuilds == 3 && reordered.peakBytes == updated.peakBytes,
          "Same-size update counted reused allocations twice");
    std::cout << "geometry_reuse=1 reordered_ids=exact peak_bytes=" << reordered.peakBytes << '\n';

    scene.objects.back().mesh = 1;
    try
    {
        session.UpdateScene(scene, true, false, false);
    }
    catch (const std::invalid_argument& error)
    {
        Check(std::string_view(error.what()).contains("existing mesh GAS"), "Unexpected geometry update failure");
        return;
    }
    throw std::runtime_error("Instance update silently built a missing GAS");
}

void Finish(studio::Preview& preview, const studio::PreviewSettings& settings)
{
    using namespace std::chrono_literals;
    const auto deadline = std::chrono::steady_clock::now() + 60s;
    unsigned accepted = 0;
    while (preview.Busy())
    {
        if (preview.Update(settings))
            ++accepted;
        Check(std::chrono::steady_clock::now() < deadline, "Preview timed out");
        std::this_thread::sleep_for(1ms);
    }
    Check(accepted == 1, "Expected exactly one published revision");
}

// Replay the same camera commands as the viewport without window/presentation timing.
bool OrbitBenchmark(const std::filesystem::path& scene, const std::filesystem::path& hdr)
{
    using Clock = std::chrono::steady_clock;
    using namespace std::chrono_literals;
    const auto ms = [](Clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); };
    studio::Preview preview;
    studio::PreviewSettings settings;
    settings.render = {800, 600, 8, 42, 4, 64, 0, 1, 0, true};
    const auto start = Clock::now();
    preview.Load(scene, hdr);
    Finish(preview, settings);
    std::cout << "cold_ms=" << ms(Clock::now() - start) << '\n';
    const auto original = preview.Frame().beauty;
    const auto base = preview.Metrics();
    for (int i = 1; i <= 5; ++i)
    {
        settings.yaw = 3.0f * static_cast<float>(i);
        const auto begin = Clock::now();
        preview.Request();
        Finish(preview, settings);
        std::cout << "full_ms=" << ms(Clock::now() - begin) << '\n';
    }

    const auto drag = Clock::now();
    auto previous = drag;
    unsigned frames = 0;
    for (int i = 0; i < 120; ++i)
    {
        std::this_thread::sleep_until(drag + std::chrono::microseconds(i * 1'000'000 / 60));
        if (preview.Update(settings))
        {
            const auto now = Clock::now();
            std::cout << "interval_ms=" << ms(now - previous) << '\n';
            previous = now;
            ++frames;
        }
        settings.yaw += 0.75f;
        preview.Motion();
    }
    const auto release = Clock::now();
    settings.yaw = 0;
    preview.Request();
    Finish(preview, settings);
    const auto done = Clock::now();
    const auto& final = preview.Frame().beauty;
    Check(preview.Pickable() && final.size() == original.size() &&
              std::memcmp(original.data(), final.data(), original.size() * sizeof(rt::Vec3)) == 0,
          "Release did not restore the target image");
    const auto last = preview.Metrics();
    Check(last.gasBuilds == base.gasBuilds && last.iasBuilds == base.iasBuilds && last.skyUploads == base.skyUploads &&
              last.materialUploads == base.materialUploads && last.textureUploads == base.textureUploads &&
              last.lightBuilds == base.lightBuilds,
          "Camera movement rebuilt scene resources");
    std::cout << "frames=" << frames << " drag_ms=" << ms(release - drag) << " tail_ms=" << ms(release - previous)
              << " settle_ms=" << ms(done - release) << " exact=1\n";
    return frames != 0;
}
void CheckFrame(const rt::Frame& frame, const rt::Frame& reference)
{
    Check(frame.beauty.size() == reference.beauty.size() && frame.layers.size() == reference.layers.size() &&
              std::memcmp(frame.beauty.data(), reference.beauty.data(), reference.beauty.size() * sizeof(rt::Vec3)) ==
                  0 &&
              std::memcmp(frame.layers.data(), reference.layers.data(),
                          reference.layers.size() * sizeof(rt::FilmAov)) == 0,
          "Incremental image or AOVs differ from a fresh build");
}

void CheckRelink(const std::filesystem::path& file, const std::filesystem::path& replacement,
                 const studio::Sources& saved, const rt::Frame& expected)
{
    studio::Relink retry;
    retry.revision = saved.revision;
    retry.scene.file = replacement;
    try
    {
        studio::OpenProject(file, retry);
        throw std::runtime_error("Changed model did not require approval");
    }
    catch (const studio::ResourceIssue& issue)
    {
        Check(!issue.environment && !issue.observed.files.empty() && issue.revision == retry.revision,
              "Unexpected replacement approval");
        retry.scene = issue.observed;
    }
    studio::Preview reloaded;
    reloaded.Load(file, {}, retry);
    Finish(reloaded, {});
    Check(reloaded.SourceFiles().relinked, "Changed model not marked for save");
    CheckFrame(reloaded.Frame(), expected);
    studio::SaveProject(file, reloaded.SourceFiles(), *reloaded.Document(), reloaded.OpenedSettings());
    reloaded.Load(file, {});
    Finish(reloaded, {});
    Check(!reloaded.SourceFiles().relinked, "Approved replacement not persisted");
    CheckFrame(reloaded.Frame(), expected);
}

void WriteFilm(std::filesystem::path file, const rt::Frame& frame)
{
    Check(frame.layers.size() == frame.beauty.size(), "Missing Studio reference AOVs");
    const auto write = [&](const char* extension, const auto& pixels)
    {
        const auto bytes = std::as_bytes(std::span(pixels));
        std::ofstream expected(file.replace_extension(extension), std::ios::binary | std::ios::noreplace);
        expected.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        expected.close();
        Check(bool(expected), "Cannot write Studio reference pixels");
    };
    write(".rgb", frame.beauty);
    write(".aov", frame.layers);
}

// Camera motion is not an undoable scene edit. A duplicate can change
// the automatic layout while a manually composed view stays put.
void CheckOrbitLayout(studio::Preview& preview, studio::PreviewSettings settings,
                      const std::filesystem::path& directory, const std::filesystem::path& replacement)
{
    auto& workspace = *preview.Document();
    const auto initial = workspace.framing;
    studio::History history;
    history.Before(workspace);
    workspace.Selected()->position[0] += 0.125f;
    history.EndGroup();
    preview.Request();
    Finish(preview, settings);
    if (!replacement.empty())
    {
        const auto file = directory / "translated.peanut";
        WriteFilm(file, preview.Frame());
        const auto saved = studio::SaveProject(file, preview.SourceFiles(), workspace, settings);
        CheckRelink(file, replacement, saved, preview.Frame());
    }

    studio::ProjectScene checker(studio::Import(preview.SceneFile()), workspace.anchor);
    const auto view = [&]
    {
        settings.TrackOrbit(workspace.framing);
        return checker.Prepare(settings, workspace.ExportEdits(), workspace.framing).view;
    };
    settings.yaw = 12;
    settings.zoom = 2;
    const auto manual = view();
    const auto unchanged = [&]
    {
        const auto now = view();
        return now.pivot == manual.pivot && now.origin == manual.origin && now.forward == manual.forward &&
               now.right == manual.right && now.up == manual.up && now.halfHeight == manual.halfHeight &&
               now.halfWidth == manual.halfWidth;
    };
    history.Before(workspace);
    workspace.Duplicate();
    history.EndGroup();
    Check(workspace.framing != initial && unchanged(), "Duplicate moved the hand-framed camera");
    Check(history.Undo(workspace) && unchanged() && history.Redo(workspace) && unchanged(),
          "Undo/redo moved the hand-framed camera");
    settings.render.camera = workspace.cameras.front().id;
    Check(!view().orthographic, "Imported camera did not take precedence");
    settings.render.camera = 0;
    Check(unchanged(), "Switching cameras lost the manual view");
    preview.Request();
    Finish(preview, settings);
    const auto pinned = directory / "pinned.peanut";
    WriteFilm(pinned, preview.Frame());
    studio::SaveProject(pinned, preview.SourceFiles(), workspace, settings);
    {
        studio::Preview reloaded;
        reloaded.Load(pinned, {});
        Finish(reloaded, {});
        Check(reloaded.OpenedSettings().orbitBase == initial && reloaded.Document()->framing == workspace.framing,
              "Pinned orbit and layout were confused");
        CheckFrame(reloaded.Frame(), preview.Frame());
    }

    settings.yaw = 0;
    settings.zoom = 1;
    const auto reset = view();
    Check(!settings.orbitBase && reset.halfWidth > manual.halfWidth * 2 && reset.pivot.x != manual.pivot.x,
          "Reset did not include the new copy");
    Check(history.Undo(workspace) && history.Redo(workspace) && view().pivot == reset.pivot,
          "Undo/redo resurrected a previous orbit");
    Check(history.Undo(workspace) && history.Undo(workspace) && workspace.framing == initial,
          "Failed to restore the starting layout");
    preview.Request();
    Finish(preview, settings);
}

void CheckMaterialOrder(studio::Preview& preview, const studio::PreviewSettings& settings,
                        const std::filesystem::path& directory)
{
    auto& workspace = *preview.Document();
    const auto source = workspace.instances.front().object.id;
    workspace.Select(source);
    studio::History history;
    history.Before(workspace);
    const auto edit = [&](unsigned slot, float roughness)
    {
        workspace.slot = slot;
        auto material = workspace.Material();
        material.roughness = roughness;
        workspace.SetMaterial(material);
    };
    edit(0, .35f);
    workspace.Duplicate();
    const auto copy = workspace.selected;
    const auto roundTrip = [&](const char* name)
    {
        preview.Request();
        Finish(preview, settings);
        const auto& film = preview.Frame();
        for (const auto id : {source, copy})
            Check(std::ranges::any_of(film.layers,
                                      [&](const auto& pixel)
                                      {
                                          return pixel.objectLow == id && pixel.material != rt::kNone &&
                                                 pixel.material >= workspace.ImportedMaterials();
                                      }),
                  "Edited material not visible on both instances");
        const auto file = directory / name;
        WriteFilm(file, film);
        studio::SaveProject(file, preview.SourceFiles(), workspace, settings);
        studio::Preview reopened;
        reopened.Load(file, {});
        Finish(reopened, {});
        CheckFrame(reopened.Frame(), film);
    };
    roundTrip("shared.peanut"); // The two objects still share the same edited material in memory.
    edit(1, .65f);
    workspace.Select(source);
    edit(1, .95f);
    edit(0, .15f); // Detach last, opposite to the order of instances and slots on disk.
    roundTrip("reverse.peanut");
    history.EndGroup();
    Check(history.Undo(workspace), "Failed to restore the unedited materials");
    preview.Request();
    Finish(preview, settings);
}

// scripts/test_project.py moves these bundles, renders each via the real
// command line and compares the EXR bytes to the film *before* saving.
void TestProjects(const std::filesystem::path& source, const std::filesystem::path& hdr,
                  const std::filesystem::path& directory, const std::filesystem::path& replacement,
                  const std::filesystem::path& shared)
{
    studio::Preview preview;
    studio::PreviewSettings settings;
    settings.render = {160, 120, 5, 917, 4, 3, 0, 0.8f, -65, true};
    settings.exposure = 1.5f;
    preview.Load(source, hdr);
    Finish(preview, settings);
    auto& workspace = *preview.Document();
    Check(workspace.instances.size() == 2 && !workspace.cameras.empty() &&
              preview.SourceFiles().scene.files.size() == 3,
          "Expected two textured test meshes and a camera");
    const auto original = preview.Frame();
    CheckMaterialOrder(preview, settings, directory);
    CheckFrame(preview.Frame(), original);
    CheckOrbitLayout(preview, settings, directory, replacement);
    CheckFrame(preview.Frame(), original);
    const auto sourceId = workspace.instances.front().object.id;
    const auto gas = preview.Metrics().gasBuilds;
    studio::History history;
    workspace.Select(workspace.instances.back().object.id);
    history.Before(workspace);
    workspace.Duplicate();
    const auto abandoned = workspace.selected;
    auto first = workspace.Material();
    first.roughness = .35f;
    workspace.SetMaterial(first);
    history.EndGroup();
    preview.Request();
    Finish(preview, settings);
    Check(history.Undo(workspace), "Failed to undo the one-slot copy");
    // Coalesced edits: do not dispatch the intermediate undo. The same
    // object ID and material index now belong to a different, two-slot mesh.
    preview.Request();
    workspace.Select(sourceId);
    history.Before(workspace);
    workspace.Duplicate();
    const auto copyId = workspace.selected;
    Check(abandoned == copyId && !history.CanRedo(), "Unexpected branch identity or redo history");
    workspace.Selected()->position = {0.625f, 0.15f, 0.125f};
    workspace.Selected()->rotation[2] = 20;
    workspace.slot = 1;
    auto material = workspace.Material();
    material.emissive = {0.1f, 1.5f, 0.7f};
    workspace.SetMaterial(material);
    history.EndGroup();
    preview.Request();
    Finish(preview, settings);
    const auto edited = preview.Frame();
    const auto lit = preview.Metrics().lightBuilds;
    Check(std::ranges::any_of(edited.layers, [copyId](const auto& layer)
                              { return layer.objectLow == copyId && layer.emission.y > 1; }),
          "Copy material and geometry did not reach the film");
    Check(history.Undo(workspace), "Cannot undo the emitter");
    preview.Request();
    Finish(preview, settings);
    CheckFrame(preview.Frame(), original);
    Check(preview.Metrics().lightBuilds > lit && preview.Metrics().gasBuilds == gas,
          "Undo left a stale light distribution or rebuilt the mesh");
    Check(history.Redo(workspace), "Cannot redo the emitter");
    preview.Request();
    Finish(preview, settings);
    CheckFrame(preview.Frame(), edited);

    settings.yaw = 12;
    settings.pitch = -5;
    settings.zoom = 1.15f;
    settings.TrackOrbit(workspace.framing);
    const auto imported = workspace.cameras.front().id;
    for (const auto camera : {std::uint64_t{0}, imported})
    {
        settings.render.camera = camera;
        preview.Request(false);
        Finish(preview, settings);
        const auto file = directory / (camera ? "camera.peanut" : "orbit.peanut");
        const auto& film = preview.Frame();
        WriteFilm(file, film);
        const auto saved = studio::SaveProject(file, preview.SourceFiles(), workspace, settings);
        if (!replacement.empty())
            CheckRelink(file, replacement, saved, film);
        if (camera && !shared.empty())
        {
            const auto joint = directory / "parent.peanut";
            WriteFilm(joint, film);
            const auto together = studio::SaveProject(joint, preview.SourceFiles(), workspace, settings);
            CheckRelink(joint, shared, together, film);
        }
        studio::Preview reopened;
        reopened.Load(file, {});
        Finish(reopened, {});
        CheckFrame(reopened.Frame(), film);
        auto& loaded = *reopened.Document();
        Check(reopened.OpenedSettings() == settings && loaded.instances.size() == 3 &&
                  loaded.instances.front().object.id == sourceId && loaded.selected == copyId && loaded.Selected() &&
                  loaded.Selected()->sourceId == sourceId && loaded.slot == 1 &&
                  loaded.Selected()->position == workspace.Selected()->position &&
                  loaded.Selected()->object.mesh == loaded.instances.front().object.mesh &&
                  loaded.Material().emissive.y == 1.5f && reopened.Metrics().gasBuilds == gas,
              "Project changed camera, settings, identity, transform or material");
        loaded.Select(sourceId);
        loaded.slot = 1;
        Check(loaded.Material().emissive.y == 0, "Editing a copy changed its source");
    }
    std::cout << "Project: orbit and imported camera, emitter undo/redo, reload beauty and AOVs exact\n";
}

void TestCamera(const std::filesystem::path& hdr)
{
    // The first instance is 2^24 metres away. Anchoring rays there collapses
    // the horizontal span of this 0.8-metre orthographic view to one float.
    const auto file = "test/fixtures/editor/far.gltf";
    studio::Preview preview;
    studio::PreviewSettings settings;
    settings.render = {80, 60, 4, 42, 4, 2, 0, 1, 0, true};
    preview.Load(file, hdr);
    Finish(preview, settings);
    auto source = studio::Import(file);
    settings.render.camera = source.cameras.at(0).id;
    const auto view = rt::PathView(source, 4.f / 3, settings.render.camera);
    const auto reference = rt::RenderFrame(source, view, rt::LoadEnvironment(hdr),
                                           studio::BinaryDirectory() / "Probe.ptx", settings.render);
    for (int i = 0; i < 2; ++i)
    {
        preview.Request(false);
        Finish(preview, settings);
        Check(preview.Pick(40, 30) != 0 && preview.Pick(0, 30) == 0 && preview.Metrics().gasBuilds == 1,
              "Imported camera lost subpixel precision or rebuilt the mesh");
        CheckFrame(preview.Frame(), reference);
        settings.render.camera = 0;
        preview.Request(false);
        Finish(preview, settings);
        settings.render.camera = source.cameras.front().id;
    }
}

// Follow the near triangle, not the camera. Centroids include the actual
// ray basis, top-row-first storage and the same 64-bit picks used by Studio.
void CheckNavigation(studio::Preview& preview, studio::PreviewSettings settings)
{
    using namespace studio::viewport;
    struct Landmark
    {
        double x{}, y{}, depth{};
        unsigned pixels{}, top{};
    };
    const auto locate = [&]
    {
        Landmark p;
        p.top = preview.Height();
        for (unsigned y = 0; y < preview.Height(); ++y)
            for (unsigned x = 0; x < preview.Width(); ++x)
            {
                if (preview.Pick(x, y) != 1)
                    continue;
                p.top = std::min(p.top, y);
                p.x += x;
                p.y += y;
                p.depth += preview.Frame().layers[y * preview.Width() + x].depth;
                ++p.pixels;
            }
        Check(p.pixels != 0, "Near triangle vanished while navigating");
        p.x /= p.pixels;
        p.y /= p.pixels;
        p.depth /= p.pixels;
        return p;
    };
    const auto present = [&](ViewInput input)
    {
        settings.yaw = input.yaw;
        settings.pitch = input.pitch;
        settings.zoom = input.zoom;
        settings.TrackOrbit(preview.Document()->framing);
        preview.Request(false);
        Finish(preview, settings);
    };
    const auto render = [&](ViewInput input)
    {
        present(input);
        return locate();
    };

    const studio::ProjectSettings homeSettings = settings;
    const auto homeFrame = preview.Frame();
    const auto home = locate();
    for (float delta : {-24.f, 24.f})
    {
        const auto horizontal = render(OrbitDrag({}, delta, 0, true, false));
        const auto vertical = render(OrbitDrag({}, 0, delta, true, false));
        std::cout << "Drag " << delta << ": dx=" << horizontal.x - home.x << " dy=" << vertical.y - home.y << '\n';
        Check((horizontal.x - home.x) * delta > 0 && (vertical.y - home.y) * delta > 0,
              "Near surface moved against pointer");
    }
    const auto first = render(OrbitDrag({}, 1, 0, true, false));
    Check(std::abs(first.depth - home.depth) < .1, "First drag jumped in depth");
    // This off-centre triangle clips at the bottom when zooming in.
    // Its top edge stays visible and moves away from the image centre.
    const auto closer = render(ZoomWheel({}, 1));
    const auto farther = render(ZoomWheel({}, -1));
    std::cout << "Zoom top row (out/home/in): " << farther.top << '/' << home.top << '/' << closer.top << '\n';
    Check(closer.top > home.top && farther.top < home.top, "Wheel zoom reversed");
    const auto reset = render({});
    Check(reset.x == home.x && reset.y == home.y && reset.depth == home.depth,
          "Reset did not restore camera projection");

    const auto framing = preview.Document()->framing;
    auto input = OrbitDrag({}, 138, -111, true, false);
    present(input);
    Check(settings.orbitBase == framing, "Leaving auto framing did not freeze the layout");
    const auto& away = preview.Frame().beauty;
    Check(away.size() == homeFrame.beauty.size() &&
              std::memcmp(away.data(), homeFrame.beauty.data(), away.size() * sizeof(rt::Vec3)) != 0,
          "Deflected view did not change the rendered image");
    // Batch the return motion but still process each pointer update.
    for (int i = 1; i <= 81; ++i)
    {
        const int stepX = (i - 1) * 138 / 81 - i * 138 / 81;
        const int stepY = i * 111 / 81 - (i - 1) * 111 / 81;
        input = OrbitDrag(input, static_cast<float>(stepX), static_cast<float>(stepY), true, false);
    }
    present(input);
    std::cout << "Orbit round trip: yaw=" << settings.yaw << " pitch=" << settings.pitch
              << " frozen=" << settings.orbitBase.has_value() << '\n';
    CheckFrame(preview.Frame(), homeFrame);
    Check(!settings.orbitBase && static_cast<const studio::ProjectSettings&>(settings) == homeSettings,
          "Orbit round trip did not restore auto framing and project settings");
}

void Test(const std::filesystem::path& glb, const std::filesystem::path& hdr, const std::filesystem::path& packet)
{
    studio::Preview preview;
    studio::PreviewSettings settings;
    settings.render = {160, 120, 4, 42, 4, 4, 0, 1, 0, true};
    preview.Load(glb, hdr);
    Finish(preview, settings);
    const auto first = preview.Identity();
    auto& doc = *preview.Document();
    Check(doc.nodes.size() == 3 && doc.instances.size() == 2 && doc.instances[0].name == "Identity" &&
              doc.nodes[2].parent == doc.nodes[1].id,
          "Lost original hierarchy");
    const auto reference = rt::RenderOffline(packet, hdr, studio::BinaryDirectory() / "Probe.ptx", settings.render);
    const auto sameImage = [&]
    {
        const auto& pixels = preview.Frame().beauty;
        return pixels.size() == reference.beauty.size() &&
               std::memcmp(pixels.data(), reference.beauty.data(), pixels.size() * sizeof(rt::Vec3)) == 0;
    };
    Check(sameImage(), "Editor and CLI linear pixels differ");
    unsigned hits = 0;
    for (unsigned y = 0; y < 120; ++y)
        for (unsigned x = 0; x < 160; ++x)
        {
            const auto id = preview.Pick(x, y);
            Check(id == reference.layers[y * 160 + x].objectLow, "Pick disagrees with reference");
            hits += id != 0;
        }
    Check(hits > 0 && hits < 160 * 120, "Expected foreground and background picks");
    CheckNavigation(preview, settings);
    Check(sameImage(), "Navigation reset differs from CLI");
    // Replacing a scene while an edit is pending must keep revisions distinct.
    // A failed import must not reuse {old document, 2} for an unpublished edit.
    settings.zoom = 1.25f;
    preview.Request();
    Finish(preview, settings);
    Check(!sameImage(), "Zoom had no effect");
    settings.zoom = 1;
    preview.Request();
    preview.Load(hdr, {});
    bool failed = false;
    try
    {
        Finish(preview, settings);
    }
    catch (const std::invalid_argument&)
    {
        failed = true;
    }
    Check(failed && preview.Identity() == first && preview.Busy() && !preview.Pickable(),
          "Rollback exposed stale picks while an edit was pending");
    Finish(preview, settings);
    Check(sameImage() && preview.Pickable(), "Pending edit lost on failed load");
    doc.Select(1);
    doc.Selected()->name = "Edited";
    Check(!preview.Busy(), "Selection or rename launched a render");
    doc.Duplicate();
    const auto clone = doc.selected;
    auto material = doc.Material();
    material.emissive = {3, 0, 0};
    doc.SetMaterial(material);
    doc.Selected()->position[2] += 0.1f;
    preview.Request();
    Check(!preview.Pickable(), "Stale picks were accepted");
    Check(!preview.Update(settings), "Unexpected synchronous frame");
    doc.Selected()->position[0] += 0.3f;
    preview.Request();
    Finish(preview, settings);
    Check(!sameImage() && preview.Identity() == first, "No change after duplicate and edit");
    Check(std::ranges::any_of(preview.Frame().layers,
                              [clone](const auto& layer) { return layer.objectLow == clone && layer.emission.x > 0; }),
          "New instance not visible or material override missing");

    const auto* displayed = preview.Frame().beauty.data();
    const auto expectRollback = [&]
    {
        Check(!preview.Pickable(), "Picking enabled during replacement");
        bool rejected = false;
        try
        {
            Finish(preview, settings);
        }
        catch (const std::exception&)
        {
            rejected = true;
        }
        Check(rejected && !preview.Busy() && preview.Pickable() && preview.Identity() == first &&
                  preview.SceneFile() == glb && preview.SkyFile() == hdr && preview.Document()->selected == clone &&
                  preview.Frame().beauty.data() == displayed,
              "Failed load changed state");
    };
    preview.Load({}, glb); // Invalid HDR.
    expectRollback();
    preview.Load(hdr, hdr); // Invalid scene paired with a valid HDR.
    expectRollback();

    settings.yaw = 25;
    preview.Request();
    Check(!preview.Update(settings), "Expected pending orbit");
    preview.Load(glb, glb); // Supersede this pair, including its invalid HDR.
    Check(!preview.Update(settings), "Published old orbit during reload");
    preview.Load(packet, {});
    Finish(preview, settings);
    Check(preview.Identity() != first && preview.SkyFile() == hdr && preview.Document()->nodes.empty() &&
              preview.Document()->instances.size() == 2 && sameImage(),
          "Stale data after scene switch");
    settings.yaw = 15;
    settings.zoom = 1.5f;
    preview.Request();
    Finish(preview, settings);
    Check(!sameImage(), "Orbit and zoom had no effect");
    settings.yaw = 0;
    settings.zoom = 1;
    preview.Request();
    Finish(preview, settings);
    Check(sameImage(), "Reset view failed to restore the original frame");
    const auto loaded = preview.Metrics();
    // The two-instance fixture has two 2x2 RGBA8 images shared by all instances.
    Check(loaded.deviceMemory.textureBytes == 2 * 2 * 2 * 4, "Shared texture payload counted per instance");
    Check(loaded.gasBuilds == 1 && loaded.iasBuilds == 1 && loaded.skyUploads == 1 && loaded.materialUploads == 1 &&
              loaded.lightBuilds == 1,
          "Unexpected initial upload counts");
    auto& current = *preview.Document();
    current.Duplicate();
    preview.Request();
    Finish(preview, settings);
    const auto copied = preview.Metrics();
    const auto framing = current.framing;
    Check(copied.iasBuilds == 2 && copied.gasBuilds == 1 && copied.materialUploads == 1 && copied.lightBuilds == 1,
          "Copy re-uploaded mesh or material payloads");
    current.Selected()->rotation[1] = 30;
    preview.Request();
    Finish(preview, settings);
    Check(current.framing == framing, "Transform edit moved the camera");
    const auto moved = preview.Metrics();
    Check(moved.iasBuilds == 3 && moved.gasBuilds == 1 && moved.materialUploads == 1 && moved.lightBuilds == 1,
          "Transform must change only the IAS");
    auto local = current.Material();
    local.roughness = .31f;
    current.SetMaterial(local);
    preview.Request();
    Finish(preview, settings);
    const auto shaded = preview.Metrics();
    Check(shaded.deviceMemory.textureBytes == loaded.deviceMemory.textureBytes,
          "An instance material override counted the same textures again");
    Check(shaded.iasBuilds == 3 && shaded.materialUploads == 2 && shaded.lightBuilds == 1,
          "Roughness rebuilt geometry or emitters");
    local.emissive = {2, 1, 0};
    current.SetMaterial(local);
    preview.Request();
    Finish(preview, settings);
    Check(preview.Metrics().lightBuilds == 2 && preview.Metrics().materialUploads == 3,
          "Emitter edit did not refresh sampling");
    settings.render.intensity = 2;
    settings.render.rotationDegrees = 90;
    preview.Request(false);
    Finish(preview, settings);
    auto rebuilt = rt::LoadScene(packet);
    // With just one edited slot the raw workspace already has file order.
    // Keep the fresh reference independent of the incremental export path.
    rebuilt.objects = current.Objects();
    rebuilt.materials = current.materials;
    rt::PathView(rebuilt, 4.f / 3, 0);
    const auto view = rt::FrameView(framing, 4.f / 3);
    const auto fresh = rt::RenderFrame(rebuilt, view, rt::LoadEnvironment(hdr), studio::BinaryDirectory() / "Probe.ptx",
                                       settings.render);
    CheckFrame(preview.Frame(), fresh);
    settings.yaw = 12;
    preview.Motion();
    Check(!preview.Update(settings), "Expected a queued motion frame");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!preview.Update(settings))
    {
        Check(std::chrono::steady_clock::now() < deadline, "Motion starved during continuous input");
        preview.Motion();
        std::this_thread::yield();
    }
    Check(!preview.Pickable() && preview.Width() == 80 && preview.Height() == 60 && preview.Frame().layers.empty(),
          "Motion exposed stale picking data or wrong dimensions");
    // No explicit release: wheel and paused drags settle automatically.
    while (preview.Busy())
    {
        Check(std::chrono::steady_clock::now() < deadline, "Paused drag did not settle");
        preview.Update(settings);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const auto final = preview.Metrics();
    Check(preview.Pickable() && preview.Width() == 160 && preview.Height() == 120 && final.iasBuilds == 3 &&
              final.gasBuilds == 1 && final.materialUploads == 3 && final.textureUploads == loaded.textureUploads &&
              final.skyUploads == 2 && final.lightBuilds == 2,
          "Settling changed scene resources or failed to restore picking");
    std::cout << "Incremental: gas=" << final.gasBuilds << " ias=" << final.iasBuilds
              << " materials=" << final.materialUploads << " textures=" << final.textureUploads
              << " sky=" << final.skyUploads << " lights=" << final.lightBuilds << " parity=exact\n";
    current.instances.front().position[0] += .125f;
    preview.Request();
    Finish(preview, settings);
    Check(preview.Metrics().iasBuilds == 4 && preview.Metrics().lightBuilds == 2,
          "Moving an unlit instance rebuilt unrelated lights");
    current.Selected()->position[0] += .125f;
    preview.Request();
    Finish(preview, settings);
    Check(preview.Metrics().lightBuilds == 3, "Moving the emitter did not update lights");

    const auto litFrame = preview.Frame();
    const auto litMetrics = preview.Metrics();
    local.emissive = {};
    current.SetMaterial(local);
    preview.Request();
    Finish(preview, settings);
    Check(preview.Frame().beauty.size() == litFrame.beauty.size() &&
              std::memcmp(preview.Frame().beauty.data(), litFrame.beauty.data(),
                          litFrame.beauty.size() * sizeof(rt::Vec3)) != 0,
          "Disabling emission did not change the linear frame");
    Check(preview.Metrics().lightBuilds == litMetrics.lightBuilds + 1,
          "Removing the last edited emitter left the previous light table active");
    studio::ProjectScene unlit(rt::LoadScene(packet), current.anchor);
    const auto unlitView = unlit.Prepare(settings, current.ExportEdits(), current.framing).view;
    CheckFrame(preview.Frame(), rt::RenderFrame(unlit.Packet(), unlitView, rt::LoadEnvironment(hdr),
                                                studio::BinaryDirectory() / "Probe.ptx", settings.render));

    local.emissive = {2, 1, 0};
    current.SetMaterial(local);
    preview.Request();
    Finish(preview, settings);
    const auto relit = preview.Metrics();
    Check(relit.lightBuilds == litMetrics.lightBuilds + 2 && relit.materialUploads == litMetrics.materialUploads + 2 &&
              relit.textureUploads == litMetrics.textureUploads && relit.iasBuilds == litMetrics.iasBuilds &&
              relit.gasBuilds == litMetrics.gasBuilds && relit.skyUploads == litMetrics.skyUploads,
          "Toggling emission must update only materials and lights");
    CheckFrame(preview.Frame(), litFrame);

    settings.zoom = 0;
    preview.Motion();
    Check(!preview.Update(settings), "Expected pending invalid orbit");
    settings.zoom = 1.25f;
    preview.Motion();
    bool reported = false;
    const auto retryDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (preview.Busy())
    {
        Check(std::chrono::steady_clock::now() < retryDeadline, "Recovery timed out");
        try
        {
            preview.Update(settings);
        }
        catch (const std::invalid_argument&)
        {
            reported = true;
        }
        std::this_thread::yield();
    }
    Check(reported && preview.Pickable(), "Failed motion dropped the next valid input");
    preview.Request();
    Check(!preview.Update(settings), "Expected pending frame at shutdown");
}
}

int wmain(int argc, wchar_t** argv)
{
    try
    {
        if (argc >= 5 && argc <= 7 && std::wstring_view(argv[1]) == L"--project")
        {
            TestProjects(argv[2], argv[3], argv[4], argc >= 6 ? argv[5] : L"", argc == 7 ? argv[6] : L"");
            return 0;
        }
        if (argc == 4 && std::wstring_view(argv[1]) == L"--orbit")
            return OrbitBenchmark(argv[2], argv[3]) ? 0 : 2;
        Check(argc == 4, "Usage: peanut-editor-check double_instance.glb environment.hdr double.rayscene");
        TestPipelineRecovery();
        TestGeometryUpdates(argv[2]);
        TestCamera(argv[2]);
        Test(argv[1], argv[2], argv[3]);
        std::cout << "Editor: hierarchy, linear parity, picks, duplicate, revisions, rollback, orbit and exit passed\n";
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "Editor test failed: " << error.what() << '\n';
        return 1;
    }
}
