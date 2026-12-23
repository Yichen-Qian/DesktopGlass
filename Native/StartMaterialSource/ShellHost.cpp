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

bool ActiveSearchPage() noexcept
{
    const auto search = FindWindowW(nullptr, searchControlTitle);
    if (!search || GetMode(search) != Mode::Tracking) return false;
    const auto relay = FindRelay();
    DWORD controller{}, publisher{}, foreground{}, hit{};
    GetWindowThreadProcessId(relay, &controller);
    GetWindowThreadProcessId(search, &publisher);
    if (!controller || controller != publisher) return false;
    const auto pid = static_cast<DWORD>(ReadControl(search, L"DesktopGlass.StartMaterial.SearchOwner"));
    GetWindowThreadProcessId(GetForegroundWindow(), &foreground);
    if (!pid || pid != foreground) return false;
    const auto width = ReadControl(search, L"DesktopGlass.StartMaterial.Width");
    const auto height = ReadControl(search, L"DesktopGlass.StartMaterial.Height");
    if (width < 240 || height < 240) return false;
    const POINT top{ReadControl(search, L"DesktopGlass.StartMaterial.X") + width / 2,
                    ReadControl(search, L"DesktopGlass.StartMaterial.Y") + 16};
    GetWindowThreadProcessId(WindowFromPoint(top), &hit);
    return hit == pid && width == ReadControl(search, L"DesktopGlass.StartMaterial.Width");
}

namespace {
struct AppearanceKeys { const wchar_t *transparency, *refraction, *blur, *body, *material, *text, *tint; };
#define DG_KEYS(prefix) AppearanceKeys{ L"DesktopGlass.StartMaterial." prefix L"Transparency", \
    L"DesktopGlass.StartMaterial." prefix L"Refraction", L"DesktopGlass.StartMaterial." prefix L"Blur", \
    L"DesktopGlass.StartMaterial." prefix L"BodyOpacity", L"DesktopGlass.StartMaterial." prefix L"Material", \
    L"DesktopGlass.StartMaterial." prefix L"TextTone", L"DesktopGlass.StartMaterial." prefix L"Tint" }
constexpr auto panelKeys = DG_KEYS(L"Panel"), popupKeys = DG_KEYS(L"Popup");
constexpr auto jumpKeys = DG_KEYS(L"Jump"), imeKeys = DG_KEYS(L"Ime"), pickerKeys = DG_KEYS(L"Picker");
#undef DG_KEYS

popup_glass::Appearance ReadProfile(HWND relay, AppearanceKeys const& keys, int rimOwner = 0)
{
    const auto transparency = ReadControl(relay, keys.transparency);
    const auto refraction = ReadControl(relay, keys.refraction);
    const auto blur = ReadControl(relay, keys.blur);
    const auto body = ReadControl(relay, keys.body);
    const auto material = ReadControl(relay, keys.material);
    const auto text = ReadControl(relay, keys.text);
    const auto tint = ReadControl(relay, keys.tint);
    return {1.f - std::clamp(transparency - 1, 0, 100) / 100.f,
        std::clamp(refraction - 1, 0, 100) / 100.f, std::clamp(blur - 1, 0, 30),
        body ? std::clamp(body - 1, 0, 100) : 0, std::clamp(material - 1, 0, 4), text, static_cast<unsigned int>(tint),
        rimOwner == 1, rimOwner == 2};
}

}

popup_glass::Appearance ReadPopupAppearance(HWND relay, bool popup)
{
    return ReadProfile(relay, popup ? popupKeys : panelKeys,
        popup ? 0 : ReadControl(relay, L"DesktopGlass.StartMaterial.GpuRim"));
}

popup_glass::Appearance ReadMenuAppearance(HWND relay, MenuGroup group)
{
    const auto& keys = group == MenuGroup::Jump ? jumpKeys : group == MenuGroup::Ime ? imeKeys : pickerKeys;
    return ReadProfile(relay, ReadControl(relay, keys.material) ? keys : popupKeys);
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
