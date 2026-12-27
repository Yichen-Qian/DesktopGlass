#include "../Native/StartMaterialSource/BackdropLink.h"
#include "../Native/TaskbarSplit/BackdropFeed.h"
#include <string_view>
#include <cassert>
#include <cstdio>
using namespace backdrop_link;
static void VerifyPhysicalCrop(){
 Source s{nullptr,0,{-1850,-970,-50,-70},{-1858,-978,-42,-62}};
 RECT t{-1790,-920,-850,-240},crop{};
 assert(Crop(s,t,1800,900,crop)&&crop.left==60&&crop.top==50&&crop.right==1000&&crop.bottom==730);
 assert(Crop(s,t,1816,916,crop)&&crop.left==68&&crop.top==58);
 assert(!Crop(s,t,1820,914,crop));
 assert(!Crop(s,{-1851,-910,-900,-210},1800,900,crop));
 assert(!Covers(t,{}));
 assert(Covers(t,t));
 auto other=s;
 other.pid++;
 assert(!(s==other));other=s;OffsetRect(&other.window,1,0);
 assert(!(s==other));
 assert(Resolve(nullptr,t,s));
 puts("PASS physical crop, extended frame, negative origin, partial occlusion, resize and owner loss");
}

int main(){
    VerifyPhysicalCrop();
    {
        using namespace std::literals;
        BackdropBindingWatch watch;
        assert(!watch.Observe(100,false));
        assert(!watch.Observe(1600,false));
        assert(watch.Observe(1601,false)=="host_not_bound"sv);
        assert(!watch.Observe(3000,false));
        assert(watch.Observe(3100,true)=="window_bound"sv);
        assert(!watch.Observe(6500,true));
        assert(watch.Observe(7000,false)=="window_unbound"sv);
        assert(!watch.Observe(7001,false));
        assert(watch.Observe(7200,true)=="window_bound"sv);
        assert(watch.Observe(9000,false)=="window_unbound"sv);
        assert(!watch.Observe(10500,false));
        assert(watch.Observe(10501,false)=="host_rebind_timeout"sv);
        assert(!watch.Observe(12000,false));
        assert(watch.Observe(12200,true)=="window_bound"sv);
        puts("PASS initial wait, brief detach, fresh rebind timeout and deduplication");
    }
    RECT screen{-3000,-1080,-1080,0},panel{-2800,-1050,-1980,-180},crop{};
    Source pair{reinterpret_cast<HWND>(1),23,screen,screen,reinterpret_cast<HWND>(2),screen};
    Source copy=pair;
    assert(copy==pair);
    copy.wallpaper=nullptr;assert(!(copy==pair));
    copy=pair;copy.wallpaperRect.top++;assert(!(copy==pair));
    copy=pair;copy.pid++;assert(!(copy==pair));
    copy=pair;copy.hwnd=pair.wallpaper;assert(!(copy==pair));
    assert(Crop(pair,panel,1920,1080,crop));
    RECT expected{200,30,1020,900};
    assert(EqualRect(&crop,&expected));
    assert(!Crop(pair,panel,1080,1920,crop));
    RECT seam=panel;seam.right=screen.right+1;
    assert(!Crop(pair,seam,1920,1080,crop));
    assert(!Covers(screen,{}));
    Source local{pair.hwnd,44,panel,panel};
    assert(Crop(local,panel,820,870,crop));
    RECT whole{0,0,820,870};
    assert(EqualRect(&crop,&whole));
    assert(!DesktopRoot(nullptr,0,screen,panel));
    static_assert(TransparentLayer(WS_EX_LAYERED,TRUE,LWA_ALPHA,0));
    static_assert(!TransparentLayer(WS_EX_LAYERED,TRUE,LWA_ALPHA,1));
    static_assert(!TransparentLayer(WS_EX_LAYERED,FALSE,LWA_ALPHA,0));
    static_assert(!TransparentLayer(WS_EX_LAYERED,TRUE,LWA_COLORKEY,0));
    static_assert(!TransparentLayer(WS_EX_TRANSPARENT,TRUE,LWA_ALPHA,0));
    assert(!ValidDesktop(nullptr,panel,pair.hwnd,pair.hwnd));
    assert(!ValidDesktop(nullptr,panel,nullptr,pair.wallpaper));
    assert(Reason("same_host")==8 && Reason("multiple_windows")==9 && Reason(nullptr)==17);
    Source rejected{};
    assert(DesktopSource(nullptr,0,screen,panel,rejected)!=nullptr);
    assert(!rejected.wallpaper);
    puts("Backdrop identity, two-layer bounds, negative origins and crop rejection OK.");
}
