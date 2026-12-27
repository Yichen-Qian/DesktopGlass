#pragma once

#include <windows.h>
#include <cstddef>
#include "MaterialWire.generated.h"

#define DG_WIDE_VALUE(value) L##value
#define DG_WIDE_EXPAND(value) DG_WIDE_VALUE(value)
#define DG_STRING_VALUE(value) #value
#define DG_STRING_EXPAND(value) DG_STRING_VALUE(value)
#define DG_MATERIAL_SUFFIX L"." DG_WIDE_EXPAND(DG_STRING_EXPAND(DG_COMPONENT_REVISION))

namespace material_protocol {
inline constexpr int ProtocolRevision = DG_PROTOCOL_REVISION;
inline constexpr int SupportedProtocolRevision = 72;
static_assert(ProtocolRevision == SupportedProtocolRevision, "Unsupported material protocol revision.");
inline constexpr float PanelRadius = DG_PANEL_RADIUS;
inline constexpr wchar_t FrameMapName[] = DG_FRAME_MAP_NAME DG_MATERIAL_SUFFIX;
inline constexpr int FrameHeaderBytes = DG_FRAME_HEADER_BYTES;
inline constexpr int MapHeaderBytes = DG_MAP_HEADER_BYTES;
inline constexpr int MinFrameDimension = DG_MIN_FRAME_DIMENSION;
inline constexpr int MaxFrameDimension = DG_MAX_FRAME_DIMENSION;
inline constexpr unsigned int MaxFrameBytes = FrameHeaderBytes + 4u * MaxFrameDimension * MaxFrameDimension;
// This map is tightly packed BGRA, with no per-row square padding.
constexpr bool FitsPixels(int width, int height) noexcept
{
    return width > 0 && height > 0 &&
        static_cast<long long>(width) * height <= (MaxFrameBytes - FrameHeaderBytes) / 4;
}
constexpr bool FitsFrame(int width, int height) noexcept
{
    return width >= MinFrameDimension && height >= MinFrameDimension && FitsPixels(width, height);
}
inline constexpr wchar_t TaskbarMapName[] = L"Local\\DesktopGlass." DG_TASKBAR_MAP_NAME DG_MATERIAL_SUFFIX;
inline constexpr wchar_t TrayMapName[] = L"Local\\DesktopGlass." DG_TRAY_MAP_NAME DG_MATERIAL_SUFFIX;
inline constexpr int TargetCapacity = DG_TARGET_CAPACITY;
struct TargetMap { volatile LONG sequence; LONG count; RECT bounds; RECT targets[TargetCapacity]; };
static_assert(offsetof(TargetMap, bounds) == MapHeaderBytes);
static_assert(offsetof(TargetMap, targets) == MapHeaderBytes + 4 * sizeof(LONG));
static_assert(sizeof(TargetMap) == MapHeaderBytes + (TargetCapacity + 1) * 4 * sizeof(LONG));
static_assert(FrameHeaderBytes == 4 * sizeof(int));
static_assert(MapHeaderBytes == 2 * sizeof(int));
}
