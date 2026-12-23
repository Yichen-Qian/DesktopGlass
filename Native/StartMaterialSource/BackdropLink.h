#pragma once
#include <windows.h>
#include <dwmapi.h>
#include "SubsurfaceRimTrial.h"

// Each backdrop belongs to one existing main-panel site. The shell owns the
// surface. The producer can withdraw readiness without tearing down the rim.
namespace backdrop_link {
struct Keys { PCWSTR offer, ready, source, pulse, bound; };
#define DG_LINK(n) {L"DG.Background." n L".Offer",L"DG.Background." n L".Ready",L"DG.Background." n L".Source",L"DG.Background." n L".Pulse",L"DG.Background." n L".Bound"}
inline constexpr Keys channels[]{DG_LINK(L"0"),DG_LINK(L"1")};
#undef DG_LINK
static_assert(sizeof(channels)/sizeof(Keys)==sizeof(sub_rim::panels)/sizeof(sub_rim::PanelSlot));
inline const Keys* Find(HWND host,RECT r) noexcept {
    for(unsigned i=0;i<sizeof(channels)/sizeof(Keys);++i)
        if(sub_rim::Fits(reinterpret_cast<UINT_PTR>(GetPropW(host,sub_rim::panels[i].bounds)),r))return channels+i;
    return nullptr;
}
inline bool Covers(RECT a,RECT b) noexcept {
    return !IsRectEmpty(&b) && a.left<=b.left && a.top<=b.top && a.right>=b.right && a.bottom>=b.bottom;
}
struct Source {
    HWND hwnd{}; DWORD pid{};
    RECT frame{},window{};
    bool operator==(Source const& b) const noexcept {
        return hwnd==b.hwnd && pid==b.pid && EqualRect(&frame,&b.frame)&&EqualRect(&window,&b.window);
    }
};
inline bool Visible(HWND w) noexcept {
    DWORD cloak=0;
    return IsWindowVisible(w)&&!IsIconic(w)&&SUCCEEDED(DwmGetWindowAttribute(w,DWMWA_CLOAKED,&cloak,sizeof cloak))&&!cloak;
}
// Never look through a partly covering or unsupported window to find an
// easier source farther back in Z order. Native composition owns those cases.
inline const char* Resolve(HWND host,RECT area,Source& result) noexcept {
    DWORD owner=0;
    if(!GetWindowThreadProcessId(host,&owner)||!Visible(host))return "host_hidden";
    for(HWND w=GetWindow(host,GW_HWNDNEXT);w;w=GetWindow(w,GW_HWNDNEXT)){
        if(w==host)return "zorder_changed";
        if(!IsWindowVisible(w)||IsIconic(w))continue;
        RECT b{},hit{};
        if(!GetWindowRect(w,&b))return "window_changed";
        if(!IntersectRect(&hit,&area,&b))continue;
        DWORD cloak{};
        if(FAILED(DwmGetWindowAttribute(w,DWMWA_CLOAKED,&cloak,sizeof cloak)))return "unknown_visibility";
        if(cloak)continue;
        DWORD other{};
        if(!GetWindowThreadProcessId(w,&other)||other==owner||other==GetCurrentProcessId())return "same_host";
        if(!Covers(b,area))return "multiple_windows";
        const auto ex=GetWindowLongPtrW(w,GWL_EXSTYLE);
        if(ex&(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_LAYERED|WS_EX_TRANSPARENT))return "nonstandard_window";
        wchar_t type[128]{};
        if(!GetClassNameW(w,type,128)||!wcscmp(type,L"Progman")||!wcscmp(type,L"WorkerW")||
            !wcscmp(type,L"Shell_TrayWnd")||!wcscmp(type,L"Shell_SecondaryTrayWnd")||
            !wcscmp(type,L"Windows.UI.Core.CoreWindow"))return "shell_surface";
        RECT client{},frame{};
        if(!GetClientRect(w,&client)||!ClientToScreen(w,reinterpret_cast<POINT*>(&client))||
           !ClientToScreen(w,reinterpret_cast<POINT*>(&client.right))||!Covers(client,area))return "partial_client";
        if(FAILED(DwmGetWindowAttribute(w,DWMWA_EXTENDED_FRAME_BOUNDS,&frame,sizeof frame))||!Covers(frame,area))return "frame_bounds";
        RECT region{};
        const auto shape=GetWindowRgnBox(w,&region);
        if(shape!=ERROR){
            OffsetRect(&region,b.left,b.top);
            if(shape!=SIMPLEREGION||!Covers(region,area))return "window_region";
        }
        result={w,other,frame,b};
        return nullptr;
    }
    return "no_source";
}
inline bool Crop(Source const& source, RECT area,LONG width,LONG height,RECT& out) noexcept {
    for(auto rect:{source.frame,source.window}){
        if(width!=rect.right-rect.left||height!=rect.bottom-rect.top||!Covers(rect,area))continue;
        out=area;OffsetRect(&out,-rect.left,-rect.top);return true;
    }
    return false;
}
}
