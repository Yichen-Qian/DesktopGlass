#pragma once

#include "GlassFrameReader.h"
#include <string>
#include <string_view>

namespace search_glass {

struct Viewport
{
    RECT bounds{};
    float scale{};
    static Viewport From(RECT panel, float scale, double x, double y, double width, double height) noexcept;
};

// Only the package-local Search document can supply menu geometry. It never
// chooses a desktop origin, initiates a capture or receives the source frame.
class MenuRim
{
public:
    bool Bounds(Viewport view, RECT& box) const noexcept {
        box={view.bounds.left+x,view.bounds.top+y,view.bounds.left+x+width,view.bounds.top+y+height};
        // The document and its host round opposite edges independently.
        // Clip only a layout rounding overhang, never sample outside the view.
        if(!ticket || !(view.scale>0) || box.right-view.bounds.right>3 || box.bottom-view.bounds.bottom>3)return false;
        RECT clipped{};
        if(!IntersectRect(&clipped,&box,&view.bounds))return false;
        box=clipped;
        return true;
    }
    int Radius() const noexcept { return radius; }
    void Receive(std::wstring_view response);
    void Reset();
    void Invalidate() noexcept {sequence=0;previous.clear();}
    bool Pending(GlassFrameReader const& frames, Viewport viewport, glass_optics::Settings settings) const noexcept;
    std::wstring Paint(GlassFrameReader const& frames, Viewport viewport, glass_optics::Settings settings, glass_optics::Backdrop const* live);
private:
    unsigned ticket{};
    int x{}, y{}, width{}, height{}, radius{};
    glass_optics::Frame frame;
    LONG sequence{};
    RECT lastBounds{};
    float lastScale{};
    glass_optics::Settings lastSettings{};
    std::vector<unsigned char> previous, scratch;
};

}
