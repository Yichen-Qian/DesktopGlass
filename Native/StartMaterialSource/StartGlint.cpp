#include "StartGlint.h"
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Controls.Primitives.h>
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <algorithm>
#include <cmath>

namespace xaml = winrt::Windows::UI::Xaml;
namespace comp = winrt::Windows::UI::Composition;
using winrt::Windows::Foundation::Numerics::float2;
using xaml::Hosting::ElementCompositionPreview;

namespace glass_optics {

void Glint::Hide() noexcept
{
    try { if (visual && visual.IsVisible()) visual.IsVisible(false); } catch (...) {}
}

void Glint::Detach() noexcept
{
    Hide();
    try
    {
        auto target = element.get();
        if (visual && target && ElementCompositionPreview::GetElementChildVisual(target) == visual)
            ElementCompositionPreview::SetElementChildVisual(target, nullptr);
    }
    catch (...) {}
    visual = nullptr;
    outline = nullptr;
    reflection = nullptr;
    rim = nullptr;
}

void Glint::Paint(xaml::FrameworkElement const& panel, float2 pointer, bool selected, bool lightSurface)
{
    auto target = element.get();
    if (!target || !target.IsLoaded() || target.XamlRoot() != panel.XamlRoot() ||
        target.Visibility() != xaml::Visibility::Visible)
    {
        if (visual) visual.IsVisible(false);
        return;
    }
    for (auto node = xaml::Media::VisualTreeHelper::GetParent(target); node;
        node = xaml::Media::VisualTreeHelper::GetParent(node))
    {
        auto parent = node.try_as<xaml::FrameworkElement>();
        if (parent && parent.Visibility() != xaml::Visibility::Visible)
        {
            if (visual) visual.IsVisible(false);
            return;
        }
    }

    auto source = background.get();
    if (!source || !source.IsLoaded() || source.XamlRoot() != target.XamlRoot() ||
        source.ActualWidth() < 12 || source.ActualHeight() < 12)
    {
        if (shape == GlintShape::Tile || shape == GlintShape::ListRow)
        {
            if (visual) visual.IsVisible(false);
            return;
        }
        source = target;
    }
    const auto w = static_cast<float>(target.ActualWidth());
    const auto h = static_cast<float>(target.ActualHeight());
    xaml::Thickness margin{};
    float radius = 4;
    if (auto presenter = source.try_as<xaml::Controls::Primitives::ListViewItemPresenter>())
        margin = presenter.PointerOverBackgroundMargin();
    else if (auto presenter = source.try_as<xaml::Controls::Primitives::GridViewItemPresenter>())
        margin = presenter.PointerOverBackgroundMargin();
    else if (auto border = source.try_as<xaml::Controls::Border>()) radius = static_cast<float>(border.CornerRadius().TopLeft);
    else if (auto presenter = source.try_as<xaml::Controls::ContentPresenter>()) radius = static_cast<float>(presenter.CornerRadius().TopLeft);
    else if (auto grid = source.try_as<xaml::Controls::Grid>()) radius = static_cast<float>(grid.CornerRadius().TopLeft);
    else if (auto control = source.try_as<xaml::Controls::Control>()) radius = static_cast<float>(control.CornerRadius().TopLeft);
    const auto area = source.TransformToVisual(target).TransformBounds({static_cast<float>(margin.Left), static_cast<float>(margin.Top),
        static_cast<float>(source.ActualWidth() - margin.Left - margin.Right),
        static_cast<float>(source.ActualHeight() - margin.Top - margin.Bottom)});
    constexpr float inset = .8f;
    const auto x = area.X + inset, y = area.Y + inset;
    const auto width = area.Width - 2 * inset, height = area.Height - 2 * inset;
    if (shape == GlintShape::Search) radius = height * .5f;
    if (width < 12 || height < 12 || width > panel.ActualWidth() + 6 || height > panel.ActualHeight() + 6)
    {
        if (visual) visual.IsVisible(false);
        return;
    }

    const auto origin = target.TransformToVisual(panel).TransformPoint({0, 0});
    const auto cx = pointer.x - origin.X, cy = pointer.y - origin.Y;
    const auto dx = std::max({x - cx, cx - (x + width), 0.f});
    const auto dy = std::max({y - cy, cy - (y + height), 0.f});
    const auto proximity = 1.f - std::hypot(dx, dy) / 53.f;
    if ((!selected && proximity <= 0) || origin.X + w < 0 || origin.Y + h < 0 ||
        origin.X > panel.ActualWidth() || origin.Y > panel.ActualHeight())
    {
        if (visual) visual.IsVisible(false);
        return;
    }

    const auto attached = ElementCompositionPreview::GetElementChildVisual(target);
    if (attached && attached != visual) { Hide(); return; }
    if (!visual || !attached)
    {
        const auto compositor = ElementCompositionPreview::GetElementVisual(target).Compositor();
        auto layer = compositor.CreateShapeVisual();
        layer.IsHitTestVisible(false);
        outline = compositor.CreateRoundedRectangleGeometry();
        reflection = compositor.CreateRadialGradientBrush();
        reflection.MappingMode(comp::CompositionMappingMode::Absolute);
        const auto stops = reflection.ColorStops();
        stops.Append(compositor.CreateColorGradientStop(0, {230, 253, 251, 242}));
        stops.Append(compositor.CreateColorGradientStop(.34f, {148, 229, 244, 255}));
        stops.Append(compositor.CreateColorGradientStop(.70f, {47, 175, 212, 255}));
        stops.Append(compositor.CreateColorGradientStop(1, {0, 175, 212, 255}));
        const auto edge = compositor.CreateSpriteShape(outline);
        edge.StrokeThickness(1.45f);
        edge.StrokeBrush(reflection);
        const auto contour = compositor.CreateSpriteShape(outline);
        contour.StrokeThickness(1.f);
        rim = compositor.CreateColorBrush({0, 202, 224, 248});
        contour.StrokeBrush(rim);
        layer.Shapes().Append(contour);
        layer.Shapes().Append(edge);
        ElementCompositionPreview::SetElementChildVisual(target, layer);
        visual = layer;
    }

    const auto glow = std::max(proximity, 0.f);
    const auto reach = 35.f + 45.f * glow;
    const auto corner = std::min(radius, std::min(width, height) / 2);
    outline.Offset({x, y});
    outline.Size({width, height});
    outline.CornerRadius({corner, corner});
    reflection.EllipseCenter({cx, cy});
    reflection.EllipseRadius({reach, reach});
    const auto rimAlpha = static_cast<uint8_t>(dx == 0 && dy == 0 ? 123 : selected ? 100 : 0);
    rim.Color(lightSurface ? winrt::Windows::UI::Color{rimAlpha, 53, 86, 129} :
        winrt::Windows::UI::Color{rimAlpha, 202, 224, 248});
    visual.Size({w, h});
    visual.Opacity(std::max(glow * std::sqrt(glow), selected ? .72f : 0.f));
    visual.IsVisible(true);
}

}
