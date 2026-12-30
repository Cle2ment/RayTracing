#include "Diagnostics.h"
#include "Exr.h"
#include "../rtx/ImageOutput.h"
#include "../rtx/Offline.h"
#include "../project/Import.h"
#include "../project/ProjectFiles.h"
#include "../project/ProjectScene.h"
#include "../rtx/PixelIndex.h"
#include "../rtx/SceneTrace.h"
#include "../rtx/TraceSession.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <chrono>
#include <optional>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <set>
#include <iostream>
#include <limits>
#include <locale>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Peanut::CLI
{
namespace
{
template <typename T> T ReadNumber(std::istream& input, const char* field)
{
    std::string token;
    T value{};
    if (input >> std::setw(64) >> token && token.size() < 64)
    {
        const char* end = token.data() + token.size();
        const auto [ptr, ec] = std::from_chars(token.data(), end, value);
        if (ec == std::errc{} && ptr == end && std::isfinite(value))
            return value;
    }
    throw std::runtime_error(std::string("invalid or missing ") + field);
}

unsigned ReadCount(std::istream& input, const char* field, unsigned limit)
{
    const auto count = ReadNumber<unsigned>(input, field);
    if (count == 0 || count > limit)
        throw std::runtime_error(std::string(field) + " must be in 1.." + std::to_string(limit));
    return count;
}

template <typename T = unsigned> T ReadUnsigned(std::string_view text, const char* field, bool allowZero = false)
{
    T value{};
    const auto end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, value);
    if (ec != std::errc{} || ptr != end || (!allowZero && value == 0))
        throw std::invalid_argument(std::string("invalid ") + field);
    return value;
}

float ReadFloat(std::string_view text, const char* field)
{
    float value{};
    const auto end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, value);
    if (ec != std::errc{} || ptr != end || !std::isfinite(value))
        throw std::invalid_argument(std::string("invalid ") + field);
    return value;
}

void RequireEnd(std::istream& input, const char* message)
{
    input >> std::ws;
    if (!input.eof() || input.bad())
        throw std::runtime_error(message);
}

rt::Vec3 ReadVec3(std::istream& input, const char* field)
{
    return {ReadNumber<float>(input, field), ReadNumber<float>(input, field), ReadNumber<float>(input, field)};
}

double LinearDeterminant(const float (&m)[12])
{
    const double a = m[0], b = m[1], c = m[2];
    const double d = m[4], e = m[5], f = m[6];
    const double g = m[8], h = m[9], i = m[10];
    return a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
}

void ReadRays(std::istream& input, std::span<rt::ProbeRay> rays)
{
    for (auto& ray : rays)
    {
        ray.origin = ReadVec3(input, "ray origin");
        ray.direction = ReadVec3(input, "ray direction");
        if (ray.direction.x == 0 && ray.direction.y == 0 && ray.direction.z == 0)
            throw std::runtime_error("ray direction must be nonzero");
    }
    RequireEnd(input, "unexpected trailing input or read error");
}

struct ProbeInput
{
    rt::Mesh mesh;
    std::vector<rt::Instance> instances;
    std::vector<rt::ProbeRay> rays;
};

ProbeInput ReadProbe(std::istream& input)
{
    char header[256];
    if (!input.getline(header, sizeof(header)) || input.eof())
        throw std::runtime_error("expected a header with four counts");
    std::istringstream counts(std::string(header, static_cast<std::size_t>(input.gcount()) - 1));
    const auto vertices = ReadCount(counts, "vertex count", 1'000'000);
    const auto triangles = ReadCount(counts, "triangle count", 1'000'000);
    const auto instances = ReadCount(counts, "instance count", 65'536);
    const auto rays = ReadCount(counts, "ray count", 65'536);
    RequireEnd(counts, "expected exactly four counts on the first line");

    ProbeInput probe;
    probe.mesh.positions.resize(vertices);
    probe.mesh.triangles.resize(triangles);
    probe.instances.resize(instances);
    probe.rays.resize(rays);
    for (auto& vertex : probe.mesh.positions)
        vertex = ReadVec3(input, "vertex coordinate");
    for (auto& triangle : probe.mesh.triangles)
    {
        for (auto& index : triangle.indices)
        {
            index = ReadNumber<unsigned>(input, "vertex index");
            if (index >= vertices)
                throw std::runtime_error("triangle vertex index out of range");
        }
        triangle.materialSlot = ReadNumber<unsigned>(input, "material slot");
    }
    for (auto& instance : probe.instances)
    {
        instance.id = ReadNumber<unsigned>(input, "instance ID");
        for (auto& entry : instance.transform)
            entry = ReadNumber<float>(input, "transform entry");
        if (LinearDeterminant(instance.transform) == 0.0)
            throw std::runtime_error("singular transform for instance ID " + std::to_string(instance.id));
    }
    ReadRays(input, probe.rays);
    return probe;
}

std::filesystem::path ProbePtx()
{
    const auto ptx = studio::BinaryDirectory() / "Probe.ptx";
    if (!std::filesystem::is_regular_file(ptx))
        throw std::runtime_error("Probe.ptx was not found next to peanut.exe");
    return ptx;
}

std::filesystem::path File(std::string_view text)
{
    const auto* begin = reinterpret_cast<const char8_t*>(text.data());
    return std::filesystem::path(begin, begin + text.size());
}

bool Equal(rt::Vec3 a, rt::Vec3 b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}

void RequireEquivalent(std::span<const rt::ProbeHit> reference, std::span<const rt::ProbeHit> result)
{
    if (result.size() != reference.size())
        throw std::runtime_error("stress launch returned a different result count");
    for (std::size_t i = 0; i < reference.size(); ++i)
    {
        const auto& a = reference[i];
        const auto& b = result[i];
        if (a.hit != b.hit ||
            (a.hit && (a.instanceId != b.instanceId || a.primitiveIndex != b.primitiveIndex || a.t != b.t ||
                       !Equal(a.barycentrics, b.barycentrics) || !Equal(a.worldNormal, b.worldNormal))))
            throw std::runtime_error("stress launch returned a different result for ray " + std::to_string(i));
    }
}

std::vector<rt::ProbeHit> TraceProbe(const ProbeInput& probe, const std::filesystem::path& ptx, bool stress)
{
    const std::span<const rt::ProbeRay> rays(probe.rays);
    const auto count = static_cast<unsigned>(rays.size());
    std::vector<rt::ProbeRay> reversedRays;
    if (stress)
        reversedRays.assign(rays.rbegin(), rays.rend());
    std::vector<rt::ProbeHit> reference, result;
    for (unsigned run = 0; run < (stress ? 2u : 1u); ++run)
    {
        rt::TraceSession session(probe.mesh, probe.instances, ptx);
        if (stress)
        {
            const auto first = session.Trace(rays.first(1), 1, 1);
            // Change the input between equal-capacity launches to catch stale hits.
            auto vertical = session.Trace(reversedRays, 1, count);
            std::reverse(vertical.begin(), vertical.end());
            if (run == 0)
            {
                if (vertical.size() != count)
                    throw std::runtime_error("probe launch returned the wrong result count");
                reference = std::move(vertical);
            }
            else
                RequireEquivalent(reference, vertical);
            RequireEquivalent(std::span(reference).first(1), first);
        }
        result = session.Trace(rays, count, 1);
        if (stress)
            RequireEquivalent(reference, result);
        else if (result.size() != count)
            throw std::runtime_error("probe launch returned the wrong result count");
    }
    return result;
}

void PrintVec3(rt::Vec3 v)
{
    std::cout << '[' << v.x << ',' << v.y << ',' << v.z << ']';
}

void PrintHits(const std::vector<rt::ProbeHit>& hits, const rt::ScenePacket* scene = nullptr,
               std::span<const rt::MaterialSample> samples = {})
{
    std::cout.imbue(std::locale::classic());
    std::cout << std::setprecision(std::numeric_limits<float>::max_digits10);
    for (size_t i = 0; i < hits.size(); ++i)
    {
        const auto& hit = hits[i];
        std::cout << "{\"hit\":" << (hit.hit ? "true" : "false");
        if (hit.hit)
        {
            std::cout << ",\"instanceId\":" << hit.instanceId << ",\"primitiveIndex\":" << hit.primitiveIndex
                      << ",\"t\":" << hit.t << ",\"barycentrics\":";
            PrintVec3(hit.barycentrics);
            std::cout << ",\"worldNormal\":";
            PrintVec3(hit.worldNormal);
            if (scene)
            {
                const auto surface = rt::ResolveHit(*scene, hit);
                if (!samples.empty())
                {
                    const auto& s = samples[i];
                    const auto expected = surface.material == rt::kNone ? scene->materials.size() : surface.material;
                    if (s.material != expected)
                        throw std::runtime_error("GPU and CPU material indices disagree");
                    std::cout << ",\"baseColor\":";
                    PrintVec3(s.baseColor);
                    std::cout << ",\"normal\":";
                    PrintVec3(s.normal);
                    std::cout << ",\"emissive\":";
                    PrintVec3(s.emissive);
                    std::cout << ",\"alpha\":" << s.alpha << ",\"metallic\":" << s.metallic
                              << ",\"roughness\":" << s.roughness << ",\"occlusion\":" << s.occlusion;
                }
                std::cout << ",\"objectId\":" << surface.object << ",\"mesh\":" << surface.mesh
                          << ",\"slot\":" << surface.slot << ",\"material\":";
                if (surface.material == rt::kNone)
                    std::cout << "null";
                else
                    std::cout << surface.material;
                std::cout << ",\"shadingNormal\":";
                PrintVec3(surface.shadingNormal);
                std::cout << ",\"uv\":";
                if (surface.hasUV)
                    std::cout << '[' << surface.uv[0] << ',' << surface.uv[1] << ']';
                else
                    std::cout << "null";
            }
        }
        std::cout << "}\n";
    }
    if (!std::cout.flush())
        throw std::runtime_error("failed to write probe results");
}

void PrintIndices(const ProbeInput& probe, unsigned width, unsigned height)
{
    if (!rt::ValidLaunch(width, height, probe.rays.size()))
        throw std::invalid_argument("Launch dimensions must match the ray count");
    rt::TraceSession session(probe.mesh, probe.instances, ProbePtx());
    std::cout.imbue(std::locale::classic());
    for (const auto& hit : session.Trace(probe.rays, width, height, true))
        std::cout << hit.primitiveIndex << '\n';
    if (!std::cout.flush())
        throw std::runtime_error("failed to write probe indices");
}

constexpr std::string_view kRenderUsage =
    "Usage: peanut render FILE.peanut --output NEW.exr [options]\n"
    "       peanut render FILE.rayscene --environment FILE.hdr --output NEW.exr\n"
    "       [--preview NEW.png] [--exposure EV] [--aovs] [--camera ID]\n"
    "       [--width W] [--height H] [--samples N] [--bounces N] [--seed N]\n"
    "       [--batch-spp N] [--intensity SCALE] [--rotation DEGREES] [--benchmark N]\n";

void CheckDestination(const std::filesystem::path& file, const char* extension)
{
    if (file.extension() != extension)
        throw std::invalid_argument(std::string("Expected output extension ") + extension);
    if (std::filesystem::exists(file))
        throw std::invalid_argument("Output already exists: " + studio::project::Utf8(file));
    if (file.has_parent_path() && !std::filesystem::is_directory(file.parent_path()))
        throw std::invalid_argument("Output directory does not exist: " + studio::project::Utf8(file.parent_path()));
}

void Render(int argc, const std::string_view* argv)
{
    if (argc < 3)
        throw std::invalid_argument(std::string(kRenderUsage));
    const auto start = std::chrono::steady_clock::now();
    const auto input = File(argv[2]);
    std::optional<studio::Project> project;
    if (studio::IsProject(input))
        project = studio::OpenProject(input);
    rt::RenderSettings options = project ? project->settings.render : rt::RenderSettings{};
    options.aovs = false;
    rt::Benchmark benchmark;
    std::filesystem::path environment, output, preview;
    float exposure = project ? project->settings.exposure : 0;
    std::set<std::string_view> seen;
    for (int i = 3; i < argc; ++i)
    {
        const std::string_view key = argv[i];
        if (!seen.insert(key).second)
            throw std::invalid_argument("Duplicate option: " + std::string(key));
        if (key == "--aovs")
        {
            options.aovs = true;
            continue;
        }
        if (++i == argc || std::string_view(argv[i]).starts_with("--"))
            throw std::invalid_argument("Missing value for " + std::string(key));
        const std::string_view value = argv[i];
        if (key == "--environment")
            environment = File(value);
        else if (key == "--output")
            output = File(value);
        else if (key == "--preview")
            preview = File(value);
        else if (key == "--width")
            options.width = ReadUnsigned(value, "width");
        else if (key == "--height")
            options.height = ReadUnsigned(value, "height");
        else if (key == "--samples")
            options.samples = ReadUnsigned(value, "samples");
        else if (key == "--seed")
            options.seed = ReadUnsigned(value, "seed", true);
        else if (key == "--bounces")
            options.bounces = ReadUnsigned(value, "bounces");
        else if (key == "--batch-spp")
            options.batchSamples = ReadUnsigned(value, "batch samples");
        else if (key == "--benchmark")
            benchmark.warmFrames = ReadUnsigned(value, "benchmark");
        else if (key == "--camera")
            options.camera = ReadUnsigned<uint64_t>(value, "camera ID", project.has_value());
        else if (key == "--intensity")
            options.intensity = ReadFloat(value, "intensity");
        else if (key == "--rotation")
            options.rotationDegrees = ReadFloat(value, "rotation");
        else if (key == "--exposure")
            exposure = ReadFloat(value, "exposure");
        else
            throw std::invalid_argument("Unknown render option: " + std::string(key));
    }
    if (project && seen.contains("--environment"))
        throw std::invalid_argument("A project already defines its environment");
    if (project && output.empty())
        throw std::invalid_argument("render requires --output");
    if (!project && (environment.empty() || output.empty()))
        throw std::invalid_argument("render requires --environment and --output");
    if (std::abs(exposure) > 32 || (seen.contains("--exposure") && preview.empty()))
        throw std::invalid_argument("--exposure requires --preview and EV in [-32,32]");
    CheckDestination(output, ".exr");
    if (seen.contains("--preview"))
        CheckDestination(preview, ".png");

    const auto progress = +[](unsigned percent) { std::cerr << "Render " << percent << "%\n"; };
    auto* stats = benchmark.warmFrames ? &benchmark : nullptr;
    auto* report = stats ? nullptr : progress;
    const auto ptx = ProbePtx();
    auto frame = [&]
    {
        if (!project)
            return rt::RenderOffline(input, environment, ptx, options, stats, report);

        project->settings.render = options;
        studio::ProjectScene scene(std::move(project->packet), project->workspace.anchor);
        const auto prepared =
            scene.Prepare(project->settings, project->workspace.ExportEdits(), project->workspace.framing);
        if (stats)
            stats->loadMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        return rt::RenderFrame(scene.Packet(), prepared.view, *project->sky, ptx, options, stats, report);
    }();
    std::ofstream stream(output, std::ios::binary | std::ios::noreplace);
    if (!stream)
        throw std::runtime_error("Cannot create " + studio::project::Utf8(output));
    WriteExr(stream, options.width, options.height, frame.beauty, frame.layers);
    stream.close();
    if (!stream)
        throw std::runtime_error("Incomplete output: " + studio::project::Utf8(output));
    if (!preview.empty())
        SavePreview(preview, options.width, options.height, frame.beauty, exposure);
    if (benchmark.warmFrames)
    {
        const auto& m = benchmark.trace;
        std::cout << std::setprecision(12) << R"(BENCH {"load_ms":)" << benchmark.loadMs << R"(,"setup_ms":)"
                  << benchmark.setupMs << R"(,"gas_ms":)" << m.gasMs << R"(,"ias_ms":)" << m.iasMs << R"(,"upload_ms":)"
                  << m.uploadMs << R"(,"peak_bytes":)" << m.peakBytes << R"(,"rays":)" << m.rays << R"(,"first_ms":)"
                  << benchmark.firstMs << R"(,"frames_ms":[)";
        for (size_t i = 0; i < benchmark.framesMs.size(); ++i)
            std::cout << (i ? "," : "") << benchmark.framesMs[i];
        std::cout << "]}\n";
    }
    std::cout << "Render: " << options.width << 'x' << options.height << ", spp=" << options.samples
              << ", bounces=" << options.bounces << ", seed=" << options.seed
              << ", output=" << studio::project::Utf8(output) << '\n';
}
} // namespace

int Run(int argc, const std::string_view* argv)
{
    const std::string_view command = argc > 1 ? argv[1] : "";
    if (command == "render" && argc == 3 && std::string_view(argv[2]) == "--help")
    {
        std::cout << kRenderUsage;
        return 0;
    }
    const bool sample = command == "sample";
    const bool materials = command == "materials";
    const bool trace = argc == 3 && (command == "trace" || sample);
    const bool diagnose = (argc == 6 || argc == 7) && (command == "diagnose" || materials);
    const bool environment = (argc == 9 || argc == 10) && command == "environment";
    constexpr std::string_view batchFlag = "--batch-spp=";
    const std::string_view last = argc > 1 ? argv[argc - 1] : "";
    const bool hasBatch = command == "path" && last.starts_with(batchFlag);
    const int positional = argc - (hasBatch ? 1 : 0);
    const bool path = (positional == 10 || positional == 11) && command == "path";
    const bool stress = argc == 3 && std::string_view(argv[2]) == "--stress";
    const bool indices = argc == 5 && std::string_view(argv[2]) == "--indices";
    if (command != "render" && !trace && !diagnose && !environment && !path &&
        (argc < 2 || std::string_view(argv[1]) != "--probe" || (argc != 2 && !stress && !indices)))
    {
        std::cerr << kRenderUsage
                  << "       peanut --probe [--stress]\n"
                     "       peanut --probe --indices WIDTH HEIGHT\n"
                     "       peanut trace|sample FILE.rayscene\n"
                     "       peanut diagnose|materials FILE.rayscene NEW_DIR WIDTH HEIGHT [CAMERA_ID]\n"
                     "       peanut environment FILE.rayscene FILE.hdr NEW_DIR WIDTH HEIGHT SPP SEED [CAMERA_ID]\n"
                     "       peanut path FILE.rayscene FILE.hdr NEW_DIR WIDTH HEIGHT SPP SEED BOUNCES [CAMERA_ID] "
                     "[--batch-spp=N]\n";
        return 1;
    }
    try
    {
        if (command == "render")
            Render(argc, argv);
        else if (environment || path)
        {
            const auto bounces = path ? ReadUnsigned(argv[9], "bounces") : 0;
            const int cameraArg = path ? 10 : 9;
            const unsigned batch = hasBatch ? ReadUnsigned(last.substr(batchFlag.size()), "batch samples") : 64;
            const auto camera = positional > cameraArg ? ReadUnsigned<uint64_t>(argv[cameraArg], "camera ID") : 0;
            RenderLighting(File(argv[2]), File(argv[3]), File(argv[4]), ReadUnsigned(argv[5], "width"),
                           ReadUnsigned(argv[6], "height"), ReadUnsigned(argv[7], "samples"),
                           ReadUnsigned(argv[8], "seed", true), bounces, batch, camera, ProbePtx());
        }
        else if (diagnose)
        {
            const auto camera = argc == 7 ? ReadUnsigned<uint64_t>(argv[6], "camera ID") : 0;
            Diagnose(File(argv[2]), File(argv[3]), ReadUnsigned(argv[4], "width"), ReadUnsigned(argv[5], "height"),
                     camera, ProbePtx(), materials);
        }
        else if (trace)
        {
            const auto scene = rt::LoadScene(File(argv[2]));
            const unsigned count = ReadCount(std::cin, "ray count", 65'536);
            std::vector<rt::ProbeRay> rays(count);
            ReadRays(std::cin, rays);
            rt::TraceSession session(scene, ProbePtx(), sample);
            std::vector<rt::MaterialSample> samples(sample ? count : 0);
            const auto hits = session.Trace(rays, count, 1, false, samples);
            PrintHits(hits, &scene, samples);
        }
        else if (indices)
        {
            const unsigned width = ReadUnsigned(argv[3], "launch width");
            const unsigned height = ReadUnsigned(argv[4], "launch height");
            PrintIndices(ReadProbe(std::cin), width, height);
        }
        else
        {
            const auto probe = ReadProbe(std::cin);
            PrintHits(TraceProbe(probe, ProbePtx(), stress));
        }
    }
    catch (const std::exception& error)
    {
        std::cerr << "peanut: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
} // namespace Peanut::CLI

int wmain(int argc, wchar_t** argv)
{
    try
    {
        std::vector<std::u8string> storage;
        std::vector<std::string_view> args;
        storage.reserve(argc);
        args.reserve(argc);
        for (int i = 0; i < argc; ++i)
        {
            const auto& text = storage.emplace_back(std::filesystem::path(argv[i]).u8string());
            args.emplace_back(reinterpret_cast<const char*>(text.data()), text.size());
        }
        return Peanut::CLI::Run(argc, args.data());
    }
    catch (const std::exception& error)
    {
        std::cerr << "peanut: " << error.what() << '\n';
        return 1;
    }
}
