#pragma once

#include "Probe.h"
#include "Materials.h"
#include "Environment.h"
#include "Film.h"
#include "TriangleEmitter.h"
#include <optix.h>
#include <cstddef>

namespace rt
{
struct ProbeGeometry
{
    const Vec3* positions;
    const Triangle* triangles;
    unsigned vertexCount;
    unsigned triangleCount;
};
static_assert(sizeof(ProbeGeometry) == 24 && offsetof(ProbeGeometry, vertexCount) == 16);

struct PathLaunch
{
    const TriangleEmitter* lights;
    unsigned lightCount, bounces;
    double* accumulation; // Interleaved RGB, null for single-batch tiles.
    ProbeRay dx, dy;
    unsigned firstSample;
    FilmAov* aovs; // Null for beauty-only rendering.
    FilmSum* sums; // Only present when AOVs span multiple launches.
    float skyCos, skySin, nearClip;
    unsigned* rayCounts; // Optional per-pixel OptiX trace calls, including shadows.
};

struct LaunchParams
{
    OptixTraversableHandle scene;
    const ProbeGeometry* geometries; // In IAS input order, not indexed by instance ID.
    const ProbeRay* rays;
    ProbeHit* hits;
    unsigned instanceCount;
    bool indicesOnly;
    MaterialTable table;
    MaterialSample* samples;       // Null for the unfiltered geometry probe.
    EnvironmentLaunch environment; // Null output for non-lighting passes.
    PathLaunch path;
};
static_assert(sizeof(bool) == 1 && offsetof(LaunchParams, instanceCount) == 32 &&
              offsetof(LaunchParams, indicesOnly) == 36 && offsetof(LaunchParams, table) == 40 &&
              offsetof(LaunchParams, samples) == 80 && offsetof(LaunchParams, environment) == 88 &&
              offsetof(LaunchParams, path) == 128 && sizeof(LaunchParams) == 248);
static_assert(offsetof(PathLaunch, aovs) == 80 && offsetof(PathLaunch, sums) == 88 &&
              offsetof(PathLaunch, skyCos) == 96 && offsetof(PathLaunch, skySin) == 100 &&
              offsetof(PathLaunch, nearClip) == 104 && offsetof(PathLaunch, rayCounts) == 112 &&
              sizeof(PathLaunch) == 120);
}
