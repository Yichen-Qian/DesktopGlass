#pragma once
#include "BackdropLink.h"
#include <dcomp.h>
#include <windows.ui.composition.interop.h>
#pragma comment(lib,"dcomp.lib")
namespace glass_optics {
struct BackdropReceiver {
    HWND host{};
    RECT area{};
    const backdrop_link::Keys* keys{};
    winrt::handle offer;
    comp::CompositionSurfaceBrush feed{nullptr};
    comp::CompositionEffectBrush target{nullptr};
    comp::CompositionBackdropBrush native{nullptr};
    bool active{};
    unsigned status{};
    void Status(unsigned next) noexcept {
        if(next!=status && SetPropW(host,keys->status,reinterpret_cast<HANDLE>(UINT_PTR(next))))status=next;
    }
    void Select(bool use) {
        if(active==use)return;
        target.SetSourceParameter(L"Backdrop",use ? feed.as<comp::CompositionBrush>() : native.as<comp::CompositionBrush>());
        active=use;
        if(use)SetPropW(host,keys->bound,offer.get());
        else if(GetPropW(host,keys->bound)==offer.get())RemovePropW(host,keys->bound);
    }
    ~BackdropReceiver(){
        try{Select(false);}catch(...){}
        if(keys && offer && GetPropW(host,keys->offer)==offer.get()){
            RemovePropW(host,keys->offer);
            RemovePropW(host,keys->bound);
            RemovePropW(host,keys->ready);
            RemovePropW(host,keys->pulse);
            RemovePropW(host,keys->source);
            RemovePropW(host,keys->wallpaper);
            RemovePropW(host,keys->status);
        }
    }
    bool Open(HWND w,RECT r, const backdrop_link::Keys* slot,comp::CompositionEffectBrush const& effect){
        host=w;keys=slot;area=r;target=effect;
        if(GetPropW(w,keys->offer))return false;
        auto c=effect.Compositor();
        native=c.CreateBackdropBrush();
        winrt::check_hresult(DCompositionCreateSurfaceHandle(COMPOSITIONOBJECT_ALL_ACCESS,nullptr,offer.put()));
        comp::ICompositionSurface input{nullptr};
        winrt::check_hresult(c.as<ABI::Windows::UI::Composition::ICompositorInterop>()->CreateCompositionSurfaceForHandle(
            offer.get(),reinterpret_cast<ABI::Windows::UI::Composition::ICompositionSurface**>(winrt::put_abi(input))));
        feed=c.CreateSurfaceBrush(input);feed.Stretch(comp::CompositionStretch::Fill);
        return SetPropW(w,keys->offer,offer.get())!=FALSE;
    }
    void Update(){
        const auto pulse=reinterpret_cast<UINT_PTR>(GetPropW(host,keys->pulse));
        if(GetPropW(host,keys->ready)!=offer.get()){Status(1);Select(false);return;}
        if(!pulse || GetTickCount64()-pulse>=200){Status(2);Select(false);return;}
        const auto source=static_cast<HWND>(GetPropW(host,keys->source));
        const auto desktop=static_cast<HWND>(GetPropW(host,keys->wallpaper));
        backdrop_link::Source current{};
        unsigned state=6;
        if(desktop){
            if(!backdrop_link::ValidDesktop(host,area,source,desktop)){
                Status(3);Select(false);return;
            }
            // Record any discrepancy at attachment for the producer's log.
            if(!active){
                auto why=backdrop_link::Resolve(host,area,current);
                if(why || current.hwnd!=source || current.wallpaper!=desktop)
                    state=backdrop_link::Reason(why);
            }else state=status;
        }else if(backdrop_link::Resolve(host,area,current) || current.hwnd!=source || current.wallpaper){
            Status(4);Select(false);return;
        }
        if(GetPropW(host,keys->ready)!=offer.get() || GetPropW(host,keys->source)!=source ||
           GetPropW(host,keys->wallpaper)!=desktop){Status(5);Select(false);return;}
        Status(state);
        Select(true);
    }
};

void SurfaceBlur::Follow(HWND w,RECT area) noexcept {
    try{
        auto slot=w && brush && pixels>0 ? backdrop_link::Find(w,area):nullptr;
        if(!slot){receiver.reset();return;}
        if(receiver && (receiver->host!=w || slot!=receiver->keys || !EqualRect(&receiver->area,&area) ||
           receiver->target!=brush || GetPropW(w,slot->offer)!=receiver->offer.get()))receiver.reset();
        if(!receiver){
            auto next=std::make_shared<BackdropReceiver>();
            if(!next->Open(w,area,slot,brush))return;
            receiver=std::move(next);
        }
        receiver->Update();
    }catch(...){receiver.reset();}
}
}
