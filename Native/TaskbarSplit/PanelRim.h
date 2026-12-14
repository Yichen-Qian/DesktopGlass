#pragma once
#include "PanelAppearance.h"
namespace panel_gpu {
struct Layout {
    RECT panel,src;
    std::array<RECT,4> strips;
    bool init(RECT r,RECT screen,const RECT* peer=nullptr){
        panel=r;
        const LONG w=r.right-r.left,h=r.bottom-r.top;
        if(w<300||h<200||w>2000||h>2000||screen.left||screen.top||
            r.left<4||r.top<4||r.right>screen.right-4||r.bottom>screen.bottom-4)return false;
        RECT area{r.left-40,r.top-40,r.right+40,r.bottom+40};
        if(!IntersectRect(&src,&area,&screen))return false;
        if(peer){
            RECT excluded=*peer;InflateRect(&excluded,2,2);
            if(hit(src,excluded)){
                if(excluded.bottom<=r.top-4)src.top=std::max(src.top,excluded.bottom);
                else if(excluded.top>=r.bottom+4)src.bottom=std::min(src.bottom,excluded.top);
                else return false;
            }
        }
        strips={RECT{src.left,src.top,src.right,r.top-2},RECT{src.left,r.bottom+2,src.right,src.bottom},
                RECT{src.left,r.top-2,r.left-2,r.bottom+2},RECT{r.right+2,r.top-2,src.right,r.bottom+2}};
        for(auto& s:strips)if(hit(panel,s)||IsRectEmpty(&s))return false;
        return true;
    }
};
// Only the four disjoint source strips are populated. Comparing pixels
// elsewhere cannot change the result and unnecessarily reads the textures.
struct ComparePlan {
    std::array<std::array<UINT,4>,4> strips{};
    std::array<UINT,4> groupEnds{};
    static ComparePlan Build(const Layout& layout){
        ComparePlan plan{};
        UINT total=0;
        for(size_t i=0;i<layout.strips.size();++i){
            const auto& rect=layout.strips[i];
            const UINT w=rect.right-rect.left,h=rect.bottom-rect.top;
            plan.strips[i]={UINT(rect.left-layout.src.left),UINT(rect.top-layout.src.top),w,h};
            total+=((w+15)/16)*((h+7)/8);
            plan.groupEnds[i]=total;
        }
        return plan;
    }
    UINT GroupCount() const {return groupEnds.back();}
};
static_assert(sizeof(ComparePlan)==5*16);
}
bool panelSelfTest(){
    RECT screen{0,0,3840,2160};panel_gpu::Layout l{};
    if(l.init({0,12,800,912},screen)||l.init({800,1000,1600,2158},screen))return false;
    for(int i=4;i<65;++i){
        if(!l.init({i,1000,801+i,2160-i},screen))return false;
        RECT excluded=l.panel;InflateRect(&excluded,2,2);
        for(auto& s:l.strips)if(hit(s,excluded))return false;
    }
    RECT other{1518,2087,2320,2150}, current{1518,1200,2320,2075};
    if(!l.init(current,screen,&other)||l.src.bottom!=2085)return false;
    for(const auto& s:l.strips)if(hit(s,other))return false;
    if(l.init(current,screen,&current))return false;
    return true;
}
template<typename Guard>
int panelRim(RECT r,const wchar_t* token,HWND host,DWORD expectedPid,RECT screen,const RECT* peer,Rate::Settings requested,
    HANDLE prepare,HANDLE go,HANDLE ready,HANDLE stop,HANDLE parent,
    ComPtr<IDXGIFactory2> factory,ComPtr<ID3D11Device> dev,ComPtr<ID3D11DeviceContext> ctx,
    ComPtr<IDXGIOutputDuplication> dup,Guard guardHost){
    panel_gpu::Layout l{};
    PanelAppearanceReader style(token);
    if(!l.init(r,screen,peer)||!style.Ready())return 4;
    const int w=r.right-r.left,h=r.bottom-r.top,sw=l.src.right-l.src.left,sh=l.src.bottom-l.src.top;
    auto guard=[&]{
        guardHost();
        DWORD pid=0;GetWindowThreadProcessId(host,&pid);
        DWORD cloaked=0;
        if(!pid||pid!=expectedPid||IsIconic(host)||
            FAILED(DwmGetWindowAttribute(host,DWMWA_CLOAKED,&cloaked,sizeof cloaked))||cloaked)throw Cancel{};
        // Start can legitimately have SearchHost in the foreground. Validate visible hit ownership,
        // not foreground identity. Test interior points to avoid rounded corner hit masks.
        const POINT samples[]{{(r.left+r.right)/2,(r.top+r.bottom)/2},
            {(r.left+r.right)/2,r.top+std::max(18,h/5)},
            {(r.left+r.right)/2,r.bottom-std::max(18,h/5)}};
        unsigned owned=0;
        for(const auto& point:samples){
            const auto hit=GetAncestor(WindowFromPoint(point),GA_ROOT);
            DWORD hitPid=0;GetWindowThreadProcessId(hit,&hitPid);
            if(hit==host || hitPid==expectedPid)++owned;
        }
        if(owned<2)throw Cancel{};
    };
    guard();
    WNDCLASSW wc{};wc.lpfnWndProc=layerWindow;wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=L"DesktopGlass.PanelRim";
    if(!RegisterClassW(&wc))throw std::runtime_error("panel class");
    Win glass{CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_TRANSPARENT|WS_EX_LAYERED|
        WS_EX_TOPMOST|WS_EX_NOREDIRECTIONBITMAP,wc.lpszClassName,L"",WS_POPUP|WS_DISABLED,
        r.left,r.top,w,h,nullptr,nullptr,wc.hInstance,nullptr)};
    if(!glass.h||!SetLayeredWindowAttributes(glass.h,0,255,LWA_ALPHA))return 5;
    ComPtr<IDXGIDevice> dx;check(dev.As(&dx),"dxgi device");
        ComPtr<IDCompositionDevice> comp;check(DCompositionCreateDevice(dx.Get(),IID_PPV_ARGS(&comp)),"composition");
        ComPtr<IDCompositionTarget> target;check(comp->CreateTargetForHwnd(glass.h,TRUE,&target),"target");
        ComPtr<IDCompositionVisual> visual;check(comp->CreateVisual(&visual),"visual");
        DXGI_SWAP_CHAIN_DESC1 swap{};swap.Width=w;swap.Height=h;swap.Format=DXGI_FORMAT_B8G8R8A8_UNORM;swap.SampleDesc.Count=1;
        swap.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;swap.BufferCount=2;swap.Scaling=DXGI_SCALING_STRETCH;swap.SwapEffect=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;swap.AlphaMode=DXGI_ALPHA_MODE_PREMULTIPLIED;
        ComPtr<IDXGISwapChain1> chain;check(factory->CreateSwapChainForComposition(dev.Get(),&swap,nullptr,&chain),"swap chain");
        check(visual->SetContent(chain.Get()),"SetContent");check(target->SetRoot(visual.Get()),"SetRoot");
        check(comp->Commit(),"Commit");
        ComPtr<ID3D11Texture2D> back;check(chain->GetBuffer(0,IID_PPV_ARGS(&back)),"back buffer");
        ComPtr<ID3D11RenderTargetView> rtv;check(dev->CreateRenderTargetView(back.Get(),nullptr,&rtv),"render target");

    D3D11_TEXTURE2D_DESC t{};t.Width=sw;t.Height=sh;t.MipLevels=t.ArraySize=t.SampleDesc.Count=1;
    t.Format=DXGI_FORMAT_B8G8R8A8_UNORM;t.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    std::vector<unsigned> zeros(size_t(sw)*sh);
    D3D11_SUBRESOURCE_DATA zeroImage{zeros.data(),UINT(sw*4),0};
    ComPtr<ID3D11Texture2D> region;check(dev->CreateTexture2D(&t,&zeroImage,&region),"GPU region");
        ComPtr<ID3D11ShaderResourceView> srv;check(dev->CreateShaderResourceView(region.Get(),nullptr,&srv),"shader view");
        const D3D_SHADER_MACRO defines[]={{"DG_PANEL","1"},{nullptr,nullptr}};
        auto loadOptics=[&](const char* entry,const char* profile){
            ComPtr<ID3DBlob> code,msg;
            const auto h=D3DCompileFromFile(L"PanelOptics.hlsl",defines,nullptr,entry,profile,D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&msg);
            if(FAILED(h)&&msg)puts(static_cast<const char*>(msg->GetBufferPointer()));
            check(h,"hybrid optics compile");return code;
        };
        const auto v=loadOptics("VS","vs_5_0"), p=loadOptics("PS","ps_5_0");
        ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
        check(dev->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),nullptr,&vs),"vertex shader");
        check(dev->CreatePixelShader(p->GetBufferPointer(),p->GetBufferSize(),nullptr,&ps),"pixel shader");

    D3D11_VIEWPORT vp{0,0,float(w),float(h),0,1};ctx->RSSetViewports(1,&vp);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs.Get(),nullptr,0);ctx->PSSetShader(ps.Get(),nullptr,0);
    struct Optics{int w,h,sw,sh,ox,oy;float scale,radius,opacity,refraction,blur;unsigned tint;};
    auto applied = style.Word();
    auto appearance = PanelAppearance::Decode(applied);
    if(!appearance.Valid())return 4;
    Optics o{w,h,sw,sh,r.left-l.src.left,r.top-l.src.top,1.25f,20.f,
        appearance.opacity/100.f,appearance.refraction/100.f,float(appearance.blur),appearance.tint};
    D3D11_BUFFER_DESC cbd{};cbd.ByteWidth=sizeof(o);cbd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA data{&o,0,0};ComPtr<ID3D11Buffer> constants;
    check(dev->CreateBuffer(&cbd,&data,&constants),"lens constants");
    ctx->PSSetConstantBuffers(0,1,constants.GetAddressOf());
    auto draw=[&]{
        ctx->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);
        ctx->PSSetShaderResources(0,1,srv.GetAddressOf());
        ctx->Draw(3,0);
        ID3D11ShaderResourceView* none=nullptr;ctx->PSSetShaderResources(0,1,&none);
        check(chain->Present(1,0),"panel present");
    };
    auto capture=[&](Frame& f,ID3D11Texture2D* dst){
        ComPtr<ID3D11Texture2D> raw;check(f.data.As(&raw),"panel input");
        for(const auto& s:l.strips){
            D3D11_BOX part{UINT(s.left),UINT(s.top),0,UINT(s.right),UINT(s.bottom),1};
            ctx->CopySubresourceRegion(dst,0,s.left-l.src.left,s.top-l.src.top,0,raw.Get(),0,&part);
        }
    };
    const auto comparePlan=panel_gpu::ComparePlan::Build(l);
    D3D11_BUFFER_DESC compareDesc{};
    compareDesc.ByteWidth=sizeof(comparePlan);
    compareDesc.Usage=D3D11_USAGE_IMMUTABLE;
    compareDesc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA compareData{&comparePlan,0,0};
    ComPtr<ID3D11Buffer> compareBounds;
    check(dev->CreateBuffer(&compareDesc,&compareData,&compareBounds),"compare strip bounds");
    const auto bytes=compile("panelCS","cs_5_0",deltaHlsl);
        ComPtr<ID3D11ComputeShader> cs;
        check(dev->CreateComputeShader(bytes->GetBufferPointer(),bytes->GetBufferSize(),nullptr,&cs),"compare shader");
        ComPtr<ID3D11Texture2D> trial, latest;
        ComPtr<ID3D11ShaderResourceView> trialView, latestView;
        check(dev->CreateTexture2D(&t,&zeroImage,&trial),"compare texture");
        check(dev->CreateTexture2D(&t,&zeroImage,&latest),"latest texture");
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
        ctx->CSSetConstantBuffers(0,1,compareBounds.GetAddressOf());
        bool pending=false, queued=false;
        auto startCompare=[&]{
            std::swap(trial,latest);std::swap(trialView,latestView);queued=false;
            UINT zero[4]{};ctx->ClearUnorderedAccessViewUint(uav.Get(),zero);
            ID3D11ShaderResourceView* textures[]{srv.Get(),trialView.Get()};ctx->CSSetShaderResources(0,2,textures);
            ctx->CSSetUnorderedAccessViews(0,1,uav.GetAddressOf(),nullptr);ctx->Dispatch(comparePlan.GroupCount(),1,1);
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


    if(!SetEvent(prepare))return 6;
    HANDLE wait[]{stop,parent,go};
    if(WaitForMultipleObjects(3,wait,FALSE,3500)!=WAIT_OBJECT_0+2)return 0;
    guard();
    {Frame f(dup.Get(),350);if(!f.ok)return 7;capture(f,region.Get());}
    draw();guard();ShowWindow(glass.h,SW_SHOWNOACTIVATE);DwmFlush();guard();
    if(!SetEvent(ready))return 8;
    printf("panel_ready,%.2f,%ld,%ld,%d,%d,guard,2,pid,%lu\n",requested.hz,r.left,r.top,w,h,expectedPid);
    for(auto& s:l.strips)printf("strip,%ld,%ld,%ld,%ld\n",s.left,s.top,s.right,s.bottom);
    fflush(stdout);
    Budget limit{ms(),0.,requested.hz/1000.};bool fresh=false;
    std::vector<RECT> dirty;std::vector<DXGI_OUTDUPL_MOVE_RECT> moves;
    unsigned draws=0,reads=0;double sample=ms();
    for(;;){
        guard();
        if(pending){int change=changed();if(change>=0){
            pending=false;
            if(change){std::swap(region,trial);std::swap(srv,trialView);fresh=true;}
        }}
        const double now=ms();
        const auto revision = style.Word();
        if((fresh || revision != applied) && limit.take(now)){
            if(revision != applied){
                appearance = PanelAppearance::Decode(revision);
                if(!appearance.Valid())return 4;
                o.opacity=appearance.opacity/100.f;
                o.refraction=appearance.refraction/100.f;
                o.blur=float(appearance.blur);
                o.tint=appearance.tint;
                ctx->UpdateSubresource(constants.Get(),0,nullptr,&o,0,0);
                applied=revision;
            }
            draw(); fresh=false; ++draws;
        }
        if(!pending&&queued)startCompare();
        Frame f(dup.Get(),pending||fresh?1:12);
        if(f.ok)for(auto& s:l.strips)if(intersects(f,s,dirty,moves)){
            capture(f,latest.Get());queued=true;++reads;break;
        }
        if(now-sample>=1000){
            printf("panel_interval,%.2f,%u,%u\n",now-sample,reads,draws);fflush(stdout);
            reads=draws=0;sample=now;
        }
    }
}
