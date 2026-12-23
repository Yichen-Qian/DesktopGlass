#pragma once
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
namespace Rate {
struct Settings { double hz; };
inline Settings resolve(const char* name) {
    if(!std::strcmp(name,"30"))return {30};
    if(!std::strcmp(name,"120"))return {120};
    return {60};
}
inline bool selfTest(){
    return resolve("30").hz==30 && resolve("60").hz==60 && resolve("120").hz==120 &&
        resolve("display").hz==60 && resolve("165").hz==60;
}
}
