#pragma once

#include "Probe.h"

namespace rt
{
// Plain shared host/PTX layout. Offsets are element indices, not byte offsets.
struct TextureView
{
    unsigned long long handle; // Point-sampled CUDA RGBA array, unnormalized coordinates.
    unsigned width, height, wrapS, wrapT, mag;
};

struct DeviceMaterial
{
    Vec3 baseColor;
    float alpha, metallic, roughness;
    Vec3 emissive;
    float normalScale, occlusionStrength, alphaCutoff;
    unsigned alphaMode, doubleSided;
    TextureView textures[5]; // base color, metallic-roughness, emission, normal, occlusion
};

struct VertexAttributes
{
    Vec3 normal, tangent;
    float sign, u, v;
};

struct MaterialInstance
{
    unsigned vertices, slots, overrides, overrideCount;
    float handedness;
};

struct MaterialOverride
{
    unsigned slot, material;
};

struct MaterialTable
{
    const MaterialInstance* instances;
    const VertexAttributes* vertices;
    const unsigned* slots;
    const MaterialOverride* overrides;
    const DeviceMaterial* materials;
};

struct MaterialSample
{
    Vec3 baseColor, emissive, normal;
    float alpha, metallic, roughness, occlusion;
    unsigned material;
};

static_assert(sizeof(TextureView) == 32 && sizeof(DeviceMaterial) == 216);
static_assert(sizeof(VertexAttributes) == 36 && sizeof(MaterialInstance) == 20);
static_assert(sizeof(MaterialTable) == 40 && sizeof(MaterialSample) == 56);
}
