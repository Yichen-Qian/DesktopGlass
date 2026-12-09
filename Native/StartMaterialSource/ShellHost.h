#pragma once

#include <windows.h>
#undef GetCurrentTime
#include "PopupGlass.h"

namespace shell_host {
enum class Mode { System, ClearLight, Acrylic, Lens, Highlight, Tracking };
constexpr int InitialPollIntervalMs(Mode mode, bool taskbarPopupMaterial) noexcept
{
    return mode == Mode::System && !taskbarPopupMaterial ? 180 : 34;
}
enum class Tone { Auto, Light, Dark };

bool IsPanelHost(HANDLE process);
bool IsTaskbarProcess(HANDLE process);
bool SearchHost();
bool TaskbarHost();
bool FlyoutHost();
HWND FindRelay();
int ReadControl(HWND relay, wchar_t const* name);
popup_glass::Appearance ReadPopupAppearance(HWND relay, bool popup);
Mode GetMode(HWND relay);
Tone GetTone(HWND relay);
Tone GetTaskbarTone();
}
