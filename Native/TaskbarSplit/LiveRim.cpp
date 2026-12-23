#include <windows.h>
#include "RatePolicy.h"
#include "BackdropFeed.h"
#include "TaskbarVs.generated.h"
#include "TaskbarPs.generated.h"
#include "PanelVs.generated.h"
#include "PanelPs.generated.h"
#include <shellapi.h>
#include <dwmapi.h>
#include <d3d11_1.h>
#include <dxgi1_6.h>
#include <dcomp.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <stdexcept>
#include <vector>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <atomic>
#include <set>
#include <utility>
using Microsoft::WRL::ComPtr;
// A worker owns exactly one surface. The output and capture use physical pixels.
static int W=0,H=0,outH=0;


void check(HRESULT h,const char* where){if(FAILED(h)){printf("error,%s,%08lx\n",where,(unsigned long)h);throw std::runtime_error(where);}}
double ms(){LARGE_INTEGER a,b;QueryPerformanceCounter(&a);QueryPerformanceFrequency(&b);return 1000.*a.QuadPart/b.QuadPart;}
struct Win{HWND h;~Win(){if(h)DestroyWindow(h);}};
struct Handle{HANDLE v;~Handle(){if(v)CloseHandle(v);}};
struct Cancel{};
LRESULT CALLBACK layerWindow(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_NCHITTEST)return HTTRANSPARENT;
    if(m==WM_MOUSEACTIVATE)return MA_NOACTIVATE;
    return DefWindowProcW(h,m,w,l);
}
struct Frame {
    IDXGIOutputDuplication* dup;
    ComPtr<IDXGIResource> data;
    DXGI_OUTDUPL_FRAME_INFO info{};
    bool ok=false;
    Frame(IDXGIOutputDuplication* d,UINT timeout):dup(d){
        auto hr=dup->AcquireNextFrame(timeout,&info,&data);
        if(hr!=DXGI_ERROR_WAIT_TIMEOUT){check(hr,"AcquireNextFrame");ok=true;}
    }
    ~Frame(){if(ok)dup->ReleaseFrame();}
};
// Keep the same shader source and optimization, but never compile it in the reveal path.
template<size_t V, size_t P>
static auto makeRimShaders(ID3D11Device* dev, const BYTE (&vertex)[V], const BYTE (&pixel)[P]) {
    ComPtr<ID3D11VertexShader> vs; ComPtr<ID3D11PixelShader> ps;
    check(dev->CreateVertexShader(vertex, V, nullptr, &vs), "rim vertex shader");
    check(dev->CreatePixelShader(pixel, P, nullptr, &ps), "rim pixel shader");
    return std::pair{vs,ps};
}
static void verifyRimShaders() {
    ComPtr<ID3D11Device> dev;
    check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,
        D3D11_SDK_VERSION,&dev,nullptr,nullptr), "taskbar shader verify device");
    const auto begin=ms();
    auto shaders=makeRimShaders(dev.Get(),TaskbarVs,TaskbarPs);
    printf("embedded_taskbar_shader_create_ms,%.3f\n",ms()-begin);
    const auto panelBegin=ms();
    auto panel=makeRimShaders(dev.Get(),PanelVs,PanelPs);
    printf("embedded_panel_shader_create_ms,%.3f\n",ms()-panelBegin);
}
bool hit(const RECT&a,const RECT&b){return a.left<b.right&&a.right>b.left&&a.top<b.bottom&&a.bottom>b.top;}
bool intersects(Frame& f,const RECT& box,std::vector<RECT>& dirty,std::vector<DXGI_OUTDUPL_MOVE_RECT>& moves){
    if(!f.info.LastPresentTime.QuadPart) return false;
    const auto bytes=f.info.TotalMetadataBufferSize;
    if(!bytes) return true; // be conservative when a desktop update has no region metadata
    dirty.resize((bytes+sizeof(RECT)-1)/sizeof(RECT));
    moves.resize((bytes+sizeof(DXGI_OUTDUPL_MOVE_RECT)-1)/sizeof(DXGI_OUTDUPL_MOVE_RECT));
    UINT n=0;
    if(FAILED(f.dup->GetFrameDirtyRects(bytes,dirty.data(),&n))) return true;
    for(UINT i=0;i<n/sizeof(RECT);++i)if(hit(box,dirty[i]))return true;
    if(FAILED(f.dup->GetFrameMoveRects(bytes,moves.data(),&n))) return true;
    for(UINT i=0;i<n/sizeof(DXGI_OUTDUPL_MOVE_RECT);++i){
        auto& m=moves[i]; auto& d=m.DestinationRect;
        RECT src{m.SourcePoint.x,m.SourcePoint.y,m.SourcePoint.x+d.right-d.left,m.SourcePoint.y+d.bottom-d.top};
        if(hit(box,d)||hit(box,src))return true;
    }
    return false;
}
const char* deltaHlsl=R"(
Texture2D<float4> oldPixels:register(t0);
Texture2D<float4> newPixels:register(t1);
RWBuffer<uint> result:register(u0);
groupshared uint diff;
void checkPixels(uint2 at, bool valid, uint i) {
  if(i==0)diff=0;
  GroupMemoryBarrierWithGroupSync();
  if(valid && any(oldPixels.Load(int3(at,0)).rgb!=newPixels.Load(int3(at,0)).rgb))InterlockedOr(diff,1);
  GroupMemoryBarrierWithGroupSync();
  if(i==0 && diff)InterlockedOr(result[0],1);
}
[numthreads(16,8,1)]
void cs(uint3 at:SV_DispatchThreadID,uint i:SV_GroupIndex) {
  uint w,h;oldPixels.GetDimensions(w,h);checkPixels(at.xy,at.x<w && at.y<h,i);
}
cbuffer PanelComparePlan : register(b0) {
  uint4 strip[4];  // origin xy, extent zw in retained source texture
  uint4 groupEnds; // cumulative groups per strip
};
[numthreads(16,8,1)]
void panelCS(uint3 group:SV_GroupID,uint3 lane:SV_GroupThreadID,uint i:SV_GroupIndex) {
  uint band=(group.x>=groupEnds.x?1:0)+(group.x>=groupEnds.y?1:0)+(group.x>=groupEnds.z?1:0);
  uint groupInBand=group.x-(band==0?0:groupEnds[band-1]);
  uint4 area=strip[band];
  uint pitch=(area.z+15)/16;
  uint2 offset=uint2((groupInBand%pitch)*16,(groupInBand/pitch)*8)+lane.xy;
  checkPixels(area.xy+offset,all(offset<area.zw),i);
}
)";

ComPtr<ID3DBlob> compile(const char* name,const char* profile,const char* text){
    ComPtr<ID3DBlob> b,e;auto h=D3DCompile(text,strlen(text),nullptr,nullptr,nullptr,name,profile,D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&b,&e);
    if(FAILED(h)&&e)puts(static_cast<const char*>(e->GetBufferPointer()));check(h,"compute shader");return b;
}
#include "PanelAppearance.h"
#include "TaskbarSourceMask.h"
#include "SubsurfaceRimTrial.h"

// A tray transition can put Explorer above our still-visible rim. Only move
// our own HWND when the bar is provably in front. Keep all intervening
// topmost windows (including control glints) above the rim.
template<class Window, class Previous>
static bool barInFront(Window rim, Window bar, Previous previous) {
    for (unsigned i=0; i<64; ++i) {
        rim=previous(rim);
        if (!rim) return false;
        if (rim==bar) return true;
    }
    return false;
}

static bool orderSelfTest() {
    auto prev=[](int w){return w-1;};
    return barInFront(4,3,prev) && barInFront(7,2,prev) &&
           !barInFront(2,7,prev) && !barInFront(1,0,prev) &&
           !barInFront(4,2,[](int w){return w;});
}

static bool restoreRimOrder(HWND rim, HWND bar, DWORD explorer) {
    auto prev=[](HWND w){return GetWindow(w,GW_HWNDPREV);};
    if (!barInFront(rim,bar,prev)) return false;
    DWORD owner=0;
    GetWindowThreadProcessId(bar,&owner);
    if (owner!=explorer || !(GetWindowLongW(bar,GWL_EXSTYLE)&WS_EX_TOPMOST)) return false;
    const HWND anchor=prev(bar);
    if (anchor==rim || (anchor && !(GetWindowLongW(anchor,GWL_EXSTYLE)&WS_EX_TOPMOST))) return false;
    return SetWindowPos(rim,anchor?anchor:HWND_TOPMOST,0,0,0,0,
        SWP_NOSIZE|SWP_NOMOVE|SWP_NOACTIVATE|SWP_NOOWNERZORDER)!=FALSE;
}


// The native plate can be in a higher Shell band. Only sibling glass layers
// for the same verified owner may intervene between it and its backing edge.
constexpr auto rimHostKey = L"DesktopGlass.PanelRim.Host";
static bool siblingLayer(HWND w, DWORD owner) {
    wchar_t type[64]{};
    if(!GetClassNameW(w,type,64))return false;
    if(!wcscmp(type,L"DesktopGlass.PanelRim")){
        auto target=static_cast<HWND>(GetPropW(w,rimHostKey));
        DWORD pid{};
        return target && GetWindowThreadProcessId(target,&pid) && pid==owner;
    }
    DWORD pid{};
    return GetWindowThreadProcessId(w,&pid) && pid==owner &&
        (!wcscmp(type,L"Windows.UI.Core.CoreWindow") || !wcscmp(type,L"Xaml_WindowedPopupClass"));
}

// Windowed XAML presenters reserve an extra 16 DIP below the shadow on
// 23H2. Project only the optical worker onto the presenter, not the HWND.
// Preserve the original claim for stale-window invalidation.
static RECT presenterRect(RECT plate,RECT window,UINT dpi) {
    const LONG dx=plate.left-window.left,dy=plate.top-window.top;
    const auto offset=MulDiv(8,dpi,96);
    if(dy>=offset && std::abs(dx-dy)<=2 && std::abs(window.bottom-plate.bottom-dy)<=1 &&
        std::abs(window.right-plate.right-dx)<=1)
        OffsetRect(&plate,0,-offset);
    return plate;
}
static bool ensureSurfaceRimOrder(HWND rim, HWND host, DWORD owner) {
    if(!IsWindowVisible(rim)||!IsWindowVisible(host)||rim==host)return false;
    DWORD actual=0;
    GetWindowThreadProcessId(host,&actual);
    if(!actual||actual!=owner)return false;
    auto next=[](HWND w){return GetWindow(w,GW_HWNDNEXT);};
    if(barInFront(rim,host,next))return true;
    // Transparent XAML can live in a Shell band above ordinary topmost windows.
    // Accept a directly adjacent backing layer only for this plate. No unrelated
    // visible window may intervene. The same ownership checks run on each revisit.
    RECT area{};
    if(GetWindowRect(rim,&area) && !IsRectEmpty(&area)){
        auto w=next(host);
        for(unsigned i=0;w && i<128;++i,w=next(w)){
            if(w==rim)return true;
            if(!IsWindowVisible(w))continue;
            RECT box{};
            if(!GetWindowRect(w,&box))break;
            if(!hit(area,box) || siblingLayer(w,owner))continue;
            DWORD cloaked{};
            if(SUCCEEDED(DwmGetWindowAttribute(w,DWMWA_CLOAKED,&cloaked,sizeof cloaked)) && cloaked)continue;
            break;
        }
    }
    if(restoreRimOrder(rim,host,owner)&&barInFront(rim,host,next))return true;

    // A topmost anchor in another shell band may not change relative order.
    // Retry only if moving our overlay cannot cover a higher visible pane.
    RECT plate{};
    if(!(GetWindowLongW(host,GWL_EXSTYLE)&WS_EX_TOPMOST)||
       !GetWindowRect(rim,&plate)||IsRectEmpty(&plate))return false;
    HWND w=GetWindow(host,GW_HWNDPREV);
    for(unsigned i=0;w&&i<128;++i,w=GetWindow(w,GW_HWNDPREV)){
        if(w==rim||!IsWindowVisible(w))continue;
        DWORD cloaked=0;
        if(SUCCEEDED(DwmGetWindowAttribute(w,DWMWA_CLOAKED,&cloaked,sizeof cloaked))&&cloaked)continue;
        RECT q{};
        if(!GetWindowRect(w,&q)||hit(plate,q))return false;
    }
    if(w)return false;
    return SetWindowPos(rim,HWND_TOPMOST,0,0,0,0,
        SWP_NOSIZE|SWP_NOMOVE|SWP_NOACTIVATE|SWP_NOOWNERZORDER)!=FALSE &&
        barInFront(rim,host,next);
}


// Batched QPC markers on the existing redirected pipe, never per-frame file I/O.
struct TraceFrames {
    char data[8192]{};
    int used=0;
    double last=0;
    void flush(){
        if(used){data[used]=0;printf("dg_frames,%s\n",data);fflush(stdout);used=0;}
        last=ms();
    }
    void tick(){if(used && ms()-last>125.)flush();}
    void mark(char tag){
        LARGE_INTEGER at{};QueryPerformanceCounter(&at);
        if(used>8100)flush();
        used+=sprintf_s(data+used,sizeof(data)-used,"%c%lld ",tag,at.QuadPart);
    }
    ~TraceFrames(){flush();}
};
static TraceFrames trace;
static void reason(const char* stage){printf("dg_reason,%s\n",stage);fflush(stdout);}

#include "FixedRim.h"
#include "PanelRim.h"

int live(DWORD parent,const wchar_t* token,HWND taskbar,const char* selected,const RECT* panel=nullptr,DWORD panelPid=0,const RECT* peer=nullptr,int subRole=-1){
    for(auto t=token;*t;++t)if(!iswxdigit(*t))return 2;
    if(wcslen(token)!=32)return 2;
    auto get=[&](const wchar_t* suffix,DWORD mask){
        wchar_t n[128];swprintf_s(n,L"Local\\DesktopGlass.Split.%s.%s",token,suffix);
        return OpenEventW(mask,FALSE,n);
    };
    Handle parentGone{OpenProcess(SYNCHRONIZE,FALSE,parent)},stop{get(L"Stop",SYNCHRONIZE)},
    go{get(L"Go",SYNCHRONIZE)},prepared{get(L"Prepared",EVENT_MODIFY_STATE)},ready{get(L"Ready",EVENT_MODIFY_STATE)};
    if(!parentGone.v||!stop.v||!go.v||!prepared.v||!ready.v)return 3;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    RECT shown{}; wchar_t k[48]{};
    DWORD initialPid=0;GetWindowThreadProcessId(taskbar,&initialPid);
    if(!GetClassNameW(taskbar,k,48)||
        (panel?(panelPid==0||initialPid!=panelPid||
            (wcscmp(k,L"Windows.UI.Core.CoreWindow")&&wcscmp(k,L"TopLevelWindowForOverflowXamlIsland")&&wcscmp(k,L"Shell_InputSwitchTopLevelWindow")&&wcscmp(k,L"Xaml_WindowedPopupClass")))
        :wcscmp(k,L"Shell_TrayWnd")!=0)||
        !GetWindowRect(taskbar,&shown)||IsRectEmpty(&shown)||
        !GetDpiForWindow(taskbar)){reason("host_class_pid_monitor_geometry_dpi");return 4;}
    const HMONITOR monitor=MonitorFromWindow(taskbar,MONITOR_DEFAULTTONULL);
    const wchar_t* subPlateClaim = subRole >= 0 ? sub_rim::keys[subRole].bounds : nullptr;
    const HANDLE subPlateWord = panel && subPlateClaim ? reinterpret_cast<HANDLE>(sub_rim::Pack(*panel)) : nullptr;
    if (subPlateClaim && (!subPlateWord || GetPropW(taskbar, subPlateClaim) != subPlateWord)) {reason("claim_missing");return 4;}

    auto guardTaskbar=[&]{
        if (subPlateClaim && GetPropW(taskbar, subPlateClaim) != subPlateWord){reason("claim_changed");throw Cancel{};}
        MSG l;while(PeekMessageW(&l,nullptr,0,0,PM_REMOVE)){if(l.message==WM_QUIT)throw Cancel{};TranslateMessage(&l);DispatchMessageW(&l);}
        RECT r{};if(WaitForSingleObject(stop.v,0)==WAIT_OBJECT_0||WaitForSingleObject(parentGone.v,0)==WAIT_OBJECT_0||
            !IsWindowVisible(taskbar)||!GetWindowRect(taskbar,&r)||!EqualRect(&shown,&r)){reason(WaitForSingleObject(stop.v,0)==WAIT_OBJECT_0?"stop_requested":WaitForSingleObject(parentGone.v,0)==WAIT_OBJECT_0?"parent_exit":!IsWindowVisible(taskbar)?"window_hidden":"window_rect_changed");throw Cancel{};}
    };
    int fieldX=0,fieldY=0;
        ComPtr<IDXGIFactory2> factory;check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)),"factory");
        ComPtr<IDXGIAdapter1> adapter; ComPtr<IDXGIOutput> output;
        DXGI_OUTPUT_DESC desc{};
        for(UINT a=0;!output;++a){
            ComPtr<IDXGIAdapter1> candidate;
            HRESULT hr=factory->EnumAdapters1(a,&candidate);
            if(hr==DXGI_ERROR_NOT_FOUND) break;
            check(hr,"EnumAdapters1");
            for(UINT o=0;;++o){
                ComPtr<IDXGIOutput> tmp;hr=candidate->EnumOutputs(o,&tmp);
                if(hr==DXGI_ERROR_NOT_FOUND)break;
                check(hr,"EnumOutputs");check(tmp->GetDesc(&desc),"output");
                if(desc.AttachedToDesktop&&desc.Monitor==monitor){adapter=candidate;output=tmp;break;}
            }
        }
        if(!output)throw std::runtime_error("monitor_adapter_not_found");
        if(desc.Rotation!=DXGI_MODE_ROTATION_IDENTITY)throw std::runtime_error("unsupported_rotated_source_coordinates");
        const RECT mon=desc.DesktopCoordinates;
        if(!panel){
            W=shown.right-shown.left;outH=shown.bottom-shown.top;
            H=std::min<int>(shown.top-mon.top,MulDiv(32,GetDpiForWindow(taskbar),96));
            if(H<=0 || shown.left<mon.left)throw std::runtime_error("no exterior above taskbar");
            fieldX=shown.left;fieldY=shown.top-int(H);
            if(fieldY<mon.top||int(shown.right)>mon.right||shown.bottom>mon.bottom)throw std::runtime_error("nonoverlap geometry");
            printf("geometry,capture_bottom,%ld,overlay_top,%ld,overlay_height,%u,taskbar_height,%ld\n",shown.top,shown.top,outH,shown.bottom-shown.top);
        }
        RECT box{fieldX-mon.left,fieldY-mon.top,fieldX-mon.left+LONG(W),fieldY-mon.top+LONG(H)};
        const auto requested=Rate::resolve(selected);
        ComPtr<IDXGIOutput6> o6; DXGI_OUTPUT_DESC1 col{};
        if(FAILED(output.As(&o6))||FAILED(o6->GetDesc1(&col))||col.ColorSpace!=DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709)throw std::runtime_error("unsupported_or_unknown_output_color_space_SDR_required");
        ComPtr<ID3D11Device> dev;ComPtr<ID3D11DeviceContext> ctx;
        check(D3D11CreateDevice(adapter.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,&ctx),"device");
        ComPtr<IDXGIOutput1> out1;check(output.As(&out1),"output1");
        ComPtr<IDXGIOutputDuplication> dup;check(out1->DuplicateOutput(dev.Get(),&dup),"duplication");
    RECT plateBounds{};
    if(panel) plateBounds = subPlateClaim && !wcscmp(k,L"Xaml_WindowedPopupClass") ?
        presenterRect(*panel,shown,GetDpiForWindow(taskbar)) : *panel;
    if(panel)return panelRim(plateBounds,token,taskbar,panelPid,mon,peer,requested,prepared.v,go.v,ready.v,stop.v,parentGone.v,
        factory,dev,ctx,dup,guardTaskbar,
        subRole==int(sub_rim::Role::Inset),!subPlateClaim);

    PanelAppearanceReader style(token);
    if(!style.Ready()){reason("style_not_ready");return 4;}
    auto appliedStyle=style.Word();
    if(!PanelAppearance::Decode(appliedStyle).Valid()){reason("style_invalid");return 4;}
    HINSTANCE inst=GetModuleHandleW(nullptr);
    WNDCLASSW wc{};wc.lpfnWndProc=layerWindow;wc.hInstance=inst;wc.lpszClassName=L"DesktopGlass.SplitPreview";
    if(!RegisterClassW(&wc))throw std::runtime_error("window registration");
    const DWORD ex=WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_TRANSPARENT|WS_EX_LAYERED|WS_EX_TOPMOST;
    Win glass{CreateWindowExW(ex|WS_EX_NOREDIRECTIONBITMAP,wc.lpszClassName,L"DesktopGlass.TaskbarRim",WS_POPUP|WS_DISABLED,
        fieldX,shown.top,W,outH,nullptr,nullptr,inst,nullptr)};
    if(!glass.h||!SetLayeredWindowAttributes(glass.h,0,255,LWA_ALPHA))throw std::runtime_error("overlay window");
        ComPtr<IDXGIDevice> dx;check(dev.As(&dx),"dxgi device");
        ComPtr<IDCompositionDevice> comp;check(DCompositionCreateDevice(dx.Get(),IID_PPV_ARGS(&comp)),"composition");
        ComPtr<IDCompositionTarget> target;check(comp->CreateTargetForHwnd(glass.h,TRUE,&target),"target");
        ComPtr<IDCompositionVisual> visual;check(comp->CreateVisual(&visual),"visual");
        DXGI_SWAP_CHAIN_DESC1 s{};s.Width=W;s.Height=outH;s.Format=DXGI_FORMAT_B8G8R8A8_UNORM;s.SampleDesc.Count=1;
        s.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;s.BufferCount=2;s.Scaling=DXGI_SCALING_STRETCH;s.SwapEffect=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;s.AlphaMode=DXGI_ALPHA_MODE_PREMULTIPLIED;
        ComPtr<IDXGISwapChain1> chain;check(factory->CreateSwapChainForComposition(dev.Get(),&s,nullptr,&chain),"swap chain");
        check(visual->SetContent(chain.Get()),"SetContent");check(target->SetRoot(visual.Get()),"SetRoot");
        check(comp->Commit(),"Commit");
        ComPtr<ID3D11Texture2D> back;check(chain->GetBuffer(0,IID_PPV_ARGS(&back)),"back buffer");
        ComPtr<ID3D11RenderTargetView> rtv;check(dev->CreateRenderTargetView(back.Get(),nullptr,&rtv),"render target");
        D3D11_TEXTURE2D_DESC t{};t.Width=W;t.Height=H;t.MipLevels=1;t.ArraySize=1;t.Format=DXGI_FORMAT_B8G8R8A8_UNORM;t.SampleDesc.Count=1;t.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> region;check(dev->CreateTexture2D(&t,nullptr,&region),"GPU region");
        ComPtr<ID3D11ShaderResourceView> srv;check(dev->CreateShaderResourceView(region.Get(),nullptr,&srv),"shader view");
    auto shaders=makeRimShaders(dev.Get(),TaskbarVs,TaskbarPs);
    const auto& vs=shaders.first;const auto& ps=shaders.second;
    D3D11_VIEWPORT viewport{0,0,float(W),float(outH),0,1};
    ctx->RSSetViewports(1,&viewport);ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs.Get(),nullptr,0);ctx->PSSetShader(ps.Get(),nullptr,0);
    const float scale=GetDpiForWindow(taskbar)/96.f;
    auto optical=TaskbarOpticsParams::From(scale,PanelAppearance::Decode(appliedStyle));
    D3D11_BUFFER_DESC constants{};constants.ByteWidth=sizeof(optical);constants.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA initial{&optical,0,0};
    ComPtr<ID3D11Buffer> parameters;
    check(dev->CreateBuffer(&constants,&initial,&parameters),"taskbar optics");
    ctx->PSSetConstantBuffers(0,1,parameters.GetAddressOf());
    D3D11_BOX crop{UINT(box.left),UINT(box.top),0,UINT(box.right),UINT(box.bottom),1};
    auto capture=[&](Frame& f,ID3D11Texture2D* texture,const TraySourceMask& mask){
        ComPtr<ID3D11Texture2D> raw;check(f.data.As(&raw),"render source");
        auto clean=[&](UINT begin,UINT end){
            if(begin>=end)return;
            auto cut=crop;cut.left+=begin;cut.right=crop.left+end;
            ctx->CopySubresourceRegion(texture,0,begin,0,0,raw.Get(),0,&cut);
        };
        if(!mask.masked()){clean(0,W);return;}
        clean(0,mask.begin);clean(mask.end,W);
        if(texture==region.Get()){
            const auto seed=mask.seedBegin();
            if(seed==W)throw Cancel{};
            auto first=crop;
            first.left+=seed;
            first.right=first.left+(mask.end-mask.begin);
            ctx->CopySubresourceRegion(texture,0,mask.begin,0,0,raw.Get(),0,&first);
            return;
        }
        D3D11_BOX hold{mask.begin,0,0,mask.end,H,1};
        ctx->CopySubresourceRegion(texture,0,mask.begin,0,0,region.Get(),0,&hold);
    };
    fixed_rim::Completions meter(dev.Get(),ctx.Get(),requested.hz);
    auto draw=[&]{
        meter.beforeDraw();
        ctx->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);
        ctx->PSSetShaderResources(0,1,srv.GetAddressOf());
        ctx->Draw(3,0);
        meter.afterDraw();
        ID3D11ShaderResourceView* none=nullptr;ctx->PSSetShaderResources(0,1,&none);
        check(chain->Present(1,0),"taskbar rim present");meter.presented();trace.mark('s');
    };

    if(!SetEvent(prepared.v))throw std::runtime_error("prepare");
    HANDLE events[]{stop.v,parentGone.v,go.v};
    if(WaitForMultipleObjects(3,events,FALSE,3500)!=WAIT_OBJECT_0+2){reason("go_wait_cancel_or_timeout");return 0;}
    guardTaskbar();DwmFlush();guardTaskbar();
    bool heldStrip=false;
    {
        auto opening=TraySourceMask::Read(shown,initialPid);
        Frame f(dup.Get(),450);
        opening.merge(TraySourceMask::Read(shown,initialPid));
        if(!f.ok||opening.unsafe){reason(!f.ok?"first_frame_timeout":"unsafe_capture");throw Cancel{};}
        capture(f,region.Get(),opening);trace.mark('c');
        heldStrip=opening.masked();
    }
    draw();guardTaskbar();ShowWindow(glass.h,SW_SHOWNOACTIVATE);
    if(!SetEvent(ready.v))throw std::runtime_error("ready");
    printf("ready,%.3f\n",requested.hz);fflush(stdout);
        std::vector<RECT> dirty;
        std::vector<DXGI_OUTDUPL_MOVE_RECT> moves;
        const auto bytes=compile("cs","cs_5_0",deltaHlsl);
        ComPtr<ID3D11ComputeShader> cs;
        check(dev->CreateComputeShader(bytes->GetBufferPointer(),bytes->GetBufferSize(),nullptr,&cs),"compare shader");
        ComPtr<ID3D11Texture2D> trial, latest;
        ComPtr<ID3D11ShaderResourceView> trialView, latestView;
        check(dev->CreateTexture2D(&t,nullptr,&trial),"compare texture");
        check(dev->CreateTexture2D(&t,nullptr,&latest),"latest texture");
        check(dev->CreateShaderResourceView(trial.Get(),nullptr,&trialView),"compare view");
        check(dev->CreateShaderResourceView(latest.Get(),nullptr,&latestView),"latest view");
        D3D11_BUFFER_DESC bd{}; bd.ByteWidth=4;bd.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
        ComPtr<ID3D11Buffer> flag, cpuFlag;
        check(dev->CreateBuffer(&bd,nullptr,&flag),"GPU change bit");
        bd.BindFlags=0;bd.Usage=D3D11_USAGE_STAGING;bd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        check(dev->CreateBuffer(&bd,nullptr,&cpuFlag),"async change bit");
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};ud.Format=DXGI_FORMAT_R32_UINT;ud.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;ud.Buffer.NumElements=1;
        ComPtr<ID3D11UnorderedAccessView> uav;check(dev->CreateUnorderedAccessView(flag.Get(),&ud,&uav),"change bit UAV");
        D3D11_QUERY_DESC qd{D3D11_QUERY_EVENT,0};ComPtr<ID3D11Query> done;check(dev->CreateQuery(&qd,&done),"compare completion");
        ctx->CSSetShader(cs.Get(),nullptr,0);
        bool pending=false, queued=false;
        auto startCompare=[&]{
            std::swap(trial,latest);std::swap(trialView,latestView); queued=false;
            UINT zero[4]{};ctx->ClearUnorderedAccessViewUint(uav.Get(),zero);
            ID3D11ShaderResourceView* textures[]{srv.Get(),trialView.Get()};ctx->CSSetShaderResources(0,2,textures);
            ctx->CSSetUnorderedAccessViews(0,1,uav.GetAddressOf(),nullptr);ctx->Dispatch((W+15)/16,(H+7)/8,1);
            ID3D11ShaderResourceView* none[]{nullptr,nullptr};ctx->CSSetShaderResources(0,2,none);
            ID3D11UnorderedAccessView* noUav=nullptr;ctx->CSSetUnorderedAccessViews(0,1,&noUav,nullptr);
            ctx->CopyResource(cpuFlag.Get(),flag.Get());ctx->End(done.Get());ctx->Flush();pending=true;
        };
        auto changed=[&]{
            auto hr=ctx->GetData(done.Get(),nullptr,0,D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if(hr==S_FALSE)return -1;
            check(hr,"compare completion");
            D3D11_MAPPED_SUBRESOURCE data{};
            hr=ctx->Map(cpuFlag.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&data);
            if(hr==DXGI_ERROR_WAS_STILL_DRAWING)return -1;
            check(hr,"async bit only");
            auto value=*static_cast<const UINT*>(data.pData);ctx->Unmap(cpuFlag.Get(),0);
            return value?1:0;
        };

    fixed_rim::Clock clock(stop.v,parentGone.v,requested.hz);
    meter.start();
    double nextOrderCheck=ms();
    auto finishCompare=[&]{
        if(!pending)return;
        int d=changed();
        if(d<0)return;
        pending=false;
        if(d){trace.mark('i');std::swap(region,trial);std::swap(srv,trialView);}
    };
    for(;;){
        clock.sample();trace.tick();guardTaskbar();finishCompare();
        const auto revision=style.Word();
        if(revision!=appliedStyle){
            const auto look=PanelAppearance::Decode(revision);
            if(!look.Valid()){reason("style_changed_invalid");return 4;}
            optical=TaskbarOpticsParams::From(scale,look);
            ctx->UpdateSubresource(parameters.Get(),0,nullptr,&optical,0,0);
            appliedStyle=revision;
        }
        const auto now=ms();
        if(now>=nextOrderCheck){
            const bool moved=restoreRimOrder(glass.h,taskbar,initialPid);
            nextOrderCheck=now+(moved?250.:100.);
            if(moved){printf("rim_order_restored\n");fflush(stdout);}
        }
        {
            auto mask=TraySourceMask::Read(shown,initialPid);
            Frame f(dup.Get(),0);
            if(f.ok&&((heldStrip&&!mask.masked())||intersects(f,box,dirty,moves))){
                mask.merge(TraySourceMask::Read(shown,initialPid));
                if(mask.unsafe)throw Cancel{};
                capture(f,latest.Get(),mask);trace.mark('c');heldStrip=mask.masked();queued=true;
            }
        }
        if(!pending&&queued)startCompare();
        clock.beat();guardTaskbar();
        if(!IsWindowVisible(glass.h)){reason("rim_hidden");throw Cancel{};}
        finishCompare();
        meter.account(clock.slots.advance(ms()));
        draw();
    }
}
int wmain(int argc,wchar_t** argv){
    try{
        if(argc==2&&!wcscmp(argv[1],L"--self-test"))return
            presenterRect({3100,2019,3263,2110},{3087,2006,3276,2123},120).top==2009 &&
            presenterRect({3100,2019,3263,2110},{3099,2018,3264,2111},120).top==2019 && orderSelfTest()&&fixed_rim::selfTest()&&Rate::selfTest()&&panelSelfTest()&&panelAppearanceSelfTest()&&traySourceMaskSelfTest()?0:9;
        if(argc==2&&!wcscmp(argv[1],L"--verify-rim-shaders")){verifyRimShaders();return 0;}
        int subRole=-1;
        if((argc==11||argc==15)&&wcsncmp(argv[argc-1],L"--sub=",6)==0)
        {
            const auto value=argv[argc-1][6];
            if(value<L'0'||value>L'7'||argv[argc-1][7]) return 2;
            subRole=value-L'0';
            --argc;
        }
        if(argc!=5&&argc!=10&&argc!=14)return 2;
        char rate[24]{};
        if(!WideCharToMultiByte(CP_ACP,0,argv[4],-1,rate,sizeof(rate),nullptr,nullptr))return 2;
        RECT panel{}, peer{};DWORD owner=0;
        if(argc>=10){panel={_wtoi(argv[5]),_wtoi(argv[6]),_wtoi(argv[7]),_wtoi(argv[8])};owner=wcstoul(argv[9],nullptr,10);}
        if(argc==14)peer={_wtoi(argv[10]),_wtoi(argv[11]),_wtoi(argv[12]),_wtoi(argv[13])};
        return live(wcstoul(argv[1],nullptr,10),argv[2],reinterpret_cast<HWND>(_wcstoui64(argv[3],nullptr,10)),rate,
            argc>=10?&panel:nullptr,owner,argc==14?&peer:nullptr,subRole);
    }catch(const Cancel&){return 0;}catch(const std::exception& e){printf("fallback,%s\n",e.what());return 20;}
}
