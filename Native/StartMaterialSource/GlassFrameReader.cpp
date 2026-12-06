#include "GlassFrameReader.h"

void GlassFrameReader::Read()
{
    constexpr size_t capacity = material_protocol::MapHeaderBytes + material_protocol::MaxFrameBytes;
    if (!mappedPixels)
    {
        mapping.attach(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
            static_cast<DWORD>(capacity), material_protocol::FrameMapName));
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
    glass_optics::Backdrop captured;
    if (!captured.Read(data, static_cast<size_t>(bytes))) return;
    MemoryBarrier();
    if (sequence != header[0]) return;
    backdrop = std::move(captured);
    lastGlassSequence = sequence;
}

void GlassFrameReader::Close() noexcept
{
    if (mappedPixels) UnmapViewOfFile(mappedPixels);
    mappedPixels = nullptr;
    mapping.close();
    backdrop.pixels.clear();
    lastGlassSequence = 0;
}
