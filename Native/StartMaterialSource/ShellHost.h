#pragma once

#include <windows.h>
#undef GetCurrentTime
#include "PopupGlass.h"

namespace shell_host {
enum class Mode { System, ClearLight, Acrylic, Lens, Highlight, Tracking };
// ClearLight is also the Search opening state while panel bounds are pending.
constexpr bool SearchPageEnabled(Mode mode) noexcept
{
    return mode == Mode::ClearLight || mode == Mode::Lens || mode == Mode::Highlight || mode == Mode::Tracking;
}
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
bool ActiveSearchPage() noexcept;
int ReadControl(HWND relay, wchar_t const* name);
enum class MenuGroup { Jump, Ime, Picker };
popup_glass::Appearance ReadMenuAppearance(HWND relay, MenuGroup group);
popup_glass::Appearance ReadPopupAppearance(HWND relay, bool popup);
Mode GetMode(HWND relay);
Tone GetTone(HWND relay);
Tone GetTaskbarTone();
}
