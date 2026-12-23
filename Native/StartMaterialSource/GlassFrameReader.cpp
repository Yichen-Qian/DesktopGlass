#include "GlassFrameReader.h"
#include <utility>

void GlassFrameReader::Read(bool inset)
{
    constexpr size_t capacity = material_protocol::MapHeaderBytes + material_protocol::MaxFrameBytes;
    if (!mappedPixels)
    {
        mapping.attach(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
            static_cast<DWORD>(capacity), inset ? DG_FRAME_MAP_NAME DG_MATERIAL_SUFFIX L".Insets" : material_protocol::FrameMapName));
        if (!mapping) return;
        mappedPixels = MapViewOfFile(mapping.get(), FILE_MAP_READ, 0, 0, capacity);
        if (!mappedPixels) { mapping.close(); return; }
    }
    auto header = static_cast<volatile LONG const*>(mappedPixels);
    const auto sequence = header[0];
    if (!sequence || (sequence & 1) || sequence == lastGlassSequence) return;
    MemoryBarrier();
    const auto bytes = header[1];
    if (bytes < material_protocol::FrameHeaderBytes || static_cast<size_t>(bytes) > material_protocol::MaxFrameBytes) return;
    const auto* data = static_cast<unsigned char const*>(mappedPixels) + material_protocol::MapHeaderBytes;
    // Keep a bounded reusable slot for normal panels, not a second large frame.
    constexpr size_t reusableBytes = 4 * 1024 * 1024;
    const bool reuse = static_cast<size_t>(bytes) <= reusableBytes;
    glass_optics::Backdrop largeFrame;
    auto& captured = reuse ? staging : largeFrame;
    if (!captured.Read(data, static_cast<size_t>(bytes))) return;
    MemoryBarrier();
    if (sequence != header[0]) return;
    if (reuse)
    {
        std::swap(backdrop, staging);
        if (staging.pixels.capacity() > reusableBytes) staging = {};
    }
    else backdrop = std::move(largeFrame);
    lastGlassSequence = sequence;
}

void GlassFrameReader::Close() noexcept
{
    if (mappedPixels) UnmapViewOfFile(mappedPixels);
    mappedPixels = nullptr;
    mapping.close();
    backdrop = {};
    staging = {};
    lastGlassSequence = 0;
}
