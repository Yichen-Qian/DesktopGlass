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
        backdrop_link::Source current;
        const bool fresh=GetPropW(host,keys->ready)==offer.get() && pulse && GetTickCount64()-pulse<200 &&
            !backdrop_link::Resolve(host,area,current) && GetPropW(host,keys->source)==current.hwnd;
        Select(fresh);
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
