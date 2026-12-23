#pragma once
#include "HostedBinding.h"
#include <vector>

namespace sub_rim {
struct InsetPlane {
    HostedBinding output;
    std::vector<RECT> next, current;
    HWND owner{};
    int shape{};
    bool live{};
    void Begin(){next.clear();}
    bool Register(RECT box) {
        next.push_back(box);
        return live && next.size()<=current.size() && EqualRect(&box,&current[next.size()-1]);
    }
    static void Property(HWND h,const wchar_t* k,std::uint64_t value){
        if(!value)RemovePropW(h,k);
        else winrt::check_bool(SetPropW(h,k,reinterpret_cast<HANDLE>(value)));
    }
    static void Box(HWND h,unsigned i,std::uint64_t v){
        wchar_t k[64]{};
        swprintf_s(k,L"DesktopGlass.SubRim.Inset.%u",i);
        Property(h,k,v);
    }
    void Clear() noexcept {
        output.Clear();
        if(owner){
            for(unsigned i=0;i<current.size();++i)Box(owner,i,0);
            Property(owner,insetRadius,0);
            Property(owner,insetCount,0);
        }
        owner=nullptr;current.clear();live=false;
    }
    ~InsetPlane(){Clear();}
    bool Commit(HWND relay, HostedBinding::Element const& site, RECT parent,float scale,int radius=-1,HostedBinding::Group* paired=nullptr) noexcept {
        live=false;
        try{
            if(!site || next.empty() || next.size()>maxBoxes || !Armed(relay,Role::Inset) || scale<=0) {
                Clear();return false;
            }
            RECT area=next.front();
            for(auto& b:next){
                RECT overlap{};
                if(!Pack(b) || !IntersectRect(&overlap,&b,&parent) || !EqualRect(&overlap,&b)){
                    Clear();return false;
                }
                UnionRect(&area,&area,&b);
            }
            auto h=PanelWindow(area);
            DWORD pid{};
            wchar_t type[64]{};
            if(!h || !GetWindowThreadProcessId(h,&pid) || pid!=GetCurrentProcessId() ||
                !GetClassNameW(h,type,64) || wcscmp(type,L"Windows.UI.Core.CoreWindow")){
                Clear();return false;
            }
            if(owner!=h || radius!=shape || next.size()!=current.size() ||
                memcmp(current.data(),next.data(),next.size()*sizeof(RECT))){
                Clear();
                owner=h;
                current=next;
                shape=radius;
                for(unsigned i=0;i<current.size();++i)Box(h,i,Pack(current[i]));
                Property(h,insetRadius,1+radius);
                Property(h,insetCount,current.size());
            }
            const bool ready=output.Update(relay,h,area,Role::Inset,site,paired);
            if(!output.plane)return false;
            auto& sprite=output.plane->layer;
            const winrt::Windows::Foundation::Numerics::float2 size{(area.right-area.left)/scale,(area.bottom-area.top)/scale};
            const winrt::Windows::Foundation::Numerics::float3 pos{(area.left-parent.left)/scale,(area.top-parent.top)/scale,0};
            if(sprite.Offset()!=pos)sprite.Offset(pos);
            if(sprite.Size()!=size)sprite.Size(size);
            if(sprite.IsVisible()!=ready)sprite.IsVisible(ready);
            live=ready;
        }catch(...){Clear();}
        return live;
    }
};
}
