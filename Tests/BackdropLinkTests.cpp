#include "../Native/StartMaterialSource/BackdropLink.h"
#include <cassert>
#include <cstdio>
using namespace backdrop_link;
int main(){
 Source s{nullptr,0,{-1850,-970,-50,-70},{-1858,-978,-42,-62}};
 RECT t{-1790,-920,-850,-240},crop{};
 assert(Crop(s,t,1800,900,crop)&&crop.left==60&&crop.top==50&&crop.right==1000&&crop.bottom==730);
 assert(Crop(s,t,1816,916,crop)&&crop.left==68&&crop.top==58);
 assert(!Crop(s,t,1820,914,crop));
 assert(!Crop(s,{-1851,-910,-900,-210},1800,900,crop));
 assert(!Covers(t,{}));
 assert(Covers(t,t));
 auto other=s;
 other.pid++;
 assert(!(s==other));other=s;OffsetRect(&other.window,1,0);
 assert(!(s==other));
 assert(Resolve(nullptr,t,s));
 puts("PASS physical crop, extended frame, negative origin, partial occlusion, resize and owner loss");
}
