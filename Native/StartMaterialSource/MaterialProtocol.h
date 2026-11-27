#pragma once

#define DG_WIDE_VALUE(value) L##value
#define DG_WIDE_EXPAND(value) DG_WIDE_VALUE(value)
#define DG_STRING_VALUE(value) #value
#define DG_STRING_EXPAND(value) DG_STRING_VALUE(value)
#define DG_MATERIAL_SUFFIX L"." DG_WIDE_EXPAND(DG_STRING_EXPAND(DG_MATERIAL_REVISION))

namespace material_protocol {
inline constexpr float PanelRadius = DG_PANEL_RADIUS;
}
