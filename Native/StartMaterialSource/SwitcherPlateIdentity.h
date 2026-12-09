#pragma once
#include <string_view>

namespace popup_glass {
inline constexpr std::wstring_view SwitcherPickerClass = L"Shell_InputSwitchTopLevelWindow";
inline constexpr std::wstring_view SwitcherControlType =
    L"WindowsInternal.ComposableShell.Experiences.TextInput.Common.InputSwitcher";

constexpr bool KeepImeDuringClose(unsigned long long missingMs) noexcept { return missingMs < 180; }

constexpr bool PickerTreeRetryPending(bool sessionActive, bool alreadyPrimed,
    bool glassBound, unsigned attempts, unsigned long long now, unsigned long long deadline) noexcept
{
    return sessionActive && !alreadyPrimed && !glassBound && attempts < 48 && now < deadline;
}

constexpr bool IsConfirmedPickerOpeningAcrylic(bool localIsEffective, unsigned argb) noexcept
{
    return localIsEffective && argb == 0xfff3f3f3u;
}

constexpr bool PickerOpeningGuardPending(unsigned attempts, unsigned long long now,
    unsigned long long until) noexcept
{
    return attempts < 3 && now < until;
}

constexpr bool KeepSwitcherGlassWhileClosing(bool ownsGlass, unsigned long long missingMs) noexcept
{
    return ownsGlass && missingMs < 240;
}

constexpr bool ConfirmedSwitcherNativeStroke(unsigned argb, double tl, double tr, double br, double bl,
    double left, double top, double right, double bottom) noexcept
{
    return argb == 0x66757575u && tl == 8. && tr == 8. && br == 8. && bl == 8. &&
        left == 1. && top == 1. && right == 1. && bottom == 1.;
}

constexpr bool SwitcherPlateCandidate(std::wstring_view name, bool acrylic, double width, double height,
    double hostWidth, double hostHeight) noexcept
{
    return name.empty() && acrylic && width >= 64 && height >= 48 &&
        width >= .75 * hostWidth && width <= hostWidth &&
        height >= .70 * hostHeight && height <= hostHeight;
}

// The measured inner panel is nearly full width and occupies the list portion,
// not the footer or any per-row selection visual.
constexpr bool SwitcherListBacking(std::wstring_view name, unsigned argb,
    double width, double height, double plateWidth, double plateHeight) noexcept
{
    return name == L"OverlayPanel" && argb == 0x40ffffffu &&
        plateWidth >= 64. && plateHeight >= 48. &&
        width >= .94 * plateWidth && width <= plateWidth + 2. &&
        height >= .69 * plateHeight && height <= .83 * plateHeight;
}

// Scope is supplied by the resolved picker and its unique direct child.
constexpr bool SwitcherUnarrangedListBacking(std::wstring_view name, unsigned argb, bool exactLocalBrush,
    double width, double height, double plateWidth, double plateHeight) noexcept
{
    if (name != L"OverlayPanel" || argb != 0x40ffffffu || !exactLocalBrush ||
        !(width >= 0. && height >= 0. && plateWidth >= 0. && plateHeight >= 0.) ||
        (width > 0. && height > 0. && plateWidth > 0. && plateHeight > 0.)) return false;
    // Already known dimensions must not contradict the confirmed footprint.
    return (width == 0. || plateWidth == 0. || (width >= .94 * plateWidth && width <= plateWidth + 2.)) &&
        (height == 0. || plateHeight == 0. || (height >= .69 * plateHeight && height <= .83 * plateHeight));
}

constexpr bool SwitcherListRow(bool selectionControl, double width, double height,
    double listWidth, double listHeight) noexcept
{
    return selectionControl && listWidth >= 64. && listHeight >= 48. &&
        width >= .75 * listWidth && width <= listWidth + 2. &&
        height >= 22. && height <= .60 * listHeight;
}
constexpr bool SwitcherPlateFits(double x, double y, double width, double height,
    double clientWidth, double clientHeight) noexcept
{
    constexpr double slop = 2.;
    return x >= -slop && y >= -slop && width >= 32. && height >= 24. &&
        x + width <= clientWidth + slop && y + height <= clientHeight + slop;
}
}
