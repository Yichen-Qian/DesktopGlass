#include "../Native/StartMaterialSource/BlurInsetGeometry.h"
#include <cassert>
int main() {
    using glass_optics::BlurPlateGeometry;
    const auto start = BlurPlateGeometry(800,900,16);
    assert(start.width==800 && start.height==900 && start.radius==16);
    const auto compact = BlurPlateGeometry(263,163,16);
    assert(compact.width==263 && compact.height==163 && compact.radius==16);
    const auto clipped = BlurPlateGeometry(44,20,16);
    assert(clipped.width==44 && clipped.height==20 && clipped.radius==10);
    const auto invalid = BlurPlateGeometry(-1,0,4);
    assert(invalid.width==0 && invalid.height==0 && invalid.radius==0);
}