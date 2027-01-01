#include "DropTests.h"
#include "ProjectSandbox.h"
#include "../../src/editor/Display.h"
#include "../../src/editor/EditorController.h"
#include "../../src/editor/Panels.h"
#include "../../src/editor/Preview.h"
#include "../../src/project/Workspace.h"
#include "../../src/project/Import.h"
#include "../../src/editor/ViewportInput.h"
#include "../../src/rtx/ImageOutput.h"
#include "../../src/rtx/Offline.h"
#include "../../src/gpu/VkCUDAInterop.h"

#include <Peanut/Application.h>
#include <cuda.h>
#include <cuda_runtime_api.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace studio::test
{
struct InteropAccess
{
    using NativeCalls = VkCUDAInterop::NativeCalls;
    using ResourceKind = VkCUDAInterop::ResourceKind;
    using ResourceEvent = VkCUDAInterop::ResourceEvent;

    static VkCUDAInterop Create(NativeCalls calls) { return VkCUDAInterop(1, 1, calls); }
};
}

namespace
{
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
using Pixels = std::vector<std::uint32_t>;
using Linear = std::vector<rt::Vec3>;
using PresentCallback = studio::Preview::Present;
constexpr unsigned kWidth = 800, kHeight = 600;

void Check(bool ok, const char* message)
{
    if (!ok)
        throw std::runtime_error(message);
}

void CheckCuda(cudaError_t result, const char* call)
{
    if (result != cudaSuccess)
        throw std::runtime_error(std::string(call) + ": " + cudaGetErrorString(result));
}

double Milliseconds(Clock::duration duration)
{
    return std::chrono::duration<double, std::milli>(duration).count();
}

// Nearest-rank percentiles: pass a sorted, nonempty sample.
double Percentile(const std::vector<double>& sorted, unsigned percent)
{
    return sorted[(percent * sorted.size() + 99) / 100 - 1];
}

void Finish(studio::Preview& preview, const studio::PreviewSettings& settings, const PresentCallback& present = {})
{
    const auto deadline = Clock::now() + 60s;
    unsigned published = 0;
    while (preview.Busy())
    {
        if (preview.Update(settings, present))
            ++published;
        if (preview.Busy())
        {
            Check(Clock::now() < deadline, "Preview timed out");
            std::this_thread::sleep_for(1ms);
        }
    }
    Check(published == 1, "Expected exactly one settled preview frame");
    Check(preview.Pickable() == settings.render.aovs && preview.Width() == kWidth && preview.Height() == kHeight,
          "Settled preview is not full-resolution and pickable");
    Check(preview.Frame().layers.size() == (settings.render.aovs ? kWidth * kHeight : 0),
          "Settled preview has unexpected AOV count");
}

const void* DeviceOutput(const rt::Frame& frame)
{
    Check(frame.deviceOutput != 0 && frame.beauty.empty(), "Preview did not publish device-only beauty");
    return reinterpret_cast<const void*>(static_cast<std::uintptr_t>(frame.deviceOutput));
}

Linear ReadLinear(const void* device, std::size_t count)
{
    Linear linear(count);
    CheckCuda(cudaMemcpy(linear.data(), device, linear.size() * sizeof(rt::Vec3), cudaMemcpyDeviceToHost),
              "cudaMemcpy(device beauty)");
    return linear;
}

Linear ReadLinear(const studio::Preview& preview)
{
    return ReadLinear(DeviceOutput(preview.Frame()), static_cast<std::size_t>(preview.Width()) * preview.Height());
}

bool SameLinear(const Linear& a, const Linear& b)
{
    return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(rt::Vec3)) == 0);
}

void CheckTileReuse(studio::Preview& preview, studio::PreviewSettings settings, const Linear& original)
{
    const auto layers = preview.Frame().layers;
    const auto gas = preview.Metrics().gasBuilds;
    for (const unsigned batch : {3u, 8u, 3u, 8u})
    {
        settings.render.batchSamples = batch;
        for (bool enabled : {false, true})
        {
            settings.render.aovs = enabled;
            const auto previous = preview.Frame().deviceOutput;
            preview.Request(false);
            Finish(preview, settings);
            Check(previous != preview.Frame().deviceOutput && SameLinear(ReadLinear(preview), original),
                  "Changed sample batching corrupted a device tile");
            Check(preview.Metrics().gasBuilds == gas, "Batch change rebuilt scene geometry");
            if (enabled)
                Check(std::memcmp(layers.data(), preview.Frame().layers.data(), layers.size() * sizeof(rt::FilmAov)) ==
                          0,
                      "Reusing a tile changed the AOVs");
        }
    }
}

void CheckPresentationResult(const studio::Presentation& result, bool denoise, bool interop)
{
    if (result.interop != interop || !result.texture || (denoise && !result.warning.empty()))
        throw std::runtime_error(std::string("Presentation failed: requested interop=") + (interop ? "on" : "off") +
                                 ", actual=" + (result.interop ? "on" : "off") +
                                 ", denoise=" + (denoise ? "on" : "off") + ", warning=" + result.warning);
}

double Present(studio::Display& display, const studio::Preview& preview, float exposure, bool denoise, bool interop,
               Pixels* capture = nullptr)
{
    DeviceOutput(preview.Frame());
    const auto start = Clock::now();
    const auto result =
        display.Present(preview.Frame(), preview.Width(), preview.Height(), exposure, denoise, interop, capture);
    display.Wait();
    const auto elapsed = Milliseconds(Clock::now() - start);
    CheckPresentationResult(result, denoise, interop);
    if (capture)
        Check(capture->size() == static_cast<std::size_t>(preview.Width()) * preview.Height(),
              "RGBA8 capture has the wrong size");
    return elapsed;
}

void CheckPreviewColor(const Linear& linear, const Pixels& rgba, float exposure)
{
    Check(linear.size() == rgba.size(), "RGBA8 and linear image sizes differ");
    const double gain = std::exp2(static_cast<double>(exposure));
    for (std::size_t i = 0; i < linear.size(); ++i)
    {
        const auto c = linear[i];
        if (!std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.z) || c.x < 0 || c.y < 0 || c.z < 0)
            throw std::runtime_error("Invalid linear color at pixel " + std::to_string(i));
        const auto expected = Peanut::CLI::PreviewColor(c, gain);
        if ((rgba[i] >> 24) != 255)
            throw std::runtime_error("Invalid alpha at pixel " + std::to_string(i));
        for (unsigned channel = 0; channel < 3; ++channel)
        {
            const int actual = static_cast<int>((rgba[i] >> (8 * channel)) & 255u);
            if (std::abs(actual - expected[channel]) > 1)
                throw std::runtime_error("PreviewColor differs at pixel " + std::to_string(i) + ", channel " +
                                         std::to_string(channel) + ", exposure " + std::to_string(exposure));
        }
    }
}

bool HasDeviceMapping(CUdeviceptr address)
{
    // The plural query returns a null device pointer for a released address.
    CUpointer_attribute attribute = CU_POINTER_ATTRIBUTE_DEVICE_POINTER;
    CUdeviceptr mapped{};
    void* result = &mapped;
    Check(cuPointerGetAttributes(1, &attribute, &result, address) == CUDA_SUCCESS, "Cannot query CUDA mapping");
    return mapped != 0;
}

void CheckInteropCancellation()
{
    // No Vulkan copy is submitted. Destruction must drain CUDA and unmap the
    // buffer without relying on the next presentation or a test-side sync.
    for (bool signal : {false, true})
    {
        CUdeviceptr address{};
        {
            VkCUDAInterop shared(1, 1);
            shared.WaitBeforeCUDAWrite(nullptr);
            address = reinterpret_cast<CUdeviceptr>(shared.GetCUDADevicePtr());
            Check(HasDeviceMapping(address), "Missing mapped CUDA buffer");
            if (signal)
                shared.SignalCUDAReady(nullptr);
            bool rejected = false;
            try
            {
                shared.SubmitUpload(VK_NULL_HANDLE);
            }
            catch (const std::logic_error&)
            {
                rejected = true;
            }
            Check(rejected, "Upload accepted before CUDA synchronization");
        }
        Check(!HasDeviceMapping(address), "Cancelled interop left a CUDA mapping alive");
    }
}

void ExpectInteropFailure(auto&& operation, std::string_view name, VkResult result)
{
    try
    {
        operation();
    }
    catch (const VkCUDAInterop::Unavailable&)
    {
        throw; // Display would treat this as a capability failure and read back.
    }
    catch (const std::runtime_error& error)
    {
        const auto expected = std::string(name) + " failed (VkResult " + std::to_string(result) + ")";
        if (error.what() != expected)
            throw;
        std::cout << "Expected interop failure: " << error.what() << '\n';
        return;
    }
    throw std::runtime_error("Non-capability interop failure did not propagate");
}

using InteropKind = studio::test::InteropAccess::ResourceKind;
using InteropEvent = studio::test::InteropAccess::ResourceEvent;

struct InteropLedger
{
    static constexpr std::array expected = {
        3u, 1u, 2u, 1u, 1u, 1u, 2u, 1u, 1u // One entry per InteropKind, in declaration order.
    };
    struct Entry
    {
        InteropKind kind{};
        uint64_t handle{};
        unsigned released{};
        bool releasing{};
    };
    std::array<Entry, 13> entries{};
    std::size_t count{};
    unsigned releases{};
    bool invalid{};

    bool Record(InteropKind kind, InteropEvent event, uint64_t handle) noexcept
    {
        auto live = std::find_if(entries.begin(), entries.begin() + count, [=](const auto& entry)
                                 { return entry.kind == kind && entry.handle == handle && !entry.released; });
        if (event == InteropEvent::Acquired)
        {
            if (!handle || count == entries.size() || live != entries.begin() + count)
            {
                invalid = true;
                return false;
            }
            entries[count++] = {kind, handle};
            return true;
        }

        // Match identities while live; Win32 may reuse a previously closed value.
        if (live == entries.begin() + count || live->releasing != (event == InteropEvent::Released))
        {
            invalid = true;
            return false;
        }
        if (event == InteropEvent::Releasing)
            live->releasing = true;
        else
            live->released = ++releases;
        return true;
    }

    void CheckLive() const
    {
        Check(!invalid && count == entries.size() && releases == 3, "Interop resources were retired too early");
        for (const auto& entry : entries)
            Check(entry.releasing == (entry.kind == InteropKind::Win32Handle), "Unexpected cleanup before retirement");
    }

    void CheckRetired() const
    {
        Check(!invalid && count == entries.size() && releases == count,
              "Interop resource cleanup was missing or duplicated");
        auto remaining = expected;
        for (const auto& entry : entries)
        {
            auto& left = remaining[static_cast<std::size_t>(entry.kind)];
            Check(left && entry.released, "Wrong interop resource count or unsuccessful cleanup");
            --left;
            if (entry.kind == InteropKind::Win32Handle)
                Check(entry.released <= 3, "Exported Win32 handle did not close during construction");
        }

        const auto before = [&](InteropKind first, InteropKind second)
        {
            for (const auto& a : entries)
                for (const auto& b : entries)
                    if (a.kind == first && b.kind == second)
                        Check(a.released < b.released, "Interop resources were retired out of dependency order");
        };
        before(InteropKind::Mapping, InteropKind::CudaMemory);
        before(InteropKind::CudaMemory, InteropKind::VulkanBuffer);
        before(InteropKind::VulkanBuffer, InteropKind::VulkanMemory);
        before(InteropKind::CudaSemaphore, InteropKind::VulkanSemaphore);
    }
};

void CheckInteropConstructionFailure()
{
    using studio::test::InteropAccess;
    struct Construction
    {
        InteropLedger ledger;
        CUdeviceptr address{};
    } construction;
    InteropAccess::NativeCalls calls{};
    calls.context = &construction;
    calls.audit = {&construction.ledger,
                   [](void* context, InteropKind kind, InteropEvent event, uint64_t handle) noexcept
                   { return static_cast<InteropLedger*>(context)->Record(kind, event, handle); }};
    calls.submit = [](void* context, VkQueue, const VkSubmitInfo2&, VkFence, void* mapped)
    {
        auto& state = *static_cast<Construction*>(context);
        state.address = reinterpret_cast<CUdeviceptr>(mapped);
        Check(state.address && HasDeviceMapping(state.address),
              "Injected submit failure did not reach a live CUDA mapping");
        state.ledger.CheckLive();
        return VK_ERROR_OUT_OF_DEVICE_MEMORY; // Do not submit the command buffer.
    };
    ExpectInteropFailure([&] { (void)InteropAccess::Create(calls); }, "vkQueueSubmit2", VK_ERROR_OUT_OF_DEVICE_MEMORY);
    Check(construction.address != 0, "Submit failure injection was not reached");
    Check(!HasDeviceMapping(construction.address), "Failed interop construction left a CUDA mapping alive");
    construction.ledger.CheckRetired();
}

struct PendingInterop
{
    explicit PendingInterop(VkResult injected) : injected(injected) {}

    VkResult Finish() noexcept
    {
        if (!fence || completion != VK_NOT_READY)
            return completion;
        const auto result = vkWaitForFences(Peanut::Application::GetDevice(), 1, &fence, VK_TRUE, UINT64_MAX);
        if (result == VK_SUCCESS || result == VK_ERROR_DEVICE_LOST)
            completion = result;
        return result;
    }

    InteropLedger ledger;
    VkResult injected;
    VkResult completion = VK_NOT_READY;
    VkFence fence = VK_NULL_HANDLE;
    unsigned injections{}, deferrals{};
    bool earlyRelease{};
    std::function<void()> deferred{};
};

void CheckInteropPendingFailure(VkResult injected)
{
    using studio::test::InteropAccess;
    auto pending = std::make_shared<PendingInterop>(injected);
    const bool terminal = injected == VK_ERROR_DEVICE_LOST;

    InteropAccess::NativeCalls calls{};
    calls.context = pending.get();
    calls.audit = {pending.get(), [](void* context, InteropKind kind, InteropEvent event, uint64_t handle) noexcept
                   {
                       auto& state = *static_cast<PendingInterop*>(context);
                       if (!state.ledger.Record(kind, event, handle))
                           return false;
                       if (event == InteropEvent::Releasing && state.fence && state.completion == VK_NOT_READY)
                       {
                           // Record an early attempt, but drain before letting a broken path touch the GPU objects.
                           state.earlyRelease = true;
                           const auto result = state.Finish();
                           return result == VK_SUCCESS || result == VK_ERROR_DEVICE_LOST;
                       }
                       return true;
                   }};
    calls.submit = [](void* context, VkQueue queue, const VkSubmitInfo2& submit, VkFence fence, void*)
    {
        auto& state = *static_cast<PendingInterop*>(context);
        const auto result = vkQueueSubmit2(queue, 1, &submit, fence);
        if (result == VK_SUCCESS)
            state.fence = fence;
        return result;
    };
    calls.wait = [](void* context, VkDevice, VkFence) noexcept
    {
        auto& state = *static_cast<PendingInterop*>(context);
        // Nonterminal failure supplies no completion evidence. For the simulated
        // terminal branch, drain the healthy device before allowing destruction.
        if (state.injected == VK_ERROR_DEVICE_LOST)
        {
            const auto result = state.Finish();
            if (result != VK_SUCCESS)
                return result;
        }
        ++state.injections;
        return state.injected;
    };
    calls.defer = [](void* context, std::function<void()>&& destroy)
    {
        auto& state = *static_cast<PendingInterop*>(context);
        ++state.deferrals;
        state.deferred = std::move(destroy);
    };

    try
    {
        CUdeviceptr address{};
        {
            auto shared = InteropAccess::Create(calls);
            try
            {
                address = reinterpret_cast<CUdeviceptr>(shared.GetCUDADevicePtr());
                Check(HasDeviceMapping(address), "Missing mapped CUDA buffer before the pending wait failure");
                ExpectInteropFailure([&] { shared.WaitBeforeCUDAWrite(nullptr); }, "vkWaitForFences", injected);
            }
            catch (...)
            {
                pending->Finish(); // Drain if a regression let a real CUDA acquire through.
                throw;
            }
        }
        Check(pending->injections == 2 && !pending->earlyRelease, "Pending wait did not fail closed during both waits");
        if (terminal)
            Check(!pending->deferred && pending->deferrals == 0, "Device loss did not take the terminal cleanup path");
        else
        {
            Check(pending->deferred && pending->deferrals == 1 && HasDeviceMapping(address),
                  "Pending resources did not survive until deferred cleanup");
            pending->ledger.CheckLive();
            Check(pending->Finish() == VK_SUCCESS, "Cannot complete the Vulkan submission before deferred cleanup");
            std::exchange(pending->deferred, nullptr)();
        }

        Check(!HasDeviceMapping(address), "Retired interop left a CUDA mapping alive");
        pending->ledger.CheckRetired();
    }
    catch (...)
    {
        if (pending->deferred)
        {
            if (const auto result = pending->Finish(); result == VK_SUCCESS || result == VK_ERROR_DEVICE_LOST)
                std::exchange(pending->deferred, nullptr)();
            else
            {
                try
                {
                    Peanut::Application::SubmitResourceFree(
                        [pending]
                        {
                            pending->completion = VK_SUCCESS;
                            std::exchange(pending->deferred, nullptr)();
                        });
                }
                catch (...)
                {
                    // Preserve the test failure. No fence evidence means we cannot destroy here.
                    std::fputs("Cannot enqueue interop test cleanup; retaining pending handles\n", stderr);
                }
            }
        }
        throw;
    }
}

void CheckInteropFailures()
{
    CheckInteropConstructionFailure();
    CheckInteropPendingFailure(VK_ERROR_OUT_OF_HOST_MEMORY);
    CheckInteropPendingFailure(VK_ERROR_DEVICE_LOST);
    std::cout
        << "interop_failures=passed construction=unmapped pending=deferred device_lost=terminal resources=balanced\n";
}

void CheckPresentation(studio::Display& display, const studio::Preview& preview, const Linear& original)
{
    Pixels interop, readback;
    for (float exposure : {0.f, 1.5f})
    {
        Present(display, preview, exposure, false, true, &interop);
        Present(display, preview, exposure, false, false, &readback);
        Check(interop == readback, "Raw interop and readback RGBA8 differ");
        CheckPreviewColor(original, interop, exposure);

        const auto interopMs = Present(display, preview, exposure, true, true, &interop);
        Check(SameLinear(original, ReadLinear(preview)), "Interop denoising modified device beauty");
        const auto readbackMs = Present(display, preview, exposure, true, false, &readback);
        Check(SameLinear(original, ReadLinear(preview)), "Readback denoising modified device beauty");
        Check(interop == readback, "Denoised interop and readback RGBA8 differ");
        if (exposure == 0.f)
            std::cout << "first_denoise_capture_interop_ms=" << interopMs
                      << " first_denoise_capture_readback_ms=" << readbackMs << '\n';
    }
}

void CheckFailedResize(studio::Display& display, const studio::Preview& preview)
{
    const auto present = [&]
    { return display.Present(preview.Frame(), preview.Width(), preview.Height(), 0.f, false, true); };
    const auto published = present();
    display.Wait();
    // Force validation to fail after creating a differently sized surface, before Vulkan upload.
    // The worker is idle; write only the unpublished linear slot.
    const auto [a, b] = display.Targets().slots;
    rt::Frame invalid;
    invalid.deviceOutput = preview.Frame().deviceOutput == a ? b : a;
    invalid.layers.resize(1);
    const rt::Vec3 negative{-1, 0, 0};
    CheckCuda(
        cudaMemcpy(reinterpret_cast<void*>(invalid.deviceOutput), &negative, sizeof(negative), cudaMemcpyHostToDevice),
        "Inject invalid display pixel");
    try
    {
        display.Present(invalid, 1, 1, 0.f, false, true);
        Check(false, "Invalid resize was accepted");
    }
    catch (const std::runtime_error& error)
    {
        if (std::string_view(error.what()) != "Invalid linear radiance in display")
            throw;
    }
    const auto recovered = present();
    display.Wait();
    Check(published.texture && published.texture == recovered.texture && recovered.interop,
          "Rejected resize discarded the published texture");
    std::cout << "resize_rollback=passed\n";
}

void CheckPresentationBurst(studio::Display& display, const studio::Preview& preview)
{
    constexpr std::array modes{true, true, false, true, false, false, true};
    std::array<studio::Presentation, modes.size()> results;
    for (std::size_t i = 0; i < modes.size(); ++i)
        results[i] =
            display.Present(preview.Frame(), preview.Width(), preview.Height(), i % 2 ? 1.5f : 0.f, false, modes[i]);
    display.Wait();
    for (std::size_t i = 0; i < modes.size(); ++i)
        CheckPresentationResult(results[i], false, modes[i]);
    std::cout << "burst_presentations=" << modes.size() << '\n';
}

void CheckPublication(studio::Display& display, studio::Preview& preview, const studio::PreviewSettings& settings,
                      const fs::path& scene, const fs::path& hdr, const fs::path& alternate, const Linear& original)
{
    const auto identity = preview.Identity();
    const auto* document = preview.Document();
    const auto* film = DeviceOutput(preview.Frame());
    const auto& layers = preview.Frame().layers;
    const auto hit = std::find_if(layers.begin(), layers.end(),
                                  [](const auto& layer) { return layer.objectLow || layer.objectHigh; });
    const auto pixel = hit == layers.end() ? 0u : static_cast<unsigned>(hit - layers.begin());
    const auto picked = preview.Pick(pixel % kWidth, pixel / kWidth);
    Pixels before, after;
    Present(display, preview, 0.f, false, true, &before);

    struct InjectedFailure : std::runtime_error
    {
        using std::runtime_error::runtime_error;
    };
    preview.Load(alternate, hdr);
    bool rejected = false;
    try
    {
        Finish(preview, settings,
               [&](const rt::Frame& candidate, const studio::ProjectSettings& image, studio::PreviewSize size)
               {
                   Check(image.render.width == kWidth && image.render.height == kHeight && size.width == kWidth &&
                             size.height == kHeight && DeviceOutput(candidate) != film &&
                             preview.Identity() == identity && preview.Document() == document,
                         "Replacement reached the presentation callback after publication or reused the old film");
                   throw InjectedFailure("Injected presentation failure");
               });
    }
    catch (const InjectedFailure&)
    {
        rejected = true;
    }
    Check(rejected && !preview.Busy() && preview.Identity() == identity && preview.Document() == document &&
              preview.SceneFile() == scene && preview.SkyFile() == hdr && DeviceOutput(preview.Frame()) == film &&
              preview.Pickable() && preview.Pick(pixel % kWidth, pixel / kWidth) == picked &&
              SameLinear(original, ReadLinear(preview)),
          "Failed presentation did not preserve the original preview");
    Present(display, preview, 0.f, false, true, &after);
    Check(before == after, "Failed presentation changed the redisplayed image");

    preview.Load(alternate, hdr);
    Check(!preview.Update(settings) && preview.Busy(), "Expected an in-flight replacement to supersede");
    preview.Load(scene, hdr);
    unsigned callbacks = 0;
    const void* presentedFilm = nullptr;
    Finish(preview, settings,
           [&](const rt::Frame& candidate, const studio::ProjectSettings&, studio::PreviewSize size)
           {
               const auto [width, height] = size;
               presentedFilm = DeviceOutput(candidate);
               Check(++callbacks == 1 && preview.Identity() == identity && width == kWidth && height == kHeight &&
                         presentedFilm != film && SameLinear(original, ReadLinear(presentedFilm, original.size())),
                     "Superseded replacement reached the presentation callback");
               const auto result = display.Present(candidate, width, height, 0.f, false, true);
               display.Wait();
               CheckPresentationResult(result, false, true);
           });
    Check(callbacks == 1 && preview.Identity() > identity && preview.SceneFile() == scene && preview.SkyFile() == hdr &&
              DeviceOutput(preview.Frame()) == presentedFilm && SameLinear(original, ReadLinear(film, original.size())),
          "Resubmission did not publish only the newest replacement and preserve the old film");
    // A callback cannot queue a new load between the revision check and publication.
    const auto current = preview.Identity();
    preview.Request(false);
    bool blocked = false;
    try
    {
        Finish(preview, settings,
               [&](const rt::Frame&, const studio::ProjectSettings&, studio::PreviewSize)
               {
                   preview.Load(alternate, hdr);
                   throw std::runtime_error("Reentrant load was accepted during presentation");
               });
    }
    catch (const std::logic_error& error)
    {
        blocked = std::string_view(error.what()) == "Cannot modify preview during presentation";
    }
    Check(blocked && !preview.Busy() && !preview.Loading() && !preview.CanSave() && preview.Identity() == current &&
              DeviceOutput(preview.Frame()) == presentedFilm,
          "Reentrant presentation changed the document or published a stale frame");
    preview.Request(false);
    Finish(preview, settings);
    Check(preview.Identity() == current && preview.SceneFile() == scene && SameLinear(original, ReadLinear(preview)),
          "Redraw failed after rejecting a reentrant load");
    std::cout << "publication_rollback=1 superseded_callbacks=0\n";
}

void TimeHotPresentation(studio::Display& display, const studio::Preview& preview, bool interop)
{
    constexpr unsigned kSamples = 32;
    Present(display, preview, 0.f, false, interop);
    std::vector<double> samples;
    samples.reserve(kSamples);
    for (unsigned i = 0; i < kSamples; ++i)
        samples.push_back(Present(display, preview, 0.f, false, interop));
    std::sort(samples.begin(), samples.end());
    std::cout << "hot_mode=" << (interop ? "interop" : "readback") << " samples=" << samples.size()
              << " p50_ms=" << Percentile(samples, 50) << " p95_ms=" << Percentile(samples, 95) << '\n';
}

void CopyView(studio::PreviewSettings& settings, studio::viewport::ViewInput view)
{
    settings.yaw = view.yaw;
    settings.pitch = view.pitch;
    settings.zoom = view.zoom;
}

void CheckMotion(studio::Display& display, studio::Preview& preview, studio::PreviewSettings& settings)
{
    const auto document = preview.Identity();
    studio::viewport::ViewInput view;
    std::vector<double> intervals;
    unsigned delivered = 0;
    const auto start = Clock::now();
    auto previous = start;
    for (int i = 0; i < 120; ++i)
    {
        std::this_thread::sleep_until(start + std::chrono::microseconds(i * 1'000'000 / 60));
        const auto next = studio::viewport::OrbitDrag(view, 2.f, .25f, true, i == 0);
        if (next != view)
        {
            view = next;
            CopyView(settings, view);
            preview.Motion();
        }
        if (preview.Update(settings))
        {
            Check(preview.Identity() == document && preview.Interactive() && preview.Width() == kWidth / 2 &&
                      preview.Height() == kHeight / 2,
                  "Motion published an unexpected frame");
            Present(display, preview, 0.f, false, true);
            const auto now = Clock::now();
            if (delivered++)
                intervals.push_back(Milliseconds(now - previous));
            previous = now;
        }
    }
    std::sort(intervals.begin(), intervals.end());
    std::cout << "motion_steps=120 delivered=" << delivered << " interval_p95_ms=";
    if (intervals.empty())
        std::cout << "n/a\n";
    else
        std::cout << Percentile(intervals, 95) << '\n';
    Check(delivered != 0, "Motion delivered no frames");

    const auto release = Clock::now();
    preview.Request(false);
    Finish(preview, settings);
    Present(display, preview, 0.f, false, true);
    Check(preview.Identity() == document, "Motion convergence changed document identity");
    std::cout << "settle_ms=" << Milliseconds(Clock::now() - release) << '\n';
}

void CheckPausedMotion(studio::Display& display, studio::Preview& preview, studio::PreviewSettings settings)
{
    using namespace std::chrono_literals;
    const auto document = preview.Identity();
    const auto original = ReadLinear(preview);
    const auto layers = preview.Frame().layers;
    const auto yaw = settings.yaw;
    double maxGap = 0;
    auto lastInput = Clock::now();
    for (int step = 7; step >= 0; --step)
    {
        if (step != 7)
            std::this_thread::sleep_until(lastInput + 16ms);
        settings.yaw = yaw + step;
        const auto now = Clock::now();
        if (step != 7)
            maxGap = std::max(maxGap, Milliseconds(now - lastInput));
        lastInput = now;
        preview.Motion();
        if (preview.Update(settings))
            Present(display, preview, 0.f, false, true);
    }

    // No release event: a stopped wheel or a paused drag must converge on its own.
    while (preview.Busy())
    {
        Check(Clock::now() - lastInput < 30s, "Paused motion did not settle");
        if (preview.Update(settings))
            Present(display, preview, 0.f, false, true);
        if (preview.Busy())
            std::this_thread::sleep_for(1ms);
    }
    const double elapsed = Milliseconds(Clock::now() - lastInput);
    Check(preview.Identity() == document && preview.Pickable() && preview.CanSave() && preview.Width() == kWidth &&
              preview.Height() == kHeight && SameLinear(original, ReadLinear(preview)) &&
              preview.Frame().layers.size() == layers.size() &&
              std::memcmp(layers.data(), preview.Frame().layers.data(), layers.size() * sizeof(rt::FilmAov)) == 0,
          "Paused orbit did not restore the original document, linear frame and picks");
    std::cout << "pause_to_full_ms=" << elapsed << " max_input_gap_ms=" << maxGap << '\n';
}

void CheckReloads(studio::Display& display, studio::Preview& preview, const studio::PreviewSettings& settings,
                  const fs::path& scene, const fs::path& hdr, const fs::path& other, const Linear& reference,
                  const Linear& otherReference)
{
    auto document = preview.Identity();
    // Keep the orbit settings from the drag: Load must reset the camera itself.
    for (unsigned i = 0; i < 8; ++i)
    {
        const bool alternate = !other.empty() && i % 2 == 0;
        const auto& path = alternate ? other : scene;
        preview.Load(path, hdr);
        Finish(preview, settings);
        Check(preview.Identity() > document && preview.SceneFile() == path && preview.SkyFile() == hdr,
              "Reload did not publish a new document for the requested scene and environment");
        document = preview.Identity();
        Present(display, preview, 0.f, false, true);
        Check(SameLinear(ReadLinear(preview), alternate ? otherReference : reference),
              "Reload did not match the scene's independent offline beauty");
        std::size_t freeBytes{}, totalBytes{};
        CheckCuda(cudaMemGetInfo(&freeBytes, &totalBytes), "cudaMemGetInfo");
        std::cout << "reload=" << i + 1 << " document=" << document << " scene=" << (alternate ? "other" : "primary")
                  << " free_bytes=" << freeBytes << " total_bytes=" << totalBytes << '\n';
    }
}

bool IsScene(const fs::path& path)
{
    auto extension = path.extension().native();
    for (auto& c : extension)
        if (c >= L'A' && c <= L'Z')
            c += L'a' - L'A';
    return extension == L".rayscene";
}

void CheckProjectPublication(studio::Display& display, studio::Preview& preview,
                             const studio::PreviewSettings& settings, const Linear& reference)
{
    studio::test::ProjectSandbox sandbox;
    const auto file = sandbox.root / "candidate.peanut";
    const auto id = preview.Identity();
    const auto* document = preview.Document();
    const auto film = preview.Frame().deviceOutput;
    const auto savedBytes = display.ReadLinearBytes(preview.Frame());
    const auto hit = preview.Pick(kWidth / 2, kHeight / 2);
    const auto opened = preview.OpenedSettings();
    const auto source = preview.SourceFiles().scene;
    auto changed = opened;
    changed.exposure = 1.5f;
    const auto saved = studio::SaveProject(file, preview.SourceFiles(), *document, changed);
    const auto stillOriginal = [&]
    {
        return preview.Identity() == id && preview.Document() == document && preview.SourceFiles().project.empty() &&
               preview.SourceFiles().scene == source && preview.OpenedSettings() == opened &&
               preview.Frame().deviceOutput == film;
    };
    struct Rejected
    {
    };
    Pixels rgba;
    for (bool reject : {true, false})
    {
        preview.Load(file, {});
        try
        {
            Finish(preview, settings,
                   [&](const rt::Frame& candidate, const studio::ProjectSettings& state, studio::PreviewSize size)
                   {
                       Check(stillOriginal() && state == changed && candidate.deviceOutput != film &&
                                 display.ReadLinearBytes(candidate) == savedBytes,
                             "Project was published before presentation");
                       if (reject)
                           throw Rejected{};
                       const auto result =
                           display.Present(candidate, size.width, size.height, state.exposure, false, true, &rgba);
                       display.Wait();
                       CheckPresentationResult(result, false, true);
                   });
            Check(!reject, "The failed project was accepted");
        }
        catch (const Rejected&)
        {
            Check(reject && stillOriginal() && !preview.Busy() && !preview.Loading() && preview.Pickable() &&
                      preview.Pick(kWidth / 2, kHeight / 2) == hit &&
                      display.ReadLinearBytes(preview.Frame()) == savedBytes,
                  "Failed project presentation lost the active document, film or picks");
        }
    }
    Check(preview.Identity() > id && preview.SourceFiles().project == saved.project &&
              preview.SourceFiles().revision == saved.revision && preview.OpenedSettings() == changed &&
              SameLinear(ReadLinear(preview), reference),
          "New project and display did not commit together");
    CheckPreviewColor(reference, rgba, changed.exposure);
    Check(preview.CanSave(), "A committed revision should be saveable");
    // A failed edit is different from a failed Open: the document now
    // contains an edit that the last successfully presented film lacks.
    // Use the adopted camera, not the input orbit from the preceding drag.
    auto editing = settings;
    static_cast<studio::ProjectSettings&>(editing) = preview.OpenedSettings();
    auto* selected = preview.Document()->Selected();
    Check(selected != nullptr, "No object selected for failure injection");
    const auto position = selected->position;
    selected->position[0] += 0.125f;
    preview.Request();
    Check(!preview.CanSave(), "Pending edit allowed overwriting the saved project");
    try
    {
        Finish(preview, editing, [](const auto&, const auto&, auto) { throw Rejected{}; });
        Check(false, "Expected failed edit presentation");
    }
    catch (const Rejected&)
    {
        Check(!preview.CanSave() && !preview.Busy() && !preview.Pickable() &&
                  display.ReadLinearBytes(preview.Frame()) == savedBytes,
              "A failed edit can overwrite the last good project");
    }
    selected->position = position;
    preview.Request();
    Finish(preview, editing,
           [&](const rt::Frame& candidate, const studio::ProjectSettings& state, studio::PreviewSize size)
           {
               const auto result = display.Present(candidate, size.width, size.height, state.exposure, false, true);
               display.Wait();
               CheckPresentationResult(result, false, true);
           });
    Check(preview.CanSave(), "Recovered edit is still blocked");
    Check(display.ReadLinearBytes(preview.Frame()) == savedBytes, "Recovered edit differs from the saved project");
    std::cout << "project_publication_rollback=1 edit_save_guard=1 project_exposure=1.5 linear=exact\n";
}

void CheckOutliner()
{
    studio::Workspace scene;
    scene.nodes = {{5, 0, "Root"}, {7, 5, "Parent"}, {9, 7, "Mesh"}};
    auto& instance = scene.instances.emplace_back();
    instance.object.id = 9;
    instance.name = "Node";
    studio::EditorState state;
    state.scene = &scene;
    studio::Outliner tree;
    const auto& rows = tree.Rows(state);
    Check(rows.size() == 3 && rows[2].id == 9 && rows[2].object && rows[2].depth == 2, "Wrong CPUI hierarchy");
    tree.Toggle(1);
    Check(tree.Rows(state).size() == 1, "Collapsing an ancestor did not hide its descendants");
    scene.selected = 9;
    Check(tree.Rows(state).size() == 3 && rows[0].expanded, "Picked object was not revealed");
    instance.name = "Renamed";
    tree.InvalidateLabels();
    Check(static_cast<std::string>(tree.Rows(state)[2].label) == instance.name, "Stale CPUI label");
    tree.Toggle(1);
    ++state.document;
    scene.nodes.clear();
    Check(tree.Rows(state).size() == 2 && !rows[0].object && rows[1].id == 9, "Stale tree after document change");
    std::cout << "cpui_outliner=passed\n";
}
// A second host exercises the real editor workflow without drawing window controls.
void CheckController(const fs::path& scene, const fs::path& hdr)
{
    struct Host final : studio::EditorHost
    {
        unsigned presented{}, prompts{};
        std::uint64_t output{};
        float exposure{};
        bool denoise{}, interop{}, rejectNext{}, expectFast{};

        studio::Display storage{1280 * 720};
        fs::path destination;
        fs::path Choose(studio::FileDialog dialog) override
        {
            if (dialog == studio::FileDialog::Save && !destination.empty())
                return destination;
            throw std::runtime_error("Unexpected file chooser");
        }
        ResourceChoice AskResource(const fs::path&, bool) override { throw std::runtime_error("Unexpected relink"); }
        studio::DocumentSession::ReplacementChoice AskReplacement() override
        {
            ++prompts;
            return studio::DocumentSession::ReplacementChoice::Cancel;
        }
        Presented Present(const rt::Frame& frame, unsigned width, unsigned height, float ev, bool filter,
                          bool share) override
        {
            Check(frame.deviceOutput && frame.layers.size() == (expectFast ? 0 : size_t{width} * height),
                  "Controller submitted an invalid frame");
            if (std::exchange(rejectNext, false))
                throw std::runtime_error("Rejected redisplay");
            CheckPresentationResult(storage.Present(frame, width, height, ev, filter, share), filter, share);
            ++presented;
            output = frame.deviceOutput;
            exposure = ev;
            denoise = filter;
            interop = share;
            return {share, {}};
        }
    } host;

    studio::test::ProjectSandbox sandbox;
    studio::EditorController editor(host, host.storage.Targets());
    auto& state = editor.State();
    const auto settle = [&]
    {
        const auto deadline = Clock::now() + 60s;
        do
        {
            Check(Clock::now() < deadline, "Controller did not settle");
            editor.Update();
            editor.BeginFrame();
            Check(state.error.empty(), state.error.c_str());
            std::this_thread::yield();
        } while (state.busy);
    };

    editor.Open({scene, hdr});
    editor.BeginFrame();
    Check(state.loading && !state.Commands().open && !state.Commands().saveAs, "File operation left commands enabled");
    settle();
    Check(host.presented == 1 && state.width == kWidth && state.height == kHeight && state.pickable && !state.dirty &&
              state.Commands().saveAs,
          "Document was not adopted");
    const auto document = state.document;
    const auto output = host.output;
    state.display = {1.5f, true, false};
    editor.Apply({});
    editor.BeginFrame();
    Check(host.presented == 2 && host.output == output && host.exposure == 1.5f && host.denoise && !host.interop &&
              !state.busy && state.pickable && state.dirty,
          "Display changes must reuse the published film");
    editor.Open({scene, hdr});
    editor.BeginFrame();
    Check(host.prompts == 1 && !state.busy && state.document == document && state.dirty,
          "Cancelling replacement discarded the current document");

    state.sampling.samples = 2;
    editor.Apply({});
    editor.BeginFrame();
    Check(state.busy && !state.pickable && !state.Commands().save, "Sampling edit left stale picks or save enabled");
    settle();
    Check(host.presented == 3 && host.output != output && state.pickable && state.Commands().save,
          "Sampling edit did not publish the other slot");

    const auto previous = host.output;
    host.rejectNext = true;
    state.display.exposure = 0.5f;
    state.sampling.samples = 3;
    bool rejected = false;
    try
    {
        editor.Apply({});
    }
    catch (const std::runtime_error& error)
    {
        if (std::string_view(error.what()) != "Rejected redisplay")
            throw;
        rejected = true;
    }
    editor.BeginFrame();
    Check(rejected && state.busy && !state.pickable && !state.Commands().save && !state.Commands().saveAs,
          "Failed redisplay lost the sampling request or left stale picks or save enabled");
    settle();
    Check(host.presented == 4 && host.output != previous && host.exposure == 0.5f && state.pickable &&
              state.Commands().save,
          "Queued sampling edit did not recover after failed redisplay");

    state.sampling.outputWidth = 3840;
    state.sampling.outputHeight = 2160;
    editor.Apply({});
    editor.BeginFrame();
    Check(!state.pickable && !state.canSave && state.frameWidth == kWidth && state.frameHeight == kHeight,
          "Pending resize changed the displayed composition or allowed stale picks");
    settle();
    Check(state.width == 1280 && state.height == 720 && state.frameWidth == 3840 && state.frameHeight == 2160 &&
              state.pickable && state.dirty,
          "4K output did not fit the preview budget");
    host.destination = sandbox.root / "landscape.peanut";
    editor.Apply({.saveAs = true});
    settle();
    auto raster = studio::OpenProject(host.destination).settings.render;
    Check(!state.dirty && raster.width == 3840 && raster.height == 2160, "Saving changed the output resolution");
    raster.width = 1280;
    raster.height = 720;
    const auto reference = rt::RenderOffline(scene, hdr, studio::BinaryDirectory() / "Probe.ptx", raster).beauty;
    Check(SameLinear(ReadLinear(reinterpret_cast<const void*>(host.output), reference.size()), reference),
          "Scaled 4K preview differs from an offline render at the same raster size");

    state.sampling.outputWidth = 321;
    state.sampling.outputHeight = 517;
    state.display.interop = true;
    editor.Apply({});
    settle();
    Check(state.width == 321 && state.height == 517 && state.pickable && state.dirty, "Portrait preview failed");
    const auto last = studio::viewport::PickPixel({0, 0, 642, 1034}, 641, 1033, state.width, state.height);
    Check(last && last->x == 320 && last->y == 516, "Portrait picking used output or old dimensions");
    editor.Apply({.pickX = last->x, .pickY = last->y});
    const auto portrait = sandbox.root / "portrait.peanut";
    host.destination = portrait;
    editor.Apply({.saveAs = true});
    settle();
    editor.Open({sandbox.root / "landscape.peanut"});
    settle();
    Check(state.document != document && !state.dirty && state.sampling.outputWidth == 3840 &&
              state.sampling.outputHeight == 2160 && state.width == 1280 && state.height == 720 && state.pickable,
          "Reopening a large project lost output dimensions or published a stale raster");
    editor.Open({portrait});
    settle();
    Check(!state.dirty && state.frameWidth == 321 && state.frameHeight == 517 && state.width == 321 &&
              state.height == 517 && state.pickable,
          "Reopening portrait project failed");
    host.expectFast = true;
    state.sampling.yaw = 2;
    editor.Apply({.motion = true});
    const auto deadline = Clock::now() + 60s;
    while (state.width == 321)
    {
        Check(Clock::now() < deadline, "Portrait motion timed out");
        editor.Update();
        editor.BeginFrame();
        Check(state.error.empty(), state.error.c_str());
        std::this_thread::yield();
    }
    Check(state.width == 160 && state.height == 258 && state.frameWidth == 321 && state.frameHeight == 517 &&
              !state.pickable && !state.canSave,
          "Fast portrait preview lost composition or enabled stale picks");
    host.expectFast = false;
    editor.Apply({.released = true});
    settle();
    Check(state.width == 321 && state.height == 517 && state.pickable && state.canSave, "Portrait refinement failed");
    host.storage.Wait();
    std::cout
        << "output_roundtrip=3840x2160 preview=1280x720 linear=exact portrait=321x517 fast=160x258 edge_pick=passed\n";
    std::cout
        << "editor_controller=passed display_reuse=1 replacement_cancelled=1 sampling_refresh=1 redisplay_recovery=1\n";
}

void Run(const fs::path& scene, const fs::path& hdr, const fs::path& other, Clock::time_point initStart)
{
    // Unlike glTF import, loading compiled scenes needs no external process or temporary output.
    Check(IsScene(scene) && (other.empty() || IsScene(other)), "Expected .rayscene inputs");
    studio::Display display(kWidth * kHeight);
    studio::Preview preview;
    studio::PreviewSettings settings;
    settings.render = {kWidth, kHeight, 8, 42, 4, 64, 0, 1, 0, true};
    settings.targets = display.Targets();
    preview.Load(scene, hdr);
    Finish(preview, settings);
    Check(preview.Document() && preview.Identity() != 0, "Initial preview has no document");
    Present(display, preview, 0.f, false, true);
    std::cout << "init_to_first_frame_ms=" << Milliseconds(Clock::now() - initStart) << '\n';

    cudaPointerAttributes attributes{};
    CheckCuda(cudaPointerGetAttributes(&attributes, DeviceOutput(preview.Frame())), "cudaPointerGetAttributes");
    Check(attributes.type == cudaMemoryTypeDevice, "Frame output is not CUDA device memory");
    CheckCuda(cudaSetDevice(attributes.device), "cudaSetDevice");
    const auto original = ReadLinear(preview);
    const auto ptx = studio::BinaryDirectory() / "Probe.ptx";
    const auto reference = rt::RenderOffline(scene, hdr, ptx, settings.render).beauty;
    Check(SameLinear(original, reference), "Device beauty differs byte-for-byte from the offline beauty");
    const auto otherReference = other.empty() ? Linear{} : rt::RenderOffline(other, hdr, ptx, settings.render).beauty;
    if (!other.empty())
        std::cout << "offline_references_differ=" << !SameLinear(reference, otherReference) << '\n';
    CheckTileReuse(preview, settings, original);
    CheckPresentation(display, preview, original);
    CheckFailedResize(display, preview);
    CheckPresentationBurst(display, preview);
    CheckInteropCancellation();
    TimeHotPresentation(display, preview, true);
    TimeHotPresentation(display, preview, false);
    CheckPublication(display, preview, settings, scene, hdr, other.empty() ? scene : other, original);
    CheckMotion(display, preview, settings);
    CheckPausedMotion(display, preview, settings);
    CheckReloads(display, preview, settings, scene, hdr, other, reference, otherReference);

    CheckProjectPublication(display, preview, settings, reference);

    // No more polling: exercise Preview's cancellation and join while Display still owns the buffers.
    display.Wait();
    preview.Request(false);
    Check(!preview.Update(settings) && preview.Busy(), "Expected a pending render at shutdown");
}
}

int wmain(int argc, wchar_t** argv)
{
    const auto mode = argc >= 2 ? std::wstring_view(argv[1]) : std::wstring_view{};
    const bool drop = mode == L"--drop";
    const bool interopFailures = mode == L"--interop-failures";
    const bool valid = interopFailures ? argc == 2 : drop ? argc == 4 || argc == 5 : argc == 3 || argc == 4;
    if (!valid)
    {
        std::cerr << "Usage: <display-test> scene.rayscene environment.hdr [other.rayscene]\n"
                  << "       <display-test> --drop SHA256 (project.peanut | model.glb environment.hdr)\n"
                  << "       <display-test> --interop-failures\n";
        return 2;
    }
    try
    {
        const auto initStart = Clock::now();
        Peanut::Application app({"Studio display check", 800, 600});
        if (interopFailures)
        {
            CheckCuda(cudaSetDevice(0), "cudaSetDevice");
            CheckInteropFailures();
        }
        else if (drop)
        {
            std::string digest;
            for (const wchar_t c : std::wstring_view(argv[2]))
            {
                Check(c < 128, "Expected an ASCII digest");
                digest += static_cast<char>(c);
            }
            const std::vector<fs::path> files(argv + 3, argv + argc);
            studio::test::CheckDrop(app, files, digest);
        }
        else
        {
            Run(argv[1], argv[2], argc == 4 ? fs::path(argv[3]) : fs::path{}, initStart);
            CheckOutliner();
            CheckController(argv[1], argv[2]);
        }
    }
    catch (const std::exception& error)
    {
        std::cerr << "Studio display check: " << error.what() << '\n';
        return 1;
    }
    std::cout << "Studio display check passed\n";
    return 0;
}
