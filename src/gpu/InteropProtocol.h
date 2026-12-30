#pragma once

#include <cstdint>

namespace rt::display
{
// One external buffer, one pair of binary semaphores. Pending includes
// the initial Vulkan release as well as each copy + release submission.
enum class BufferState : unsigned
{
    Initial,
    Pending,
    Free,
    Writing,
    Signaled,
    Ready,
    Retired,
    Destroyed,
    Invalid
};
enum class Event : unsigned
{
    Release,
    Fence,
    Acquire,
    Signal,
    Sync,
    Copy,
    Drain,
    Destroy
};

// Validate before queueing work. Commit the returned buffer state only on success.
constexpr BufferState Next(BufferState state, Event event) noexcept
{
    switch (event)
    {
    case Event::Release:
        return state == BufferState::Initial ? BufferState::Pending : BufferState::Invalid;
    case Event::Fence:
        return state == BufferState::Pending ? BufferState::Free : BufferState::Invalid;
    case Event::Acquire:
        return state == BufferState::Free ? BufferState::Writing : BufferState::Invalid;
    case Event::Signal:
        return state == BufferState::Writing ? BufferState::Signaled : BufferState::Invalid;
    case Event::Sync:
        return state == BufferState::Signaled ? BufferState::Ready : BufferState::Invalid;
    case Event::Copy:
        return state == BufferState::Ready ? BufferState::Pending : BufferState::Invalid;
    case Event::Drain:
        return state == BufferState::Writing || state == BufferState::Signaled ? BufferState::Retired
                                                                               : BufferState::Invalid;
    case Event::Destroy:
        return state == BufferState::Initial || state == BufferState::Free || state == BufferState::Ready ||
                       state == BufferState::Retired
                   ? BufferState::Destroyed
                   : BufferState::Invalid;
    }
    return BufferState::Invalid;
}

struct Version
{
    std::uint64_t document{}, revision{};
    bool operator==(const Version&) const = default;
};
}
