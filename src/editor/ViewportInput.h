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
    // Whole-pixel drags move by exactly 32 hundredths of a degree. Keep them
    // reversible: even a tiny residual angle would keep auto framing frozen.
    const auto gridAngle = [](float angle, float pixels) -> std::optional<double>
    {
        const double ticks = std::round(static_cast<double>(angle) * 100);
        if (std::trunc(pixels) != pixels || static_cast<float>(ticks / 100) != angle)
            return std::nullopt;
        return ticks;
    };
    // Drag the model in screen space: positive X is right, positive Y is down.
    constexpr double ticksPerPixel = 32;
    constexpr double fullTurn = 36000;
    constexpr float degreesPerPixel = static_cast<float>(ticksPerPixel / 100);
    if (dx != 0)
    {
        if (const auto yaw = gridAngle(view.yaw, dx))
        {
            // Reduce whole turns before scaling, and use one spelling for the seam.
            const double pixels = std::fmod(static_cast<double>(dx), fullTurn / ticksPerPixel);
            const double wrapped = std::remainder(*yaw - pixels * ticksPerPixel, fullTurn);
            view.yaw = static_cast<float>((wrapped == fullTurn / 2 ? -fullTurn / 2 : wrapped) / 100);
        }
        else
            view.yaw = std::remainder(view.yaw - dx * degreesPerPixel, 360.0f);
    }
    if (dy != 0)
    {
        if (const auto pitch = gridAngle(view.pitch, dy))
            view.pitch = static_cast<float>(std::clamp(*pitch + dy * ticksPerPixel, -8900.0, 8900.0) / 100);
        else
            view.pitch = std::clamp(view.pitch + dy * degreesPerPixel, -89.0f, 89.0f);
    }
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
    Rect image{canvas.x + (canvas.width - w) * .5f, canvas.y + (canvas.height - h) * .5f, w, h};
    // A subpixel strip can miss both raster sample centers and integer cursor positions.
    const auto fitStrip = [](float origin, float extent, float& start, float& length)
    {
        if (length < 1 && extent >= 1)
        {
            start = std::clamp(std::floor(origin + extent * .5f), origin, origin + (extent - 1));
            length = 1;
        }
    };
    fitStrip(canvas.x, canvas.width, image.x, image.width);
    fitStrip(canvas.y, canvas.height, image.y, image.height);
    return image;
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
