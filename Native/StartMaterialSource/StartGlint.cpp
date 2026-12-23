#include "StartGlint.h"
#include <winrt/Windows.UI.Core.h>
#include "GlintProfile.h"
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Controls.Primitives.h>
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <algorithm>
#include <cmath>
#include <chrono>
#include <vector>

namespace xaml = winrt::Windows::UI::Xaml;
namespace comp = winrt::Windows::UI::Composition;
using winrt::Windows::Foundation::Numerics::float2;
using xaml::Hosting::ElementCompositionPreview;

namespace glass_optics {

namespace {
using Clock = std::chrono::steady_clock;
using Target = xaml::Media::CompositionTarget;
struct Motion {
    int rate{};
    POINT observed{}, delivered{};
    Clock::time_point moved{}, due{};
    winrt::event_token token{};
    std::vector<std::function<void(POINT)>> targets;
    winrt::weak_ref<winrt::Windows::UI::Core::CoreWindow> window;
    winrt::event_token wake{};
    void Stop() noexcept {
        Pause();
        if(wake) {
            try { if(auto w=window.get()) w.PointerMoved(wake); } catch(...) {}
            wake={};window={};
        }
    }
    void Dispatch() noexcept {
        if(!Poll())return;
        for(auto const& update:targets)try { update(delivered); } catch(...) {}
    }
    void Arm() noexcept {
        if(token || targets.empty() || !rate)return;
        try { token=Target::Rendering([this](auto const&,auto const&) noexcept { Dispatch(); }); }
        catch(...) { Pause(); }
    }
    void Listen() noexcept {
        if(wake)return;
        try {
            if(auto w=winrt::Windows::UI::Core::CoreWindow::GetForCurrentThread()) {
                window=winrt::make_weak(w);
                wake=w.PointerMoved([this](auto const&,auto const&) noexcept {
                    if(!token && !targets.empty() && rate) { Dispatch(); Arm(); }
                });
            }
        } catch(...) {}
    }
    void Pause() noexcept {
        if (token) {
            try { Target::Rendering(token); } catch (...) {}
            token = {};
        }
    }
    bool Poll() noexcept {
        POINT cursor{};
        if (!GetCursorPos(&cursor)) return false;
        const auto now = Clock::now();
        if (cursor.x != observed.x || cursor.y != observed.y) {
            observed = cursor;
            moved = now;
        }
        if (now - moved > std::chrono::milliseconds(90)) Pause();
        if (cursor.x == delivered.x && cursor.y == delivered.y) return false;
        if (rate > 1) {
            if (now + std::chrono::microseconds(500) < due) return false;
            const auto period = std::chrono::nanoseconds(1000000000 / rate);
            due = now - due >= period ? now + period : due + period;
        }
        delivered = cursor;
        return true;
    }
};
thread_local Motion primary, auxiliary;
thread_local unsigned auxiliaryDepth{};
Motion& active() noexcept { return auxiliaryDepth ? auxiliary : primary; }
}

POINT GlintPoint() noexcept
{
    if (active().rate) return active().delivered;
    POINT point{};
    GetCursorPos(&point);
    return point;
}
int GlintRate() noexcept { return active().rate; }
void BeginGlints(int rate) noexcept
{
    auto& motion = active();
    motion.targets.clear();
    // A pending composition pass owns the next sample. Discovery can
    // rebuild targets but must not release another tick into the same frame.
    if (motion.rate == rate && motion.token) return;
    if (motion.rate != rate) {
        motion.Stop();
        motion.due = {};
        motion.rate = rate;
        motion.delivered = {-32768, -32768};
    }
    motion.Poll();
}
void StopGlints() noexcept { primary.Stop(); primary.targets.clear(); }
void StopAuxiliaryGlints() noexcept { auxiliary.Stop(); auxiliary.targets.clear(); }
AuxiliaryGlintPass::AuxiliaryGlintPass(int rate) noexcept {
    if (++auxiliaryDepth == 1) BeginGlints(rate);
}
AuxiliaryGlintPass::~AuxiliaryGlintPass() noexcept {
    if (auxiliaryDepth == 1) EndGlints();
    --auxiliaryDepth;
}
void TrackPointer(std::function<void(POINT)> apply)
{
    if (active().rate) active().targets.push_back(std::move(apply));
}
void EndGlints() noexcept
{
    auto& motion = active();
    if (motion.targets.empty() || !motion.rate) { motion.Stop(); return; }
    motion.Listen();
    if (Clock::now() - motion.moved <= std::chrono::milliseconds(90)) motion.Arm();
}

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

bool Glint::EnsureVisual(xaml::FrameworkElement const& target, bool home)
{
    const auto attached = ElementCompositionPreview::GetElementChildVisual(target);
    if (attached && attached != visual) { Hide(); return false; }
    if (!visual || !attached)
    {
        const auto compositor = ElementCompositionPreview::GetElementVisual(target).Compositor();
        auto layer = compositor.CreateShapeVisual();
        layer.IsHitTestVisible(false);
        outline = compositor.CreateRoundedRectangleGeometry();

        reflection = compositor.CreateRadialGradientBrush();
        reflection.MappingMode(comp::CompositionMappingMode::Absolute);
        const auto stops = reflection.ColorStops();
        if (home) {
            stops.Append(compositor.CreateColorGradientStop(0.f,{235,255,252,242}));
            stops.Append(compositor.CreateColorGradientStop(.53f,{128,188,225,253}));
            stops.Append(compositor.CreateColorGradientStop(1.f,{0,188,225,253}));
        } else for (auto const& stop : glint::stops)
            stops.Append(compositor.CreateColorGradientStop(stop.at, stop.color));
        const auto edge = compositor.CreateSpriteShape(outline);
        edge.StrokeThickness(home ? 1.5f : glint::stroke);
        edge.StrokeBrush(reflection);
        const auto contour = compositor.CreateSpriteShape(outline);
        contour.StrokeThickness(1.f);
        rim = compositor.CreateColorBrush(glint::dark);
        contour.StrokeBrush(rim);
        layer.Shapes().Append(contour);
        layer.Shapes().Append(edge);
        ElementCompositionPreview::SetElementChildVisual(target, layer);
        visual = layer;
    }
    return true;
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
    constexpr float inset = glint::inset;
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

    if (!EnsureVisual(target)) return;
    const auto corner = std::min(radius, std::min(width, height) / 2);
    outline.Offset({x, y});
    outline.Size({width, height});
    outline.CornerRadius({corner, corner});
    visual.Size({w, h});
    auto const scale = static_cast<float>(panel.XamlRoot().RasterizationScale());
    // Discovery and Rendering share one screen-space sample. A second
    // GetCursorPos here used to shift the local origin mid-pass, even
    // when the selected cadence had not released a new pointer yet.
    const auto anchor = GlintPoint();
    auto paint = [layer=visual, beam=reflection, edge=rim, anchor, scale, cx, cy,
                  x, y, width, height, selected, lightSurface](POINT point) {
        const float px = cx + (point.x-anchor.x)/scale, py = cy + (point.y-anchor.y)/scale;
        const auto ax = std::max({x-px, px-x-width, 0.f});
        const auto ay = std::max({y-py, py-y-height, 0.f});
        const auto glow = std::max(0.f,1.f-std::hypot(ax,ay)/53.f);
        const auto reach = glint::reach + glint::spread * glow;
        beam.EllipseCenter({px,py});
        beam.EllipseRadius({reach,reach});
        auto color = lightSurface ? glint::light : glint::dark;
        color.A = ax == 0 && ay == 0 ? glint::hoverAlpha : selected ? glint::focusAlpha : 0;
        edge.Color(color);
        layer.Opacity(std::max(glow * std::sqrt(glow), selected ? .72f : 0.f));
    };
    paint(anchor);
    visual.IsVisible(true);
    TrackPointer(std::move(paint));
}
}
