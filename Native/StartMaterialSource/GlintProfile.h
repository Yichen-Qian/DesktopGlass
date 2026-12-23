#pragma once
#include <winrt/Windows.UI.h>

namespace glass_optics::glint {
inline constexpr float inset=.8f, stroke=1.45f, reach=35.f, spread=45.f;
inline constexpr unsigned char hoverAlpha=123, focusAlpha=100;
inline constexpr winrt::Windows::UI::Color light{0,53,86,129}, dark{0,202,224,248};
struct Stop { float at; winrt::Windows::UI::Color color; };
inline constexpr Stop stops[]{
    {0,{230,253,251,242}}, {.34f,{148,229,244,255}},
    {.70f,{47,175,212,255}}, {1,{0,175,212,255}}
};
}
