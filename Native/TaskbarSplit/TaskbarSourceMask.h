#pragma once
struct TraySourceMask {
    UINT begin=UINT(W),end=0;
    bool unsafe=false;
    bool masked() const {return begin<end;}
    // A new worker has no previous clean strip to hold under the tray.
    // Seed only that span from the nearest exposed strip, never the popup.
    UINT seedBegin() const {
        if(unsafe || !masked() || end>W) return W;
        const UINT width=end-begin;
        if(begin>=width) return begin-width;
        if(W-end>=width) return end;
        return W;
    }
    void merge(const TraySourceMask& other) {
        if(other.masked()){begin=std::min(begin,other.begin);end=std::max(end,other.end);}
        unsafe=unsafe||other.unsafe;
    }
    void cover(const RECT& bar,const RECT& popup) {
        if(IsRectEmpty(&popup)){unsafe=true;return;}
        if(hit(bar,popup)){unsafe=true;return;}
        const RECT top{bar.left,bar.top-LONG(H),bar.right,bar.top};
        if(!hit(top,popup))return;
        begin=std::min(begin,UINT(std::max(popup.left,bar.left)-bar.left));
        end=std::max(end,UINT(std::min(popup.right,bar.right)-bar.left));
    }
    static TraySourceMask Read(const RECT& bar,DWORD explorer) {
        TraySourceMask result{};
        HWND w=nullptr;
        while((w=FindWindowExW(nullptr,w,L"TopLevelWindowForOverflowXamlIsland",nullptr))!=nullptr){
            DWORD owner=0;GetWindowThreadProcessId(w,&owner);
            if(owner!=explorer||!IsWindowVisible(w))continue;
            DWORD cloaked=0;
            if(SUCCEEDED(DwmGetWindowAttribute(w,DWMWA_CLOAKED,&cloaked,sizeof cloaked))&&cloaked)continue;
            RECT r{};
            if(!GetWindowRect(w,&r)){result.unsafe=true;continue;}
            result.cover(bar,r);
        }
        return result;
    }
};

inline bool traySourceMaskSelfTest(){
    W=3840; H=40; outH=60;
    RECT bar{0,2100,3840,2160};
    TraySourceMask mask{};
    mask.cover(bar,{3357,1907,3650,2100});
    if(mask.unsafe||mask.begin!=3357||mask.end!=3650||mask.seedBegin()!=3064)return false;
    if(TraySourceMask{0,400}.seedBegin()!=400 || TraySourceMask{0,UINT(W)}.seedBegin()!=W ||
       TraySourceMask{200,300,true}.seedBegin()!=W || TraySourceMask{}.seedBegin()!=W)return false;
    mask.cover(bar,{0,1907,100,2050}); // entirely above sampler
    if(mask.begin!=3357||mask.end!=3650)return false;
    mask.cover(bar,{3500,2090,3550,2101});
    return mask.unsafe;
}

// Independent optical parameters for the high-rate upper stripe. The lower
// decoration consumes these constants but does not sample the texture.
struct TaskbarOpticsParams {
    int w,h,sw,sh,x,y;
    float scale,radius,opacity,refraction,blur;
    unsigned tint;
    static TaskbarOpticsParams From(float scale,const PanelAppearance& p){
        return {W,outH,W,H,0,H,scale,16*scale,p.opacity/100.f,p.refraction/100.f,float(p.blur),p.tint};
    }
};
static_assert(sizeof(TaskbarOpticsParams)==48);
