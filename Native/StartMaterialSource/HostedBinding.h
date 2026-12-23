#pragma once
#include "SubsurfaceRimTrial.h"
#include <dcomp.h>
#include <windows.ui.composition.interop.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <memory>
#pragma comment(lib,"dcomp.lib")

namespace sub_rim {
// Only the presentation endpoint moves. The producer still owns capture,
// appearance, scheduling and the shader. Never replace another visual.
struct HostedBinding : Binding {
    using Element=winrt::Windows::UI::Xaml::FrameworkElement;
    using Preview=winrt::Windows::UI::Xaml::Hosting::ElementCompositionPreview;
    // A Start background and its tile atlas occupy the same XAML slot.
    // Only an explicitly paired owner may adopt a container in that slot.
    using Container=winrt::Windows::UI::Composition::ContainerVisual;
    // Composition visuals do not implement IWeakReferenceSource on this host.
    // The XAML site stays weak. The owner retains only the group's identity.
    struct Group { Container visual{nullptr}; };
    struct Plane {
        Container group{nullptr};
        bool Attached(Element const& e) const {
            if(!e || site.get()!=e || !layer)return false;
            auto current=Preview::GetElementChildVisual(e);
            return group ? current==group && layer.Parent()==group : current==layer;
        }

        HWND window{};
        const wchar_t* key{planeKey};
        HANDLE handle{};
        const wchar_t* boundsKey{};
        winrt::weak_ref<Element> site;
        winrt::Windows::UI::Composition::SpriteVisual layer{nullptr};
        ~Plane(){
            if(!handle)return;
            if(window && GetPropW(window,key)==handle){
                if(boundsKey)RemovePropW(window,boundsKey);
                RemovePropW(window,key);
            }
            try{
                if(layer)layer.IsVisible(false);
                auto e=site.get();
                if(group && layer) {
                    if(layer.Parent()==group)group.Children().Remove(layer);
                    if(e && !group.Children().Count() && Preview::GetElementChildVisual(e)==group)
                        Preview::SetElementChildVisual(e,nullptr);
                } else if(Attached(e)) Preview::SetElementChildVisual(e,nullptr);
            }catch(...){}
            CloseHandle(handle);
        }
        bool Attach(HWND w,Element const& e,Group* paired=nullptr){
            if(!e || !e.IsLoaded() || GetPropW(w,key))return false;
            const auto current=Preview::GetElementChildVisual(e);
            if(current && (!paired || current!=paired->visual))return false;
            if(FAILED(DCompositionCreateSurfaceHandle(COMPOSITIONOBJECT_ALL_ACCESS,nullptr,&handle)))return false;
            const auto compositor=Preview::GetElementVisual(e).Compositor();
            auto api=compositor.as<ABI::Windows::UI::Composition::ICompositorInterop>();
            winrt::Windows::UI::Composition::ICompositionSurface input{nullptr};
            winrt::check_hresult(api->CreateCompositionSurfaceForHandle(handle,
                reinterpret_cast<ABI::Windows::UI::Composition::ICompositionSurface**>(winrt::put_abi(input))));
            auto brush=compositor.CreateSurfaceBrush(input);
            brush.Stretch(winrt::Windows::UI::Composition::CompositionStretch::Fill);
            layer=compositor.CreateSpriteVisual();
            layer.IsHitTestVisible(false);
            if(key!=insetKey)layer.RelativeSizeAdjustment({1.f,1.f});
            layer.Brush(brush);
            layer.IsVisible(false);
            site=winrt::make_weak(e);
            window=w;
            if(paired){
                group=current ? current.as<Container>() : compositor.CreateContainerVisual();
                if(!current){
                    group.IsHitTestVisible(false);
                    group.RelativeSizeAdjustment({1.f,1.f});
                }
                if(key==insetKey)group.Children().InsertAtTop(layer);
                else group.Children().InsertAtBottom(layer);
                if(!current){
                    Preview::SetElementChildVisual(e,group);
                    paired->visual=group;
                }
            }else Preview::SetElementChildVisual(e,layer);
            return SetPropW(w,key,handle)!=FALSE;
        }
    };
    std::unique_ptr<Plane> plane;
    void Clear() noexcept { Binding::Clear(); plane.reset(); }
    bool Update(HWND relay,HWND w,RECT const& r,Role slot,Element const& e,Group* paired=nullptr) noexcept {
        auto next=w && Armed(relay,slot)?Pack(r):0;
        if(!next){Clear();return false;}
        try {
            if(hwnd!=w || role!=slot || stamp!=next){
                Clear();
                if(e){
                    auto endpoint=std::make_unique<Plane>();
                    if(slot==Role::Inset)endpoint->key=insetKey;
                    if(endpoint->Attach(w,e,paired))plane=std::move(endpoint);
                }
            }
            if(slot==Role::Inset && !plane)return false;
            if(plane && !plane->Attached(e)){
                Clear();return false;
            }
            const bool ready=Binding::Update(relay,w,r,slot);
            if(slot!=Role::Inset && plane && plane->layer.IsVisible()!=ready)plane->layer.IsVisible(ready);
            return ready;
        } catch(...) {
            Clear();
            return slot!=Role::Inset && Binding::Update(relay,w,r,slot);
        }
    }
};

// A parent plate offers its own presentation site during the existing
// topology wait. Never take a site from a menu or touch the blur visual.
struct MainPlate {
    using Element=HostedBinding::Element;
    using Preview=HostedBinding::Preview;
    mutable HostedBinding::Group group;
    std::unique_ptr<HostedBinding::Plane> plane;
    void Clear() noexcept { plane.reset(); }
    void Update(Element const& site, RECT r, bool enabled, bool ready, bool paired=false) noexcept {
        try {
            if(!enabled || !Pack(r) || !site || !site.IsLoaded()){Clear();return;}
            if(plane){
                const auto w=plane->window;
                if(!plane->Attached(site) ||
                   GetPropW(w,plane->key)!=plane->handle || !Fits(reinterpret_cast<std::uint64_t>(
                       GetPropW(w,plane->boundsKey)),r))Clear();
            }
            if(!plane){
                const auto w=PanelWindow(r);
                DWORD pid=0;
                RECT host{};
                if(!w || !GetWindowThreadProcessId(w,&pid) || pid!=GetCurrentProcessId() ||
                   !GetWindowRect(w,&host) || r.left<host.left-1 || r.top<host.top-1 ||
                   r.right>host.right+1 || r.bottom>host.bottom+1 || PanelKey(w,r))return;
                for(auto const& slot:panels){
                    if(GetPropW(w,slot.surface) || GetPropW(w,slot.bounds))continue;
                    auto p=std::make_unique<HostedBinding::Plane>();
                    p->key=slot.surface;
                    p->boundsKey=slot.bounds;
                    if(!p->Attach(w,site,paired ? &group : nullptr) || !SetPropW(w,slot.bounds,reinterpret_cast<HANDLE>(Pack(r))))return;
                    plane=std::move(p);
                    break;
                }
            }
            if(plane && plane->layer.IsVisible()!=ready)plane->layer.IsVisible(ready);
        }catch(...){Clear();}
    }
};

// Grid plates have multiple children and may be recycled across pages. Give
// their rim its own leaf, outside the system's child visual and blur host.
// A Canvas reports zero desired size and cannot affect layout or hit tests.
struct GridPlate {
    using Element=HostedBinding::Element;
    using Grid=winrt::Windows::UI::Xaml::Controls::Grid;
    using Canvas=winrt::Windows::UI::Xaml::Controls::Canvas;
    using Border=winrt::Windows::UI::Xaml::Controls::Border;
    MainPlate rim;
    winrt::weak_ref<Grid> parent;
    Canvas slot{nullptr};
    Border leaf{nullptr};
    ~GridPlate(){Clear();}
    void Clear() noexcept {
        rim.Clear();
        try {
            uint32_t i{};
            if(auto grid=parent.get();grid && slot && grid.Children().IndexOf(slot,i))
                grid.Children().RemoveAt(i);
        }catch(...){}
        parent={};leaf=nullptr;slot=nullptr;
    }
    void Update(Element const& item, RECT bounds, bool ready) noexcept {
        try {
            auto grid=item.try_as<Grid>();
            if(!grid)if(auto b=item.try_as<Border>())grid=b.Child().try_as<Grid>();
            if(!grid || !item.IsLoaded()){Clear();return;}
            uint32_t i{};
            if(slot && (parent.get()!=grid || !grid.Children().IndexOf(slot,i)))Clear();
            if(!slot){
                slot=Canvas();
                slot.IsHitTestVisible(false);
                Grid::SetRowSpan(slot,std::max(1,static_cast<int>(grid.RowDefinitions().Size())));
                Grid::SetColumnSpan(slot,std::max(1,static_cast<int>(grid.ColumnDefinitions().Size())));
                leaf=Border();
                leaf.IsHitTestVisible(false);
                slot.Children().Append(leaf);
                parent=winrt::make_weak(grid);
                grid.Children().Append(slot);
            }
            const auto width=item.ActualWidth(),height=item.ActualHeight();
            if(width<=0 || height<=0 || !slot.IsLoaded())return;
            auto offset=item.TransformToVisual(slot).TransformPoint({0,0});
            if(leaf.Width()!=width)leaf.Width(width);
            if(leaf.Height()!=height)leaf.Height(height);
            if(Canvas::GetLeft(leaf)!=offset.X)Canvas::SetLeft(leaf,offset.X);
            if(Canvas::GetTop(leaf)!=offset.Y)Canvas::SetTop(leaf,offset.Y);
            rim.Update(leaf,bounds,true,ready);
        }catch(...){Clear();}
    }
};
}
