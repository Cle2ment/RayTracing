#pragma once

#include <cstdint>

namespace rt::display
{
    // One external buffer, one pair of binary semaphores. Pending includes
    // the initial Vulkan release as well as each copy + release submission.
    enum class Phase : unsigned { Initial, Pending, Free, Writing, Signaled, Ready, Retired, Destroyed, Invalid };
    enum class Event : unsigned { Release, Fence, Acquire, Signal, Sync, Copy, Drain, Destroy };

    // Validate before queueing work. Commit the returned phase only on success.
    constexpr Phase Next(Phase phase, Event event) noexcept
    {
        switch (event)
        {
        case Event::Release: return phase == Phase::Initial ? Phase::Pending : Phase::Invalid;
        case Event::Fence:   return phase == Phase::Pending ? Phase::Free : Phase::Invalid;
        case Event::Acquire: return phase == Phase::Free ? Phase::Writing : Phase::Invalid;
        case Event::Signal:  return phase == Phase::Writing ? Phase::Signaled : Phase::Invalid;
        case Event::Sync:    return phase == Phase::Signaled ? Phase::Ready : Phase::Invalid;
        case Event::Copy:    return phase == Phase::Ready ? Phase::Pending : Phase::Invalid;
        case Event::Drain:
            return phase == Phase::Writing || phase == Phase::Signaled ? Phase::Retired : Phase::Invalid;
        case Event::Destroy:
            return phase == Phase::Initial || phase == Phase::Free || phase == Phase::Ready || phase == Phase::Retired
                ? Phase::Destroyed : Phase::Invalid;
        }
        return Phase::Invalid;
    }

    struct Version
    {
        std::uint64_t document{}, revision{};
        bool operator==(const Version&) const = default;
    };
}
