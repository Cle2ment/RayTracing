#pragma once

#include "Probe.h"
#include <optix.h>
#include <cstddef>

namespace rt
{
	struct LaunchParams
	{
		OptixTraversableHandle scene;
		const Vec3* positions;
		const Triangle* triangles;
		const ProbeRay* rays;
		ProbeHit* hits;
		bool indicesOnly;
	};
	static_assert(sizeof(bool) == 1 && offsetof(LaunchParams, indicesOnly) == 40
		&& sizeof(LaunchParams) == 48);
}
