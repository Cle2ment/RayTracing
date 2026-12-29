#pragma once

#include "TriangleEmitter.h"

#include <vector>

namespace rt
{
	struct ScenePacket;

	// Returns world-space emitters ordered by dense instance and primitive index.
	[[nodiscard]] std::vector<TriangleEmitter> BuildTriangleLights(const ScenePacket& scene);
}
