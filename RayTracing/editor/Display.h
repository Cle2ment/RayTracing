#pragma once

#include "Preview.h"

#include <memory>
#include <string>
#include <vector>

namespace studio
{
    struct Presentation
    {
        void* texture{};
        bool interop{};
        std::string warning;
    };

    // Graphics thread only. Construct before Preview: its worker must join
    // before either of the two borrowed linear film buffers is freed.
    class Display
    {
    public:
        Display(unsigned width, unsigned height);
        ~Display();
        Display(const Display&) = delete;
        Display& operator=(const Display&) = delete;

        DisplayTargets Targets() const;
        Presentation Present(const rt::Frame& frame, unsigned width, unsigned height,
            float exposure, bool denoise, bool interop, std::vector<std::uint32_t>* capture = nullptr);
        Digest LinearDigest(const rt::Frame& frame);
        void Wait();

    private:
        struct State;
        std::unique_ptr<State> m_State;
    };
}
