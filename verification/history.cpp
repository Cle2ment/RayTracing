// The same sequence model runs as a deterministic test and as a libFuzzer target.
#include "../src/project/History.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <span>
#include <vector>

namespace
{
struct State
{
    unsigned slot;
    std::size_t revision;
    bool changedScene;
};

// A linear timeline plus a cursor, independent of History's two stacks.
void Check(std::span<const std::uint8_t> operations)
{
    studio::History history;
    studio::Workspace workspace{};
    std::vector<State> states{{0, 0, false}};
    std::size_t cursor = 0, saved = 0;
    for (std::size_t i = 0; i < operations.size(); ++i)
    {
        const auto byte = operations[i];
        const auto require = [i, byte](bool condition)
        {
            if (!condition)
            {
                std::cerr << "History mismatch at step " << i << ", command " << unsigned(byte) << '\n';
                std::abort();
            }
        };
        switch (byte & 7)
        {
        case 0:
            require(history.Undo(workspace) == (cursor > 0));
            if (cursor > 0)
                --cursor;
            break;
        case 1:
            require(history.Redo(workspace) == (cursor + 1 < states.size()));
            if (cursor + 1 < states.size())
                ++cursor;
            break;
        case 2:
            history.MarkSaved();
            saved = states[cursor].revision;
            break;
        default:
        {
            // Selection-only edits can merge with a scene change. Cancellation must
            // preserve both the redo branch and the oldest step at capacity.
            const unsigned value = byte >> 4;
            const bool scene = (byte & 8) != 0;
            const bool merge = (byte & 1) != 0;
            history.Before(workspace, 1, scene);
            workspace.slot = value;
            if (merge)
            {
                history.Before(workspace, 1, true);
                ++workspace.slot;
            }
            if ((byte & 7) == 3 || (byte & 7) == 4)
            {
                history.Cancel(workspace);
                break;
            }
            history.EndGroup();
            states.resize(cursor + 1);
            states.push_back({value + unsigned(merge), i + 1, scene || merge});
            if (states.size() > studio::History::kCapacity + 1)
                states.erase(states.begin());
            cursor = states.size() - 1;
            break;
        }
        }
        require(workspace.slot == states[cursor].slot);
        require(history.Dirty() == (states[cursor].revision != saved));
        require(history.CanUndo() == (cursor > 0));
        require(history.CanRedo() == (cursor + 1 < states.size()));
        require(history.UndoAffectsScene() == (cursor > 0 && states[cursor].changedScene));
        require(history.RedoAffectsScene() == (cursor + 1 < states.size() && states[cursor + 1].changedScene));
    }
}
}

#ifdef PEANUT_FUZZ_HISTORY
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    Check({data, size});
    return 0;
}
#else
int main()
{
    std::array<std::uint8_t, 1024> operations{};
    std::uint32_t state = 42;
    for (unsigned run = 0; run < 64; ++run)
    {
        for (auto& byte : operations)
        {
            state = state * 1664525u + 1013904223u;
            byte = static_cast<std::uint8_t>(state >> 24);
        }
        Check(operations);
    }
    std::cout << "History: 64 sequences of 1024 edits, cancellations, saves and traversals passed\n";
}
#endif
