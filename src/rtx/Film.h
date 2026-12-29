#pragma once

#include "Probe.h"

namespace rt
{
	// Optional film layers. Geometric channels use the pixel center; radiometric
	// channels use the same jittered paths as the beauty image.
	struct FilmAov
	{
		Vec3 albedo, normal, direct, indirect, emission;
		float depth;
		unsigned material, objectLow, objectHigh;
	};

	struct FilmSum
	{
		double direct[3], indirect[3], emission[3];
	};

	static_assert(sizeof(FilmAov) == 76 && sizeof(FilmSum) == 72);
}
