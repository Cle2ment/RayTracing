#include "ProjectCodec.h"

#include <windows.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <string_view>
#include <type_traits>
#include <utility>

namespace studio::project
{
namespace fs = std::filesystem;
namespace
{
constexpr std::string_view kMagic = "PNSTUDIO";
constexpr unsigned kMaxInstances = 1'000'000;
static_assert(std::endian::native == std::endian::little && sizeof(unsigned) == 4 && sizeof(float) == 4 &&
              std::numeric_limits<float>::is_iec559);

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
        Require(size <= kMaxBytes - bytes.size(), "Project exceeds 128 MiB");
        const auto* start = static_cast<const std::uint8_t*>(source);
        bytes.insert(bytes.end(), start, start + size);
    }

    void Magic(std::string_view magic) { Raw(magic.data(), magic.size()); }
};

template <class Stream, class T> void Number(Stream& stream, T& value)
{
    static_assert(std::is_same_v<T, float> || std::is_same_v<T, unsigned> || std::is_same_v<T, std::uint64_t>);
    stream.Raw(&value, sizeof(value));
    if constexpr (std::is_same_v<T, float>)
        Require(std::isfinite(value), "Non-finite project value");
}

template <class Stream, class Container> void Size(Stream& stream, Container& items, unsigned limit, unsigned minBytes)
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
    Require(text.find('\0') == std::string::npos && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                                                        static_cast<int>(text.size()), nullptr, 0) > 0,
            "Invalid UTF-8 project string");
}

void Path(auto& stream, fs::path& path, bool allowEmpty = false)
{
    auto text = Utf8(path);
    Text(stream, text);
    path = text.empty() && allowEmpty ? fs::path{} : RelativePath(text);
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
    Require(r.width && r.height && r.width <= 8192 && r.height <= 8192 &&
                std::uint64_t{r.width} * r.height <= 16'777'216 && r.samples && r.samples <= 64 && r.bounces &&
                r.bounces <= 12 && r.batchSamples && r.batchSamples <= 512 && r.intensity >= 0 && r.intensity <= 16 &&
                std::abs(r.rotationDegrees) <= 180 && std::abs(settings.yaw) <= 180 && std::abs(settings.pitch) <= 89 &&
                settings.zoom >= 0.1f && settings.zoom <= 10 && std::abs(settings.exposure) <= 8,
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
    Require(std::ranges::all_of(edit.base, factor) && factor(edit.metallic) && factor(edit.roughness) &&
                edit.emission.x >= 0 && edit.emission.y >= 0 && edit.emission.z >= 0,
            "Invalid project material factor");
}

template <class Stream> void Transfer(Stream& stream, Document& document)
{
    stream.Magic(kMagic);
    Number(stream, document.version);
    Require(document.version == kVersion, "Unsupported Peanut Studio project version");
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
        auto encoded = Encode(identity);
        stream.Raw(encoded.data(), encoded.size());
        if constexpr (std::is_same_v<Stream, Reader>)
            identity = Decode(encoded);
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
            Require(edit.slot < instance.slots && (&edit == &instance.edits.front() || (&edit - 1)->slot < edit.slot),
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
    const auto box = [&](FrameBounds& frame)
    {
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
}

std::vector<Dependency> ReadDependencies(const fs::path& path)
{
    auto data = ReadFileBytes(path);
    Reader reader{data};
    reader.Magic("PNDEPS01");
    std::vector<Dependency> files;
    Dependencies(reader, files);
    reader.Finish();
    return files;
}

Document DecodeProject(std::span<const std::uint8_t> bytes)
{
    Require(bytes.size() >= kMagic.size() + sizeof(unsigned) + Digest{}.size(), "Truncated project header");
    const auto body = bytes.first(bytes.size() - Digest{}.size());
    Reader reader{body};
    reader.Magic(kMagic);
    unsigned version{};
    Number(reader, version);
    Require(version == kVersion, "Unsupported Peanut Studio project version");
    Require(std::ranges::equal(Hash(body), bytes.last(Digest{}.size())), "Project checksum mismatch");
    reader.remaining = body;
    Document doc;
    Transfer(reader, doc);
    reader.Finish();
    return doc;
}

Bytes EncodeProject(Document& document)
{
    Require(document.framing.has_value(), "Resolve legacy project framing before encoding");
    Writer writer;
    Transfer(writer, document);
    const auto digest = Hash(writer.bytes);
    writer.Raw(digest.data(), digest.size());
    return std::move(writer.bytes);
}
}
