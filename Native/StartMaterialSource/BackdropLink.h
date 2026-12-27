#pragma once
#include <windows.h>
#include <dwmapi.h>
#include "SubsurfaceRimTrial.h"

// Each backdrop belongs to one existing main-panel site. The shell owns the
// surface. The producer can withdraw readiness without tearing down the rim.
namespace backdrop_link {
struct Keys { PCWSTR offer, ready, source, pulse, bound, wallpaper, status; };
#define DG_LINK(n) {L"DG.Background." n L".Offer",L"DG.Background." n L".Ready",L"DG.Background." n L".Source",L"DG.Background." n L".Pulse",L"DG.Background." n L".Bound",L"DG.Background." n L".Wallpaper",L"DG.Background." n L".Status"}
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
    // A split desktop is two distinct roots. Keep both identities for
    // handoff and revalidate both rectangles on the receiver as well.
    HWND wallpaper{};
    RECT wallpaperRect{};
    bool operator==(Source const& b) const noexcept {
        return wallpaper==b.wallpaper && EqualRect(&wallpaperRect,&b.wallpaperRect) &&
            hwnd==b.hwnd && pid==b.pid && EqualRect(&frame,&b.frame)&&EqualRect(&window,&b.window);
    }
};
inline bool Visible(HWND w) noexcept {
    DWORD cloak=0;
    return IsWindowVisible(w)&&!IsIconic(w)&&SUCCEEDED(DwmGetWindowAttribute(w,DWMWA_CLOAKED,&cloak,sizeof cloak))&&!cloak;
}
// Click-through and tool-window styles say nothing about opacity. Only
// explicit whole-window zero alpha proves there is no visible occlusion.
// Check again at every resolve, including the receiver's binding check.
constexpr bool TransparentLayer(DWORD style,BOOL known,DWORD flags,BYTE alpha) noexcept {
    return (style&WS_EX_LAYERED) && known && (flags&LWA_ALPHA) && alpha==0;
}
inline bool TransparentLayer(HWND w) noexcept {
    auto style=DWORD(GetWindowLongPtrW(w,GWL_EXSTYLE));
    if(!(style&WS_EX_LAYERED))return false;
    DWORD flags{};
    BYTE alpha{};
    const BOOL known=GetLayeredWindowAttributes(w,nullptr,&alpha,&flags);
    return TransparentLayer(style,known,flags,alpha);
}
inline bool DesktopClass(HWND w) noexcept {
    wchar_t name[64]{};
    return GetClassNameW(w,name,64) && (!wcscmp(name,L"WorkerW") || !wcscmp(name,L"Progman"));
}
inline bool DesktopRoot(HWND w,DWORD shell,RECT b,RECT area) noexcept {
    DWORD pid{};
    if(!shell || !GetWindowThreadProcessId(w,&pid) || pid!=shell || GetAncestor(w,GA_ROOT)!=w ||
        !DesktopClass(w) || !Covers(b,area))return false;
    RECT clip{};
    auto shape=GetWindowRgnBox(w,&clip);
    if(shape==ERROR)return true; // no explicit window region
    OffsetRect(&clip,b.left,b.top);
    return shape==SIMPLEREGION && Covers(clip,area);
}
inline const char* DesktopSource(HWND icons,DWORD pid,RECT top,RECT area,Source& result) noexcept {
    DWORD shell{},viewPid{};
    GetWindowThreadProcessId(GetShellWindow(),&shell);
    HWND view=FindWindowExW(icons,nullptr,L"SHELLDLL_DefView",nullptr);
    if(!view || pid!=shell || !GetWindowThreadProcessId(view,&viewPid) || viewPid!=shell ||
       !DesktopRoot(icons,shell,top,area))return "desktop_unverified";
    for(HWND w=GetWindow(icons,GW_HWNDNEXT);w;w=GetWindow(w,GW_HWNDNEXT)){
        if(w==icons)return "zorder_changed";
        if(!IsWindowVisible(w)||IsIconic(w))continue;
        RECT b{},hit{};
        if(!GetWindowRect(w,&b))return "window_changed";
        if(!IntersectRect(&hit,&area,&b))continue;
        DWORD cloak{};
        if(FAILED(DwmGetWindowAttribute(w,DWMWA_CLOAKED,&cloak,sizeof cloak)))return "unknown_visibility";
        if(cloak || TransparentLayer(w))continue;
        if(!DesktopRoot(w,shell,b,area) || FindWindowExW(w,nullptr,L"SHELLDLL_DefView",nullptr))
            return "desktop_obstructed";
        result={icons,pid,top,top,w,b};
        return nullptr;
    }
    return "desktop_no_underlay";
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
        if(cloak || TransparentLayer(w))continue;
        DWORD other{};
        if(!GetWindowThreadProcessId(w,&other)||other==owner||other==GetCurrentProcessId())return "same_host";
        if(!Covers(b,area))return "multiple_windows";
        if(DesktopClass(w))return DesktopSource(w,other,b,area,result);
        const auto ex=GetWindowLongPtrW(w,GWL_EXSTYLE);
        if(ex&(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_LAYERED|WS_EX_TRANSPARENT))return "nonstandard_window";
        wchar_t type[128]{};
        if(!GetClassNameW(w,type,128)||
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
// The external producer checks the entire Z stack before each copy and
// while waiting for frames. A shell host can see additional private windows.
// For the desktop stream verify the actual offered roots here, not a second
// independent search for a replacement source. Never capture a shell panel.
inline bool ValidDesktop(HWND host,RECT area,HWND icons,HWND wallpaper) noexcept {
    RECT top{};
    DWORD pid{},owner{};
    Source pair{};
    return icons && wallpaper && icons!=wallpaper && Visible(host) && Visible(icons) &&
        GetWindowThreadProcessId(host,&owner) && owner==GetCurrentProcessId() &&
        GetWindowThreadProcessId(icons,&pid) && pid!=owner && GetWindowRect(icons,&top) &&
        !DesktopSource(icons,pid,top,area,pair) && pair.wallpaper==wallpaper;
}
inline constexpr const char* statuses[]{
    "no_receiver_update","waiting_ready","lease_expired","desktop_roots_invalid",
    "window_source_invalid","offer_changed","receiver_bound","binding_exception",
    "same_host","multiple_windows","nonstandard_window","shell_surface","no_source",
    "unknown_visibility","window_changed","host_hidden","desktop_obstructed","source_mismatch",
    "desktop_unverified","desktop_no_underlay","partial_client","frame_bounds","window_region","zorder_changed"
};
inline unsigned Reason(const char* why) noexcept {
    if(why)for(unsigned i=8;i<sizeof(statuses)/sizeof(*statuses);++i)
        if(!lstrcmpA(why,statuses[i]))return i;
    return 17;
}
inline bool Crop(Source const& source, RECT area,LONG width,LONG height,RECT& out) noexcept {
    for(auto rect:{source.frame,source.window}){
        if(width!=rect.right-rect.left||height!=rect.bottom-rect.top||!Covers(rect,area))continue;
        out=area;OffsetRect(&out,-rect.left,-rect.top);return true;
    }
    return false;
}
}
