#include "ProjectFiles.h"
#include "ProjectProtocol.h"

#include <windows.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <string_view>
#include <type_traits>
#include <utility>

namespace studio
{
namespace fs = std::filesystem;
namespace
{
    using project::Bytes;
    using project::Identity;
    using project::Utf8;

    constexpr std::string_view kMagic = "PNSTUDIO";
    constexpr unsigned kMaxInstances = 1'000'000;
    static_assert(std::endian::native == std::endian::little && sizeof(unsigned) == 4
        && sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);

    void Require(bool ok, const char* message)
    {
        if (!ok)
            throw std::runtime_error(message);
    }

    // Only fixed-width scalars and explicit byte sequences cross the file boundary.
    // The same field order, size limits and numeric checks apply in both directions.
    struct Reader
    {
        std::span<const std::uint8_t> remaining;

        void Raw(void* destination, std::size_t size)
        {
            Require(size <= remaining.size(), "Truncated project or dependency manifest");
            std::memcpy(destination, remaining.data(), size);
            remaining = remaining.subspan(size);
        }

        void Magic(std::string_view magic)
        {
            Require(remaining.size() >= magic.size() && !std::memcmp(remaining.data(), magic.data(), magic.size()),
                    "Invalid project or dependency manifest header");
            remaining = remaining.subspan(magic.size());
        }

        void Finish() const { Require(remaining.empty(), "Unexpected data after the last record"); }
    };

    struct Writer
    {
        Bytes bytes;

        void Raw(const void* source, std::size_t size)
        {
            Require(size <= project::kMaxBytes - bytes.size(), "Project exceeds 128 MiB");
            const auto* start = static_cast<const std::uint8_t*>(source);
            bytes.insert(bytes.end(), start, start + size);
        }

        void Magic(std::string_view magic) { Raw(magic.data(), magic.size()); }
    };

    template<class Stream, class T>
    void Number(Stream& stream, T& value)
    {
        static_assert(std::is_same_v<T, float> || std::is_same_v<T, unsigned> || std::is_same_v<T, std::uint64_t>);
        stream.Raw(&value, sizeof(value));
        if constexpr (std::is_same_v<T, float>)
            Require(std::isfinite(value), "Non-finite project value");
    }

    template<class Stream, class Container>
    void Size(Stream& stream, Container& items, unsigned limit, unsigned minBytes)
    {
        Require(items.size() <= limit, "Project collection too large");
        auto count = static_cast<unsigned>(items.size());
        Number(stream, count);
        if constexpr (std::is_same_v<Stream, Reader>)
        {
            Require(count <= limit && count <= stream.remaining.size() / minBytes, "Invalid project count");
            items.resize(count);
        }
    }

    void Text(auto& stream, std::string& text)
    {
        Size(stream, text, 32767, 1);
        if (text.empty())
            return;
        stream.Raw(text.data(), text.size());
        Require(text.find('\0') == std::string::npos && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                text.data(), static_cast<int>(text.size()), nullptr, 0) > 0, "Invalid UTF-8 project string");
    }

    void Path(auto& stream, fs::path& path, bool allowEmpty = false)
    {
        auto text = Utf8(path);
        Text(stream, text);
        path = text.empty() && allowEmpty ? fs::path{} : project::RelativePath(text);
    }

    void Dependencies(auto& stream, std::vector<Dependency>& files)
    {
        Size(stream, files, 131072, 36);
        Require(!files.empty(), "Missing primary asset digest");
        std::string previous;
        for (auto& file : files)
        {
            const bool primary = &file == &files.front();
            Path(stream, file.relative, primary);
            const auto name = Utf8(file.relative);
            Require(primary ? name.empty() : name > previous, "Unsorted or duplicate project dependency");
            previous = name;
            stream.Raw(file.digest.data(), file.digest.size());
        }
    }

    struct Edit
    {
        unsigned slot{};
        rt::RGBA base{};
        float metallic{}, roughness{};
        rt::Vec3 emission{};
    };

    struct SavedInstance
    {
        std::string name;
        std::array<float, 3> position{}, rotation{};
        float scale{};
        unsigned slots{};
        std::vector<Edit> edits;
    };

    struct CameraOrigin
    {
        std::uint64_t id{};
        std::array<float, 3> position{};
    };

    struct Document
    {
        unsigned version = project::kVersion;
        Asset model, sky;
        ProjectSettings settings;
        std::optional<std::array<float, 3>> anchor;
        std::optional<FrameBounds> framing;
        std::vector<CameraOrigin> cameras;
        std::uint64_t selected{};
        unsigned slot{};
        std::vector<std::pair<std::uint64_t, std::uint64_t>> nodes;
        std::vector<Identity> identities;
        std::vector<SavedInstance> instances;
    };

    void Settings(auto& stream, ProjectSettings& settings)
    {
        auto& r = settings.render;
        Number(stream, r.width);
        Number(stream, r.height);
        Number(stream, r.samples);
        Number(stream, r.seed);
        Number(stream, r.bounces);
        Number(stream, r.batchSamples);
        Number(stream, r.camera);
        Number(stream, r.intensity);
        Number(stream, r.rotationDegrees);
        Number(stream, settings.yaw);
        Number(stream, settings.pitch);
        Number(stream, settings.zoom);
        Number(stream, settings.exposure);
        Require(r.width && r.height && r.width <= 8192 && r.height <= 8192
                && std::uint64_t{r.width} * r.height <= 16'777'216
                && r.samples && r.samples <= 64 && r.bounces && r.bounces <= 12
                && r.batchSamples && r.batchSamples <= 512
                && r.intensity >= 0 && r.intensity <= 16 && std::abs(r.rotationDegrees) <= 180
                && std::abs(settings.yaw) <= 180 && std::abs(settings.pitch) <= 89
                && settings.zoom >= 0.1f && settings.zoom <= 10 && std::abs(settings.exposure) <= 8,
                "Invalid project render or view settings");
        // AOV collection is an output choice. Studio always needs the picking layers.
        r.aovs = true;
    }

    void Material(auto& stream, Edit& edit)
    {
        Number(stream, edit.slot);
        for (auto& x : edit.base)
            Number(stream, x);
        Number(stream, edit.metallic);
        Number(stream, edit.roughness);
        Number(stream, edit.emission.x);
        Number(stream, edit.emission.y);
        Number(stream, edit.emission.z);
        auto factor = [](float x) { return x >= 0 && x <= 1; };
        Require(std::ranges::all_of(edit.base, factor) && factor(edit.metallic) && factor(edit.roughness)
            && edit.emission.x >= 0 && edit.emission.y >= 0 && edit.emission.z >= 0,
            "Invalid project material factor");
    }

    template<class Stream>
    void Transfer(Stream& stream, Document& document)
    {
        stream.Magic(kMagic);
        Number(stream, document.version);
        Require(document.version == project::kVersion, "Unsupported Peanut Studio project version");
        Path(stream, document.model.file);
        Dependencies(stream, document.model.files);
        Path(stream, document.sky.file, true);
        if (!document.sky.file.empty())
        {
            Dependencies(stream, document.sky.files);
            Require(document.sky.files.size() == 1, "Invalid HDR manifest");
        }
        Settings(stream, document.settings);
        Number(stream, document.selected);
        Number(stream, document.slot);
        Size(stream, document.nodes, 2 * kMaxInstances, 16);
        for (auto& [id, parent] : document.nodes)
        {
            Number(stream, id);
            Number(stream, parent);
        }
        Size(stream, document.instances, kMaxInstances, 64);
        Require(!document.instances.empty(), "Project contains no instances");
        document.identities.resize(document.instances.size());
        OverrideBudget edits;
        for (std::size_t i = 0; i < document.instances.size(); ++i)
        {
            auto& identity = document.identities[i];
            auto encoded = project::Encode(identity);
            stream.Raw(encoded.data(), encoded.size());
            if constexpr (std::is_same_v<Stream, Reader>)
                identity = project::Decode(encoded);
            auto& instance = document.instances[i];
            Text(stream, instance.name);
            for (auto& x : instance.position)
                Number(stream, x);
            for (auto& x : instance.rotation)
                Number(stream, x);
            Number(stream, instance.scale);
            Require(instance.scale > 0, "Invalid project scale");
            Number(stream, instance.slots);
            Size(stream, instance.edits, instance.slots, 40);
            edits.Charge(instance.edits.size());
            for (auto& edit : instance.edits)
            {
                Material(stream, edit);
                Require(edit.slot < instance.slots
                        && (&edit == &instance.edits.front() || (&edit - 1)->slot < edit.slot),
                        "Invalid or duplicate material slot");
            }
        }
        // Early PNSTUDIO v1 files either ended here or carried just BOX1.
        // BOX2 binds both compositions to the original import coordinate system.
        if constexpr (std::is_same_v<Stream, Reader>)
        {
            if (stream.remaining.empty())
                return;
            document.framing.emplace();
            if (stream.remaining.size() != 4 + 6 * sizeof(float))
                document.anchor.emplace();
        }
        if (document.anchor)
        {
            stream.Magic("BOX2");
            for (auto& x : *document.anchor)
                Number(stream, x);
        }
        else
            stream.Magic("BOX1");
        const auto box = [&](FrameBounds& frame) {
            auto& [low, high] = frame;
            for (auto& x : low)
                Number(stream, x);
            for (auto& x : high)
                Number(stream, x);
            for (unsigned i = 0; i < 3; ++i)
                Require(high[i] >= low[i] && std::isfinite(high[i] - low[i]), "Invalid project framing");
            Require(high[0] > low[0] || high[1] > low[1], "Degenerate project framing");
        };
        box(*document.framing);
        if (document.anchor)
        {
            document.settings.TrackOrbit(*document.framing);
            if (document.settings.orbitBase)
                box(*document.settings.orbitBase);

            // Keep the same world origins for both instances and cameras
            // even after a new file moves their common parent. Earlier BOX2
            // files contained no camera table and need the original asset.
            if constexpr (std::is_same_v<Stream, Reader>)
            {
                if (stream.remaining.empty())
                    return;
            }
            else if (document.cameras.empty())
                return;
            stream.Magic("CAM1");
            Size(stream, document.cameras, 65'536, 20);
            Require(!document.cameras.empty(), "Empty project camera table");
            std::uint64_t previous = 0;
            for (auto& [id, position] : document.cameras)
            {
                Number(stream, id);
                Require(id > previous, "Invalid or duplicate project camera ID");
                previous = id;
                for (auto& x : position)
                    Number(stream, x);
            }
        }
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
        const auto found = std::ranges::find_if(workspace.instances, [&](const auto& i) {
            return i.object.id == workspace.selected;
        });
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
        Require(std::ranges::equal(workspace.nodes, doc.nodes, [](const auto& node, const auto& pair) {
            return node.id == pair.first && node.parent == pair.second;
        }), "Incompatible project node hierarchy");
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

    template<class Load>
    auto Resolve(const fs::path& root, const Asset& saved, const Asset& retry, bool environment,
                 const Digest& revision, Asset& actual, Load load)
    {
        if (saved.file.empty())
            return load(actual);
        actual.file = retry.file.empty() ? root / saved.file : retry.file;
        actual.bundled = retry.file.empty();
        auto result = [&] {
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
                throw ResourceIssue(environment, revision, actual, std::string("Cannot load project asset: ") + error.what());
            }
        }();
        if (!Matches(actual, saved, retry))
            throw ResourceIssue(environment, revision, actual, "Project asset content changed");
        return result;
    }
}

std::vector<Dependency> project::ReadDependencies(const fs::path& path)
{
    auto data = ReadFileBytes(path);
    Reader reader{data};
    reader.Magic("PNDEPS01");
    std::vector<Dependency> files;
    Dependencies(reader, files);
    reader.Finish();
    return files;
}

Project OpenProject(const fs::path& file, const Relink& retry)
{
    Require(IsProject(file), "Expected a .peanut project");
    Project result;
    auto& sources = result.sources;
    sources.project = fs::absolute(file).lexically_normal();
    const auto root = sources.project.parent_path();
    const auto data = project::ReadFileBytes(sources.project);
    const auto bytes = std::span(data);
    Require(bytes.size() >= kMagic.size() + sizeof(unsigned) + Digest{}.size(), "Truncated project header");
    const auto body = bytes.first(bytes.size() - Digest{}.size());
    Reader reader{body};
    reader.Magic(kMagic);
    unsigned version{};
    Number(reader, version);
    Require(version == project::kVersion, "Unsupported Peanut Studio project version");
    Require(std::ranges::equal(project::Hash(body), bytes.last(Digest{}.size())), "Project checksum mismatch");
    reader.remaining = body;
    Document doc;
    Transfer(reader, doc);
    reader.Finish();
    sources.revision = project::Hash(bytes);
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
    result.workspace = Restore(result.packet, doc, Matches(sources.scene, doc.model, retry.scene)
        && Matches(sources.sky, doc.sky, retry.sky));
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
    Writer writer;
    Transfer(writer, doc);
    const auto digest = project::Hash(writer.bytes);
    writer.Raw(digest.data(), digest.size());
    saved.revision = project::Hash(writer.bytes);
    transaction.Publish(writer.bytes);
    return saved;
}
}
