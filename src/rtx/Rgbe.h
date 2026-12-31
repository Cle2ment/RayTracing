#pragma once

#include "Environment.h"
#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>

namespace rt::detail
{
// Keep the scalar contract in sync with Rgbe.zig and Rgbe.asm, including nested RGB offsets.
static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559);
static_assert(std::is_standard_layout_v<Vec3> && std::is_standard_layout_v<EnvironmentTexel> &&
              std::is_trivially_copyable_v<EnvironmentTexel>);
static_assert(offsetof(Vec3, x) == 0 && offsetof(Vec3, y) == 4 && offsetof(Vec3, z) == 8);
static_assert(sizeof(EnvironmentTexel) == 24 && alignof(EnvironmentTexel) == 4);
static_assert(offsetof(EnvironmentTexel, radiance) == 0 && offsetof(EnvironmentTexel, pdf) == 12 &&
              offsetof(EnvironmentTexel, threshold) == 16 && offsetof(EnvironmentTexel, alias) == 20);
static_assert(std::is_same_v<decltype(EnvironmentTexel::alias), std::uint32_t>);

// One validated RLE scanline: four byte planes (R, G, B, E), each width bytes.
// Only radiance is written; the sampling table is built after all rows.
void DecodeRgbeRow(const std::uint8_t* row, std::uint32_t width, EnvironmentTexel* output);

const char* RgbeBackend();

#if defined(PN_RGBE_ZIG) && defined(PN_RGBE_ASM)
#error "Choose a single RGBE decoder"
#elif defined(PN_RGBE_ASM)
// A ceiling can exercise the narrower paths but cannot enable unsupported instructions.
enum class RgbeLimit
{
    Scalar,
    Avx2,
    Avx512
};
void DecodeRgbeRowLimited(const std::uint8_t* row, std::uint32_t width, EnvironmentTexel* output, RgbeLimit limit);
#endif
}
