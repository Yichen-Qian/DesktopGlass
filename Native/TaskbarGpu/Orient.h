#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include "OrientVs.generated.h"
#include "OrientPs.generated.h"

namespace desktop_feed {
using Microsoft::WRL::ComPtr;
struct Orientation {
    int dx[2],dy[2],origin[2],padding[2]{};
};
class Upright {
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> pixel;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11Texture2D> input;
    ComPtr<ID3D11ShaderResourceView> view;
    UINT width{},height{},rawW{},rawH{};
    static void test(HRESULT hr) { if(FAILED(hr))throw hr; }
public:
    void prepare(ID3D11Device* device,UINT w,UINT h,DXGI_MODE_ROTATION rotation) {
        width=rawW=w;height=rawH=h;
        Orientation transform{};
        switch(rotation) {
        case DXGI_MODE_ROTATION_IDENTITY:return;
        case DXGI_MODE_ROTATION_ROTATE90:
            rawW=h;rawH=w;transform={{0,-1},{1,0},{0,int(w)-1}};break;
        case DXGI_MODE_ROTATION_ROTATE180:
            transform={{-1,0},{0,-1},{int(w)-1,int(h)-1}};break;
        case DXGI_MODE_ROTATION_ROTATE270:
            rawW=h;rawH=w;transform={{0,1},{-1,0},{int(h)-1,0}};break;
        default:throw DXGI_ERROR_UNSUPPORTED;
        }
        test(device->CreateVertexShader(OrientVs,sizeof OrientVs,nullptr,&vertex));
        test(device->CreatePixelShader(OrientPs,sizeof OrientPs,nullptr,&pixel));
        D3D11_BUFFER_DESC cb{};
        cb.ByteWidth=sizeof transform;cb.Usage=D3D11_USAGE_IMMUTABLE;cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA data{&transform};
        test(device->CreateBuffer(&cb,&data,&constants));
        // Duplication textures need not have D3D11_BIND_SHADER_RESOURCE.
        D3D11_TEXTURE2D_DESC d{};
        d.Width=rawW;d.Height=rawH;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
        d.Format=DXGI_FORMAT_B8G8R8A8_UNORM;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        test(device->CreateTexture2D(&d,nullptr,&input));
        test(device->CreateShaderResourceView(input.Get(),nullptr,&view));
    }
    bool rotated() const { return input.Get()!=nullptr; }
    void copy(ID3D11DeviceContext* ctx,ID3D11Texture2D* source,ID3D11Texture2D* dest,ID3D11RenderTargetView* target) {
        D3D11_TEXTURE2D_DESC d{};source->GetDesc(&d);
        if(d.Width!=rawW || d.Height!=rawH || d.Format!=DXGI_FORMAT_B8G8R8A8_UNORM)
            throw DXGI_ERROR_ACCESS_LOST;
        if(!rotated()){ctx->CopyResource(dest,source);return;}
        ctx->CopyResource(input.Get(),source);
        D3D11_VIEWPORT vp{0,0,float(width),float(height),0,1};
        ctx->RSSetViewports(1,&vp);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(vertex.Get(),nullptr,0);ctx->PSSetShader(pixel.Get(),nullptr,0);
        ctx->PSSetConstantBuffers(0,1,constants.GetAddressOf());
        ctx->PSSetShaderResources(0,1,view.GetAddressOf());
        ctx->OMSetRenderTargets(1,&target,nullptr);
        ctx->Draw(3,0);
        ctx->OMSetRenderTargets(0,nullptr,nullptr);
        ID3D11ShaderResourceView* empty=nullptr;
        ctx->PSSetShaderResources(0,1,&empty);
    }
};
}
