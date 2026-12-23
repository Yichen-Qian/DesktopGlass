#pragma once
#include <algorithm>
#include <cmath>

namespace glass_optics {
struct BlurGeometry { float width, height, radius; };

// The blur is the material body, not a cutout for the optical rim.
// Readiness, surface choice and frame rate cannot change its coverage.
inline BlurGeometry BlurPlateGeometry(float width, float height, float radius) noexcept
{
    if (!std::isfinite(width) || !std::isfinite(height) || !std::isfinite(radius) ||
        width <= 0.f || height <= 0.f) return {};
    return {width, height, std::clamp(radius, 0.f, .5f * std::min(width, height))};
}
}