#pragma once

#include "ScenePacket.h"

namespace rt
{
// The dense OptiX ID indexes ScenePacket::objects; document IDs stay 64-bit.
[[nodiscard]] std::vector<Instance> TraceInstances(const ScenePacket& scene);

struct SurfaceHit
{
    uint64_t object;
    unsigned mesh, slot, material;
    Vec3 shadingNormal;
    UV uv;
    bool hasUV;
};

// Resolve a valid closest hit; miss records never reference scene arrays.
[[nodiscard]] SurfaceHit ResolveHit(const ScenePacket& scene, const ProbeHit& hit);
}
