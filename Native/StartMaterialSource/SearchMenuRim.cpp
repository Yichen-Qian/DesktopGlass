#include <windows.h>
#undef GetCurrentTime
#include "SearchMenuRim.h"
#include <winrt/Windows.Security.Cryptography.h>
#include <algorithm>
#include <array>
#include <cmath>

namespace search_glass {

Viewport Viewport::From(RECT panel, float scale, double x, double y, double width, double height) noexcept
{
    if (!std::isfinite(scale) || scale <= 0 || !(width >= 1 && height >= 1) || IsRectEmpty(&panel)) return {};
    const auto w = double(panel.right) - panel.left, h = double(panel.bottom) - panel.top;
    if (!(std::abs(x)*scale <= w && std::abs(y)*scale <= h &&
          width*scale <= w+3 && height*scale <= h+3)) return {};
    if (panel.left + x*scale < LONG_MIN || panel.top + y*scale < LONG_MIN ||
        panel.left + (x+width)*scale > LONG_MAX-1. || panel.top + (y+height)*scale > LONG_MAX-1.) return {};
    auto left = panel.left + std::lround(x * scale);
    auto top = panel.top + std::lround(y * scale);
    return {{left, top, left + std::lround(width * scale), top + std::lround(height * scale)}, scale};
}

void MenuRim::Reset()
{
    ticket = 0;
    sequence = 0;
    previous.clear();
    scratch.clear();
    frame = {};
}

void MenuRim::Receive(std::wstring_view message)
{
    if (message == L"ready") { if (ticket) Reset(); return; }
    if (!message.starts_with(L"menu,") || message.size() > 72) { Reset(); return; }
    message.remove_prefix(5);
    std::array<int, 6> fields{};
    for (size_t i=0; i<fields.size(); ++i)
    {
        const auto end = message.find(L',');
        const auto token = message.substr(0, end);
        if (token.empty() || token.size()>8 || (end==message.npos) != (i+1==fields.size()))
        { Reset(); return; }
        for (auto c : token)
        {
            if (c < L'0' || c > L'9') { Reset(); return; }
            fields[i] = fields[i]*10 + c-L'0';
        }
        if (end != message.npos) message.remove_prefix(end+1);
    }
    auto [id, left, top, w, h, r] = fields;
    // Coordinates are relative to the WebView. Bounds and Pending check
    // containment against its live viewport before use.
    if (id < 1 || !material_protocol::FitsPixels(w,h) || r > std::min(w,h)) { Reset(); return; }
    if (ticket != static_cast<unsigned>(id) || x!=left || y!=top || w!=width || h!=height || r!=radius)
    {
        Reset();
        ticket=id; x=left; y=top; width=w; height=h; radius=r;
    }
}

bool MenuRim::Pending(GlassFrameReader const& frames, Viewport view, glass_optics::Settings settings) const noexcept
{
    if (!ticket || !frames.Sequence() || view.scale<=0 || x+width>view.bounds.right-view.bounds.left+1 ||
        y+height>view.bounds.bottom-view.bounds.top+1) return false;
    return sequence!=frames.Sequence() || !EqualRect(&view.bounds,&lastBounds) ||
        lastScale!=view.scale || !(lastSettings==settings);
}

namespace {
// Codec for transparent-centre menu frames. Each run starts with a little-endian
// pixel index (32 bits) and length (16 bits), followed by straight-alpha RGBA.
bool PackRim(unsigned char const* data, unsigned count, std::vector<unsigned char>& bytes)
{
    bytes.clear();
    const auto put = [&](unsigned v) { bytes.push_back(static_cast<unsigned char>(v)); };
    for (unsigned i=0;i<count;)
    {
        if (!data[4*i+3]) { ++i; continue; }
        auto start=i;
        while (i<count && data[4*i+3] && i-start<65535) ++i;
        // Each non-empty run has one 6-byte header. The payload is bounded
        // by the validated frame dimensions rather than a fixed byte cutoff.
        for (auto shift : {0,8,16,24}) put(start>>shift);
        put(i-start); put((i-start)>>8);
        for (unsigned k=start;k<i;++k)
        {
            const auto p=data+4*k;
            const unsigned a=p[3];
            for (auto c : {2,1,0}) put(std::min(255u,(p[c]*255u+a/2)/a));
            put(a);
        }
    }
    return !bytes.empty();
}
}

std::wstring MenuRim::Paint(GlassFrameReader const& frames, Viewport view, glass_optics::Settings settings, glass_optics::Backdrop const* live)
{
    RECT checked{};
    if (live ? !Bounds(view,checked) : !Pending(frames,view,settings)) return {};
    lastBounds=view.bounds; lastScale=view.scale; lastSettings=settings; sequence=frames.Sequence();
    RECT box{view.bounds.left+x,view.bounds.top+y,view.bounds.left+x+width,view.bounds.top+y+height};
    auto const& backdrop=live ? *live : frames.Backdrop();
    if (!backdrop.Contains(box)) return {};
    // The normal Search relay already samples the pane. Render only the rim
    // using the same exterior sampling and lens profile as native popups.
    settings.bodyTint=0;
    if (!frame.Render(box, view.scale, static_cast<float>(radius), {},
            glass_optics::Finish::Highlight, settings, backdrop)) return {};
    const auto buffer=frame.Bitmap().PixelBuffer();
    if (!PackRim(buffer.data(),static_cast<unsigned>(width*height),scratch) || previous==scratch) return {};
    using winrt::Windows::Security::Cryptography::CryptographicBuffer;
    const auto encoded=CryptographicBuffer::EncodeToBase64String(CryptographicBuffer::CreateFromByteArray(scratch));
    auto script=L"window.__desktopGlassSearch && window.__desktopGlassSearch.rim(" +
        std::to_wstring(ticket)+L","+std::to_wstring(width)+L","+std::to_wstring(height)+L",'"+encoded.c_str()+L"');";
    previous.swap(scratch);
    return script;
}
}
