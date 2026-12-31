#include "EnvironmentMap.h"
#include "ScenePacket.h"

#include <bit>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <string_view>

namespace
{
using Clock = std::chrono::steady_clock;

// Fingerprint the decoded fields, not struct padding, pointers or file bytes.
// Outside the timed region: the intent is to detect changed benchmark outputs.
struct Fingerprint
{
    uint64_t value = 14695981039346656037ull;

    void Add(unsigned word) { value = (value ^ word) * 1099511628211ull; }
    void Add(float x) { Add(std::bit_cast<unsigned>(x)); }
    void Add(rt::Vec3 v)
    {
        Add(v.x);
        Add(v.y);
        Add(v.z);
    }
};

uint64_t Result(const rt::ScenePacket& scene)
{
    Fingerprint hash;
    for (const auto& mesh : scene.meshes)
    {
        for (auto p : mesh.positions)
            hash.Add(p);
        for (const auto& t : mesh.triangles)
        {
            for (auto index : t.indices)
                hash.Add(index);
            hash.Add(t.materialSlot);
        }
    }
    for (const auto& parts : scene.surfaces)
        for (const auto& part : parts)
        {
            for (auto n : part.normals)
                hash.Add(n);
            for (auto t : part.tangents)
                for (float x : t)
                    hash.Add(x);
            for (auto uv : part.uvs)
                for (float x : uv)
                    hash.Add(x);
        }
    return hash.value;
}

uint64_t Result(const rt::EnvironmentMap& map)
{
    Fingerprint hash;
    for (const auto& t : map.texels)
    {
        hash.Add(t.radiance);
        hash.Add(t.pdf);
        hash.Add(t.threshold);
        hash.Add(t.alias);
    }
    return hash.value;
}

template <class Load> void Measure(const char* name, const std::filesystem::path& path, unsigned repeat, Load load)
{
    uint64_t reference = 0;
    for (unsigned i = 0; i <= repeat; ++i)
    {
        const auto start = Clock::now();
        const auto data = load(path);
        const double ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        const auto hash = Result(data);
        if (i && hash != reference)
            throw std::runtime_error("Decoded data changed between runs");
        reference = hash;
        std::printf("%s,%u,%.6f,%016llx\n", name, i, ms, static_cast<unsigned long long>(hash));
    }
}
}

int main(int argc, char** argv)
{
    if (argc != 4)
    {
        std::fprintf(stderr, "Usage: peanut-load-benchmark scene.rayscene environment.hdr repeats\n");
        return 2;
    }
    try
    {
        unsigned repeat = 0;
        const std::string_view arg = argv[3];
        const auto end = arg.data() + arg.size();
        const auto [ptr, error] = std::from_chars(arg.data(), end, repeat);
        if (ptr != end || error != std::errc{} || !repeat || repeat > 1000)
            throw std::runtime_error("Expected 1..1000 repeats");
        std::puts("stage,iteration,ms,fingerprint");
        Measure("scene", argv[1], repeat, rt::LoadScene);
        Measure("environment", argv[2], repeat, rt::LoadEnvironment);
        return 0;
    }
    catch (const std::exception& e)
    {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
