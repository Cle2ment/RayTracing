#pragma once

#include <cuda.h>
#include <optix_stubs.h>

#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <string>

#define CUDA(call) ::rt::detail::Check((call), #call)
#define OPTIX(call) ::rt::detail::Check((call), #call)

namespace rt::detail
{
inline void Check(CUresult result, const char* call)
{
    if (result == CUDA_SUCCESS)
        return;
    const char* reason = nullptr;
    cuGetErrorString(result, &reason);
    throw std::runtime_error(std::string(call) + ": " + (reason ? reason : "CUDA error"));
}

inline void Check(OptixResult result, const char* call, const char* log = "")
{
    if (result != OPTIX_SUCCESS)
        throw std::runtime_error(std::string(call) + ": " + optixGetErrorString(result) + " " + log);
}

template <typename Result> void Release(Result result, const char* operation) noexcept
{
    if (result != 0)
        std::fprintf(stderr, "[cleanup] %s failed (%d)\n", operation, static_cast<int>(result));
}

using Clock = std::chrono::steady_clock;

inline double Milliseconds(Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

struct Buffer
{
    CUdeviceptr data{};
    size_t capacity{};
    double uploadMs{};

    Buffer() = default;
    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;

    ~Buffer()
    {
        if (data)
            Release(cuMemFree(data), "cuMemFree");
    }

    void Reserve(size_t bytes)
    {
        if (bytes <= capacity)
            return;
        if (data)
            CUDA(cuMemFree(data));
        data = 0;
        capacity = 0;
        CUDA(cuMemAlloc(&data, bytes));
        capacity = bytes;
    }

    void Upload(const void* src, size_t bytes)
    {
        Reserve(bytes);
        const auto start = Clock::now();
        CUDA(cuMemcpyHtoD(data, src, bytes));
        uploadMs = Milliseconds(start);
    }
};
}
