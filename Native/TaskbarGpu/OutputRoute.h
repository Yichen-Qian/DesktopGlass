#pragma once
#include <dxgi1_6.h>
#include <wrl/client.h>

namespace desktop_feed {
struct Route {
    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
    Microsoft::WRL::ComPtr<IDXGIOutput1> output;
    DXGI_OUTPUT_DESC desc{};
    LUID luid{};
};
inline bool matches(const DXGI_OUTPUT_DESC& d,HMONITOR requested) {
    const auto& r=d.DesktopCoordinates;
    return requested && d.AttachedToDesktop && d.Monitor==requested && r.left<r.right && r.top<r.bottom;
}
inline bool sameAdapter(LUID a,LUID b) {
    return a.LowPart==b.LowPart && a.HighPart==b.HighPart;
}
// Enumerate the actual scan-out owner. An unrelated adapter can have no usable
// outputs (render-only, sleeping, remote). Do not substitute the default GPU.
inline HRESULT resolve(IDXGIFactory1* factory,HMONITOR monitor,Route& result) {
    using Microsoft::WRL::ComPtr;
    if(!monitor)return E_INVALIDARG;
    HRESULT error=DXGI_ERROR_NOT_FOUND;
    for(UINT i=0;;++i) {
        ComPtr<IDXGIAdapter1> gpu;
        HRESULT hr=factory->EnumAdapters1(i,&gpu);
        if(hr==DXGI_ERROR_NOT_FOUND)return error;
        if(FAILED(hr))return hr;
        for(UINT j=0;;++j) {
            ComPtr<IDXGIOutput> port;
            hr=gpu->EnumOutputs(j,&port);
            if(hr==DXGI_ERROR_NOT_FOUND)break;
            if(FAILED(hr)){error=hr;break;}
            DXGI_OUTPUT_DESC d{};
            hr=port->GetDesc(&d);
            if(FAILED(hr)){error=hr;continue;}
            if(!matches(d,monitor))continue;
            DXGI_ADAPTER_DESC1 info{};
            if(FAILED(hr=gpu->GetDesc1(&info)))return hr;
            if(FAILED(hr=port.As(&result.output)))return hr;
            result.adapter=gpu;result.desc=d;result.luid=info.AdapterLuid;
            return S_OK;
        }
    }
}
inline HRESULT checkSDR(IDXGIOutput1* output) {
    Microsoft::WRL::ComPtr<IDXGIOutput6> advanced;
    DXGI_OUTPUT_DESC1 d{};
    HRESULT hr=output->QueryInterface(IID_PPV_ARGS(&advanced));
    if(FAILED(hr)||FAILED(hr=advanced->GetDesc1(&d)))return hr;
    return d.ColorSpace==DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709 ? S_OK : DXGI_ERROR_UNSUPPORTED;
}
}
