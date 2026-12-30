#pragma once

// Plain mesh data shared by the importer, CPU tests and the OptiX device program.
// Indices are zero-based. The material slot belongs to the primitive, not the instance.
namespace rt
{
struct Vec3
{
    float x, y, z;
};

struct Triangle
{
    unsigned indices[3];
    unsigned materialSlot;
};

struct Instance
{
    unsigned id;
    float transform[12]; // Row-major object-to-world 3x4.
    unsigned mesh = 0;   // Index in the session's mesh span.
};

struct ProbeRay
{
    Vec3 origin, direction;
};

struct ProbeHit
{
    unsigned hit, instanceId, primitiveIndex;
    float t;
    Vec3 barycentrics, worldNormal;
};

static_assert(sizeof(Vec3) == 12 && sizeof(Triangle) == 16);
static_assert(sizeof(ProbeRay) == 24 && sizeof(ProbeHit) == 40);
}
