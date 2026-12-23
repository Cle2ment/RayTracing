#pragma once

#include "Probe.h"
#include <optix.h>

namespace rt
{
	struct LaunchParams
	{
		OptixTraversableHandle scene;
		const Vec3* positions;
		const Triangle* triangles;
		const ProbeRay* rays;
		ProbeHit* hits;
	};
	static_assert(sizeof(LaunchParams) == 40);
}
