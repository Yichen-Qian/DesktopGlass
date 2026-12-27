#define NOMINMAX
#include <windows.h>
#include <dxgi1_6.h>
#include <d3d11_1.h>
#include <wrl/client.h>
#include "DesktopFeed.h"
#include "Orient.h"

namespace desktop_feed {
using Microsoft::WRL::ComPtr;
static void require(HRESULT hr){if(FAILED(hr))throw hr;}
struct Slot {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<IDXGIKeyedMutex> lock;
    ComPtr<ID3D11RenderTargetView> target;
    HANDLE shared{};
    ~Slot(){if(shared)CloseHandle(shared);}
    void init(ID3D11Device* device, RECT area, std::wstring name) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width=area.right-area.left; d.Height=area.bottom-area.top;
        d.Format=DXGI_FORMAT_B8G8R8A8_UNORM;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
        d.MiscFlags=D3D11_RESOURCE_MISC_SHARED_NTHANDLE|D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
        require(device->CreateTexture2D(&d,nullptr,&texture));
        require(texture.As(&lock));
        ComPtr<IDXGIResource1> link;
        require(texture.As(&link));
        require(link->CreateSharedHandle(nullptr,DXGI_SHARED_RESOURCE_READ,name.c_str(),&shared));
    }
};
static void serve(State& state,HMONITOR monitor,const std::wstring& key,HANDLE stop){
    ComPtr<IDXGIFactory1> factory;
    require(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
    Route route;
    require(resolve(factory.Get(),monitor,route));
    require(checkSDR(route.output.Get()));
    const auto& desc=route.desc;
    const auto& adapter=route.adapter;
    const auto& output=route.output;
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    require(D3D11CreateDevice(adapter.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context));
    ComPtr<IDXGIOutputDuplication> dup;
    // A previous last lease may still be inside AcquireNextFrame on fast reopen.
    for(unsigned attempt=0;;++attempt){
        HRESULT result=output->DuplicateOutput(device.Get(),dup.ReleaseAndGetAddressOf());
        if((result!=DXGI_ERROR_NOT_CURRENTLY_AVAILABLE && result!=E_INVALIDARG)||attempt>=4){
            require(result);break;
        }
        if(WaitForSingleObject(stop,15)!=WAIT_TIMEOUT)return;
    }
    DXGI_OUTDUPL_DESC capture{};
    dup->GetDesc(&capture);
    if(capture.Rotation!=desc.Rotation)throw DXGI_ERROR_ACCESS_LOST;
    Slot slots[2];
    state.adapter=route.luid;
    state.rotation=desc.Rotation;
    state.screen=desc.DesktopCoordinates;
    state.monitor=reinterpret_cast<UINT64>(monitor);
    Upright upright;
    upright.prepare(device.Get(),state.screen.right-state.screen.left,state.screen.bottom-state.screen.top,desc.Rotation);
    for(int i=0;i<2;i++){
        slots[i].init(device.Get(),state.screen,key+std::to_wstring(i));
        if(upright.rotated())require(device->CreateRenderTargetView(slots[i].texture.Get(),nullptr,&slots[i].target));
    }
    UINT64 seq=0;
    while(WaitForSingleObject(stop,0)==WAIT_TIMEOUT){
        state.heartbeat=GetTickCount64();
        DXGI_OUTDUPL_FRAME_INFO info{}; ComPtr<IDXGIResource> source;
        HRESULT result=dup->AcquireNextFrame(16,&info,&source);
        if(result==DXGI_ERROR_WAIT_TIMEOUT)continue;
        require(result);
        struct Release { IDXGIOutputDuplication* d; ~Release(){d->ReleaseFrame();} } release{dup.Get()};
        if(seq && !info.LastPresentTime.QuadPart)continue;
        ComPtr<ID3D11Texture2D> image;
        require(source.As(&image));
        UINT index=(seq+1)&1;
        auto& slot=slots[index];
        HRESULT hr=slot.lock->AcquireSync(0,3);
        // A slow client must not evict the other panels. Retain the last
        // publication until this input is copied or the source stalls.
        auto start=GetTickCount64();
        while(hr==WAIT_TIMEOUT && GetTickCount64()-start<500){
            if(WaitForSingleObject(stop,0)!=WAIT_TIMEOUT)return;
            hr=slot.lock->AcquireSync(0,5);
        }
        if(hr!=S_OK)throw hr==WAIT_TIMEOUT ? HRESULT_FROM_WIN32(ERROR_TIMEOUT) : E_FAIL;
        try { upright.copy(context.Get(),image.Get(),slot.texture.Get(),slot.target.Get()); }
        catch(...) { slot.lock->ReleaseSync(0); throw; }
        state.timestamp[index]=info.LastPresentTime.QuadPart;
        require(slot.lock->ReleaseSync(0));
        state.current=++seq;
    }
}
extern "C" __declspec(dllexport) HRESULT WINAPI PublishDesktop(HMONITOR monitor,const wchar_t* id,HANDLE stop) noexcept {
    File f;
    try{
        auto key=base(id);
        f.handle=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(State),key.c_str());
        if(!f.handle || GetLastError()==ERROR_ALREADY_EXISTS)return E_FAIL;
        f.data=static_cast<State*>(MapViewOfFile(f.handle,FILE_MAP_WRITE,0,0,sizeof(State)));
        if(!f.data)return HRESULT_FROM_WIN32(GetLastError());
        new(f.data)State{};
        serve(*f.data,monitor,key,stop);
        f.data->failure=E_ABORT;
        return S_OK;
    }catch(HRESULT hr){if(f.data)f.data->failure=hr;return hr;}
    catch(...){if(f.data)f.data->failure=E_FAIL;return E_FAIL;}
}
}
