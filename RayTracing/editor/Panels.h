#pragma once

#include <cstdint>
#include <string>

namespace studio
{
	struct Workspace;

	struct PanelState
	{
		Workspace* scene{};
		std::string sceneName, environmentName, status, error;
		void* texture{};
		unsigned width{}, height{};
		bool busy{}, pickable{};
		float exposure{}, intensity = 1, rotation{}, yaw{}, pitch{}, zoom = 1;
		std::uint64_t camera{}, document{};
		int samples = 8, bounces = 4;
		bool denoise = false, interop = true;
	};

	struct Actions
	{
		bool openScene{}, openEnvironment{}, render{}, display{}, dismiss{};
		int pickX = -1, pickY = -1;
		bool motion{};       // Live input changed the preview this frame.
		bool sceneChanged{}; // Workspace geometry or material data changed.
	};

	void Style();
	Actions Draw(PanelState& state);
}
