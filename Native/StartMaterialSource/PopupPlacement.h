#pragma once

namespace popup_glass
{
enum class Placement { Missing, OccludedByInput, Visible, CoveredJump };

// Call only for an already identified, visible native host window.
// Calendar and app-icon menus freeze even when the overlay intersects
// the margin rather than the center. Quick Settings keeps its old priority.
constexpr Placement ResolvePopupHit(bool freezeOnInput, bool quickSettings,
    bool hostOwnsHit, bool inputOwnsHit, bool inputOverlap) noexcept
{
    if (freezeOnInput && (inputOwnsHit || inputOverlap)) return Placement::OccludedByInput;
    if (hostOwnsHit) return Placement::Visible;
    if (quickSettings && inputOwnsHit) return Placement::OccludedByInput;
    return Placement::Missing;
}
}