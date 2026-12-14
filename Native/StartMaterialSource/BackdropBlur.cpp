#include <windows.h>
#undef GetCurrentTime
#include <initguid.h>
#include <d2d1effects.h>
#include <windows.graphics.effects.interop.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Graphics.Effects.h>
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include "BackdropBlur.h"
#include "BlurInsetGeometry.h"
#include <algorithm>

namespace xaml = winrt::Windows::UI::Xaml;
namespace comp = winrt::Windows::UI::Composition;
namespace effects = winrt::Windows::Graphics::Effects;
namespace abi = ABI::Windows::Graphics::Effects;
using xaml::Hosting::ElementCompositionPreview;
using winrt::Windows::Foundation::PropertyValue;

namespace {

struct GaussianBlur : winrt::implements<GaussianBlur, effects::IGraphicsEffect,
    effects::IGraphicsEffectSource, abi::IGraphicsEffectD2D1Interop>
{
    effects::IGraphicsEffectSource source{nullptr};
    winrt::hstring name{L"GlassBlur"};

    explicit GaussianBlur(effects::IGraphicsEffectSource const& source) : source(source) {}
    winrt::hstring Name() const { return name; }
    void Name(winrt::hstring const& value) { name = value; }
    HRESULT STDMETHODCALLTYPE GetEffectId(GUID* id) noexcept override { *id = CLSID_D2D1GaussianBlur; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetNamedPropertyMapping(LPCWSTR property, UINT* index,
        abi::GRAPHICS_EFFECT_PROPERTY_MAPPING* mapping) noexcept override
    {
        if (!property || wcscmp(property, L"Radius") != 0) return E_INVALIDARG;
        *index = D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION;
        *mapping = abi::GRAPHICS_EFFECT_PROPERTY_MAPPING_DIRECT;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPropertyCount(UINT* count) noexcept override { *count = 3; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetSourceCount(UINT* count) noexcept override { *count = 1; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetProperty(UINT index, ABI::Windows::Foundation::IPropertyValue** value) noexcept override
    {
        try
        {
            if (index > D2D1_GAUSSIANBLUR_PROP_BORDER_MODE) return E_INVALIDARG;
            auto property = index == D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION ? PropertyValue::CreateSingle(0.f) :
                PropertyValue::CreateUInt32(index == D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION ?
                    static_cast<UINT>(D2D1_GAUSSIANBLUR_OPTIMIZATION_BALANCED) : static_cast<UINT>(D2D1_BORDER_MODE_HARD));
            auto result = property.as<winrt::Windows::Foundation::IPropertyValue>();
            *value = reinterpret_cast<ABI::Windows::Foundation::IPropertyValue*>(winrt::detach_abi(result));
            return S_OK;
        }
        catch (...) { return winrt::to_hresult(); }
    }
    HRESULT STDMETHODCALLTYPE GetSource(UINT index, abi::IGraphicsEffectSource** value) noexcept override
    {
        if (index != 0) return E_INVALIDARG;
        auto copy = source;
        *value = reinterpret_cast<abi::IGraphicsEffectSource*>(winrt::detach_abi(copy));
        return S_OK;
    }
};

}

namespace glass_optics {

void SurfaceBlur::Clear() noexcept
{
    try
    {
        const auto host = underlay ? underlay.as<xaml::FrameworkElement>() : owner.get();
        if (visual && host && ElementCompositionPreview::GetElementChildVisual(host) == visual)
            ElementCompositionPreview::SetElementChildVisual(host, nullptr);
        if (underlay)
        {
            const auto parent = xaml::Media::VisualTreeHelper::GetParent(underlay);
            if (auto panel = parent.try_as<xaml::Controls::Panel>())
            {
                uint32_t index = 0;
                if (panel.Children().IndexOf(underlay, index)) panel.Children().RemoveAt(index);
            }
        }
    }
    catch (...) {}
    owner = {};
    visual = nullptr;
    brush = nullptr;
    outline = nullptr;
    underlay = nullptr;
    pixels = 0;
}

bool SurfaceBlur::Apply(xaml::FrameworkElement const& background, int strength, float radius, bool separateEdge)
{
    if (strength <= 0 || !background) { Clear(); return false; }
    if (owner.get() != background) Clear();
    try
    {
        if (radius > 0)
        {
            auto parent = xaml::Media::VisualTreeHelper::GetParent(background).try_as<xaml::Controls::Panel>();
            uint32_t index = 0;
            if (!parent || !parent.Children().IndexOf(background, index)) return false;
            if (underlay && xaml::Media::VisualTreeHelper::GetParent(underlay) != parent) Clear();
            if (!underlay)
            {
                underlay = xaml::Controls::Canvas();
                underlay.IsHitTestVisible(false);
                if (auto grid = parent.try_as<xaml::Controls::Grid>())
                {
                    xaml::Controls::Grid::SetRowSpan(underlay, std::max(1, static_cast<int>(grid.RowDefinitions().Size())));
                    xaml::Controls::Grid::SetColumnSpan(underlay, std::max(1, static_cast<int>(grid.ColumnDefinitions().Size())));
                }
                xaml::Controls::Canvas::SetZIndex(underlay, xaml::Controls::Canvas::GetZIndex(background));
                parent.Children().InsertAt(index, underlay);
            }
        }
        const auto host = underlay ? underlay.as<xaml::FrameworkElement>() : background;
        const auto attached = ElementCompositionPreview::GetElementChildVisual(host);
        if (attached && attached != visual) return false;
        if (!visual || !attached)
        {
            const auto compositor = ElementCompositionPreview::GetElementVisual(host).Compositor();
            const auto source = comp::CompositionEffectSourceParameter(L"Backdrop");
            const auto graph = winrt::make<GaussianBlur>(source);
            const auto properties = winrt::single_threaded_vector<winrt::hstring>({L"GlassBlur.Radius"});
            brush = compositor.CreateEffectFactory(graph, properties).CreateBrush();
            brush.SetSourceParameter(L"Backdrop", compositor.CreateBackdropBrush());
            visual = compositor.CreateSpriteVisual();
            visual.Brush(brush);
            if (underlay)
            {
                outline = compositor.CreateRoundedRectangleGeometry();
                visual.Clip(compositor.CreateGeometricClip(outline));
            }
            else visual.RelativeSizeAdjustment({1.f,1.f});
            visual.IsHitTestVisible(false);
            ElementCompositionPreview::SetElementChildVisual(host, visual);
            owner = winrt::make_weak(background);
            pixels = 0;
        }
        if (outline)
        {
            const auto offset = background.TransformToVisual(host).TransformPoint({0,0});
            const auto width = static_cast<float>(background.ActualWidth());
            const auto height = static_cast<float>(background.ActualHeight());
            const auto geometry = BlurInsetGeometry(width, height, radius, separateEdge);
            const winrt::Windows::Foundation::Numerics::float3 point{
                offset.X + geometry.inset, offset.Y + geometry.inset, 0.f};
            const winrt::Windows::Foundation::Numerics::float2 size{geometry.width, geometry.height},
                corners{geometry.radius, geometry.radius};
            if (visual.Offset() != point) visual.Offset(point);
            if (visual.Size() != size) { visual.Size(size); outline.Size(size); }
            if (outline.CornerRadius() != corners) outline.CornerRadius(corners);
        }
        if (pixels != strength)
        {
            brush.Properties().InsertScalar(L"GlassBlur.Radius", strength * .52f);
            pixels = strength;
        }
        return true;
    }
    catch (...) { Clear(); return false; }
}

}
