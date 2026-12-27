#include <windows.h>
#include <cassert>
#include <cstdio>
#include <vector>
#include "OutputRoute.h"
#include "Orient.h"
using namespace desktop_feed;
static void ok(HRESULT hr){if(FAILED(hr))throw hr;}
static void exercise(ID3D11Device* d,ID3D11DeviceContext* c,DXGI_MODE_ROTATION rotation,UINT w,UINT h){
    const bool swapped=rotation==DXGI_MODE_ROTATION_ROTATE90||rotation==DXGI_MODE_ROTATION_ROTATE270;
    const UINT tw=swapped?h:w,th=swapped?w:h;
    Upright orient;
    orient.prepare(d,tw,th,rotation);
    std::vector<UINT> pixels(w*h);
    for(UINT i=0;i<w*h;++i)pixels[i]=i*2654435761u;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=w;desc.Height=h;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
    desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
    D3D11_SUBRESOURCE_DATA data{pixels.data(),w*4};
    ComPtr<ID3D11Texture2D> raw,upright,staging;
    ok(d->CreateTexture2D(&desc,&data,&raw));
    desc.Width=tw;desc.Height=th;desc.BindFlags=D3D11_BIND_RENDER_TARGET;
    ok(d->CreateTexture2D(&desc,nullptr,&upright));
    ComPtr<ID3D11RenderTargetView> target;
    ok(d->CreateRenderTargetView(upright.Get(),nullptr,&target));
    orient.copy(c,raw.Get(),upright.Get(),target.Get());
    desc.BindFlags=0;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;desc.Usage=D3D11_USAGE_STAGING;
    ok(d->CreateTexture2D(&desc,nullptr,&staging));
    c->CopyResource(staging.Get(),upright.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    ok(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped));
    for(UINT y=0;y<h;y++)for(UINT x=0;x<w;x++){
        UINT u=x,v=y;
        switch(rotation){
        case DXGI_MODE_ROTATION_ROTATE90:u=h-1-y;v=x;break;
        case DXGI_MODE_ROTATION_ROTATE180:u=w-1-x;v=h-1-y;break;
        case DXGI_MODE_ROTATION_ROTATE270:u=y;v=w-1-x;break;
        }
        auto row=reinterpret_cast<UINT*>(static_cast<BYTE*>(mapped.pData)+v*mapped.RowPitch);
        if(row[u]!=pixels[y*w+x])throw E_FAIL;
    }
    c->Unmap(staging.Get(),0);
}
int main()try{
    auto a=reinterpret_cast<HMONITOR>(1),b=reinterpret_cast<HMONITOR>(2);
    DXGI_OUTPUT_DESC desc{};desc.DesktopCoordinates={-2160,-3840,0,0};desc.Monitor=b;
    assert(!matches(desc,b));
    desc.AttachedToDesktop=TRUE;
    assert(matches(desc,b)&&!matches(desc,a)&&!matches(desc,nullptr));
    desc.DesktopCoordinates.right=desc.DesktopCoordinates.left;
    assert(!matches(desc,b));
    assert(sameAdapter({7,2},{7,2})&&!sameAdapter({7,2},{7,3})&&!sameAdapter({6,2},{7,2}));
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> ctx;
    ok(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&ctx));
    for(int i=1;i<=4;i++){
        auto rotation=DXGI_MODE_ROTATION(i);
        exercise(device.Get(),ctx.Get(),rotation,7,3);
        exercise(device.Get(),ctx.Get(),rotation,1,13);
        exercise(device.Get(),ctx.Get(),rotation,1919,1081);
    }
    puts("Output identity, disconnected outputs, negative origins and LUID checks OK. WARP 12 pixel-exact cases OK.");
    return 0;
}catch(HRESULT hr){printf("output regression: %08lx\n",hr);return 1;}
