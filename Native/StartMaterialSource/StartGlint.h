#pragma once

#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.Foundation.Numerics.h>

namespace glass_optics {

enum class GlintShape { None, Tile, ListRow, Button, Search };

struct Glint
{
    winrt::weak_ref<winrt::Windows::UI::Xaml::FrameworkElement> element;
    GlintShape shape;
    winrt::weak_ref<winrt::Windows::UI::Xaml::FrameworkElement> background;
    bool tray = false;

    void Paint(winrt::Windows::UI::Xaml::FrameworkElement const& panel,
        winrt::Windows::Foundation::Numerics::float2 pointer, bool selected = false, bool lightSurface = false);
    void Hide() noexcept;
    void Detach() noexcept;

    winrt::Windows::UI::Composition::ShapeVisual visual{nullptr};
    winrt::Windows::UI::Composition::CompositionRoundedRectangleGeometry outline{nullptr};
    winrt::Windows::UI::Composition::CompositionRadialGradientBrush reflection{nullptr};
    winrt::Windows::UI::Composition::CompositionColorBrush rim{nullptr};
};

}
