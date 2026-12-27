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
#include <vector>

namespace xaml = winrt::Windows::UI::Xaml;
namespace comp = winrt::Windows::UI::Composition;
namespace effects = winrt::Windows::Graphics::Effects;
namespace abi = ABI::Windows::Graphics::Effects;
using xaml::Hosting::ElementCompositionPreview;
using winrt::Windows::Foundation::PropertyValue;
#include "BackdropReceiver.h"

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

void SurfaceBlur::SetLayerOpacity(float opacity) noexcept
{
    try
    {
        // This container holds only our own blur and optical face. Never
        // attenuate the native text, focus rectangle or hit area.
        if (face && underlay && underlay.Opacity() != opacity) underlay.Opacity(opacity);
    }
    catch (...) {}
}

void SurfaceBlur::AboveBlur(xaml::Media::ImageBrush const& image) noexcept
{
    if (!face || !visual || !image) return;
    try
    {
        if (!front)
        {
            front = xaml::Media::ImageBrush();
            front.Stretch(xaml::Media::Stretch::Fill);
            face.Background(front);
        }
        if (front.ImageSource() != image.ImageSource()) front.ImageSource(image.ImageSource());
        if (original != image)
        {
            if (original) original.Opacity(1);
            original = image;
            // Only our own brush. Retain the existing binding and original hit area.
            original.Opacity(0);
        }
    }
    catch (...) { Clear(); }
}

void SurfaceBlur::CancelLayout() noexcept
{
    remaining.reset();
    layout.revoke();
}

// A presenter can be identified before its template or its first measured size exists.
// Retry at layout completion on that same XAML thread, independently of the glass image.
void SurfaceBlur::PrimeMenu(xaml::FrameworkElement const& item, int strength, float radius) noexcept
{
    CancelLayout();
    try
    {
        if (Apply(item, strength, radius, true) || strength <= 0 || !item) return;
        remaining = std::make_shared<int>(4);
        layout = item.LayoutUpdated(winrt::auto_revoke,
            [this, guard = std::weak_ptr<int>(remaining), target = winrt::make_weak(item),
             deadline = GetTickCount64() + 240, strength, radius](auto const&, auto const&) noexcept
        {
            const auto left = guard.lock();
            if (!left) return;
            try
            {
                const auto plate = target.get();
                if (plate && GetTickCount64() < deadline)
                {
                    if ((plate.ActualWidth() <= 0 || plate.ActualHeight() <= 0) && --*left > 0) return;
                    CancelLayout();
                    Apply(plate, strength, radius, true);
                    return;
                }
            }
            catch (...) {}
            CancelLayout();
        });
    }
    catch (...) { CancelLayout(); }
}

// Clone only siblings below the nested plate. Using an ancestor of our
// own underlay as a source would feed the blur back into itself.
struct NestedBlur {
    struct Part {
        comp::Visual source{nullptr};
        winrt::Windows::Foundation::Numerics::float2 origin{};
        bool operator==(Part const&) const = default;
    };
    std::vector<Part> parts;
    winrt::Windows::Foundation::Numerics::float2 size{};
    comp::ContainerVisual stack{nullptr};
    comp::CompositionEffectBrush target{nullptr};
    ~NestedBlur(){
        try { if(target)target.SetSourceParameter(L"Backdrop",target.Compositor().CreateBackdropBrush()); }catch(...){}
    }
};

void SurfaceBlur::FollowParent(SurfaceBlur const* base) noexcept {
    try {
        if(!base || !base->receiver || !base->receiver->active || !base->underlay ||
           !brush || !underlay || !visual || !owner.get()){nested.reset();return;}
        using Tree=xaml::Media::VisualTreeHelper;
        using Element=xaml::FrameworkElement;
        const auto faceElement=owner.get();
        const auto size=visual.Size();
        if(size.x<=0 || size.y<=0){nested.reset();return;}
        std::vector<xaml::DependencyObject> backing;
        for(xaml::DependencyObject w=base->underlay;w;w=Tree::GetParent(w))backing.push_back(w);
        std::vector<NestedBlur::Part> parts;
        bool found=false;
        for(xaml::DependencyObject branch=underlay;branch;){
            auto parent=Tree::GetParent(branch);
            if(!parent)break;
            const auto end=Tree::GetChildrenCount(parent);
            bool before=false;
            for(int i=end-1;i>=0;--i){
                auto sibling=Tree::GetChild(parent,i);
                if(sibling==branch){before=true;continue;}
                if(!before)continue;
                auto e=sibling.try_as<Element>();
                if(!e || !e.IsLoaded() || e.Visibility()!=xaml::Visibility::Visible || e.Opacity()<=0)continue;
                auto point=faceElement.TransformToVisual(e).TransformPoint({0,0});
                const bool plate=std::find(backing.begin(),backing.end(),sibling)!=backing.end();
                if(!plate && (point.X>=e.ActualWidth() || point.Y>=e.ActualHeight() ||
                              point.X+size.x<=0 || point.Y+size.y<=0))continue;
                auto source=ElementCompositionPreview::GetElementVisual(e);
                parts.push_back({source,{point.X,point.Y}});
                if(plate){found=true;break;}
            }
            if(found || std::find(backing.begin(),backing.end(),parent)!=backing.end())break;
            branch=parent;
        }
        if(!found){nested.reset();return;}
        if(nested && nested->target==brush && nested->size==size && nested->parts==parts)return;
        auto next=std::make_shared<NestedBlur>();
        const auto c=brush.Compositor();
        auto stack=c.CreateContainerVisual();
        stack.Size(size);
        const auto sample=[&](comp::Visual const& source,auto offset){
            auto surface=c.CreateVisualSurface();
            surface.SourceOffset(offset);
            surface.SourceSize(size);
            surface.SourceVisual(source);
            return c.CreateSurfaceBrush(surface);
        };
        for(auto const& part:parts){
            auto layer=c.CreateSpriteVisual();
            layer.Size(size);
            layer.Brush(sample(part.source,part.origin));
            stack.Children().InsertAtBottom(layer);
        }
        auto input=sample(stack,winrt::Windows::Foundation::Numerics::float2{});
        next->parts=std::move(parts);
        next->size=size;
        next->stack=stack;
        nested.reset();
        brush.SetSourceParameter(L"Backdrop",input);
        next->target=brush;
        nested=std::move(next);
    }catch(...){nested.reset();}
}

void SurfaceBlur::Clear() noexcept
{
    nested.reset();
    receiver.reset();
    quickSizeLifetime.reset();
    quickSizeChanged.revoke();
    CancelLayout();
    try { if (original) original.Opacity(1); } catch (...) {}
    original = nullptr;
    front = nullptr;
    face = nullptr;
    try
    {
        const auto host = blurHost ? blurHost.as<xaml::FrameworkElement>() : underlay ? underlay.as<xaml::FrameworkElement>() : owner.get();
        if (visual && host && ElementCompositionPreview::GetElementChildVisual(host) == visual)
            ElementCompositionPreview::SetElementChildVisual(host, nullptr);
    }
    catch (...) {}
    // GetParent may already be null during teardown or before first layout.
    // Remove only the exact child we inserted, even if detaching the visual failed.
    try
    {
        if (auto parent = slotParent.get(); parent && underlay)
        {
            uint32_t index = 0;
            if (parent.Children().IndexOf(underlay, index)) parent.Children().RemoveAt(index);
        }
    }
    catch (...) {}
    slotParent = {};
    owner = {};
    visual = nullptr;
    brush = nullptr;
    outline = nullptr;
    blurHost = nullptr;
    underlay = nullptr;
    pixels = 0;
}

void SurfaceBlur::SyncGeometry(xaml::FrameworkElement const& background,
    xaml::FrameworkElement const& host, bool inside, float width, float height, float radius)
{
    if (outline)
    {
        // A just-inserted child may not have an arranged transform yet.
        // A direct full-grid slot already shares the plate's local origin.
        const auto direct = inside && slotParent.get() == background;
        const auto offset = direct ? winrt::Windows::Foundation::Point{0,0} :
            background.TransformToVisual(host).TransformPoint({0,0});
        const auto geometry = BlurPlateGeometry(width, height, radius);
        const winrt::Windows::Foundation::Numerics::float3 point{
            offset.X, offset.Y, 0.f};
        const winrt::Windows::Foundation::Numerics::float2 size{geometry.width, geometry.height},
            corners{geometry.radius, geometry.radius};
        if (face)
        {
            if (face.Width() != width) face.Width(width);
            if (face.Height() != height) face.Height(height);
            if (xaml::Controls::Canvas::GetLeft(face) != offset.X) xaml::Controls::Canvas::SetLeft(face, offset.X);
            if (xaml::Controls::Canvas::GetTop(face) != offset.Y) xaml::Controls::Canvas::SetTop(face, offset.Y);
        }
        if (visual.Offset() != point) {
            visual.Offset(point);
        }
        if (visual.Size() != size) {
            visual.Size(size); outline.Size(size);
        }
        if (outline.CornerRadius() != corners) outline.CornerRadius(corners);
    }
}

bool SurfaceBlur::Apply(xaml::FrameworkElement const& background, int strength, float radius, bool inside)
{
    if (strength <= 0 || !background) { Clear(); return false; }
    try
    {
        const bool quickPlate = background.Name() == L"ControlCenterRegion";
        if (owner.get() != background) Clear();
        if (radius > 0 && !underlay && (background.ActualWidth() <= 0 || background.ActualHeight() <= 0))
            return false;
        if (inside) CancelLayout();
        if (radius > 0)
        {
            using namespace xaml::Controls;
            using Tree = xaml::Media::VisualTreeHelper;
            Panel parent{nullptr};
            uint32_t index = 0;
            if (inside)
            {
                // A windowed popup's outer PopupRoot is not the content of its HWND.
                // Only follow the template's single-child path to its layout grid.
                xaml::DependencyObject root = background;
                for (int i = 0; i <= 5; ++i)
                {
                    if (auto grid = root.try_as<Grid>()) { parent = grid; break; }
                    if (auto border = root.try_as<Border>(); border && border.Child())
                    {
                        root = border.Child();
                        continue;
                    }
                    if (Tree::GetChildrenCount(root) != 1) { Clear(); return false; }
                    root = Tree::GetChild(root, 0);
                }
                if (!parent) { Clear(); return false; }
            }
            else
            {
                parent = Tree::GetParent(background).try_as<Panel>();
                if (!parent || !parent.Children().IndexOf(background, index)) { Clear(); return false; }
            }
            uint32_t existing = 0;
            if (underlay && (slotParent.get() != parent || !parent.Children().IndexOf(underlay, existing) ||
                inside != static_cast<bool>(face))) Clear();
            if (!underlay)
            {
                underlay = xaml::Controls::Canvas();
                underlay.IsHitTestVisible(false);
                if (auto grid = parent.try_as<xaml::Controls::Grid>())
                {
                    xaml::Controls::Grid::SetRowSpan(underlay, std::max(1, static_cast<int>(grid.RowDefinitions().Size())));
                    xaml::Controls::Grid::SetColumnSpan(underlay, std::max(1, static_cast<int>(grid.ColumnDefinitions().Size())));
                }
                // A child of the moving plate must stay behind its controls,
                // irrespective of the plate's Z order amongst its siblings.
                xaml::Controls::Canvas::SetZIndex(underlay,
                    inside && parent == background ? -1 : xaml::Controls::Canvas::GetZIndex(background));
                if (inside)
                {
                    blurHost = Canvas();
                    face = Border();
                    underlay.Children().Append(blurHost);
                    underlay.Children().Append(face);
                }
                slotParent = winrt::make_weak(parent);
                parent.Children().InsertAt(index, underlay);
            }
        }
        const auto host = blurHost ? blurHost.as<xaml::FrameworkElement>() : underlay ? underlay.as<xaml::FrameworkElement>() : background;
        const auto attached = ElementCompositionPreview::GetElementChildVisual(host);
        if (attached && attached != visual) { Clear(); return false; }
        if (!visual || !attached)
        {
            const auto compositor = ElementCompositionPreview::GetElementVisual(host).Compositor();
            const auto source = comp::CompositionEffectSourceParameter(L"Backdrop");
            const auto graph = winrt::make<GaussianBlur>(source);
            const auto properties = winrt::single_threaded_vector<winrt::hstring>({L"GlassBlur.Radius"});
            nested.reset();
            receiver.reset();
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
        SyncGeometry(background, host, inside, static_cast<float>(background.ActualWidth()),
            static_cast<float>(background.ActualHeight()), radius);
        if (quickPlate && inside && outline && !quickSizeLifetime)
        {
            // The Quick Settings template can create a one-DIP plate before
            // its first full arrange. Resize the existing blur on that same
            // layout event instead of waiting for the next material poll.
            auto lifetime = std::make_shared<int>(0);
            quickSizeChanged = background.SizeChanged(winrt::auto_revoke,
                [self = this, guard = std::weak_ptr<int>(lifetime), target = winrt::make_weak(background), radius]
                (auto const&, xaml::SizeChangedEventArgs const& args) noexcept
            {
                if (guard.expired()) return;
                try
                {
                    const auto plate = target.get();
                    const auto size = args.NewSize();
                    if (!plate || self->owner.get() != plate || !self->blurHost ||
                        !self->visual || !self->outline || size.Width <= 0.f || size.Height <= 0.f) return;
                    self->SyncGeometry(plate, self->blurHost.as<xaml::FrameworkElement>(), true,
                        size.Width, size.Height, radius);
                }
                catch (...) {}
            });
            quickSizeLifetime = std::move(lifetime);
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
