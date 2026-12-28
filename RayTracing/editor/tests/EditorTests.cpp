#include "../Import.h"
#include "../Preview.h"
#include "../ViewportInput.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <string_view>

namespace
{
    void Check(bool valid, const char* message)
    {
        if (!valid)
            throw std::runtime_error(message);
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
        Check(preview.Pickable() && final.size() == original.size()
            && std::memcmp(original.data(), final.data(), original.size() * sizeof(rt::Vec3)) == 0,
            "Release did not restore the target image");
        std::cout << "frames=" << frames << " drag_ms=" << ms(release - drag)
                  << " tail_ms=" << ms(release - previous) << " settle_ms=" << ms(done - release)
                  << " exact=1\n";
        const auto last = preview.Metrics();
        Check(last.gasBuilds == base.gasBuilds && last.iasBuilds == base.iasBuilds
            && last.skyUploads == base.skyUploads && last.materialUploads == base.materialUploads
            && last.textureUploads == base.textureUploads && last.lightBuilds == base.lightBuilds,
            "Camera movement rebuilt scene resources");
        return frames != 0;
    }
    void CheckFrame(const rt::Frame& frame, const rt::Frame& reference)
    {
        Check(frame.beauty.size() == reference.beauty.size() && frame.layers.size() == reference.layers.size()
            && std::memcmp(frame.beauty.data(), reference.beauty.data(), reference.beauty.size() * sizeof(rt::Vec3)) == 0
            && std::memcmp(frame.layers.data(), reference.layers.data(), reference.layers.size() * sizeof(rt::FilmAov)) == 0,
            "Incremental image or AOVs differ from a fresh build");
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
        struct Landmark { double x{}, y{}, depth{}; unsigned pixels{}, top{}; };
        const auto locate = [&] {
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
        const auto render = [&](ViewInput input) {
            settings.yaw = input.yaw;
            settings.pitch = input.pitch;
            settings.zoom = input.zoom;
            preview.Request(false);
            Finish(preview, settings);
            return locate();
        };

        const auto home = locate();
        for (float delta : {-24.f, 24.f})
        {
            const auto horizontal = render(OrbitDrag({}, delta, 0, true, false));
            const auto vertical = render(OrbitDrag({}, 0, delta, true, false));
            std::cout << "Drag " << delta << ": dx=" << horizontal.x - home.x
                      << " dy=" << vertical.y - home.y << '\n';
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
    }

    void Test(const std::filesystem::path& glb, const std::filesystem::path& hdr,
              const std::filesystem::path& packet)
    {
        studio::Preview preview;
        studio::PreviewSettings settings;
        settings.render = {160, 120, 4, 42, 4, 4, 0, 1, 0, true};
        preview.Load(glb, hdr);
        Finish(preview, settings);
        const auto first = preview.Identity();
        auto& doc = *preview.Document();
        Check(doc.nodes.size() == 3 && doc.instances.size() == 2 && doc.instances[0].name == "Identity"
            && doc.nodes[2].parent == doc.nodes[1].id, "Lost original hierarchy");
        const auto reference = rt::RenderOffline(packet, hdr, studio::BinaryDirectory() / "Probe.ptx", settings.render);
        const auto sameImage = [&] {
            const auto& pixels = preview.Frame().beauty;
            return pixels.size() == reference.beauty.size() && std::memcmp(pixels.data(),
                reference.beauty.data(), pixels.size() * sizeof(rt::Vec3)) == 0;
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
        try { Finish(preview, settings); }
        catch (const std::invalid_argument&) { failed = true; }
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
        Check(std::ranges::any_of(preview.Frame().layers, [clone](const auto& layer) {
            return layer.objectLow == clone && layer.emission.x > 0;
        }), "New instance not visible or material override missing");

        const auto* displayed = preview.Frame().beauty.data();
        const auto expectRollback = [&] {
            Check(!preview.Pickable(), "Picking enabled during replacement");
            bool rejected = false;
            try { Finish(preview, settings); }
            catch (const std::exception&) { rejected = true; }
            Check(rejected && !preview.Busy() && preview.Pickable() && preview.Identity() == first
                && preview.SceneFile() == glb && preview.SkyFile() == hdr && preview.Document()->selected == clone
                && preview.Frame().beauty.data() == displayed, "Failed load changed state");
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
        Check(preview.Identity() != first && preview.SkyFile() == hdr && preview.Document()->nodes.empty()
            && preview.Document()->instances.size() == 2 && sameImage(), "Stale data after scene switch");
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
        Check(loaded.gasBuilds == 1 && loaded.iasBuilds == 1 && loaded.skyUploads == 1
            && loaded.materialUploads == 1 && loaded.lightBuilds == 1, "Unexpected initial upload counts");
        auto& current = *preview.Document();
        current.Duplicate();
        preview.Request();
        Finish(preview, settings);
        const auto copied = preview.Metrics();
        Check(copied.iasBuilds == 2 && copied.gasBuilds == 1 && copied.materialUploads == 1
            && copied.lightBuilds == 1, "Copy re-uploaded mesh or material payloads");
        current.Selected()->rotation[1] = 30;
        preview.Request();
        Finish(preview, settings);
        const auto moved = preview.Metrics();
        Check(moved.iasBuilds == 3 && moved.gasBuilds == 1 && moved.materialUploads == 1
            && moved.lightBuilds == 1, "Transform must change only the IAS");
        auto local = current.Material();
        local.roughness = .31f;
        current.SetMaterial(local);
        preview.Request();
        Finish(preview, settings);
        const auto shaded = preview.Metrics();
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
        rebuilt.objects = current.Objects();
        rebuilt.materials = current.materials;
        rt::PathView(rebuilt, 4.f / 3, 0);
        auto source = rt::LoadScene(packet);
        const auto view = rt::PathView(source, 4.f / 3, 0);
        const auto fresh = rt::RenderFrame(rebuilt, view, rt::LoadEnvironment(hdr),
            studio::BinaryDirectory() / "Probe.ptx", settings.render);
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
        Check(!preview.Pickable() && preview.Width() == 80 && preview.Height() == 60
            && preview.Frame().layers.empty(), "Motion exposed stale picking data or wrong dimensions");
        // No explicit release: wheel and paused drags settle automatically.
        while (preview.Busy())
        {
            Check(std::chrono::steady_clock::now() < deadline, "Paused drag did not settle");
            preview.Update(settings);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const auto final = preview.Metrics();
        Check(preview.Pickable() && preview.Width() == 160 && preview.Height() == 120
            && final.iasBuilds == 3 && final.gasBuilds == 1 && final.materialUploads == 3
            && final.textureUploads == loaded.textureUploads && final.skyUploads == 2 && final.lightBuilds == 2,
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
            try { preview.Update(settings); }
            catch (const std::invalid_argument&) { reported = true; }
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
        if (argc == 4 && std::wstring_view(argv[1]) == L"--orbit")
            return OrbitBenchmark(argv[2], argv[3]) ? 0 : 2;
        Check(argc == 4, "Usage: peanut-editor-check double_instance.glb environment.hdr double.rayscene");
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
