#include "ScenePacket.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <limits>
#include <numbers>
#include <set>
#include <stdexcept>
#include <string_view>
#include <type_traits>

namespace rt
{
namespace
{
static_assert(std::endian::native == std::endian::little && sizeof(unsigned) == 4 && sizeof(float) == 4 &&
              std::numeric_limits<float>::is_iec559);

void Require(bool valid, const char* error)
{
    if (!valid)
        throw std::runtime_error(error);
}

// Validate byte budgets before allocating. Never read a native struct from the wire.
class Reader
{
    std::ifstream stream;
    uintmax_t remaining;

public:
    explicit Reader(const std::filesystem::path& file)
        : stream(file, std::ios::binary), remaining(std::filesystem::file_size(file))
    {
        Require(stream && remaining <= (1ull << 30), "Unreadable or oversized scene");
    }

    void Check(size_t bytes) const { Require(bytes <= remaining, "Truncated scene"); }
    void Finish() { Require(!remaining && stream.peek() == EOF, "Trailing scene data"); }

    void Read(void* destination, size_t bytes)
    {
        Check(bytes);
        Require(bool(stream.read(static_cast<char*>(destination), static_cast<std::streamsize>(bytes))),
                "Cannot read scene");
        remaining -= bytes;
    }

    template <class T = unsigned> T Number()
    {
        static_assert(std::is_arithmetic_v<T>);
        T value;
        Read(&value, sizeof(value));
        if constexpr (std::is_floating_point_v<T>)
            Require(std::isfinite(value), "Non-finite scene value");
        return value;
    }

    unsigned Count(unsigned limit, bool nonempty = false)
    {
        const auto n = Number();
        Require(n <= limit && (n || !nonempty), "Invalid scene count");
        return n;
    }

    template <size_t N> std::array<float, N> Floats()
    {
        std::array<float, N> values;
        for (auto& f : values)
            f = Number<float>();
        return values;
    }

    Vec3 Vector() { return {Number<float>(), Number<float>(), Number<float>()}; }

    Transform Matrix()
    {
        const auto m = Floats<12>();
        // A float determinant can be nonzero even with two identical rows.
        const double a = m[0], b = m[1], c = m[2];
        const double d = m[4], e = m[5], f = m[6];
        const double g = m[8], h = m[9], i = m[10];
        const double det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
        const double scale =
            std::sqrt(a * a + b * b + c * c) * std::sqrt(d * d + e * e + f * f) * std::sqrt(g * g + h * h + i * i);
        Require(std::abs(det) > 1e-12 * scale && std::abs(det) <= std::numeric_limits<float>::max() &&
                    static_cast<float>(det) != 0,
                "Singular transform");
        return m;
    }
};

void Unit(double x, double y, double z)
{
    Require(std::abs(std::sqrt(x * x + y * y + z * z) - 1) <= 5e-4, "Invalid direction");
}

// Read wire scalars in bounded batches. Keep validation in record order and
// construct native fields explicitly (triangle records also have a material slot).
template <class T, size_t N, class Record, class Decode>
void ReadRecords(Reader& in, std::vector<Record>& out, Decode decode)
{
    // Leave room in the stack frame even for four-component tangents.
    constexpr size_t kBufferBytes = 12 * 1024;
    constexpr size_t kBatch = std::min<size_t>(1024, kBufferBytes / (N * sizeof(T)));
    static_assert(kBatch > 0);
    std::array<T, kBatch * N> buffer;
    for (size_t start = 0; start < out.size(); start += kBatch)
    {
        const size_t count = std::min(kBatch, out.size() - start);
        in.Read(buffer.data(), count * N * sizeof(T));
        for (size_t i = 0; i < count; ++i)
        {
            const auto* values = buffer.data() + i * N;
            if constexpr (std::is_floating_point_v<T>)
                for (size_t j = 0; j < N; ++j)
                    Require(std::isfinite(values[j]), "Non-finite scene value");
            decode(out[start + i], values);
        }
    }
}

void ReadMesh(Reader& in, ScenePacket& scene, unsigned& verticesLeft, unsigned& trianglesLeft)
{
    const auto nv = in.Count(verticesLeft, true);
    const auto nt = in.Count(trianglesLeft, true);
    const auto np = in.Count(std::min(nv, nt), true);
    verticesLeft -= nv;
    trianglesLeft -= nt;
    in.Check(12ull * (nv + nt) + 16ull * np);
    auto& mesh = scene.meshes.emplace_back();
    mesh.positions.resize(nv);
    ReadRecords<float, 3>(in, mesh.positions, [](auto& p, const float* v) { p = {v[0], v[1], v[2]}; });
    mesh.triangles.resize(nt);
    ReadRecords<unsigned, 3>(in, mesh.triangles, [](auto& t, const unsigned* v) { t = {{v[0], v[1], v[2]}, 0}; });

    auto& surfaces = scene.surfaces.emplace_back();
    unsigned first = 0, triangle = 0;
    for (unsigned slot = 0; slot < np; ++slot)
    {
        const auto n = in.Count(nv - first, true);
        const auto count = in.Count(nt - triangle, true);
        auto& part = surfaces.emplace_back();
        part.firstVertex = first;
        part.material = in.Number();
        const unsigned flags = in.Count(7);
        for (unsigned j = 0; j < count; ++j)
        {
            auto& t = mesh.triangles[triangle++];
            t.materialSlot = slot;
            for (auto i : t.indices)
                Require(i >= first && i < first + n, "Triangle outside primitive");
        }
        if (flags & 1)
        {
            in.Check(12ull * n);
            part.normals.resize(n);
            ReadRecords<float, 3>(in, part.normals,
                                  [](auto& normal, const float* v)
                                  {
                                      Unit(v[0], v[1], v[2]);
                                      normal = {v[0], v[1], v[2]};
                                  });
        }
        if (flags & 2)
        {
            in.Check(16ull * n);
            part.tangents.resize(n);
            ReadRecords<float, 4>(in, part.tangents,
                                  [](auto& t, const float* v)
                                  {
                                      Unit(v[0], v[1], v[2]);
                                      Require(std::abs(v[3]) == 1, "Invalid tangent sign");
                                      t = {v[0], v[1], v[2], v[3]};
                                  });
        }
        if (flags & 4)
        {
            in.Check(8ull * n);
            part.uvs.resize(n);
            ReadRecords<float, 2>(in, part.uvs, [](auto& uv, const float* v) { uv = {v[0], v[1]}; });
        }
        first += n;
    }
    Require(first == nv && triangle == nt, "Incomplete primitive ranges");
}

bool Wrap(unsigned mode)
{
    return mode == 10497 || mode == 33071 || mode == 33648;
}
bool Filter(unsigned mode)
{
    return !mode || mode == 9728 || mode == 9729;
}
bool Factor(float x)
{
    return x >= 0 && x <= 1;
}

Material ReadMaterial(Reader& in, unsigned images)
{
    Material m;
    m.baseColor = in.Floats<4>();
    m.metallic = in.Number<float>();
    m.roughness = in.Number<float>();
    m.emissive = in.Vector();
    m.normalScale = in.Number<float>();
    m.occlusionStrength = in.Number<float>();
    m.alphaCutoff = in.Number<float>();
    m.alphaMode = in.Count(2);
    m.doubleSided = in.Count(1);
    Require(std::all_of(m.baseColor.begin(), m.baseColor.end(), Factor) && Factor(m.metallic) && Factor(m.roughness) &&
                Factor(m.occlusionStrength) && Factor(m.emissive.x) && Factor(m.emissive.y) && Factor(m.emissive.z) &&
                m.alphaCutoff >= 0,
            "Invalid material");
    for (auto& b : m.textures)
    {
        b.image = in.Number();
        if (b.image == kNone)
            continue;
        Require(b.image < images, "Invalid image index");
        b.wrapS = in.Number();
        b.wrapT = in.Number();
        b.mag = in.Number();
        b.minFilter = in.Number();
        Require(Wrap(b.wrapS) && Wrap(b.wrapT) && Filter(b.mag) &&
                    (Filter(b.minFilter) || (b.minFilter >= 9984 && b.minFilter <= 9987)),
                "Invalid sampler");
    }
    return m;
}

void ValidateSlot(const ScenePacket& scene, const Surface& part, unsigned index)
{
    Require(index < scene.materials.size(), "Invalid material index");
    Require(!part.uvs.empty() || !scene.materials[index].Textured(), "Missing texture coordinates");
}

bool ValidName(std::string_view name)
{
    size_t i = 0;
    while (i < name.size())
    {
        const auto lead = static_cast<unsigned char>(name[i++]);
        if (!lead)
            return false;
        if (lead < 0x80)
            continue;
        if (lead < 0xc2 || lead > 0xf4)
            return false;
        const unsigned count = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
        if (count > name.size() - i)
            return false;
        unsigned scalar = lead & (0x7f >> (count + 1));
        for (unsigned j = 0; j < count; ++j)
        {
            const auto next = static_cast<unsigned char>(name[i++]);
            if ((next & 0xc0) != 0x80)
                return false;
            scalar = (scalar << 6) | (next & 0x3f);
        }
        if ((count == 2 && scalar < 0x800) || (count == 3 && scalar < 0x10000) ||
            (scalar >= 0xd800 && scalar <= 0xdfff) || scalar > 0x10ffff)
            return false;
    }
    return true;
}

void ReadNodes(Reader& in, ScenePacket& scene)
{
    const auto count = in.Count(1000000);
    in.Check(20ull * count);
    std::map<uint64_t, unsigned> indices;
    scene.nodes.reserve(count);
    unsigned namesLeft = 16u << 20;
    for (unsigned i = 0; i < count; ++i)
    {
        auto& node = scene.nodes.emplace_back();
        node.id = in.Number<uint64_t>();
        Require(node.id && indices.emplace(node.id, i).second, "Invalid or duplicate node ID");
        node.parent = in.Number<uint64_t>();
        const auto bytes = in.Count(4096);
        Require(bytes <= namesLeft, "Node name budget exceeded");
        in.Check(bytes);
        node.name.resize(bytes);
        in.Read(node.name.data(), bytes);
        Require(ValidName(node.name), "Invalid node name (UTF-8 or NUL)");
        namesLeft -= bytes;
    }
    for (const auto& object : scene.objects)
        Require(indices.contains(object.id), "Missing object node");
    for (const auto& camera : scene.cameras)
        Require(indices.contains(camera.id), "Missing camera node");

    std::vector<unsigned> parents(count, count); // count is the root sentinel.
    for (unsigned i = 0; i < count; ++i)
    {
        if (const auto parent = scene.nodes[i].parent)
        {
            const auto it = indices.find(parent);
            Require(it != indices.end(), "Missing parent node");
            parents[i] = it->second;
        }
    }
    // Linear, iterative parent walks: visiting marks only the current walk.
    enum Visit : unsigned char
    {
        Unseen,
        Visiting,
        Done
    };
    std::vector<Visit> visits(count, Unseen);
    for (unsigned i = 0; i < count; ++i)
    {
        unsigned at = i;
        for (; at != count && visits[at] == Unseen; at = parents[at])
            visits[at] = Visiting;
        Require(at == count || visits[at] == Done, "Cycle in node hierarchy");
        for (at = i; at != count && visits[at] == Visiting; at = parents[at])
            visits[at] = Done;
    }
}
}

bool Material::Textured() const
{
    return std::any_of(textures.begin(), textures.end(), [](const Binding& b) { return b.image != kNone; });
}

unsigned ScenePacket::MaterialIndex(const Object& object, unsigned slot) const
{
    const auto it = object.overrides.find(slot);
    return it == object.overrides.end() ? surfaces.at(object.mesh).at(slot).material : it->second;
}

ScenePacket LoadScene(const std::filesystem::path& file)
{
    Reader in(file);
    char magic[8];
    in.Read(magic, sizeof(magic));
    Require(std::string_view(magic, 8) == "RAYSCENE", "Unsupported scene format");
    const auto version = in.Number();
    Require(version == 1 || version == 2, "Unsupported scene format");
    const auto meshes = in.Count(65536, true);
    const auto instances = in.Count(1000000, true);
    const auto materials = in.Count(65536);
    const auto images = in.Count(65536);
    const auto cameras = in.Count(65536);
    ScenePacket scene;
    unsigned vertices = 4000000, triangles = 4000000;
    for (unsigned i = 0; i < meshes; ++i)
        ReadMesh(in, scene, vertices, triangles);

    std::set<uint64_t> ids;
    in.Check(64ull * instances);
    for (unsigned i = 0; i < instances; ++i)
    {
        auto& obj = scene.objects.emplace_back();
        obj.id = in.Number<uint64_t>();
        Require(obj.id && ids.insert(obj.id).second, "Invalid or duplicate object ID");
        obj.mesh = in.Count(meshes - 1);
        obj.world = in.Matrix();
        const auto count = in.Count(static_cast<unsigned>(scene.surfaces[obj.mesh].size()));
        for (unsigned j = 0; j < count; ++j)
        {
            const auto slot = in.Number();
            const auto material = in.Number();
            Require(slot < scene.surfaces[obj.mesh].size() && material < materials &&
                        obj.overrides.emplace(slot, material).second,
                    "Invalid or duplicate material override");
        }
    }
    for (unsigned i = 0; i < materials; ++i)
        scene.materials.push_back(ReadMaterial(in, images));
    for (const auto& parts : scene.surfaces)
        for (const auto& part : parts)
            if (part.material != kNone)
                ValidateSlot(scene, part, part.material);
    for (const auto& obj : scene.objects)
        for (auto [slot, index] : obj.overrides)
            ValidateSlot(scene, scene.surfaces[obj.mesh][slot], index);

    size_t budget = 768u << 20;
    for (unsigned i = 0; i < images; ++i)
    {
        auto& image = scene.images.emplace_back();
        image.width = in.Count(8192, true);
        image.height = in.Count(8192, true);
        image.bits = in.Number();
        Require(image.bits == 8 || image.bits == 16, "Invalid texture precision");
        const size_t bytes = size_t(image.width) * image.height * (image.bits / 2);
        Require(bytes <= (64u << 20) && bytes <= budget, "Texture budget exceeded");
        in.Check(bytes);
        image.pixels.resize(bytes);
        in.Read(image.pixels.data(), bytes);
        budget -= bytes;
    }

    ids.clear();
    for (unsigned i = 0; i < cameras; ++i)
    {
        auto& c = scene.cameras.emplace_back();
        c.id = in.Number<uint64_t>();
        Require(c.id && ids.insert(c.id).second, "Invalid or duplicate camera ID");
        c.world = in.Matrix();
        c.orthographic = in.Count(1) != 0;
        c.x = in.Number<float>();
        c.y = in.Number<float>();
        c.nearClip = in.Number<float>();
        c.farClip = in.Number<float>();
        Require(c.x > 0 && (c.orthographic ? c.y > 0 && c.nearClip >= 0 && c.farClip > c.nearClip
                                           : c.x < std::numbers::pi_v<float> && c.y >= 0 && c.nearClip > 0 &&
                                                 (!c.farClip || c.farClip > c.nearClip)),
                "Invalid camera");
    }
    if (version == 2)
        ReadNodes(in, scene);
    in.Finish();
    return scene;
}
}
