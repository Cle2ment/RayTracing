#include "../Import.h"
#include "../Preview.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <thread>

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
        // The replacement starts at revision 1 while the displayed scene is at 2.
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
        preview.Request();
        Check(!preview.Update(settings), "Expected pending frame at shutdown");
    }
}

int wmain(int argc, wchar_t** argv)
{
    try
    {
        Check(argc == 4, "Usage: peanut-editor-check double_instance.glb environment.hdr double.rayscene");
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
