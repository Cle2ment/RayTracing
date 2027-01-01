#include "Display.h"
#include "DisplayKernel.h"
#include "../gpu/OptiXDenoiser.h"
#include "../gpu/VkCUDAInterop.h"

#include <Peanut/Application.h>
#include <Peanut/Image.h>

#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>

namespace studio
{
namespace
{
void Check(cudaError_t status, const char* operation)
{
    if (status != cudaSuccess)
        throw std::runtime_error(std::string(operation) + ": " + cudaGetErrorString(status));
}

void Cleanup(cudaError_t status, const char* operation) noexcept
{
    if (status != cudaSuccess)
        std::fprintf(stderr, "[Display] %s: %s\n", operation, cudaGetErrorString(status));
}

struct Surface
{
    std::unique_ptr<Peanut::Image> image;
    std::unique_ptr<VkCUDAInterop> shared;
};
}

struct Display::State
{
    size_t capacity{};
    cudaStream_t stream{};
    float3* films[2]{};
    float4* input{};
    float4* filtered{};
    uchar4* staging{};
    unsigned* invalid{};
    unsigned hostInvalid{};
    std::unique_ptr<OptiXDenoiser> denoiser;
    Surface full, fast;
    std::vector<std::uint32_t> pixels;

    ~State()
    {
        if (stream)
            Cleanup(cudaStreamSynchronize(stream), "drain display");
        full.shared.reset();
        fast.shared.reset();
        denoiser.reset();
        if (invalid)
            Cleanup(cudaFree(invalid), "free validation flag");
        if (input)
            Cleanup(cudaFree(input), "free denoiser input");
        if (filtered)
            Cleanup(cudaFree(filtered), "free denoiser output");
        if (staging)
            Cleanup(cudaFree(staging), "free staging");
        for (auto film : films)
            if (film)
                Cleanup(cudaFree(film), "free linear film");
        if (stream)
            Cleanup(cudaStreamDestroy(stream), "destroy display stream");
    }

    void Filter(const float3* linear, unsigned width, unsigned height)
    {
        if (!input)
            Check(cudaMalloc(&input, capacity * sizeof(float4)), "allocate denoiser input");
        if (!filtered)
            Check(cudaMalloc(&filtered, capacity * sizeof(float4)), "allocate denoiser output");
        if (!denoiser)
        {
            auto next = std::make_unique<OptiXDenoiser>();
            if (!next->Initialize(width, height, stream))
                throw std::runtime_error("OptiX display denoiser unavailable");
            denoiser = std::move(next);
        }
        else
            denoiser->Resize(width, height, stream);
        if (!denoiser->IsValid())
            throw std::runtime_error("OptiX display denoiser resize failed");
        const unsigned count = width * height;
        Check(Expand(linear, input, count, invalid, stream), "expand linear film");
        if (!denoiser->Denoise(input, filtered, width, height, stream))
            throw std::runtime_error("OptiX display denoising failed");
    }
};

Display::Display(std::uint64_t count) : m_State(std::make_unique<State>())
{
    static_assert(sizeof(rt::Vec3) == sizeof(float3));
    if (!count || count > std::numeric_limits<unsigned>::max() / sizeof(float4))
        throw std::invalid_argument("Invalid display dimensions");
    auto& s = *m_State;
    s.capacity = count;
    // TraceSession uses the primary context of ordinal zero on its own thread.
    Check(cudaSetDevice(0), "select display GPU");
    Check(cudaStreamCreateWithFlags(&s.stream, cudaStreamNonBlocking), "create display stream");
    Check(cudaMalloc(&s.invalid, sizeof(unsigned)), "allocate validation flag");
    for (auto& film : s.films)
        Check(cudaMalloc(&film, count * sizeof(float3)), "allocate linear film");
}

Display::~Display() = default;

DisplayTargets Display::Targets() const
{
    const auto& s = *m_State;
    return {{reinterpret_cast<uint64_t>(s.films[0]), reinterpret_cast<uint64_t>(s.films[1])}, s.capacity};
}

Presentation Display::Present(const rt::Frame& frame, unsigned width, unsigned height, float exposure, bool denoise,
                              bool interop, std::vector<std::uint32_t>* capture)
{
    auto& s = *m_State;
    const auto* linear = reinterpret_cast<const float3*>(frame.deviceOutput);
    const auto pixels = uint64_t{width} * height;
    // Studio requests pick layers for settled previews only.
    const bool full = !frame.layers.empty();
    if (!pixels || pixels > s.capacity || (full && frame.layers.size() != pixels) ||
        (linear != s.films[0] && linear != s.films[1]) || !std::isfinite(exposure))
        throw std::invalid_argument("Invalid display frame");
    const unsigned count = width * height;
    auto& cached = full ? s.full : s.fast;
    // Keep the last published descriptor alive if allocation, encoding or upload fails.
    const bool resize = !cached.image || cached.image->GetWidth() != width || cached.image->GetHeight() != height;
    Surface replacement;
    auto& surface = resize ? replacement : cached;
    if (resize)
        surface.image = std::make_unique<Peanut::Image>(width, height, Peanut::ImageFormat::RGBA);

    Presentation result;
    if (interop && !surface.shared)
    {
        try
        {
            surface.shared = std::make_unique<VkCUDAInterop>(width, height);
        }
        catch (const VkCUDAInterop::Unavailable& error)
        {
            result.warning = std::string("CUDA/Vulkan interop unavailable; using GPU readback: ") + error.what();
            std::fprintf(stderr, "[Display] %s\n", result.warning.c_str());
        }
    }
    auto* shared = interop ? surface.shared.get() : nullptr;
    if (!shared && !s.staging)
        Check(cudaMalloc(&s.staging, s.capacity * sizeof(uchar4)), "allocate RGBA staging");
    if (!shared || capture)
        s.pixels.resize(count);

    try
    {
        Check(cudaMemsetAsync(s.invalid, 0, sizeof(unsigned), s.stream), "reset validation flag");
        if (full && denoise)
            s.Filter(linear, width, height);
        if (shared)
            shared->WaitBeforeCUDAWrite(s.stream);
        auto* dest = shared ? static_cast<uchar4*>(shared->GetCUDADevicePtr()) : s.staging;
        Check(Encode(linear, full && denoise ? s.filtered : nullptr, dest, count,
                     std::exp2(static_cast<double>(exposure)), s.invalid, s.stream),
              "encode display");
        Check(cudaMemcpyAsync(&s.hostInvalid, s.invalid, sizeof(unsigned), cudaMemcpyDeviceToHost, s.stream),
              "validate display");
        // Test captures read the exact bytes before ownership passes to Vulkan.
        if (!shared || capture)
            Check(cudaMemcpyAsync(s.pixels.data(), dest, count * sizeof(uchar4), cudaMemcpyDeviceToHost, s.stream),
                  "read back display");
        if (shared)
            shared->SignalCUDAReady(s.stream);
        Check(cudaStreamSynchronize(s.stream), "finish display");
        if (s.hostInvalid)
            throw std::runtime_error("Invalid linear radiance in display");
        if (shared)
        {
            shared->ConfirmCUDAReady();
            shared->SubmitUpload(surface.image->GetImage());
        }
        else
            surface.image->SetData(s.pixels.data());
    }
    catch (...)
    {
        Cleanup(cudaStreamSynchronize(s.stream), "drain failed display");
        surface.shared.reset();
        s.denoiser.reset();
        throw;
    }
    if (capture)
        *capture = s.pixels;
    result.texture = surface.image->GetDescriptorSet();
    result.interop = shared != nullptr;
    if (resize)
        std::swap(cached, replacement);
    return result;
}

std::vector<std::uint8_t> Display::ReadLinearBytes(const rt::Frame& frame)
{
    // Opt-in diagnostics only. Never read a filtered or display-transformed buffer.
    const auto targets = Targets();
    if (frame.layers.empty() || frame.layers.size() > targets.capacity ||
        (frame.deviceOutput != targets.slots[0] && frame.deviceOutput != targets.slots[1]))
        throw std::invalid_argument("Expected a settled device film");
    std::vector<std::uint8_t> bytes(frame.layers.size() * sizeof(float3));
    Check(cudaMemcpyAsync(bytes.data(), reinterpret_cast<const void*>(frame.deviceOutput), bytes.size(),
                          cudaMemcpyDeviceToHost, m_State->stream),
          "read diagnostic linear film");
    Check(cudaStreamSynchronize(m_State->stream), "wait for diagnostic film");
    return bytes;
}

void Display::Wait()
{
    Check(cudaStreamSynchronize(m_State->stream), "wait for display");
    const auto status = vkQueueWaitIdle(Peanut::Application::GetQueue());
    if (status != VK_SUCCESS)
        throw std::runtime_error("Display queue failed: " + std::to_string(static_cast<int>(status)));
}
}
