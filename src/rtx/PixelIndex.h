#pragma once

namespace rt
{
static_assert(sizeof(unsigned) == 4 && ~0u == 0xffffffffu);

constexpr bool ValidLaunch(unsigned width, unsigned height, unsigned long long rayCount)
{
    const auto area = static_cast<unsigned long long>(width) * height;
    return width != 0 && height != 0 && area <= 0xffffffffull && area == rayCount;
}

#if defined(__CUDACC__)
__host__ __device__
#endif
    constexpr unsigned PixelIndex(unsigned x, unsigned y, unsigned width)
{
    return y * width + x;
}
}
