#pragma once

// ─── Mathematical Constants ───
inline constexpr float kPi = 3.14159265358979323846f;

// ─── Epsilon Constants ───
inline constexpr float kSelfIntersectionEpsilon  = 0.0001f; // normal offset for ray self-intersection avoidance
inline constexpr float kDenominatorEpsilon       = 0.0001f; // GGX_G1 division guard
inline constexpr float kRoughnessMin             = 0.001f;  // minimum roughness for microfacet stability
inline constexpr float kNdotMin                  = 0.001f;  // minimum dot(N,*) for microfacet stability
inline constexpr float kRussianRouletteThreshold = 0.001f;  // path termination probability threshold
inline constexpr float kSpecDenominatorEps       = 0.001f;  // specular BRDF denominator guard

// ─── Luminance Constants (BT.709) ───
inline constexpr float kLuminanceR = 0.2126f;
inline constexpr float kLuminanceG = 0.7152f;
inline constexpr float kLuminanceB = 0.0722f;

// ─── Algorithmic Constants ───
inline constexpr float kONBThreshold      = 0.9999f;  // BuildONB degeneracy check
inline constexpr int   kBVHMaxStackDepth  = 64;       // BVH traversal stack (supports ~2^64 spheres)

// ─── Unit Conversion ───
inline constexpr int kBytesPerMB = 1024 * 1024;
