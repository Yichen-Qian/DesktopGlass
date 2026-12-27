#include "BackdropFeed.h"
#include "BackdropLink.h"
#include <dxgi1_3.h>
#include <d3d11.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include "DesktopRelay.h"
#include <cstdio>
#include <memory>
#include <algorithm>
#include <string>

namespace {
namespace capture=winrt::Windows::Graphics::Capture;
namespace dx=winrt::Windows::Graphics::DirectX;
using winrt::com_ptr;
using winrt::check_hresult;
using namespace backdrop_link;
struct Report {
    std::string last;
    void Set(const char* state,HRESULT hr=S_OK){
        if(last==state)return;
        last=state;
        LARGE_INTEGER at{};
        QueryPerformanceCounter(&at);
        printf("dg_background,%s,%08lx,qpc=%lld\n",state,hr,at.QuadPart);fflush(stdout);
    }
};
struct Link {
    HWND host;
    DWORD pid;
    RECT area;
    Keys const& keys;
    HANDLE offer;
    bool Current()const noexcept{
        DWORD now=0;
        return GetWindowThreadProcessId(host,&now)&&now==pid&&GetPropW(host,keys.offer)==offer &&
            Find(host,area)==&keys;
    }
    void Withdraw()const noexcept{
        if(GetPropW(host,keys.offer)==offer && GetPropW(host,keys.ready)==offer)
            RemovePropW(host,keys.ready);
    }
    ~Link(){Withdraw();}
};
struct Stream {
    capture::Direct3D11CaptureFramePool pool{nullptr};
    capture::GraphicsCaptureSession session{nullptr};
    capture::GraphicsCaptureItem item{nullptr};
    winrt::event_token arrived{},closed{};
    std::shared_ptr<winrt::handle> signal=std::make_shared<winrt::handle>(CreateEventW(nullptr,FALSE,FALSE,nullptr));
    std::shared_ptr<winrt::handle> ended=std::make_shared<winrt::handle>(CreateEventW(nullptr,TRUE,FALSE,nullptr));
    RECT box{};
    ~Stream(){
        try{if(pool && arrived.value)pool.FrameArrived(arrived);}catch(...){}
        try{if(item && closed.value)item.Closed(closed);}catch(...){}
        try{if(session)session.Close();}catch(...){}
        try{if(pool)pool.Close();}catch(...){}
    }
    void Begin(Source source,RECT area,ID3D11Device* device){
        auto create=winrt::get_activation_factory<capture::GraphicsCaptureItem,IGraphicsCaptureItemInterop>();
        check_hresult(create->CreateForWindow(source.hwnd,winrt::guid_of<capture::GraphicsCaptureItem>(),winrt::put_abi(item)));
        auto size=item.Size();
        if(!Crop(source,area,size.Width,size.Height,box))throw winrt::hresult_error(E_BOUNDS);
        com_ptr<IDXGIDevice> dxgi;check_hresult(device->QueryInterface(IID_PPV_ARGS(dxgi.put())));
        com_ptr<::IInspectable> bridge;
        check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgi.get(),bridge.put()));
        pool=capture::Direct3D11CaptureFramePool::CreateFreeThreaded(bridge.as<dx::Direct3D11::IDirect3DDevice>(),
            dx::DirectXPixelFormat::B8G8R8A8UIntNormalized,3,size);
        session=pool.CreateCaptureSession(item);session.IsCursorCaptureEnabled(false);
        arrived=pool.FrameArrived([event=signal](auto const&,auto const&){SetEvent(event->get());});
        closed=item.Closed([event=ended](auto const&,auto const&){SetEvent(event->get());});
        session.StartCapture();
    }
    unsigned samples{};
    ULONGLONG reportAt=GetTickCount64();
    long long begin{},lastStamp{};
    double maxGap{};
    bool Copy(Source source,RECT area,ID3D11DeviceContext* ctx,IDXGISwapChain1* chain){
        auto frame=pool.TryGetNextFrame();if(!frame)return false;
        while(auto next=pool.TryGetNextFrame())frame=next;
        RECT current{};
        if(!Crop(source,area,frame.ContentSize().Width,frame.ContentSize().Height,current)||!EqualRect(&box,&current))
            throw winrt::hresult_error(E_BOUNDS);
        auto access=frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
        com_ptr<ID3D11Texture2D> input,out;
        check_hresult(access->GetInterface(IID_PPV_ARGS(input.put())));
        D3D11_TEXTURE2D_DESC desc{};input->GetDesc(&desc);
        if(desc.Width<UINT(box.right)||desc.Height<UINT(box.bottom)||desc.Format!=DXGI_FORMAT_B8G8R8A8_UNORM)
            throw winrt::hresult_error(E_BOUNDS);
        check_hresult(chain->GetBuffer(0,IID_PPV_ARGS(out.put())));
        D3D11_BOX region{UINT(box.left),UINT(box.top),0,UINT(box.right),UINT(box.bottom),1};
        ctx->CopySubresourceRegion(out.get(),0,0,0,0,input.get(),0,&region);
        check_hresult(chain->Present(0,0));
        const auto t=frame.SystemRelativeTime().count();
        if(!begin)begin=t;
        if(lastStamp)maxGap=std::max(maxGap,(t-lastStamp)/10000.);
        lastStamp=t;++samples;
        return true;
    }
    void ReportFrames(ULONGLONG tick){
        if(tick-reportAt>=1000){
            reportAt=tick;
            printf("dg_feed,%lld,%lld,%u,%.3f\n",samples?begin:0,lastStamp,samples,maxGap);fflush(stdout);
            begin=0;samples=0;maxGap=0.;
        }
    }
};
struct Producer {
    com_ptr<ID3D11Device> device;
    com_ptr<ID3D11DeviceContext> ctx;
    winrt::handle surface;
    com_ptr<IDXGISwapChain1> chain;
    void Init(Link const& link,IDXGIAdapter* adapter){
        winrt::handle process{OpenProcess(PROCESS_DUP_HANDLE,FALSE,link.pid)};
        if(!process||!DuplicateHandle(process.get(),link.offer,GetCurrentProcess(),surface.put(),0,FALSE,DUPLICATE_SAME_ACCESS))
            winrt::throw_last_error();
        if(!link.Current())throw winrt::hresult_error(E_ABORT);
        check_hresult(D3D11CreateDevice(adapter,D3D_DRIVER_TYPE_UNKNOWN,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            nullptr,0,D3D11_SDK_VERSION,device.put(),nullptr,ctx.put()));
        com_ptr<IDXGIFactoryMedia> factory;
        check_hresult(adapter->GetParent(__uuidof(IDXGIFactoryMedia),factory.put_void()));
        DXGI_SWAP_CHAIN_DESC1 sc{};sc.Width=link.area.right-link.area.left;sc.Height=link.area.bottom-link.area.top;
        sc.SampleDesc.Count=1;sc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;sc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sc.BufferCount=2;sc.Scaling=DXGI_SCALING_STRETCH;sc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        sc.AlphaMode=DXGI_ALPHA_MODE_PREMULTIPLIED;
        check_hresult(factory->CreateSwapChainForCompositionSurfaceHandle(device.get(),surface.get(),&sc,nullptr,chain.put()));
    }
    void Run(std::stop_token stop,Link const& link,Source source,Report& report){
        DesktopRelay relay;
        const auto input=source.wallpaper ? relay.Open(source,link.area) : source;
        Stream stream;
        stream.Begin(input,link.area,device.get());
        const auto start=GetTickCount64();
        ULONGLONG pulse=0;
        BackdropBindingWatch binding;
        UINT_PTR receiver=0;
        HANDLE events[]{stream.signal->get(),stream.ended->get()};
        while(!stop.stop_requested()){
            const DWORD result=WaitForMultipleObjects(2,events,FALSE,16);
            if(result==WAIT_FAILED)winrt::throw_last_error();
            if(result==WAIT_OBJECT_0+1){report.Set("source_closed");break;}
            if(source.wallpaper && !relay.Current()){
                report.Set("desktop_relay_invalid");break;
            }
            Source now{};
            if(!link.Current()){report.Set("offer_changed");break;}
            if(auto why=Resolve(link.host,link.area,now)){report.Set(why);break;}
            if(!(source==now)){report.Set("source_changed");break;}
            auto tick=GetTickCount64();
            const bool presented=result==WAIT_OBJECT_0 && stream.Copy(input,link.area,ctx.get(),chain.get());
            stream.ReportFrames(tick);
            if(presented && !pulse){
                if(!link.Current()||Resolve(link.host,link.area,now)||!(source==now)){
                    report.Set("source_changed_before_ready");break;
                }
                if(source.wallpaper){
                    if(!SetPropW(link.host,link.keys.wallpaper,source.wallpaper))winrt::throw_last_error();
                }else RemovePropW(link.host,link.keys.wallpaper);
                if(!SetPropW(link.host,link.keys.source,source.hwnd)||
                   !SetPropW(link.host,link.keys.pulse,reinterpret_cast<HANDLE>(tick))||
                   !SetPropW(link.host,link.keys.ready,link.offer))winrt::throw_last_error();
                pulse=tick;
                report.Set(source.wallpaper?"desktop_frame_available":"frame_available");
            }
            if(!pulse && tick-start>1000)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
            if(pulse && tick-pulse>=50){
                if(!SetPropW(link.host,link.keys.pulse,reinterpret_cast<HANDLE>(tick)))winrt::throw_last_error();
                pulse=tick;
            }
            const bool bound=pulse && GetPropW(link.host,link.keys.bound)==link.offer;
            const auto next=reinterpret_cast<UINT_PTR>(GetPropW(link.host,link.keys.status));
            if(next!=receiver){
                receiver=next;
                printf("dg_background,receiver_%s,%u\n",
                    next<sizeof(statuses)/sizeof(*statuses)?statuses[next]:"invalid_status",bound?1:0);
                fflush(stdout);
            }
            if(pulse) {
                if (const char* state=binding.Observe(GetTickCount64(),bound)) report.Set(state);
            }
        }
        link.Withdraw();
    }
};
void Serve(std::stop_token stop, HWND host,DWORD pid,RECT area,IDXGIAdapter* adapter){
    Report report;
    while(!stop.stop_requested()){
        auto keys=Find(host,area);
        HANDLE offer=keys?GetPropW(host,keys->offer):nullptr;
        if(!offer){report.Set("native_no_request");Sleep(50);continue;}
        Link link{host,pid,area,*keys,offer};
        Producer producer;
        while(!stop.stop_requested()&&link.Current()){
            Source source{};
            if(auto reason=Resolve(host,area,source)){report.Set(reason);Sleep(50);continue;}
            try {
                if(!producer.chain)producer.Init(link,adapter);
                producer.Run(stop,link,source,report);
            } catch(winrt::hresult_error const& error) {
                link.Withdraw();
                report.Set(source.wallpaper?"desktop_capture_error":"native_capture_error",error.code());
                for(int i=0;i<20&&!stop.stop_requested()&&link.Current();++i)Sleep(50);
                break;
            }
        }
    }
}
}
void BackdropFeed::Start(HWND host,DWORD pid,RECT area,IDXGIAdapter* adapter) noexcept {
    try{
        com_ptr<IDXGIAdapter> owned;owned.copy_from(adapter);
        producer=std::jthread([=](std::stop_token stop) noexcept{
            try{
                winrt::init_apartment(winrt::apartment_type::multi_threaded);
                try{Serve(stop,host,pid,area,owned.get());}catch(...){puts("dg_background,native_exception");fflush(stdout);}
                winrt::uninit_apartment();
            }catch(...){puts("dg_background,apartment_failed");fflush(stdout);}
        });
    }catch(...){puts("dg_background,thread_failed");fflush(stdout);}
}
