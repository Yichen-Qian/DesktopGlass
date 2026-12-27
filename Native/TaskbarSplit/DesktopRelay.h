#pragma once
#include "BackdropLink.h"
#include <winrt/base.h>

namespace backdrop_link {
// DWM supplies both desktop layers at 1:1. Capture only this process's
// cloaked, non-interactive destination. No monitor or panel is sampled.
class DesktopRelay {
    HWND window{};
    HTHUMBNAIL back{},front{};
    RECT location{};
    void Attach(HWND source,RECT bounds,RECT area,HTHUMBNAIL& thumbnail) {
        winrt::check_hresult(DwmRegisterThumbnail(window,source,&thumbnail));
        SIZE size{};
        winrt::check_hresult(DwmQueryThumbnailSourceSize(thumbnail,&size));
        RECT crop{};
        if(!Crop({source,0,bounds,bounds},area,size.cx,size.cy,crop))
            throw winrt::hresult_error(E_BOUNDS);
        DWM_THUMBNAIL_PROPERTIES p{};
        p.dwFlags=DWM_TNP_VISIBLE|DWM_TNP_RECTDESTINATION|DWM_TNP_RECTSOURCE|DWM_TNP_OPACITY;
        p.fVisible=TRUE;p.opacity=255;p.rcSource=crop;
        p.rcDestination={0,0,area.right-area.left,area.bottom-area.top};
        winrt::check_hresult(DwmUpdateThumbnailProperties(thumbnail,&p));
    }
public:
    DesktopRelay()=default;
    DesktopRelay(const DesktopRelay&)=delete;
    DesktopRelay& operator=(const DesktopRelay&)=delete;
    ~DesktopRelay(){
        if(front)DwmUnregisterThumbnail(front);
        if(back)DwmUnregisterThumbnail(back);
        if(window)DestroyWindow(window);
    }
    bool Current() const noexcept {
        MSG message{};
        while(PeekMessageW(&message,window,0,0,PM_REMOVE))DispatchMessageW(&message);
        DWORD cloak{};
        RECT r{};
        return IsWindowVisible(window) && GetWindowRect(window,&r) && EqualRect(&r,&location) &&
            !MonitorFromRect(&r,MONITOR_DEFAULTTONULL) &&
            SUCCEEDED(DwmGetWindowAttribute(window,DWMWA_CLOAKED,&cloak,sizeof cloak)) &&
            (cloak&DWM_CLOAKED_APP);
    }
    Source Open(Source const& source,RECT area) {
        const int width=area.right-area.left,height=area.bottom-area.top;
        const int edge=GetSystemMetrics(SM_XVIRTUALSCREEN);
        location={edge-width,area.top,edge,area.bottom};
        window=CreateWindowExW(0,L"STATIC",nullptr,WS_POPUP|WS_DISABLED,location.left,location.top,
                               width,height,nullptr,nullptr,nullptr,nullptr);
        if(!window)winrt::throw_last_error();
        BOOL cloak=TRUE;
        winrt::check_hresult(DwmSetWindowAttribute(window,DWMWA_CLOAK,&cloak,sizeof cloak));
        Attach(source.wallpaper,source.wallpaperRect,area,back);
        Attach(source.hwnd,source.window,area,front);
        if(!SetWindowPos(window,HWND_BOTTOM,location.left,location.top,width,height,
                         SWP_NOACTIVATE|SWP_SHOWWINDOW))winrt::throw_last_error();
        if(!Current())throw winrt::hresult_error(E_ABORT);
        winrt::check_hresult(DwmFlush());
        // WGC returns only the requested crop. Its texture coordinates
        // are local, even if the panel is on a negative-coordinate screen.
        return {window,GetCurrentProcessId(),area,area};
    }
};
}
