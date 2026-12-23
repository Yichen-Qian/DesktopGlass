#pragma once
#include "GlassFrameReader.h"
#include "SubsurfaceRimTrial.h"
#include <algorithm>
#include <chrono>
#include <functional>
#include <cstring>
#include <winrt/Windows.UI.Xaml.Media.h>

// An inset samples its surroundings inside a larger plate. Keep a single
// union capture per visible XAML root and recompute using the last valid sample on each active tick.
class InsetFrames {
    using Source = glass_optics::Backdrop;
    using Clock = std::chrono::steady_clock;
    using Rendering = winrt::Windows::UI::Xaml::Media::CompositionTarget;
    struct Item { RECT bounds; std::function<void(Source const&)> paint; };
    std::vector<Item> items;
    Source previous, sample;
    GlassFrameReader fast;
    LONG fastSequence{};
    HWND owner{};
    HANDLE claim{};
    bool streaming{};
    static constexpr auto key=L"DesktopGlass.Insets" DG_MATERIAL_SUFFIX;
    RECT region{};
    winrt::event_token token{};
    Clock::time_point due{};
    int rate{};
    LONG lastSequence{};
    bool painting{};

    void Pause() noexcept {
        if(owner && GetPropW(owner,key)==claim)RemovePropW(owner,key);
        owner=nullptr;
        fast.Close();fastSequence=0;
        streaming=false;
        if(token) { try { Rendering::Rendering(token); } catch(...) {} token={}; }
    }
    void Present(Source const& source) {
        painting=true;
        for(auto const& item:items) {
            try { item.paint(source); } catch(...) {}
        }
        painting=false;
    }
    void Tick() noexcept {
        try {
            auto now=Clock::now();
            if(items.empty() || !owner || !IsWindowVisible(owner) || GetPropW(owner,key)!=claim) {
                Pause();return;
            }
            if(painting || now<due)return;
            if(rate>1) {
                const auto period=std::chrono::nanoseconds(1000000000/rate);
                due=now-due>=period ? now+period : due+period;
            }
            fast.Read(true);
            if(fastSequence!=fast.Sequence() && fast.Backdrop().Contains(region)) {
                fastSequence=fast.Sequence();
                streaming=true;
                Consume(fast.Backdrop());
            } else if(previous.Contains(region)) Present(previous);
        } catch(...) { Pause(); previous={}; }
    }
    void Consume(Source const& source) {
        const auto width=region.right-region.left;
        sample.bounds=region;
        sample.pixels.resize(size_t(width)*(region.bottom-region.top)*4);
        for(int y=region.top;y<region.bottom;++y)
            std::memcpy(sample.pixels.data()+size_t(y-region.top)*width*4,source.Pixel(region.left,y),size_t(width)*4);
        Present(sample);
        std::swap(previous,sample);
    }
public:
    ~InsetFrames(){Pause();}
    void Begin(int hz) {
        items.clear();
        if(rate!=hz){rate=hz;due={};}
    }
    void Add(RECT bounds,std::function<void(Source const&)> paint) {
        if(rate)items.push_back({bounds,std::move(paint)});
    }
    void End(Source const& source,LONG sequence) {
        if(items.empty() || !sequence) {
            Pause();lastSequence=0;previous={};sample={};return;
        }
        RECT next=items.front().bounds;
        for(auto const& entry:items) UnionRect(&next,&next,&entry.bounds);
        InflateRect(&next,26,26);
        if(!IntersectRect(&next,&next,&source.bounds) || next.right-next.left>material_protocol::MaxFrameDimension ||
           next.bottom-next.top>material_protocol::MaxFrameDimension){
            Pause();
            if(lastSequence!=sequence)Present(source);
            previous={};lastSequence=sequence;return;
        }
        if(!EqualRect(&next,&region)){Pause();previous={};region=next;lastSequence=0;}
        if(token && lastSequence==sequence && !previous.pixels.empty())return;
        lastSequence=sequence;
        if(token) {
            // While the faster transport is still priming, retain the new parent sample.
            if(!streaming && source.Contains(region))Consume(source);
            return;
        }
        Consume(source);
        const auto window=sub_rim::PanelWindow(region);
        DWORD pid{};
        if(!window || !GetWindowThreadProcessId(window,&pid) || pid!=GetCurrentProcessId())return;
        fast.Read(true);
        fastSequence=fast.Sequence();
        claim=reinterpret_cast<HANDLE>(sub_rim::Pack(region));
        if(!claim || !SetPropW(window,key,claim))return;
        owner=window;
        try { token=Rendering::Rendering([this](auto const&,auto const&) noexcept {Tick();}); }
        catch(...){Pause();}
    }
};
