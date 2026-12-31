#include "EnvironmentMap.h"
#include "Rgbe.h"
#include "ScenePacket.h"

#include <algorithm>
#include <bit>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <stdexcept>
#include <string_view>
#include <vector>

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

unsigned ReadRepeats(std::string_view arg)
{
    unsigned repeat = 0;
    const auto end = arg.data() + arg.size();
    const auto [ptr, error] = std::from_chars(arg.data(), end, repeat);
    if (ptr != end || error != std::errc{} || !repeat || repeat > 1000)
        throw std::runtime_error("Expected 1..1000 repeats");
    return repeat;
}

void ReportRgbe(const char* phase, unsigned width, unsigned rows, std::vector<double>& samples, uint64_t hash)
{
    std::sort(samples.begin(), samples.end());
    const auto n = samples.size();
    const double median = (samples[(n - 1) / 2] + samples[n / 2]) / 2;
    const auto percentile = [&](unsigned p) { return samples[(p * n + 99) / 100 - 1]; };
    const double mtexels = median > 0 ? (double(width) * rows) / (1000 * median) : 0;
    std::printf("%s,%s,%u,%u,%zu,%.6f,%.6f,%.6f,%.3f,%016llx\n", phase, rt::detail::RgbeBackend(), width, rows, n,
                median, percentile(95), percentile(99), mtexels, static_cast<unsigned long long>(hash));
}

void MeasureRgbe(unsigned repeat)
{
    constexpr unsigned width = 4093, batchRows = 64, streamBatches = 16;
    constexpr unsigned rowBytes = 4 * width, streamRows = batchRows * streamBatches;
    constexpr rt::EnvironmentTexel sentinel{{-1, -1, -1}, -0.f, 5, 0xfedcba98};
    std::mt19937 random(0x504e5247);
    std::vector<std::uint8_t> row(rowBytes);
    for (auto& byte : row)
        byte = static_cast<std::uint8_t>(random());

    std::vector<rt::EnvironmentTexel> hot(width, sentinel);
    const auto elapsedMs = [](auto start)
    { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); };
    const auto start = Clock::now();
    rt::detail::DecodeRgbeRow(row.data(), width, hot.data());
    std::vector<double> first{elapsedMs(start)};

    // Validate bit-for-bit against a scalar oracle before reporting any timings.
    std::vector<rt::Vec3> expected(width);
    Fingerprint hash;
    for (unsigned x = 0; x < width; ++x)
    {
        const int e = row[3 * width + x];
        const auto channel = [e](std::uint8_t v) { return e ? float(std::ldexp(double(v), e - 136)) : 0.f; };
        expected[x] = {channel(row[x]), channel(row[width + x]), channel(row[2 * width + x])};
        hash.Add(expected[x]);
        hash.Add(sentinel.pdf);
        hash.Add(sentinel.threshold);
        hash.Add(sentinel.alias);
    }
    const auto check = [&](const rt::EnvironmentTexel* output)
    {
        const auto equal = [](float a, float b) { return std::bit_cast<unsigned>(a) == std::bit_cast<unsigned>(b); };
        for (unsigned x = 0; x < width; ++x)
        {
            const auto& t = output[x];
            const auto& c = expected[x];
            if (!equal(t.radiance.x, c.x) || !equal(t.radiance.y, c.y) || !equal(t.radiance.z, c.z) ||
                !equal(t.pdf, sentinel.pdf) || !equal(t.threshold, sentinel.threshold) || t.alias != sentinel.alias)
                throw std::runtime_error("RGBE benchmark output mismatch");
        }
    };
    check(hot.data());

    const auto hotBatch = [&]
    {
        const auto begin = Clock::now();
        for (unsigned i = 0; i < batchRows; ++i)
            rt::detail::DecodeRgbeRow(row.data(), width, hot.data());
        return elapsedMs(begin);
    };
    hotBatch(); // Warm the decoder and reusable row/output before sampling.
    std::vector<double> hotSamples, streamSamples;
    hotSamples.reserve(repeat);
    streamSamples.reserve(repeat);
    for (unsigned i = 0; i < repeat; ++i)
        hotSamples.push_back(hotBatch());
    check(hot.data());

    // Pre-touch about 112 MiB of disjoint row/output storage, then cycle through it.
    // This measures a streaming working set, not a guaranteed cache flush per call.
    std::vector<std::uint8_t> streamInput(streamRows * rowBytes);
    std::vector<rt::EnvironmentTexel> streamOutput(streamRows * width, sentinel);
    for (unsigned i = 0; i < streamRows; ++i)
        std::copy(row.begin(), row.end(), streamInput.data() + i * rowBytes);
    for (unsigned i = 0; i < repeat; ++i)
    {
        const unsigned base = (i % streamBatches) * batchRows;
        const auto begin = Clock::now();
        for (unsigned j = base; j < base + batchRows; ++j)
            rt::detail::DecodeRgbeRow(streamInput.data() + j * rowBytes, width, streamOutput.data() + j * width);
        streamSamples.push_back(elapsedMs(begin));
    }
    for (unsigned i = 0; i < std::min(repeat, streamBatches) * batchRows; ++i)
        check(streamOutput.data() + i * width);

    std::puts("phase,backend,width,rows_per_sample,samples,median_ms,p95_ms,p99_ms,mtexels_s,fingerprint");
    ReportRgbe("first-call", width, 1, first, hash.value);
    ReportRgbe("hot", width, batchRows, hotSamples, hash.value);
    ReportRgbe("cold-stream", width, batchRows, streamSamples, hash.value);
}
}

int main(int argc, char** argv)
{
    const bool rgbe = argc == 3 && std::string_view(argv[1]) == "rgbe";
    if (argc != 4 && !rgbe)
    {
        std::fprintf(stderr, "Usage: peanut-load-benchmark scene.rayscene environment.hdr repeats\n"
                             "       peanut-load-benchmark rgbe repeats\n");
        return 2;
    }
    try
    {
        if (rgbe)
        {
            MeasureRgbe(ReadRepeats(argv[2]));
            return 0;
        }
        const auto repeat = ReadRepeats(argv[3]);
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
