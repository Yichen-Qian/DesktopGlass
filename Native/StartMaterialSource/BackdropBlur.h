#pragma once

#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.Xaml.Controls.h>

namespace glass_optics {

class SurfaceBlur
{
    winrt::weak_ref<winrt::Windows::UI::Xaml::FrameworkElement> owner;
    winrt::Windows::UI::Xaml::Controls::Canvas underlay{nullptr};
    winrt::Windows::UI::Composition::SpriteVisual visual{nullptr};
    winrt::Windows::UI::Composition::CompositionEffectBrush brush{nullptr};
    winrt::Windows::UI::Composition::CompositionRoundedRectangleGeometry outline{nullptr};
    int pixels = 0;

public:
    ~SurfaceBlur() { Clear(); }
    bool Apply(winrt::Windows::UI::Xaml::FrameworkElement const& background, int strength, float radius = 0, bool separateEdge = false);
    void Clear() noexcept;
};

}
