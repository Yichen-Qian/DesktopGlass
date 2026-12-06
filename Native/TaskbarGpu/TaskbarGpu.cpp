
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <dxcore.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>
#include "ShaderText.generated.h"
using Microsoft::WRL::ComPtr;

namespace {
struct Optics { float opacity,refraction,blur; unsigned tint,body; };
struct Params { int w,h,sw,sh,ox,oy; float scale,radius,opacity,refraction,blur; unsigned tint; };
static_assert(sizeof(Params)==48 && sizeof(Optics)==20);
struct Candidate { ComPtr<IDXGIAdapter1> adapter; bool integrated=false; };
struct Renderer {
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11Texture2D> input,output,readback;
    ComPtr<ID3D11ShaderResourceView> srv;
    ComPtr<ID3D11RenderTargetView> rtv;
    int w=0,h=0,sw=0,sh=0;
    int backend=0;

    bool CreateTextures(const Params& p) {
        if (w==p.w&&h==p.h&&sw==p.sw&&sh==p.sh) return true;
        ComPtr<ID3D11Texture2D> in,out,stage;
        ComPtr<ID3D11ShaderResourceView> viewIn;
        ComPtr<ID3D11RenderTargetView> viewOut;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=p.sw;desc.Height=p.sh;desc.MipLevels=1;desc.ArraySize=1;
        desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;desc.SampleDesc.Count=1;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        if(FAILED(dev->CreateTexture2D(&desc,nullptr,&in))||FAILED(dev->CreateShaderResourceView(in.Get(),nullptr,&viewIn)))return false;
        desc.Width=p.w;desc.Height=p.h;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
        if(FAILED(dev->CreateTexture2D(&desc,nullptr,&out))||FAILED(dev->CreateRenderTargetView(out.Get(),nullptr,&viewOut)))return false;
        desc.Usage=D3D11_USAGE_STAGING;desc.BindFlags=0;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        if(FAILED(dev->CreateTexture2D(&desc,nullptr,&stage)))return false;
        input=std::move(in);output=std::move(out);readback=std::move(stage);
        srv=std::move(viewIn);rtv=std::move(viewOut);
        w=p.w;h=p.h;sw=p.sw;sh=p.sh;
        return true;
    }

    bool Draw(const Params& p,unsigned char* dst,int dstStride,const unsigned char* src,int srcStride) {
        if(!CreateTextures(p))return false;
        ctx->UpdateSubresource(input.Get(),0,nullptr,src,srcStride,0);
        ctx->UpdateSubresource(constants.Get(),0,nullptr,&p,0,0);
        D3D11_VIEWPORT vp{0,0,float(w),float(h),0,1};ctx->RSSetViewports(1,&vp);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        auto a=rtv.Get();ctx->OMSetRenderTargets(1,&a,nullptr);
        ctx->VSSetShader(vs.Get(),nullptr,0);ctx->PSSetShader(ps.Get(),nullptr,0);
        auto b=constants.Get();ctx->PSSetConstantBuffers(0,1,&b);
        auto v=srv.Get();ctx->PSSetShaderResources(0,1,&v);
        ctx->Draw(3,0);
        ctx->OMSetRenderTargets(0,nullptr,nullptr);
        ctx->CopyResource(readback.Get(),output.Get());
        D3D11_MAPPED_SUBRESOURCE map{};
        if(FAILED(ctx->Map(readback.Get(),0,D3D11_MAP_READ,0,&map)))return false;
        for(int y=0;y<h;y++) std::memcpy(dst+size_t(y)*dstStride,
            static_cast<const unsigned char*>(map.pData)+size_t(y)*map.RowPitch,size_t(w)*4);
        ctx->Unmap(readback.Get(),0);
        return true;
    }
};
std::mutex lock;
std::unique_ptr<Renderer> active;
ULONGLONG retryAfter=0;

std::unique_ptr<Renderer> Create() {
    ComPtr<IDXGIFactory6> dxgi;
    ComPtr<IDXCoreAdapterFactory> core;
    if(FAILED(CreateDXGIFactory1(IID_PPV_ARGS(dxgi.GetAddressOf()))) ||
       FAILED(DXCoreCreateAdapterFactory(IID_PPV_ARGS(core.GetAddressOf())))) return {};
    std::vector<Candidate> list;
    for(UINT i=0;;i++){
        Candidate c;
        auto hr=dxgi->EnumAdapterByGpuPreference(i,DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,IID_PPV_ARGS(c.adapter.GetAddressOf()));
        if(hr==DXGI_ERROR_NOT_FOUND)break;if(FAILED(hr))return {};
        DXGI_ADAPTER_DESC1 desc{};
        if(FAILED(c.adapter->GetDesc1(&desc))||desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)continue;
        ComPtr<IDXCoreAdapter> attrs;
        if(FAILED(core->GetAdapterByLuid(desc.AdapterLuid,IID_PPV_ARGS(attrs.GetAddressOf()))))continue;
        bool hardware=false;
        if(FAILED(attrs->GetProperty(DXCoreAdapterProperty::IsHardware,&hardware))||!hardware||
           FAILED(attrs->GetProperty(DXCoreAdapterProperty::IsIntegrated,&c.integrated)))continue;
        list.push_back(std::move(c));
    }
    if(list.empty())return {};
    std::stable_partition(list.begin(),list.end(),[](const auto& c){return !c.integrated;});
    ComPtr<ID3DBlob> v,p;
    if(FAILED(D3DCompile(ShaderText,sizeof(ShaderText)-1,nullptr,nullptr,nullptr,"VS","vs_5_0",
        D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&v,nullptr))||
       FAILED(D3DCompile(ShaderText,sizeof(ShaderText)-1,nullptr,nullptr,nullptr,"PS","ps_5_0",
        D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&p,nullptr)))return {};
    for(auto const& c:list){
        auto r=std::make_unique<Renderer>();r->backend=c.integrated?2:1;
        const D3D_FEATURE_LEVEL level=D3D_FEATURE_LEVEL_11_0;
        HRESULT hr=D3D11CreateDevice(c.adapter.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            &level,1,D3D11_SDK_VERSION,&r->dev,nullptr,&r->ctx);
        if(FAILED(hr))continue;
        if(FAILED(r->dev->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),nullptr,&r->vs))||
           FAILED(r->dev->CreatePixelShader(p->GetBufferPointer(),p->GetBufferSize(),nullptr,&r->ps)))continue;
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth=sizeof(Params);desc.Usage=D3D11_USAGE_DEFAULT;desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        if(FAILED(r->dev->CreateBuffer(&desc,nullptr,&r->constants)))continue;
        return r;
    }
    return {};
}
}

extern "C" __declspec(dllexport) int __stdcall RenderTaskbarGpu(
    unsigned char* output,int outputStride,RECT const* plate,float scale,float radius,
    POINT const*,int finish,Optics const* settings,unsigned char const* source,
    int sourceStride,RECT const* capture,RECT const* dirty) noexcept {
    if(!output||!plate||!settings||!source||!capture||!dirty||finish!=1||settings->body||
       !std::isfinite(scale)||scale<.5f||scale>4||!std::isfinite(radius)||
       !std::isfinite(settings->opacity)||settings->opacity<0||settings->opacity>1||
       !std::isfinite(settings->refraction)||settings->refraction<0||settings->refraction>1||
       !std::isfinite(settings->blur)||settings->blur<0||settings->blur>30)return 0;
    const auto w=int64_t(plate->right)-plate->left,h=int64_t(plate->bottom)-plate->top;
    const auto sw=int64_t(capture->right)-capture->left,sh=int64_t(capture->bottom)-capture->top;
    if(w<2||h<2||sw<2||sh<2||sw>8192||sh>8192||sw*sh>8388608||
       w>sw||h>sh||capture->left>plate->left||capture->top>plate->top||
       capture->right<plate->right||capture->bottom<plate->bottom||
       outputStride<w*4||sourceStride<sw*4||
       dirty->left!=0||dirty->top!=0||dirty->right!=w||dirty->bottom!=h)return 0;
    const Params p{int(w),int(h),int(sw),int(sh),plate->left-capture->left,plate->top-capture->top,scale,
        std::clamp(radius,.5f,float(std::min(w,h))*.5f-.5f),settings->opacity,settings->refraction,settings->blur,settings->tint};
    try {
        std::unique_lock guard(lock,std::try_to_lock);
        if(!guard||GetTickCount64()<retryAfter)return 0;
        if(!active)active=Create();
        if(active&&active->Draw(p,output,outputStride,source,sourceStride))return active->backend;
        active.reset();retryAfter=GetTickCount64()+30000;
    } catch(...) {}
    return 0;
}
