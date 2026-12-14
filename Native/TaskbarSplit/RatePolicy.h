#pragma once
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
namespace Rate {
struct Settings {
    double hz;
    bool follow;
    unsigned interval;
};
inline Settings resolve(const char* name,double displayHz,bool async) {
    if(!std::isfinite(displayHz)||displayHz<20||displayHz>1000)displayHz=60;
    if(!std::strcmp(name,"display"))return {displayHz,true,async?0U:1U};
    char* end=nullptr;const double n=std::strtod(name,&end);
    if(end!=name&&!*end&&std::isfinite(n)&&n>=15&&n<=360)return {n,false,async?0U:1U};
    return {60,false,async?0U:1U};
}
struct Budget {
    double last, credit=1., rate=.06;
    unsigned retry=0;
    bool take(double now){
        credit=std::min(2.,credit+std::max(0.,now-last)*rate);
        last=now;
        if(credit<1.)return false;
        credit-=1.;return true;
    }
    void backpressure(){credit=std::min(2.,credit+1.);++retry;}
};
inline bool selfTest(){
    const auto a=resolve("30",165,false),b=resolve("60",165,false),c=resolve("display",164.84,true);
    if(a.hz!=30||b.hz!=60||!c.follow||c.interval!=0||c.hz!=164.84||resolve("bad",165,false).hz!=60)return false;
    for(auto rate:{30.,60.,120.,165.}){
        Budget z{0,0,rate/1000.};
        int frames=0;
        for(int tick=0;tick<=1000;++tick)if(z.take(tick))++frames;
        if(std::abs(frames-rate)>1)return false;
    }
    Budget z{0};if(!z.take(0))return false;z.backpressure();
    return z.retry==1&&z.take(0)&&!z.take(0);
}
}
