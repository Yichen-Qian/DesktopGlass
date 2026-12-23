#pragma once

#include "GlassOptics.h"

class GlassFrameReader
{
public:
    GlassFrameReader() = default;
    GlassFrameReader(GlassFrameReader const&) = delete;
    GlassFrameReader& operator=(GlassFrameReader const&) = delete;
    ~GlassFrameReader() { Close(); }
    void Read(bool inset=false);
    void Close() noexcept;
    glass_optics::Backdrop const& Backdrop() const noexcept { return backdrop; }
    LONG Sequence() const noexcept { return lastGlassSequence; }

private:
    glass_optics::Backdrop backdrop;
    glass_optics::Backdrop staging;
    winrt::handle mapping;
    void* mappedPixels = nullptr;
    LONG lastGlassSequence = 0;
};
