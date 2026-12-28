#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>

namespace studio::viewport
{
	struct ViewInput
	{
		float yaw{}, pitch{}, zoom = 1;
		bool operator==(const ViewInput&) const = default;
	};

	constexpr bool CanNavigate(bool hasScene, std::uint64_t camera)
	{
		return hasScene && camera == 0;
	}

	inline ViewInput OrbitDrag(ViewInput view, float dx, float dy, bool dragging, bool justPressed)
	{
		if (!dragging || justPressed || !std::isfinite(dx) || !std::isfinite(dy))
			return view;
		// Drag the model in screen space: positive X is right, positive Y is down.
		constexpr float degreesPerPixel = .32f;
		if (dx != 0)
			view.yaw = std::remainder(view.yaw - dx * degreesPerPixel, 360.0f);
		if (dy != 0)
			view.pitch = std::clamp(view.pitch + dy * degreesPerPixel, -89.0f, 89.0f);
		return view;
	}

	inline ViewInput ZoomWheel(ViewInput view, float steps)
	{
		if (steps != 0 && std::isfinite(steps))
			view.zoom = std::clamp(view.zoom * std::pow(1.14f, steps), .1f, 10.0f);
		return view;
	}

	struct Rect
	{
		float x{}, y{}, width{}, height{};
	};

	inline Rect FitImage(Rect canvas, unsigned width, unsigned height)
	{
		if (!width || !height || !(canvas.width > 0 && canvas.height > 0))
			return {};
		const auto scale = std::min(double(canvas.width) / width, double(canvas.height) / height);
		const auto w = static_cast<float>(width * scale);
		const auto h = static_cast<float>(height * scale);
		return {canvas.x + (canvas.width - w) * .5f, canvas.y + (canvas.height - h) * .5f, w, h};
	}

	struct Pixel
	{
		int x{}, y{};
		bool operator==(const Pixel&) const = default;
	};

	inline std::optional<Pixel> PickPixel(Rect image, float x, float y, unsigned width, unsigned height)
	{
		constexpr auto limit = static_cast<unsigned>(std::numeric_limits<int>::max());
		// Use the same half-open rectangle as the draw. Pixel rows start at the top.
		if (!width || !height || width > limit || height > limit ||
			!(x >= image.x && y >= image.y && x < image.x + image.width && y < image.y + image.height))
			return std::nullopt;
		const auto column = (double(x) - image.x) * width / image.width;
		const auto row = (double(y) - image.y) * height / image.height;
		return Pixel{static_cast<int>(std::min(column, double(width - 1))),
			static_cast<int>(std::min(row, double(height - 1)))};
	}
}
