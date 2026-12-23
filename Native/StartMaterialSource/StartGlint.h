#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#undef GetCurrentTime
#include <functional>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.Foundation.Numerics.h>

namespace glass_optics {

// Thread-local. Only the discovery pass traverses XAML. Rendering advances the
// existing brushes during motion, independently of the optical frame source.
// Independent discovery loops on a single dispatcher must not erase each
// other's callbacks. Both channels use exactly the same pointer sampler.
class AuxiliaryGlintPass final {
public:
    explicit AuxiliaryGlintPass(int rate) noexcept;
    ~AuxiliaryGlintPass() noexcept;
    AuxiliaryGlintPass(AuxiliaryGlintPass const&) = delete;
    AuxiliaryGlintPass& operator=(AuxiliaryGlintPass const&) = delete;
};
void StopAuxiliaryGlints() noexcept;
void BeginGlints(int rate) noexcept;
void EndGlints() noexcept;
void StopGlints() noexcept;
void TrackPointer(std::function<void(POINT)> apply);
int GlintRate() noexcept;
POINT GlintPoint() noexcept;

enum class GlintShape { None, Tile, ListRow, Button, Search };

struct Glint
{
    winrt::weak_ref<winrt::Windows::UI::Xaml::FrameworkElement> element;
    GlintShape shape;
    winrt::weak_ref<winrt::Windows::UI::Xaml::FrameworkElement> background;
    bool tray = false;

    void Paint(winrt::Windows::UI::Xaml::FrameworkElement const& panel,
        winrt::Windows::Foundation::Numerics::float2 pointer, bool selected = false, bool lightSurface = false);
    bool EnsureVisual(winrt::Windows::UI::Xaml::FrameworkElement const& target, bool home = false);
    void Hide() noexcept;
    void Detach() noexcept;

    winrt::Windows::UI::Composition::ShapeVisual visual{nullptr};
    winrt::Windows::UI::Composition::CompositionRoundedRectangleGeometry outline{nullptr};
    winrt::Windows::UI::Composition::CompositionRadialGradientBrush reflection{nullptr};
    winrt::Windows::UI::Composition::CompositionColorBrush rim{nullptr};
};

}
