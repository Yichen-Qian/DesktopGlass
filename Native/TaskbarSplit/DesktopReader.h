#pragma once
#include "DesktopFeed.h"

class DesktopReader {
    desktop_feed::File mapping;
    ComPtr<IDXGIResource> resources[2];
    ComPtr<IDXGIKeyedMutex> locks[2];
    UINT64 seen{};
    int held=-1;
public:
    DesktopReader(const wchar_t* token,ID3D11Device* device,const desktop_feed::Route& route,HANDLE stop) {
        wchar_t name[96]{}, capability[33]{};
        swprintf_s(name,L"Local\\DesktopGlass.Split.%s.Appearance",token);
        Handle channel{OpenFileMappingW(FILE_MAP_READ,FALSE,name)};
        auto p=static_cast<const BYTE*>(MapViewOfFile(channel.v,FILE_MAP_READ,0,0,72));
        if(!p)throw std::runtime_error("capture_channel");
        memcpy(capability,p+8,64);
        UnmapViewOfFile(p);
        for(int i=0;i<32;i++)if(!iswxdigit(capability[i]))throw std::runtime_error("capture_key");
        auto key=desktop_feed::base(capability);
        const auto start=GetTickCount64();
        for(;;){
            if(!mapping.handle)mapping.handle=OpenFileMappingW(FILE_MAP_READ,FALSE,key.c_str());
            if(mapping.handle&&!mapping.data){
                mapping.data=static_cast<desktop_feed::State*>(MapViewOfFile(mapping.handle,FILE_MAP_READ,0,0,sizeof(desktop_feed::State)));
                if(!mapping.data)throw std::runtime_error("capture_state");
            }
            if(mapping.data){
                check(mapping.data->failure.load(),"desktop_source");
                if(mapping.data->current.load())break;
            }
            if(GetTickCount64()-start>1200)throw std::runtime_error("desktop_first_source_timeout");
            if(WaitForSingleObject(stop,2)!=WAIT_TIMEOUT)throw Cancel{};
        }
        if(mapping.data->monitor!=reinterpret_cast<UINT64>(route.desc.Monitor) ||
           !EqualRect(&mapping.data->screen,&route.desc.DesktopCoordinates) ||
           mapping.data->rotation!=route.desc.Rotation)
            throw std::runtime_error("capture_monitor_changed");
        if(!desktop_feed::sameAdapter(mapping.data->adapter,route.luid))
            throw std::runtime_error("capture_adapter_changed");
        ComPtr<ID3D11Device1> reader;
        check(device->QueryInterface(IID_PPV_ARGS(&reader)),"desktop_device");
        for(int i=0;i<2;i++){
            ComPtr<ID3D11Texture2D> image;
            check(reader->OpenSharedResourceByName((key+std::to_wstring(i)).c_str(),DXGI_SHARED_RESOURCE_READ,
                IID_PPV_ARGS(&image)),"desktop_open");
            check(image.As(&locks[i]),"desktop_lock");
            check(image.As(&resources[i]),"desktop_texture");
        }
    }
    bool contended=false;
    bool acquire(ComPtr<IDXGIResource>& target,UINT64& stamp) {
        contended=false;
        auto& s=*mapping.data;
        check(s.failure.load(),"desktop_source");
        const auto heartbeat=s.heartbeat.load();if(GetTickCount64()-heartbeat>1200)throw std::runtime_error("desktop_source_stalled");
        const UINT64 seq=s.current.load();
        if(seq==seen)return false;
        const int i=seq&1;
        auto result=locks[i]->AcquireSync(0,0);
        if(result==WAIT_TIMEOUT){contended=true;return false;}
        if(result!=S_OK)throw std::runtime_error("desktop_mutex_abandoned");
        if(seq!=s.current.load()){check(locks[i]->ReleaseSync(0),"desktop_release");return false;}
        stamp=s.timestamp[i].load();
        held=i;seen=seq;target=resources[i];
        return true;
    }
    void release() noexcept {
        if(held>=0){locks[held]->ReleaseSync(0);held=-1;}
    }
};
struct Frame {
    DesktopReader* reader;
    ComPtr<IDXGIResource> data;
    UINT64 stamp{};
    bool ok{};
    Frame(DesktopReader* r,UINT timeout):reader(r) {
        const auto begin=GetTickCount64();
        do {
            if(reader->acquire(data,stamp)){ok=true;break;}
            if(!timeout)break;
            Sleep(1);
        }while(GetTickCount64()-begin<timeout);
    }
    // A concurrent read can briefly own the texture. Retry within the
    // existing pre-draw budget, never wait on a GPU lock at the deadline.
    Frame(DesktopReader* r,fixed_rim::Clock& clock):reader(r) {
        for (int attempt=0;attempt<3;++attempt){
            if(reader->acquire(data,stamp)){ok=true;break;}
            if(!reader->contended || attempt==2 || clock.slots.due-ms()<1.15)break;
            clock.until(ms()+.32);
        }
    }
    ~Frame(){if(ok)reader->release();}
};
