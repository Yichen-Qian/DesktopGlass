#pragma once

#include <windows.h>
#undef GetCurrentTime
#include <winrt/Windows.UI.Xaml.h>
#include <string_view>

namespace glass_optics { struct Backdrop; }

namespace popup_glass {
enum class Host { Start, Taskbar, SystemPanels };
struct Appearance
{
    float opacity, refraction;
    int blur, bodyOpacity, material, textTone;
    unsigned int tint; bool gpuRim = false, controlOnly = false;
};
HWND InputSwitcherWindow() noexcept;
void ObserveInputSwitcher(HWND window, winrt::Windows::UI::Xaml::FrameworkElement const& item);
bool Relevant(Host host, std::wstring_view name, std::wstring_view type);
void Observe(Host host, winrt::Windows::UI::Xaml::FrameworkElement const& element, bool early = false);
void FindMenus(Host host, winrt::Windows::UI::Xaml::XamlRoot const& root);
struct StartBackdrop { RECT bounds{}; int strength{}; };
void Update(bool enabled, Appearance const& panel, Appearance const& popup, glass_optics::Backdrop const* screen,
    long backdropSequence, StartBackdrop start);
}
