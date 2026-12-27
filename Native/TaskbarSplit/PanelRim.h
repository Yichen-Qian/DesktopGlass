#pragma once
#include <span>
#include "PanelAppearance.h"
namespace panel_gpu {
struct Layout {
    RECT panel,src;
    std::array<RECT,4> strips;
    // The texture stays at full capacity. Rows are packed relative to the active origin.
    void setTop(unsigned margin, LONG fullTop){
        src.top = margin ? std::max(fullTop, panel.top - LONG(margin)) : fullTop;
        strips[0].top = src.top;
    }
    bool init(RECT r,RECT screen,const RECT* peer=nullptr){
        panel=r;
        const LONG w=r.right-r.left,h=r.bottom-r.top;
        if(w<=0||h<=0||r.left<screen.left||r.top<screen.top||r.right>screen.right||r.bottom>screen.bottom)return false;
        RECT area{r.left-40,r.top-40,r.right+40,r.bottom+40};
        if(!IntersectRect(&src,&area,&screen))return false;
        if(peer){
            if(hit(r,*peer))return false;
            RECT excluded=*peer;InflateRect(&excluded,2,2);
            if(hit(src,excluded)){
                if(peer->bottom<=r.top)src.top=std::clamp(excluded.bottom,src.top,r.top);
                else if(peer->top>=r.bottom)src.bottom=std::clamp(excluded.top,r.bottom,src.bottom);
                else if(peer->right<=r.left)src.left=std::clamp(excluded.right,src.left,r.left);
                else if(peer->left>=r.right)src.right=std::clamp(excluded.left,r.right,src.right);
            }
        }
        strips={RECT{src.left,src.top,src.right,r.top-2},RECT{src.left,r.bottom+2,src.right,src.bottom},
                RECT{src.left,std::max(src.top,r.top-2),r.left-2,std::min(r.bottom+2,src.bottom)},
                RECT{r.right+2,std::max(src.top,r.top-2),src.right,std::min(r.bottom+2,src.bottom)}};
        bool available=false;
        for(auto& s:strips){
            if(IsRectEmpty(&s)){s={};continue;}
            if(hit(panel,s) || (peer && hit(*peer,s)))return false;
            available=true;
        }
        if(!available)return false;
        return true;
    }
};
// Only the four disjoint source strips are populated. Comparing pixels
// elsewhere cannot change the result and unnecessarily reads the textures.
inline bool TileSources(const std::vector<RECT>& boxes,RECT limits,std::vector<RECT>& strips) {
    strips.clear();
    for(auto b:boxes){
        RECT outer=b;
        InflateRect(&outer,24,24);
        if(!IntersectRect(&outer,&outer,&limits))return false;
        for(auto peer:boxes){
            if(EqualRect(&b,&peer))continue;
            InflateRect(&peer,2,2);
            if(hit(outer,peer))return false;
        }
        strips.push_back({outer.left,outer.top,outer.right,b.top-2});
        strips.push_back({outer.left,b.bottom+2,outer.right,outer.bottom});
        strips.push_back({outer.left,b.top-2,b.left-2,b.bottom+2});
        strips.push_back({b.right+2,b.top-2,outer.right,b.bottom+2});
    }
    return true;
}
struct ComparePlan {
    std::array<std::array<UINT,4>,4> strips{};
    std::array<UINT,4> groupEnds{};
    static ComparePlan Build(const Layout& layout){
        ComparePlan plan{};
        UINT total=0;
        for(size_t i=0;i<layout.strips.size();++i){
            const auto& rect=layout.strips[i];
            if(IsRectEmpty(&rect)){plan.groupEnds[i]=total;continue;}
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
    if(!l.init({0,12,800,912},screen)||!l.init({800,1000,1600,2158},screen)||l.init(screen,screen))return false;
    if(!l.init({-1920,0,-1860,30},{-1920,0,0,1080}))return false;
    for(int i=4;i<65;++i){
        if(!l.init({i,1000,801+i,2160-i},screen))return false;
        RECT excluded=l.panel;InflateRect(&excluded,2,2);
        for(auto& s:l.strips)if(hit(s,excluded))return false;
    }
    RECT other{1518,2087,2320,2150}, current{1518,1200,2320,2075};
    if(!l.init(current,screen,&other)||l.src.bottom!=2085)return false;
    for(const auto& s:l.strips)if(hit(s,other))return false;
    RECT leftPeer{700,1210,1501,2030};
    if(!l.init(current,screen,&leftPeer)||l.src.left!=1503) return false;
    for(const auto& s:l.strips)if(hit(s,leftPeer))return false;
    if(l.init(current,screen,&current))return false;
    for(LONG gap=0;gap<=6;++gap){
        RECT peer{current.right+gap,1300,current.right+gap+300,1700};
        if(!l.init(current,screen,&peer))return false;
        InflateRect(&peer,2,2);
        for(auto strip:l.strips)if(!IsRectEmpty(&strip)&&hit(strip,peer))return false;
    }
    for(LONG gap=-1;gap<=4;++gap)for(bool right:{true,false}){
        const auto x=right ? screen.right-gap-197 : gap;
        const RECT edge{x,1998,x+197,2085};
        if(l.init(edge,screen)!=(gap>=0))return false;
        if(gap<0)continue;
        auto plan=panel_gpu::ComparePlan::Build(l);
        const unsigned side=right?3:2;
        if((plan.groupEnds[side]==plan.groupEnds[side-1])!=(gap<3))return false;
        RECT guard=edge; InflateRect(&guard,2,2);
        for(auto s:l.strips)if(!IsRectEmpty(&s)&&hit(s,guard))return false;
    }
    std::vector<RECT> tiles{{1600,1366,1646,1412},{1720,1366,1766,1412},{1600,1471,1646,1517}};
    std::vector<RECT> sources;
    if(!panel_gpu::TileSources(tiles,screen,sources)||sources.size()!=12)return false;
    for(auto box:tiles){
        InflateRect(&box,2,2);
        for(auto strip:sources)if(hit(box,strip)||IsRectEmpty(&strip))return false;
    }
    tiles.push_back({1620,1376,1666,1422});
    if(panel_gpu::TileSources(tiles,screen,sources))return false;
    const RECT compactPopup{3357,1907,3650,2100};
    if(!l.init(compactPopup,screen))return false;
    if(!l.init(current,screen))return false;
    const auto full=l.src.top;
    l.setTop(13,full);
    if(l.src.top!=1187 || l.strips[0].top!=1187 || l.strips[0].bottom!=1198)return false;
    l.setTop(0,full);
    if(l.src.top!=1160 || l.strips[0].top!=1160)return false;
    return true;
}
template<typename Guard>
int panelRim(RECT r,const wchar_t* token,HWND host,DWORD expectedPid,RECT screen,const RECT* peer,Rate::Settings requested,
    HANDLE prepare,HANDLE go,HANDLE ready,HANDLE stop,HANDLE parent,
    ComPtr<IDXGIFactory2> factory,ComPtr<ID3D11Device> dev,ComPtr<ID3D11DeviceContext> ctx,
    DesktopReader* dup,Guard guardHost,bool inset,bool mainPlate){
    panel_gpu::Layout l{};
    PanelAppearanceReader style(token);
    const auto surfaceKey=mainPlate ? sub_rim::PanelKey(host,r)
        : inset ? sub_rim::insetKey : sub_rim::planeKey;
    HANDLE endpoint=surfaceKey ? GetPropW(host,surfaceKey) : nullptr;
    if(!l.init(r,screen,peer)||!style.Ready()){reason("layout_or_style");return 4;}
    std::vector<RECT> tiles, exterior;
    unsigned radius=0;
    if(inset){
        if(!endpoint || peer){reason("inset_endpoint_or_peer");return 4;}
        const auto count=reinterpret_cast<UINT_PTR>(GetPropW(host,sub_rim::insetCount));
        const auto code=reinterpret_cast<UINT_PTR>(GetPropW(host,sub_rim::insetRadius));
        if(count<1 || count>sub_rim::maxBoxes || code>97 || (code && count!=1)){reason("inset_count_radius");return 4;}
        radius=unsigned(code);
        RECT total{};
        for(unsigned i=0;i<count;++i){
            const auto b=sub_rim::GetBox(host,i);
            if(b.left<r.left||b.top<r.top||b.right>r.right||b.bottom>r.bottom||
                IsRectEmpty(&b) || (code && std::min(b.right-b.left,b.bottom-b.top)<2)){reason("inset_bounds");return 4;}
            UnionRect(&total,&total,&b);
            if(code)continue;
            tiles.push_back(b);
            if(!panel_gpu::TileSources(tiles,l.src,exterior)){reason("tile_source");return 4;}
        }
        if(!EqualRect(&total,&r)){reason("inset_union");return 4;}
    }
    const int w=r.right-r.left,h=r.bottom-r.top,sw=l.src.right-l.src.left,sh=l.src.bottom-l.src.top;
    auto guard=[&]{
        guardHost();
        DWORD pid=0;GetWindowThreadProcessId(host,&pid);
        DWORD cloaked=0;
        if(!pid||pid!=expectedPid){reason("host_pid_mismatch");throw Cancel{};}
        if(FAILED(DwmGetWindowAttribute(host,DWMWA_CLOAKED,&cloaked,sizeof cloaked))){
            reason("host_visibility_unknown");throw Cancel{};
        }
        if(cloaked||IsIconic(host)){reason("host_hidden");throw GenerationEnded{};}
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
        if(owned<2){reason("host_hit_ownership_lost");throw Cancel{};}
    };
    guard();
    Win glass{};
    Handle surface{};
    ComPtr<IDXGIDevice> dx;
    ComPtr<IDCompositionDevice> comp;
    ComPtr<IDCompositionTarget> target;
    ComPtr<IDCompositionVisual> visual;
    ComPtr<IDXGISwapChain1> chain;
        DXGI_SWAP_CHAIN_DESC1 swap{};swap.Width=w;swap.Height=h;swap.Format=DXGI_FORMAT_B8G8R8A8_UNORM;swap.SampleDesc.Count=1;
        swap.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;swap.BufferCount=2;swap.Scaling=DXGI_SCALING_STRETCH;swap.SwapEffect=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;swap.AlphaMode=DXGI_ALPHA_MODE_PREMULTIPLIED;

    if(endpoint && GetPropW(host,surfaceKey)==endpoint){
        Handle consumer{OpenProcess(PROCESS_DUP_HANDLE,FALSE,expectedPid)};
        ComPtr<IDXGIFactoryMedia> media;
        if(consumer.v && DuplicateHandle(consumer.v,endpoint,GetCurrentProcess(),&surface.v,0,FALSE,DUPLICATE_SAME_ACCESS)
            && SUCCEEDED(factory.As(&media)) && GetPropW(host,surfaceKey)==endpoint){
            const auto result=media->CreateSwapChainForCompositionSurfaceHandle(dev.Get(),surface.v,&swap,nullptr,&chain);
            printf("panel_plane,%lu,%ld,%ld,%08lx\n",GetCurrentProcessId(),r.left,r.top,result);
        }
    }
    if(inset&&!chain){reason("inset_surface_unavailable");return 4;}
    if(!chain){
        endpoint=nullptr;
    WNDCLASSW wc{};wc.lpfnWndProc=layerWindow;wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=L"DesktopGlass.PanelRim";
    if(!RegisterClassW(&wc))throw std::runtime_error("panel class");
    glass.h=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_TRANSPARENT|WS_EX_LAYERED|
        WS_EX_TOPMOST|WS_EX_NOREDIRECTIONBITMAP,wc.lpszClassName,L"",WS_POPUP|WS_DISABLED,
        r.left,r.top,w,h,nullptr,nullptr,wc.hInstance,nullptr);
    if(!glass.h||!SetLayeredWindowAttributes(glass.h,0,255,LWA_ALPHA))return 5;
    if(!SetPropW(glass.h,rimHostKey,host))return 5;
    check(dev.As(&dx),"dxgi device");
        check(DCompositionCreateDevice(dx.Get(),IID_PPV_ARGS(&comp)),"composition");
        check(comp->CreateTargetForHwnd(glass.h,TRUE,&target),"target");
        check(comp->CreateVisual(&visual),"visual");
        check(factory->CreateSwapChainForComposition(dev.Get(),&swap,nullptr,&chain),"swap chain");
        check(visual->SetContent(chain.Get()),"SetContent");check(target->SetRoot(visual.Get()),"SetRoot");
        check(comp->Commit(),"Commit");

    }
    auto inOrder=[&](){
        return endpoint ? GetPropW(host,surfaceKey)==endpoint :
            ensureSurfaceRimOrder(glass.h,host,expectedPid);
    };
        ComPtr<ID3D11Texture2D> back;check(chain->GetBuffer(0,IID_PPV_ARGS(&back)),"back buffer");
        ComPtr<ID3D11RenderTargetView> rtv;check(dev->CreateRenderTargetView(back.Get(),nullptr,&rtv),"render target");

    D3D11_TEXTURE2D_DESC t{};t.Width=sw;t.Height=sh;t.MipLevels=t.ArraySize=t.SampleDesc.Count=1;
    t.Format=DXGI_FORMAT_B8G8R8A8_UNORM;t.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    std::vector<unsigned> zeros(size_t(sw)*sh);
    D3D11_SUBRESOURCE_DATA zeroImage{zeros.data(),UINT(sw*4),0};
    ComPtr<ID3D11Texture2D> region;check(dev->CreateTexture2D(&t,&zeroImage,&region),"GPU region");
        ComPtr<ID3D11ShaderResourceView> srv;check(dev->CreateShaderResourceView(region.Get(),nullptr,&srv),"shader view");
    auto [vs,ps]=makeRimShaders(dev.Get(),PanelVs,PanelPs);

    D3D11_VIEWPORT vp{0,0,float(w),float(h),0,1};ctx->RSSetViewports(1,&vp);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs.Get(),nullptr,0);ctx->PSSetShader(ps.Get(),nullptr,0);
    struct Optics{int w,h,sw,sh,ox,oy;float scale,radius,opacity,refraction,blur;unsigned tint;int dx,dy,pad[2];};
    auto applied = style.Word();
    auto appearance = PanelAppearance::Decode(applied);
    if(!appearance.Valid()){reason("appearance_invalid");return 4;}
    const LONG fullTop = l.src.top;
    l.setTop(appearance.topMargin,fullTop);
    const float scale=GetDpiForWindow(host)/96.f;
    Optics o{w,h,sw,int(l.src.bottom-l.src.top),r.left-l.src.left,r.top-l.src.top,scale,16.f*scale,
        appearance.opacity/100.f,appearance.refraction/100.f,float(appearance.blur),appearance.tint};
    if(radius)o.radius=std::clamp(float(radius-1),.5f,.5f*std::min(w,h)-.5f);
    D3D11_BUFFER_DESC cbd{};cbd.ByteWidth=sizeof(o);cbd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA data{&o,0,0};ComPtr<ID3D11Buffer> constants;
    check(dev->CreateBuffer(&cbd,&data,&constants),"lens constants");
    ctx->PSSetConstantBuffers(0,1,constants.GetAddressOf());
    fixed_rim::Completions meter(dev.Get(),ctx.Get(),requested.hz);
    auto draw=[&]{
        meter.beforeDraw();
        ctx->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);
        ctx->PSSetShaderResources(0,1,srv.GetAddressOf());
        if(tiles.empty())ctx->Draw(3,0);
        else {
            const float clear[4]{};
            ctx->ClearRenderTargetView(rtv.Get(),clear);
            for(const auto& b:tiles){
                const int x=b.left-r.left,y=b.top-r.top,tw=b.right-b.left,th=b.bottom-b.top;
                D3D11_VIEWPORT part{float(x),float(y),float(tw),float(th),0,1};
                ctx->RSSetViewports(1,&part);
                Optics tile{tw,th,sw,sh,b.left-l.src.left,b.top-l.src.top,scale,5.f*scale,o.opacity,o.refraction,o.blur,o.tint,x,y};
                ctx->UpdateSubresource(constants.Get(),0,nullptr,&tile,0,0);
                ctx->Draw(3,0);
            }
        }
        meter.afterDraw();
        ID3D11ShaderResourceView* none=nullptr;ctx->PSSetShaderResources(0,1,&none);
        check(chain->Present(1,0),"panel present");meter.presented();trace.mark('s');
    };
    const auto sources=[&]()->std::span<const RECT>{
        if(!tiles.empty())return exterior;
        return l.strips;
    };
    auto capture=[&](Frame& f,ID3D11Texture2D* dst){
        ComPtr<ID3D11Texture2D> raw;check(f.data.As(&raw),"panel input");
        trace.source(f.stamp);
        for(const auto& s:sources()){
            if(IsRectEmpty(&s))continue;
            D3D11_BOX part{UINT(s.left-screen.left),UINT(s.top-screen.top),0,UINT(s.right-screen.left),UINT(s.bottom-screen.top),1};
            ctx->CopySubresourceRegion(dst,0,s.left-l.src.left,s.top-l.src.top,0,raw.Get(),0,&part);
        }
    };
    auto comparePlan=panel_gpu::ComparePlan::Build(l);
    if(!tiles.empty()){
        // Only the checked tile exteriors were copied. Unwritten pixels remain zero.
        comparePlan={};
        comparePlan.strips[0]={0,0,UINT(sw),UINT(sh)};
        comparePlan.groupEnds.fill(((sw+15)/16)*((sh+7)/8));
    }
    D3D11_BUFFER_DESC compareDesc{};
    compareDesc.ByteWidth=sizeof(comparePlan);
    compareDesc.Usage=D3D11_USAGE_DEFAULT;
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


    printf("dg_path,%s,%ld,%ld,%d,%d\n",endpoint?"host_composition":"overlay",r.left,r.top,w,h);fflush(stdout);
    if(!SetEvent(prepare))return 6;
    HANDLE wait[]{stop,parent,go};
    if(WaitForMultipleObjects(3,wait,FALSE,3500)!=WAIT_OBJECT_0+2){reason("go_wait_cancel_or_timeout");return 0;}
    guard();
    {Frame f(dup,350);if(!f.ok){reason("desktop_first_read_timeout");return 7;}capture(f,region.Get());trace.mark('c');}
    draw();guard();if(glass.h)ShowWindow(glass.h,SW_SHOWNOACTIVATE);DwmFlush();guard();
    if(!inOrder()){ puts("panel_rim_order_not_visible"); return 0; }
    if(!SetEvent(ready))return 8;
    printf("panel_ready,%.2f,%ld,%ld,%d,%d,guard,2,pid,%lu\n",requested.hz,r.left,r.top,w,h,expectedPid);
    for(auto& s:l.strips)printf("strip,%ld,%ld,%ld,%ld\n",s.left,s.top,s.right,s.bottom);
    fflush(stdout);
    BackdropFeed background;
    if(mainPlate && endpoint){
        ComPtr<IDXGIAdapter> sourceAdapter;
        ComPtr<IDXGIDevice> sourceDevice;
        if(SUCCEEDED(dev.As(&sourceDevice))&&SUCCEEDED(sourceDevice->GetAdapter(&sourceAdapter)))
            background.Start(host,expectedPid,r,sourceAdapter.Get());
    }
    fixed_rim::Clock clock(stop,parent,requested.hz);
    meter.start();
    auto finishCompare=[&]{
        if(!pending)return;
        const int change=changed();
        if(change<0)return;
        pending=false;
        if(change){trace.mark('i');std::swap(region,trial);std::swap(srv,trialView);}
    };
    for(;;){
        clock.sample();
        guard();trace.tick();finishCompare();
        const auto revision=style.Word();
        const auto next=PanelAppearance::Decode(revision);
        if(!next.Valid()){reason("appearance_changed_invalid");return 4;}
        // Replace the source geometry and matching pixels atomically. During a
        // transition keep drawing the previous valid pair without waiting.
        if(next.topMargin!=appearance.topMargin){
            if(!pending){
                Frame frame(dup,clock);
                if(frame.ok){
                    queued=false;
                    l.setTop(next.topMargin,fullTop);
                    comparePlan=panel_gpu::ComparePlan::Build(l);
                    ctx->UpdateSubresource(compareBounds.Get(),0,nullptr,&comparePlan,0,0);
                    o.oy=r.top-l.src.top;o.sh=l.src.bottom-l.src.top;
                    capture(frame,region.Get());trace.mark('c');
                    appearance.topMargin=next.topMargin;
                }
            }
        }else{
            Frame f(dup,clock);
            if(f.ok){
                capture(f,latest.Get());trace.mark('c');queued=true;
            }
            if(!pending&&queued)startCompare();
        }
        if(revision!=applied && next.topMargin==appearance.topMargin){
            appearance=next;
            o.opacity=appearance.opacity/100.f;o.refraction=appearance.refraction/100.f;
            o.blur=float(appearance.blur);o.tint=appearance.tint;
            ctx->UpdateSubresource(constants.Get(),0,nullptr,&o,0,0);
            applied=revision;
        }
        clock.beat();
        guard();
        if(!inOrder() || (glass.h && !IsWindowVisible(glass.h))){
            if(endpoint){reason("surface_replaced");return generationEnded;}
            reason("panel_rim_order_lost");return 0;
        }
        finishCompare();
        meter.account(clock.slots.advance(ms()));
        draw();
    }
}
