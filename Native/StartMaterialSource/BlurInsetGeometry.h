#pragma once
#include <algorithm>
#include <cmath>

namespace glass_optics {
struct BlurGeometry { float inset, width, height, radius; };

inline BlurGeometry BlurInsetGeometry(float width, float height, float radius, bool separateEdge) noexcept
{
    // PanelOptics: at most 15 DIP * 1.42, plus a small separation for antialiasing.
    constexpr float rimClearance = 23.f;
    if (!std::isfinite(width) || !std::isfinite(height) || !std::isfinite(radius) ||
        width <= 0.f || height <= 0.f) return {};
    const float inset = separateEdge && std::min(width, height) > 2.f * rimClearance + 4.f
        ? rimClearance : 0.f;
    return {inset, width - 2.f * inset, height - 2.f * inset, std::max(0.f, radius - inset)};
}
}
