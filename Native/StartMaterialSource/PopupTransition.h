#pragma once

#include <string_view>
#include "PopupPlacement.h"

namespace popup_glass {

constexpr bool MovingPlate(std::wstring_view name) noexcept
{
    return name == L"CalendarCenterGrid" || name == L"NotificationCenterGrid" ||
        name == L"ControlCenterRegion";
}

// Do not reacquire a dismissed Jump List on every poll just because the host
// kept its XAML root loaded. An input switcher only occludes a live menu.
struct JumpVisibility
{
    bool suspended{};
    constexpr bool CanResume(Placement placement) noexcept
    {
        if (placement == Placement::Visible) suspended = false;
        return !suspended;
    }
};

// A shared traversal budget, not a template-specific menu length.
inline constexpr unsigned MenuScanLimit = 64;

constexpr unsigned StartMove(std::wstring_view text) noexcept
{
    if (text == L"移到前面" || text == L"Move to front") return 1;
    if (text == L"左移" || text == L"Move left") return 2;
    if (text == L"右移" || text == L"Move right") return 4;
    return 0;
}

constexpr bool FolderRemoval(std::wstring_view text) noexcept
{
    return text == L"从应用文件夹中删除" || text == L"从应用文件夹中移除" ||
        text == L"從應用程式資料夾移除" || text == L"Remove from app folder" || text == L"Remove from folder";
}

// Only combine folder evidence within the same Start presenter. A move
// command or a file location command by itself cannot establish ownership.
constexpr unsigned StartAppCommand(std::wstring_view label) noexcept
{
    if (label == L"从开始屏幕取消固定" || label == L"从开始菜单取消固定" ||
        label == L"从“开始”取消固定" || label == L"固定到“开始”" || label == L"Unpin from Start" || label == L"Pin to Start" ||
        label == L"从“开始”屏幕取消固定" || label == L"从“开始”菜单取消固定" ||
        label == L"固定到“开始”屏幕" ||
        label == L"固定到“开始”菜单" || label == L"從 [開始] 取消釘選" ||
        label == L"釘選到 [開始]") return 1;
    if (label == L"Pin to taskbar" || label == L"Unpin from taskbar" ||
        label == L"固定到任务栏" || label == L"从任务栏取消固定" ||
        label == L"釘選到工作列" || label == L"從工作列取消釘選") return 2;
    if (label == L"Uninstall" || label == L"Run as administrator" || label == L"App settings" ||
        label == L"卸载" || label == L"以管理员身份运行" || label == L"应用设置" ||
        label == L"解除安裝" || label == L"以系統管理員身分執行" || label == L"應用程式設定") return 4;
    return 0;
}

constexpr bool StartAppMenu(unsigned commands) noexcept
{
    return (commands & 3) == 3 || ((commands & 3) && (commands & 4));
}

struct StartMenuEvidence
{
    unsigned direct{}, nested{};
    bool folderRemoval{}, move{}, fileLocation{};

    void Add(std::wstring_view text) noexcept
    {
        direct |= StartAppCommand(text);
        folderRemoval |= FolderRemoval(text);
        move |= StartMove(text) != 0;
        fileLocation |= text == L"打开文件位置" || text == L"Open file location" || text == L"開啟檔案位置";
    }

    bool IsApp() const noexcept
    {
        return StartAppMenu(direct | nested) || (folderRemoval && (move || (direct & 1))) ||
            (fileLocation && (direct & 3));
    }
};

// The Start backdrop already supplies some of the requested diffusion.
// Blend only the additional layer, retaining foreground blur even at equal
// settings. Never weaken an explicit tint, body fill or standalone popup.
constexpr float PowerLayerOpacity(int parent, int menu, bool covered, unsigned tint, int fill) noexcept
{
    if (!covered || parent <= 0 || menu <= 0 || tint || fill) return 1.f;
    const float fraction = parent >= menu ? 1.f : float(parent) / menu;
    return 1.f / (1.f + fraction * fraction);
}

}
