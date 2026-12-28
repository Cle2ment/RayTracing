#include "DisplayKernel.h"

namespace studio
{
namespace
{
    constexpr unsigned kBlock = 256;

    __device__ bool Valid(float3 c)
    {
        return isfinite(c.x) && isfinite(c.y) && isfinite(c.z) && c.x >= 0 && c.y >= 0 && c.z >= 0;
    }

    __global__ void ExpandKernel(const float3* linear, float4* input, unsigned count, unsigned* invalid)
    {
        const unsigned i = blockIdx.x * blockDim.x + threadIdx.x;
        if (i >= count)
            return;
        const float3 c = linear[i];
        if (!Valid(c))
            atomicExch(invalid, 1u);
        input[i] = make_float4(c.x, c.y, c.z, 1.f);
    }

    __device__ unsigned char Channel(float c, double gain)
    {
        const double exposed = gain * c;
        const float x = gain == 1 ? c / (1.f + c) : static_cast<float>(exposed / (1. + exposed));
        const float srgb = x <= .0031308f ? 12.92f * x : 1.055f * powf(x, 1.f / 2.4f) - .055f;
        return static_cast<unsigned char>(fminf(255.f, srgb * 255.f + .5f));
    }

    __global__ void EncodeKernel(const float3* linear, const float4* filtered, uchar4* rgba,
                                 unsigned count, double gain, unsigned* invalid)
    {
        const unsigned i = blockIdx.x * blockDim.x + threadIdx.x;
        if (i >= count)
            return;
        const float3 c = filtered ? make_float3(filtered[i].x, filtered[i].y, filtered[i].z) : linear[i];
        if (!Valid(c))
        {
            atomicExch(invalid, 1u);
            return;
        }
        rgba[i] = make_uchar4(Channel(c.x, gain), Channel(c.y, gain), Channel(c.z, gain), 255);
    }
}

cudaError_t Expand(const float3* linear, float4* input, unsigned count, unsigned* invalid, cudaStream_t stream)
{
    ExpandKernel<<<(count + kBlock - 1) / kBlock, kBlock, 0, stream>>>(linear, input, count, invalid);
    return cudaGetLastError();
}

cudaError_t Encode(const float3* linear, const float4* filtered, uchar4* rgba, unsigned count,
                   double gain, unsigned* invalid, cudaStream_t stream)
{
    EncodeKernel<<<(count + kBlock - 1) / kBlock, kBlock, 0, stream>>>(linear, filtered, rgba, count, gain, invalid);
    return cudaGetLastError();
}
}
