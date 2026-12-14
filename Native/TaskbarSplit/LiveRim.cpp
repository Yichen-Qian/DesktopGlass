#include <windows.h>
#include "RatePolicy.h"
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
using Microsoft::WRL::ComPtr;
constexpr UINT W=3840,H=40, pad=0, outH=60;

using Rate::Budget;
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
  checkPixels(at.xy,true,i);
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
#include "PanelRim.h"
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


int live(DWORD parent,const wchar_t* token,HWND taskbar,const char* selected,const RECT* panel=nullptr,DWORD panelPid=0,const RECT* peer=nullptr){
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
    if(GetSystemMetrics(SM_CMONITORS)!=1||!GetClassNameW(taskbar,k,48)||
        (panel?(panelPid==0||initialPid!=panelPid||
            (wcscmp(k,L"Windows.UI.Core.CoreWindow")&&wcscmp(k,L"TopLevelWindowForOverflowXamlIsland")))
        :wcscmp(k,L"Shell_TrayWnd")!=0)||
        !GetWindowRect(taskbar,&shown)||(!panel&&(shown.right-shown.left!=W||shown.bottom-shown.top!=outH))||
        GetDpiForWindow(taskbar)!=120)return 4;
    const HMONITOR monitor=MonitorFromWindow(taskbar,MONITOR_DEFAULTTONULL);
    auto guardTaskbar=[&]{
        MSG l;while(PeekMessageW(&l,nullptr,0,0,PM_REMOVE)){if(l.message==WM_QUIT)throw Cancel{};TranslateMessage(&l);DispatchMessageW(&l);}
        RECT r{};if(WaitForSingleObject(stop.v,0)==WAIT_OBJECT_0||WaitForSingleObject(parentGone.v,0)==WAIT_OBJECT_0||
            !IsWindowVisible(taskbar)||!GetWindowRect(taskbar,&r)||!EqualRect(&shown,&r))throw Cancel{};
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
        if(!output||desc.Rotation!=DXGI_MODE_ROTATION_IDENTITY)throw std::runtime_error("primary output or rotation");
        const RECT mon=desc.DesktopCoordinates;
        if(!panel){
            if(mon.right-mon.left<int(W)||mon.bottom-mon.top<500)throw std::runtime_error("probe area");
            fieldX=shown.left;fieldY=shown.top-int(H);
            if(fieldY<mon.top||int(shown.right)>mon.right||shown.bottom!=mon.bottom)throw std::runtime_error("nonoverlap geometry");
            printf("geometry,capture_bottom,%ld,overlay_top,%ld,overlay_height,%u,taskbar_height,%ld\n",shown.top,shown.top,outH,shown.bottom-shown.top);
        }
        RECT box{fieldX-mon.left,fieldY-mon.top,fieldX-mon.left+LONG(W),fieldY-mon.top+LONG(H)};
        DEVMODEW dm{};dm.dmSize=sizeof(dm); double displayHz=120.;
        MONITORINFOEXW info{};info.cbSize=sizeof(info);if(GetMonitorInfoW(monitor,reinterpret_cast<MONITORINFO*>(&info))&&EnumDisplaySettingsW(info.szDevice,ENUM_CURRENT_SETTINGS,&dm)&&dm.dmDisplayFrequency>=60)displayHz=dm.dmDisplayFrequency;
        printf("display_hz,%.0f\n",displayHz);
        const auto requested=Rate::resolve(selected,displayHz,false);
        ComPtr<IDXGIOutput6> o6; DXGI_OUTPUT_DESC1 col{};
        if(FAILED(output.As(&o6))||FAILED(o6->GetDesc1(&col))||col.ColorSpace!=DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709)throw std::runtime_error("preview SDR only");
        ComPtr<ID3D11Device> dev;ComPtr<ID3D11DeviceContext> ctx;
        check(D3D11CreateDevice(adapter.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,&ctx),"device");
        ComPtr<IDXGIOutput1> out1;check(output.As(&out1),"output1");
        ComPtr<IDXGIOutputDuplication> dup;check(out1->DuplicateOutput(dev.Get(),&dup),"duplication");
    if(panel)return panelRim(*panel,token,taskbar,panelPid,mon,peer,requested,prepared.v,go.v,ready.v,stop.v,parentGone.v,
        factory,dev,ctx,dup,guardTaskbar);

    PanelAppearanceReader style(token);
    if(!style.Ready())return 4;
    auto appliedStyle=style.Word();
    if(!PanelAppearance::Decode(appliedStyle).Valid())return 4;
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
        auto loadOptics=[&](const char* entry,const char* profile){
            ComPtr<ID3DBlob> code,msg;
            const auto h=D3DCompileFromFile(L"Hybrid.hlsl",nullptr,nullptr,entry,profile,D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&msg);
            if(FAILED(h)&&msg)puts(static_cast<const char*>(msg->GetBufferPointer()));
            check(h,"hybrid optics compile");return code;
        };
        const auto v=loadOptics("VS","vs_5_0"), p=loadOptics("PS","ps_5_0");
        ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
        check(dev->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),nullptr,&vs),"vertex shader");
        check(dev->CreatePixelShader(p->GetBufferPointer(),p->GetBufferSize(),nullptr,&ps),"pixel shader");
    D3D11_VIEWPORT viewport{0,0,float(W),float(outH),0,1};
    ctx->RSSetViewports(1,&viewport);ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs.Get(),nullptr,0);ctx->PSSetShader(ps.Get(),nullptr,0);
    const float scale=GetDpiForWindow(taskbar)/96.f;
    const UINT seedHeight=H+UINT(std::ceil(18.f*scale));
    auto optical=TaskbarOpticsParams::From(scale,PanelAppearance::Decode(appliedStyle),seedHeight);
    D3D11_BUFFER_DESC constants{};constants.ByteWidth=sizeof(optical);constants.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA initial{&optical,0,0};
    ComPtr<ID3D11Buffer> parameters;
    check(dev->CreateBuffer(&constants,&initial,&parameters),"taskbar optics");
    ctx->PSSetConstantBuffers(0,1,parameters.GetAddressOf());
    struct Blend{int x,y,w,h;float from,to;int mode,pad;};
    const Blend blend{0,0,W,H,.5f,7.5f,2,0};
    D3D11_BUFFER_DESC blendDesc{};blendDesc.ByteWidth=sizeof(blend);blendDesc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA blendData{&blend,0,0};
    ComPtr<ID3D11Buffer> blendBuffer;
    check(dev->CreateBuffer(&blendDesc,&blendData,&blendBuffer),"taskbar upper optical blend");
    ctx->PSSetConstantBuffers(1,1,blendBuffer.GetAddressOf());
    auto seedDesc=t;seedDesc.Height=seedHeight;
    ComPtr<ID3D11Texture2D> seed;
    ComPtr<ID3D11ShaderResourceView> seedView;
    check(dev->CreateTexture2D(&seedDesc,nullptr,&seed),"upper optical near-rim starter");
    check(dev->CreateShaderResourceView(seed.Get(),nullptr,&seedView),"upper optical near-rim view");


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
        D3D11_BOX hold{mask.begin,0,0,mask.end,H,1};
        ctx->CopySubresourceRegion(texture,0,mask.begin,0,0,region.Get(),0,&hold);
    };
    auto draw=[&]{
        ctx->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);
        ID3D11ShaderResourceView* source[]{seedView.Get(),srv.Get()};
        ctx->PSSetShaderResources(0,2,source);
        ctx->Draw(3,0);
        ID3D11ShaderResourceView* none[]{nullptr,nullptr};ctx->PSSetShaderResources(0,2,none);
        check(chain->Present(1,0),"taskbar rim present");
    };

    if(!SetEvent(prepared.v))throw std::runtime_error("prepare");
    HANDLE events[]{stop.v,parentGone.v,go.v};
    if(WaitForMultipleObjects(3,events,FALSE,3500)!=WAIT_OBJECT_0+2)return 0;
    guardTaskbar();DwmFlush();guardTaskbar();
    {
        auto opening=TraySourceMask::Read(shown,initialPid);
        Frame f(dup.Get(),450);
        opening.merge(TraySourceMask::Read(shown,initialPid));
        if(!f.ok||opening.unsafe||opening.masked())throw Cancel{};
        capture(f,region.Get(),opening);
        // Seed only neighboring upper rows once. The lower decoration has no input texture.
        ComPtr<ID3D11Texture2D> raw;check(f.data.As(&raw),"upper starter source");
        auto seedCrop=crop;seedCrop.bottom=seedCrop.top+seedHeight;
        ctx->CopySubresourceRegion(seed.Get(),0,0,0,0,raw.Get(),0,&seedCrop);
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
            ctx->CSSetUnorderedAccessViews(0,1,uav.GetAddressOf(),nullptr);ctx->Dispatch(W/16,H/8,1);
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

    Budget limit{ms(),1.,requested.hz/1000.};
    bool fresh=false;
    unsigned upper=0;double sample=ms(), nextOrderCheck=sample;
    for(;;){
        try{guardTaskbar();}catch(const Cancel&){break;}
        if(pending){int d=changed();if(d>=0){pending=false;if(d){std::swap(region,trial);std::swap(srv,trialView);fresh=true;}}}
        const auto revision=style.Word();
        if(revision!=appliedStyle){
            const auto look=PanelAppearance::Decode(revision);
            if(!look.Valid())return 4;
            optical=TaskbarOpticsParams::From(scale,look,seedHeight);
            ctx->UpdateSubresource(parameters.Get(),0,nullptr,&optical,0,0);
            appliedStyle=revision;
            fresh=true;
        }
        const auto now=ms();
        if(now>=nextOrderCheck){
            const bool moved=restoreRimOrder(glass.h,taskbar,initialPid);
            nextOrderCheck=now+(moved?250.:100.);
            if(moved){printf("rim_order_restored\n");fflush(stdout);}
        }
        if(fresh&&limit.take(now)){draw();fresh=false;++upper;}
        if(!pending&&queued)startCompare();
        auto mask=TraySourceMask::Read(shown,initialPid);
        Frame f(dup.Get(),pending||fresh?1:12);
        if(f.ok&&intersects(f,box,dirty,moves)){
            mask.merge(TraySourceMask::Read(shown,initialPid));
            if(mask.unsafe)throw Cancel{};
            capture(f,latest.Get(),mask);queued=true;
        }
        if(now-sample>=2500){printf("interval,%.3f,upper,%u,lower_static,1\n",now-sample,upper);fflush(stdout);sample=now;upper=0;}
    }
    ShowWindow(glass.h,SW_HIDE);return 0;
}
int wmain(int argc,wchar_t** argv){
    try{
        if(argc==2&&!wcscmp(argv[1],L"--self-test"))return orderSelfTest()&&Rate::selfTest()&&panelSelfTest()&&panelAppearanceSelfTest()&&traySourceMaskSelfTest()?0:9;
        if(argc!=5&&argc!=10&&argc!=14)return 2;
        char rate[24]{};
        if(!WideCharToMultiByte(CP_ACP,0,argv[4],-1,rate,sizeof(rate),nullptr,nullptr))return 2;
        RECT panel{}, peer{};DWORD owner=0;
        if(argc>=10){panel={_wtoi(argv[5]),_wtoi(argv[6]),_wtoi(argv[7]),_wtoi(argv[8])};owner=wcstoul(argv[9],nullptr,10);}
        if(argc==14)peer={_wtoi(argv[10]),_wtoi(argv[11]),_wtoi(argv[12]),_wtoi(argv[13])};
        return live(wcstoul(argv[1],nullptr,10),argv[2],reinterpret_cast<HWND>(_wcstoui64(argv[3],nullptr,10)),rate,
            argc>=10?&panel:nullptr,owner,argc==14?&peer:nullptr);
    }catch(const Cancel&){return 0;}catch(const std::exception& e){printf("fallback,%s\n",e.what());return 20;}
}
