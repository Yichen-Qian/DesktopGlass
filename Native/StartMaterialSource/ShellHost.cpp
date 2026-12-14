#include "ShellHost.h"
#include "MaterialProtocol.h"
#include <algorithm>
#include <iterator>
#include <string>

namespace shell_host {
namespace {
constexpr wchar_t startControlTitle[] = L"DesktopGlass.StartMaterial.Control" DG_MATERIAL_SUFFIX;
constexpr wchar_t searchControlTitle[] = L"DesktopGlass.SearchMaterial.Control" DG_MATERIAL_SUFFIX;
constexpr wchar_t taskbarControlTitle[] = L"DesktopGlass.TaskbarMaterial.Control" DG_MATERIAL_SUFFIX;
constexpr wchar_t flyoutControlTitle[] = L"DesktopGlass.FlyoutMaterial.Control" DG_MATERIAL_SUFFIX;
constexpr wchar_t modeProperty[] = L"DesktopGlass.StartMaterial.Mode";
constexpr wchar_t startRelativePath[] =
    L"\\SystemApps\\Microsoft.Windows.StartMenuExperienceHost_cw5n1h2txyewy\\StartMenuExperienceHost.exe";
constexpr wchar_t searchRelativePath[] =
    L"\\SystemApps\\MicrosoftWindows.Client.CBS_cw5n1h2txyewy\\SearchHost.exe";
constexpr wchar_t taskbarRelativePath[] = L"\\explorer.exe";
constexpr wchar_t flyoutRelativePath[] = L"\\SystemApps\\ShellExperienceHost_cw5n1h2txyewy\\ShellExperienceHost.exe";

bool MatchesHost(HANDLE process, wchar_t const* relativePath)
{
    wchar_t image[1024]{}, windows[MAX_PATH]{};
    DWORD imageLength = static_cast<DWORD>(std::size(image));
    auto windowsLength = GetWindowsDirectoryW(windows, static_cast<UINT>(std::size(windows)));
    if (!windowsLength || windowsLength >= std::size(windows) ||
        !QueryFullProcessImageNameW(process, 0, image, &imageLength)) return false;
    std::wstring expected(windows, windowsLength);
    expected += relativePath;
    return CompareStringOrdinal(image, imageLength, expected.c_str(), -1, TRUE) == CSTR_EQUAL;
}

}

bool IsTaskbarProcess(HANDLE process) { return MatchesHost(process, taskbarRelativePath); }

bool IsPanelHost(HANDLE process)
{
    return MatchesHost(process, startRelativePath) || MatchesHost(process, searchRelativePath) ||
        MatchesHost(process, taskbarRelativePath) || MatchesHost(process, flyoutRelativePath);
}

bool SearchHost()
{
    static const auto result = MatchesHost(GetCurrentProcess(), searchRelativePath);
    return result;
}

bool TaskbarHost()
{
    static const auto result = MatchesHost(GetCurrentProcess(), taskbarRelativePath);
    return result;
}

bool FlyoutHost()
{
    static const auto result = MatchesHost(GetCurrentProcess(), flyoutRelativePath);
    return result;
}

HWND FindRelay() { return FindWindowW(nullptr, TaskbarHost() ? taskbarControlTitle : SearchHost() ? searchControlTitle :
    FlyoutHost() ? flyoutControlTitle : startControlTitle); }

int ReadControl(HWND relay, wchar_t const* name)
{
    return static_cast<int>(reinterpret_cast<INT_PTR>(GetPropW(relay, name)));
}

popup_glass::Appearance ReadPopupAppearance(HWND relay, bool popup)
{
    const auto read = [&](wchar_t const* panelKey, wchar_t const* popupKey) {
        return ReadControl(relay, popup ? popupKey : panelKey);
    };
    const auto transparency = read(L"DesktopGlass.StartMaterial.PanelTransparency", L"DesktopGlass.StartMaterial.PopupTransparency");
    const auto refraction = read(L"DesktopGlass.StartMaterial.PanelRefraction", L"DesktopGlass.StartMaterial.PopupRefraction");
    const auto blur = read(L"DesktopGlass.StartMaterial.PanelBlur", L"DesktopGlass.StartMaterial.PopupBlur");
    const auto body = read(L"DesktopGlass.StartMaterial.PanelBodyOpacity", L"DesktopGlass.StartMaterial.PopupBodyOpacity");
    const auto material = read(L"DesktopGlass.StartMaterial.PanelMaterial", L"DesktopGlass.StartMaterial.PopupMaterial");
    const auto text = read(L"DesktopGlass.StartMaterial.PanelTextTone", L"DesktopGlass.StartMaterial.PopupTextTone");
    const auto tint = read(L"DesktopGlass.StartMaterial.PanelTint", L"DesktopGlass.StartMaterial.PopupTint");
    return {1.f - std::clamp(transparency - 1, 0, 100) / 100.f,
        std::clamp(refraction - 1, 0, 100) / 100.f, std::clamp(blur - 1, 0, 30),
        std::clamp(body - 1, 0, 100), std::clamp(material - 1, 0, 4), text, static_cast<unsigned int>(tint),
        !popup && ReadControl(relay, L"DesktopGlass.StartMaterial.SeparateBlurEdge") == 1};
}

Mode GetMode(HWND relay)
{
    const auto value = ReadControl(relay, modeProperty);
    return value > 0 && value <= static_cast<int>(Mode::Tracking) ? static_cast<Mode>(value) : Mode::System;
}

Tone GetTone(HWND relay)
{
    auto value = ReadControl(relay, L"DesktopGlass.StartMaterial.TextTone");
    if (!value) value = ReadControl(relay, L"DesktopGlass.StartMaterial.BackdropTone");
    return value >= 0 && value <= static_cast<int>(Tone::Dark) ? static_cast<Tone>(value) : Tone::Auto;
}

Tone GetTaskbarTone()
{
    return GetTone(FindWindowW(nullptr, taskbarControlTitle));
}
}
