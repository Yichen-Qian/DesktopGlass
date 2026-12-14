#include "../Native/StartMaterialSource/BlurInsetGeometry.h"
#include <cassert>
int main() {
    using glass_optics::BlurInsetGeometry;
    auto off = BlurInsetGeometry(800.f,900.f,16.f,false);
    assert(off.inset==0 && off.width==800 && off.height==900 && off.radius==16);
    auto enabled = BlurInsetGeometry(800.f,900.f,16.f,true);
    assert(enabled.inset>=22 && enabled.inset<=24 && enabled.width==800-2*enabled.inset);
    assert(enabled.height==900-2*enabled.inset && enabled.radius==0);
    auto rounding = BlurInsetGeometry(800.f,900.f,32.f,true);
    assert(rounding.radius==32-rounding.inset);
    auto tiny = BlurInsetGeometry(44.f,20.f,4.f,true);
    assert(tiny.inset==0 && tiny.width==44 && tiny.height==20);
    auto invalid = BlurInsetGeometry(-1.f,0.f,4.f,true);
    assert(invalid.inset==0);
}
