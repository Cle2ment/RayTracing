#pragma once

#include <cuda_runtime.h>

namespace studio
{
    // Linear film is packed RGB. OptiX takes a separate float4 input/output pair.
    cudaError_t Expand(const float3* linear, float4* input, unsigned count,
                       unsigned* invalid, cudaStream_t stream);
    cudaError_t Encode(const float3* linear, const float4* filtered, uchar4* rgba, unsigned count,
                       double gain, unsigned* invalid, cudaStream_t stream);
}
