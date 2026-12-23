#pragma once
// Render deadlines and texture freshness are independent. A late wake consumes
// one slot, not a queue of credits. Rephase after a stall to avoid a burst.
namespace fixed_rim {
struct Schedule {
    double period, due;
    Schedule(double hz, double now):period(1000./hz),due(now+period){}
    unsigned advance(double now){
        const double late=std::max(0.,now-due);
        const unsigned lost=unsigned(late/period);
        due+=(lost+1)*period;
        if(due-now<period*.65)due=now+period;
        return lost;
    }
};
inline bool selfTest(){
    for(double hz:{30.,60.,120.}){
        Schedule a(hz,0);
        for(int i=0;i<int(hz);++i)if(a.advance(a.due+.02))return false;
        if(std::abs(a.due-1000.-a.period)>.001)return false;
        double wake=a.due+3.9*a.period;
        if(a.advance(wake)!=3 || a.due-wake<a.period*.99)return false;
    }
    return true;
}
struct Clock {
    Handle timer{CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_ALL_ACCESS)};
    HANDLE events[3];
    Schedule slots;
    Clock(HANDLE stop,HANDLE parent,double hz):events{stop,parent,timer.v},slots(hz,ms()){
        if(!timer.v)throw std::runtime_error("rim_clock_create");
    }
    void until(double deadline){
        for(;;){
            const double left=deadline-ms();
            if(left<=0)return;
            LARGE_INTEGER t{};
            t.QuadPart=-std::max<LONGLONG>(1,LONGLONG(left*10000.));
            if(!SetWaitableTimer(timer.v,&t,0,nullptr,nullptr,FALSE))throw std::runtime_error("rim_clock_arm");
            DWORD rc=WaitForMultipleObjects(3,events,FALSE,INFINITE);
            if(rc==WAIT_OBJECT_0+2)continue;
            if(rc>WAIT_OBJECT_0+1)throw std::runtime_error("rim_clock_wait");
            reason(rc==WAIT_OBJECT_0?"stop_requested":"parent_exit");
            throw Cancel{};
        }
    }
    void sample(){until(slots.due-2.);}
    void beat(){until(slots.due);}
};

// Timestamps follow the last optical Draw (including all tiles), before Present.
// Only confirmed GPU results enter the interval series. Never wait on a query
// on the rendering path. A missing timestamp is explicitly reported.
class Completions {
    struct Slot {ComPtr<ID3D11Query> range,stamp;};
    std::array<Slot,16> ring;
    ID3D11DeviceContext* ctx;
    size_t head=0,count=0;
    double hz,begin=0;
    UINT64 last=0,frequency=0;
    unsigned completed=0,missed=0,unknown=0,submitted=0;
    char gaps[4096]{};
    size_t used=0;
    bool armed=false;
    void flush(bool final){
        double now=ms();
        if(!begin || (!final && now-begin<1000.))return;
        printf("dg_compute,%.0f,%.3f,%u,%u,%u,%u,%zu,%d,%s\n",hz,now-begin,completed,missed,unknown,submitted,count,int(final),gaps);
        fflush(stdout);
        begin=now;used=completed=missed=unknown=submitted=0;gaps[0]=0;
    }
    void collect(){
        while(count){
            auto& slot=ring[head];
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT range{};
            UINT64 stamp=0;
            const auto flag=D3D11_ASYNC_GETDATA_DONOTFLUSH;
            HRESULT a=ctx->GetData(slot.range.Get(),&range,sizeof(range),flag);
            HRESULT b=ctx->GetData(slot.stamp.Get(),&stamp,sizeof(stamp),flag);
            if(a==S_FALSE||b==S_FALSE)break;
            if(a!=S_OK||b!=S_OK||range.Disjoint||!range.Frequency||!stamp){
                ++unknown;last=0;
            }else{
                ++completed;
                if(last && frequency==range.Frequency && stamp>last){
                    if(used+48<sizeof(gaps))
                        used+=sprintf_s(gaps+used,sizeof(gaps)-used,"%.4f ",1000.*(stamp-last)/frequency);
                    else ++unknown;
                }else if(last)++unknown;
                last=stamp;frequency=range.Frequency;
            }
            head=(head+1)%ring.size();--count;
        }
    }
public:
    Completions(ID3D11Device* dev,ID3D11DeviceContext* c,double rate):ctx(c),hz(rate){
        D3D11_QUERY_DESC a{D3D11_QUERY_TIMESTAMP_DISJOINT,0},b{D3D11_QUERY_TIMESTAMP,0};
        for(auto& slot:ring){
            check(dev->CreateQuery(&a,&slot.range),"rim GPU clock");
            check(dev->CreateQuery(&b,&slot.stamp),"rim GPU stamp");
        }
    }
    void start(){begin=ms();}
    void account(unsigned skipped){missed+=skipped;}
    void beforeDraw(){
        if(!begin)return; // opening draw precedes successful ownership
        collect();flush(false);
        if(count==ring.size()){++unknown;return;}
        ctx->Begin(ring[(head+count)%ring.size()].range.Get());armed=true;
    }
    void afterDraw(){
        if(!armed)return;
        auto& slot=ring[(head+count)%ring.size()];
        ctx->End(slot.stamp.Get());ctx->End(slot.range.Get());++count;armed=false;
    }
    void presented(){if(begin)++submitted;}
    ~Completions(){if(begin){collect();flush(true);}}
};
}
