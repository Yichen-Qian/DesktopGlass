#include <windows.h>
#undef GetCurrentTime
#include <dwmapi.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Controls.Primitives.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include "PopupGlass.h"
#include "PopupTextTone.h"
#include "ShellHost.h"
#include "GlassOptics.h"
#include "BackdropBlur.h"
#include "StartGlint.h"
#include <winrt/Windows.UI.Xaml.Media.Animation.h>
#include <winrt/Windows.UI.Xaml.Shapes.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <memory>
#include <vector>

namespace xaml = winrt::Windows::UI::Xaml;
namespace panes = xaml::Controls;
namespace media = xaml::Media;
namespace animation = media::Animation;
namespace primitives = panes::Primitives;

namespace popup_glass {
namespace {
enum class Part { None, Plate, Nested, Menu, JumpText, DetailPlate };
enum class Placement { Missing, OccludedByInput, Visible };
thread_local std::vector<winrt::weak_ref<xaml::FrameworkElement>> jumpTextRoots;
thread_local long lastBackdropSequence = 0;

Part Locate(Host host, std::wstring_view name, std::wstring_view type)
{
    if (host != Host::SystemPanels)
        return type.ends_with(L".MenuFlyoutPresenter") || type.ends_with(L".FlyoutPresenter") ? Part::Menu : Part::None;
    if (name == L"JumpListGrid" || type == L"JumpViewUI.JumpListListViewItem" ||
        type == L"JumpViewUI.SystemItemListViewItem" || type == L"JumpViewUI.JumpListCategoryHeaderControl") return Part::JumpText;
    if (name == L"JumpListRestyledAcrylic" || name == L"ControlCenterRegion" || name == L"MediaTransportControlsRegion" ||
        name == L"NotificationCenterGrid" || name == L"CalendarCenterGrid") return Part::Plate;
    if (name == L"CalendarHeaderMinimizedOverlay" || name == L"CalendarControlScrollViewer" || name == L"FocusGrid" ||
        name == L"MediaTransportControlsRoot" || type.ends_with(L".Border")) return Part::Nested;
    return Part::None;
}

bool TaskbarSettingsEntry(panes::MenuFlyoutItem const& item)
{
    if (!item) return false;
    const auto label = item.Text();
    return label == L"Taskbar settings" || label == L"Taskbar Settings" ||
        label == L"任务栏设置" || label == L"工作列設定";
}

bool EmptyTaskbarMenu(xaml::FrameworkElement const& item)
{
    // The model can exist before the presenter is measured or has an HWND.
    const auto presenter = item.try_as<panes::MenuFlyoutPresenter>();
    if (!presenter) return false;
    const auto entries = presenter.Items();
    if (entries.Size() > 12) return false;
    for (auto const& entry : entries)
        if (TaskbarSettingsEntry(entry.try_as<panes::MenuFlyoutItem>())) return true;
    return false;
}

bool NativeMenu(xaml::DependencyObject const& node, unsigned depth = 0)
{
    if (depth > 12) return false;
    if (auto item = node.try_as<panes::MenuFlyoutItem>())
    {
        const auto label = item.Text();
        std::wstring_view text(label);
        if (text == L"关机" || text == L"Shut down" || text.starts_with(L"任务栏设置") ||
            text.starts_with(L"Taskbar settings")) return true;
    }
    if (auto submenu = node.try_as<panes::MenuFlyoutSubItem>())
    {
        const auto label = submenu.Text();
        if (label == L"关机或注销" || label == L"Shut down or sign out") return true;
    }
    for (int i = 0, count = media::VisualTreeHelper::GetChildrenCount(node); i < count; ++i)
        if (NativeMenu(media::VisualTreeHelper::GetChild(node, i), depth + 1)) return true;
    return false;
}

bool HasInputMenuOverlay(DWORD menuThread)
{
    HWND window = nullptr;
    while ((window = FindWindowExW(nullptr, window, L"Shell_InputSwitchDismissOverlay", nullptr)))
    {
        DWORD owner = 0;
        const auto thread = GetWindowThreadProcessId(window, &owner);
        if (thread == menuThread && owner == GetCurrentProcessId() && IsWindowVisible(window)) return true;
    }
    return false;
}

bool InputSwitcherOwnsHit(HWND window)
{
    wchar_t name[64]{};
    if (!GetClassNameW(window, name, ARRAYSIZE(name))) return false;
    const std::wstring_view type(name);
    if (type != L"Shell_InputSwitchDismissOverlay" && type != L"Shell_InputSwitchTopLevelWindow") return false;
    DWORD owner = 0, explorer = 0;
    GetWindowThreadProcessId(window, &owner);
    GetWindowThreadProcessId(FindWindowW(L"Shell_TrayWnd", nullptr), &explorer);
    return owner && owner == explorer;
}

bool AdjacentToTaskbar(RECT const& popup, DWORD thread, float scale)
{
    constexpr wchar_t const* classes[]{L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"};
    for (auto name : classes)
    {
        HWND window = nullptr;
        while ((window = FindWindowExW(nullptr, window, name, nullptr)))
        {
            RECT bar{};
            if (GetWindowThreadProcessId(window, nullptr) != thread || !IsWindowVisible(window) ||
                !GetWindowRect(window, &bar)) continue;
            const auto margin = static_cast<LONG>(std::lround(32.f * scale));
            if (bar.right - bar.left >= bar.bottom - bar.top)
            {
                if (popup.left < bar.right && popup.right > bar.left &&
                    std::min(std::abs(popup.bottom - bar.top), std::abs(popup.top - bar.bottom)) <= margin) return true;
            }
            else if (popup.top < bar.bottom && popup.bottom > bar.top &&
                std::min(std::abs(popup.right - bar.left), std::abs(popup.left - bar.right)) <= margin) return true;
        }
    }
    return false;
}

bool WindowedMenuBounds(xaml::FrameworkElement const& item, RECT& bounds, float& scale)
{
    const auto root = item.XamlRoot();
    if (!root) return false;
    scale = static_cast<float>(root.RasterizationScale());
    const auto width = static_cast<LONG>(std::lround(item.ActualWidth() * scale));
    const auto height = static_cast<LONG>(std::lround(item.ActualHeight() * scale));
    if (width < 32 || height < 24) return false;
    HWND next = nullptr;
    LONG best = LONG_MAX;
    while ((next = FindWindowExW(nullptr, next, L"Xaml_WindowedPopupClass", nullptr)))
    {
        DWORD cloaked = 0;
        RECT outer{};
        DWORD owner = 0;
        const auto thread = GetWindowThreadProcessId(next, &owner);
        if (!thread || owner != GetCurrentProcessId() || !IsWindowVisible(next) ||
            !GetWindowRect(next, &outer) ||
            (SUCCEEDED(DwmGetWindowAttribute(next, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) ||
            !AdjacentToTaskbar(outer, thread, scale)) continue;
        const auto x = outer.right - outer.left - width;
        const auto y = outer.bottom - outer.top - height;
        // Windowed XAML menus include a shadow gutter on all four sides.
        if (x < -2 || y < -2 || x > 40 * scale || y > 40 * scale) continue;
        const POINT center{(outer.left + outer.right) / 2, (outer.top + outer.bottom) / 2};
        if (GetAncestor(WindowFromPoint(center), GA_ROOT) != next || HasInputMenuOverlay(thread)) continue;
        const auto score = std::abs(x - y);
        if (score >= best) continue;
        best = score;
        bounds = {outer.left + x / 2, outer.top + y / 2, outer.left + x / 2 + width, outer.top + y / 2 + height};
    }
    return best != LONG_MAX;
}

Placement ScreenBounds(xaml::FrameworkElement const& item, RECT& bounds, float& scale, bool windowedMenu)
{
    if (windowedMenu) return WindowedMenuBounds(item, bounds, scale) ? Placement::Visible : Placement::Missing;
    const auto root = item.XamlRoot();
    if (!root || !root.Content() || !root.IsHostVisible()) return Placement::Missing;
    scale = static_cast<float>(root.RasterizationScale());
    const auto size = root.Size();
    const auto area = item.TransformToVisual(root.Content()).TransformBounds({0,0,
        static_cast<float>(item.ActualWidth()), static_cast<float>(item.ActualHeight())});
    if (!std::isfinite(area.X + area.Y + area.Width + area.Height) || area.Width < 32 || area.Height < 24)
        return Placement::Missing;
    const auto name = item.Name();
    const bool quickSettings = name == L"ControlCenterRegion" || name == L"MediaTransportControlsRegion";
    auto placement = Placement::Missing;
    HWND next = nullptr;
    while ((next = FindWindowExW(nullptr, next, nullptr, nullptr)))
    {
        DWORD owner = 0, cloaked = 0;
        RECT window{};
        GetWindowThreadProcessId(next, &owner);
        if (owner != GetCurrentProcessId() || !IsWindowVisible(next) || !GetWindowRect(next, &window) ||
            (SUCCEEDED(DwmGetWindowAttribute(next, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked)) continue;
        if (std::abs(window.right - window.left - size.Width * scale) > 5 * scale ||
            std::abs(window.bottom - window.top - size.Height * scale) > 5 * scale) continue;
        bounds = {window.left + std::lround(area.X * scale), window.top + std::lround(area.Y * scale),
            window.left + std::lround((area.X + area.Width) * scale), window.top + std::lround((area.Y + area.Height) * scale)};
        POINT center{(bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2};
        DWORD visibleOwner = 0;
        const auto hit = WindowFromPoint(center);
        GetWindowThreadProcessId(hit, &visibleOwner);
        if (visibleOwner == owner) return Placement::Visible;
        if (quickSettings && InputSwitcherOwnsHit(GetAncestor(hit, GA_ROOT)))
            placement = Placement::OccludedByInput;
    }
    return placement;
}

xaml::FrameworkElement TextRoot(xaml::FrameworkElement const& background, bool jumpList)
{
    if (!jumpList) return background;
    xaml::FrameworkElement fallback{nullptr};
    auto parent = media::VisualTreeHelper::GetParent(background);
    for (int depth = 0; parent && depth < 6; ++depth)
    {
        if (auto node = parent.try_as<xaml::FrameworkElement>())
        {
            if (node.Name() == L"JumpListGrid") return node;
            if (node.ActualWidth() <= background.ActualWidth() + 40 && node.ActualHeight() <= background.ActualHeight() + 40 &&
                media::VisualTreeHelper::GetChildrenCount(node) > 1) fallback = node;
        }
        parent = media::VisualTreeHelper::GetParent(parent);
    }
    return fallback;
}

enum class ForegroundGroup { Panel, Accent, Light, Dark };

ForegroundGroup LocalForeground(xaml::FrameworkElement const& item, float backdrop, bool neutralTiles)
{
    media::Brush background{nullptr};
    if (auto border = item.try_as<panes::Border>()) background = border.Background();
    else if (auto panel = item.try_as<panes::Panel>()) background = panel.Background();
    else if (auto presenter = item.try_as<panes::ContentPresenter>()) background = presenter.Background();
    else if (auto control = item.try_as<panes::Control>()) background = control.Background();
    const auto brush = background.try_as<media::SolidColorBrush>();
    if (!brush) return ForegroundGroup::Panel;
    const auto color = brush.Color();
    const auto alpha = color.A * brush.Opacity() / 255.0;
    if (alpha < .58) return ForegroundGroup::Panel;
    if (std::max({color.R, color.G, color.B}) - std::min({color.R, color.G, color.B}) >= 36)
        return ForegroundGroup::Accent;
    if (!neutralTiles) return ForegroundGroup::Panel;
    const auto fill = (.2126f * color.R + .7152f * color.G + .0722f * color.B) / 255.f;
    return std::lerp(backdrop, fill, static_cast<float>(alpha)) < .50f ?
        ForegroundGroup::Light : ForegroundGroup::Dark;
}

struct TextColor
{
    winrt::weak_ref<xaml::FrameworkElement> element;
    xaml::DependencyProperty property{nullptr};
    winrt::Windows::Foundation::IInspectable original{nullptr};
    media::SolidColorBrush applied{nullptr};

    void Restore() const
    {
        if (auto node = element.get(); applied && node && node.ReadLocalValue(property) == applied)
        {
            if (original == xaml::DependencyProperty::UnsetValue()) node.ClearValue(property);
            else node.SetValue(property, original);
        }
    }
};

struct ChromeOverride
{
    xaml::DependencyProperty property{nullptr};
    winrt::Windows::Foundation::IInspectable original{nullptr}, applied{nullptr};
    bool owned = false;

    void Set(xaml::FrameworkElement const& item)
    {
        if (item.GetValue(property) == applied || (owned && item.ReadLocalValue(property) == applied)) return;
        original = item.ReadLocalValue(property);
        item.SetValue(property, applied);
        owned = true;
    }

    void Restore(xaml::FrameworkElement const& item) const
    {
        if (!owned || item.ReadLocalValue(property) != applied) return;
        if (original == xaml::DependencyProperty::UnsetValue()) item.ClearValue(property);
        else item.SetValue(property, original);
    }
};

bool NeutralBrush(winrt::Windows::Foundation::IInspectable const& value)
{
    if (auto solid = value.try_as<media::SolidColorBrush>())
    {
        const auto color = solid.Color();
        return color.A != 0 && solid.Opacity() > .05 &&
            std::max({color.R, color.G, color.B}) - std::min({color.R, color.G, color.B}) < 32;
    }
    return false;
}

bool SelectionBackground(winrt::hstring const& pathValue)
{
    const std::wstring_view path(pathValue);
    return path == L"Background" || path.ends_with(L".Background)") || path.ends_with(L".Background") ||
        path == L"Fill" || path.ends_with(L".Fill)") || path.ends_with(L".Fill");
}

struct SelectionChrome
{
    winrt::weak_ref<xaml::FrameworkElement> element;
    ChromeOverride paint;
};

struct SelectionKey
{
    winrt::weak_ref<animation::ObjectKeyFrame> frame;
    winrt::Windows::Foundation::IInspectable original;
};

struct SelectionSetter
{
    winrt::weak_ref<xaml::Setter> setter;
    winrt::Windows::Foundation::IInspectable original;
};

bool UsesNativeQuickActionFill(xaml::DependencyObject const& node)
{
    if (auto toggle = node.try_as<primitives::ToggleButton>())
        if (auto state = toggle.IsChecked(); state && state.Value()) return true;

    // Cast presents the connection as an action with a flyout, without a checked toggle.
    // Its template supplies the connected and disconnected colors.
    return node.try_as<primitives::ButtonBase>() &&
        xaml::Automation::AutomationProperties::GetAutomationId(node) == L"Microsoft.QuickAction.Cast";
}

bool HasNativeQuickActionFill(xaml::DependencyObject const& node, unsigned depth = 0)
{
    if (depth > 8) return false;
    if (UsesNativeQuickActionFill(node)) return true;
    for (int i = 0, count = media::VisualTreeHelper::GetChildrenCount(node); i < count; ++i)
        if (HasNativeQuickActionFill(media::VisualTreeHelper::GetChild(node, i), depth + 1)) return true;
    return false;
}

struct SelectionEffects
{
    std::vector<glass_optics::Glint> items;
    std::vector<SelectionChrome> chrome;
    std::vector<SelectionKey> frames;
    std::vector<SelectionSetter> setters;
    media::SolidColorBrush clear{{0, 0, 0, 0}};
    ULONGLONG nextScan = 0;

    void Clear(xaml::FrameworkElement const& element, xaml::DependencyProperty const& property, bool neutralOnly = true)
    {
        if (neutralOnly && !NeutralBrush(element.GetValue(property))) return;
        auto found = std::find_if(chrome.begin(), chrome.end(), [&](auto const& entry) {
            return entry.paint.property == property && entry.element.get() == element;
        });
        if (found == chrome.end())
        {
            chrome.push_back({winrt::make_weak(element), {property, nullptr, clear}});
            found = std::prev(chrome.end());
        }
        found->paint.Set(element);
    }

    void ClearAnimation(animation::Timeline const& timeline)
    {
        if (auto storyboard = timeline.try_as<animation::Storyboard>())
        {
            for (auto const& child : storyboard.Children()) ClearAnimation(child);
            return;
        }
        auto keyed = timeline.try_as<animation::ObjectAnimationUsingKeyFrames>();
        if (!keyed || !SelectionBackground(animation::Storyboard::GetTargetProperty(keyed))) return;
        for (auto const& frame : keyed.KeyFrames())
        {
            const auto original = frame.Value();
            if (!NeutralBrush(original)) continue;
            try {
                auto found = std::find_if(frames.begin(), frames.end(), [&](auto const& entry) { return entry.frame.get() == frame; });
                frame.Value(clear);
                if (found == frames.end()) frames.push_back({winrt::make_weak(frame), original});
                else found->original = original;
            } catch (...) {}
        }
    }

    void ClearStates(xaml::FrameworkElement const& element)
    {
        for (auto const& group : xaml::VisualStateManager::GetVisualStateGroups(element))
        {
            for (auto const& state : group.States())
            {
                if (auto storyboard = state.Storyboard()) ClearAnimation(storyboard);
                for (auto const& change : state.Setters())
                {
                    auto setter = change.try_as<xaml::Setter>();
                    if (!setter || !setter.Target() || !setter.Target().Path() ||
                        !SelectionBackground(setter.Target().Path().Path())) continue;
                    const auto original = setter.Value();
                    if (!NeutralBrush(original)) continue;
                    try {
                        auto found = std::find_if(setters.begin(), setters.end(), [&](auto const& entry) { return entry.setter.get() == setter; });
                        setter.Value(clear);
                        if (found == setters.end()) setters.push_back({winrt::make_weak(setter), original});
                        else found->original = original;
                    } catch (...) {}
                }
            }
            for (auto const& transition : group.Transitions())
                if (auto storyboard = transition.Storyboard()) ClearAnimation(storyboard);
        }
    }

    void RestoreFills(xaml::FrameworkElement const& element)
    {
        std::erase_if(chrome, [&](auto const& entry) {
            if (entry.element.get() != element) return false;
            entry.paint.Restore(element);
            return true;
        });
    }

    void Bind(xaml::FrameworkElement const& root, bool jumpList, bool quickSettings)
    {
        std::erase_if(chrome, [](auto const& entry) { return !entry.element.get(); });
        std::erase_if(frames, [](auto const& entry) { return !entry.frame.get(); });
        std::erase_if(setters, [](auto const& entry) { return !entry.setter.get(); });
        std::erase_if(items, [&](auto& entry) {
            if (auto element = entry.element.get(); element && element.IsLoaded() && root.XamlRoot() == element.XamlRoot())
                return false;
            entry.Detach();
            return true;
        });
        unsigned visited = 0;
        const auto visit = [&](auto&& self, xaml::DependencyObject const& node, unsigned depth,
            xaml::FrameworkElement target, bool quickTile, bool activeTile) -> void {
            if (depth > 30 || ++visited > 2400) return;
            if (auto element = node.try_as<xaml::FrameworkElement>())
            {
                const auto type = winrt::get_class_name(element);
                const auto name = element.Name();
                if (quickSettings && !quickTile && element.try_as<panes::GridViewItem>())
                {
                    quickTile = true;
                    activeTile = HasNativeQuickActionFill(element);
                }
                if (quickSettings && !activeTile) activeTile = UsesNativeQuickActionFill(element);
                if (activeTile) RestoreFills(element);

                const bool row = element.try_as<panes::ListViewItem>() ||
                    type == L"JumpViewUI.JumpListListViewItem" || type == L"JumpViewUI.SystemItemListViewItem";
                const bool button = element.try_as<primitives::ButtonBase>() ||
                    element.try_as<panes::MenuFlyoutItemBase>() || element.try_as<panes::CalendarViewDayItem>();
                if (row || button)
                {
                    target = element;
                    if (std::none_of(items.begin(), items.end(), [&](auto const& entry) { return entry.element.get() == target; }))
                        items.push_back({winrt::make_weak(target), glass_optics::GlintShape::Button, {}});
                    if (!activeTile && element.try_as<panes::Control>() && !element.try_as<panes::CalendarViewDayItem>())
                        Clear(element, panes::Control::BackgroundProperty());
                }
                if (element.try_as<panes::CalendarView>())
                {
                    Clear(element, panes::CalendarView::CalendarItemBackgroundProperty());
                    Clear(element, panes::CalendarView::HoverBorderBrushProperty(), false);
                    Clear(element, panes::CalendarView::PressedBorderBrushProperty(), false);
                    Clear(element, panes::CalendarView::SelectedHoverBorderBrushProperty(), false);
                    Clear(element, panes::CalendarView::SelectedPressedBorderBrushProperty(), false);
                }
                if (target && !activeTile)
                {
                    if (element.try_as<primitives::ListViewItemPresenter>())
                    {
                        auto item = std::find_if(items.begin(), items.end(), [&](auto const& entry) { return entry.element.get() == target; });
                        if (item != items.end()) item->background = winrt::make_weak(element);
                        Clear(element, primitives::ListViewItemPresenter::PointerOverBackgroundProperty(), false);
                        Clear(element, primitives::ListViewItemPresenter::PressedBackgroundProperty(), false);
                        Clear(element, primitives::ListViewItemPresenter::SelectedBackgroundProperty());
                        Clear(element, primitives::ListViewItemPresenter::SelectedPointerOverBackgroundProperty());
                        Clear(element, primitives::ListViewItemPresenter::SelectedPressedBackgroundProperty());
                    }
                    else if (element != target)
                    {
                        const bool fillPart = name == L"Background" || name == L"BackgroundBorder" || name == L"BorderBackground" ||
                            name == L"Border" || name == L"BorderElement" || name == L"PointerOverBackground" ||
                            name == L"HoverBackground" || name == L"RootGrid" || name == L"LayoutRoot" ||
                            name == L"Root" || name == L"ButtonBackground" || name == L"ContentPresenter";
                        if (element.try_as<panes::ContentPresenter>())
                            Clear(element, panes::ContentPresenter::BackgroundProperty());
                        else if (fillPart && element.try_as<panes::Border>())
                            Clear(element, panes::Border::BackgroundProperty());
                        else if (fillPart && element.try_as<panes::Panel>())
                            Clear(element, panes::Panel::BackgroundProperty());
                        else if (fillPart && element.try_as<xaml::Shapes::Rectangle>())
                            Clear(element, xaml::Shapes::Shape::FillProperty());
                    }
                    // Quick tiles reuse their templates when a toggle becomes checked.
                    // Keep those state setters intact so the system can reapply its accent.
                    if (!quickTile && !quickSettings) ClearStates(element);
                }
            }
            for (int i = 0, count = media::VisualTreeHelper::GetChildrenCount(node); i < count; ++i)
                self(self, media::VisualTreeHelper::GetChild(node, i), depth + 1, target, quickTile, activeTile);
        };
        visit(visit, root, 0, nullptr, false, false);
        if (jumpList)
            for (auto const& entry : jumpTextRoots)
                if (auto row = entry.get(); row && row != root && row.IsLoaded() && row.XamlRoot() == root.XamlRoot())
                    visit(visit, row, 0, nullptr, false, false);
    }

    void Paint(xaml::FrameworkElement const& root, xaml::FrameworkElement const& panel, RECT const& bounds, float scale,
        POINT mouse, ULONGLONG now, bool lightSurface, bool jumpList, bool quickSettings)
    {
        if (now >= nextScan)
        {
            nextScan = now + (quickSettings ? 100 : 160);
            Bind(root, jumpList, quickSettings);
        }
        const winrt::Windows::Foundation::Numerics::float2 pointer{
            (mouse.x - bounds.left) / scale, (mouse.y - bounds.top) / scale};
        for (auto& item : items)
        {
            try {
                const auto element = item.element.get();
                if (!element) { item.Detach(); continue; }
                const auto control = element.try_as<panes::Control>();
                if (control && !control.IsEnabled()) { item.Hide(); continue; }
                const auto row = element.try_as<panes::ListViewItem>();
                const auto selected = (row && row.IsSelected()) || (control && control.FocusState() == xaml::FocusState::Keyboard);
                item.Paint(panel, pointer, selected, lightSurface);
            } catch (...) { item.Hide(); }
        }
    }

    void Reset()
    {
        for (auto& item : items) item.Detach();
        for (auto const& entry : chrome) try {
            if (auto element = entry.element.get()) entry.paint.Restore(element);
        } catch (...) {}
        for (auto const& entry : frames) try {
            if (auto frame = entry.frame.get(); frame && frame.Value() == clear) frame.Value(entry.original);
        } catch (...) {}
        for (auto const& entry : setters) try {
            if (auto setter = entry.setter.get(); setter && setter.Value() == clear) setter.Value(entry.original);
        } catch (...) {}
        items.clear();
        chrome.clear();
        frames.clear();
        setters.clear();
        nextScan = 0;
    }
};

struct Style
{
    Part part;
    bool usePopupAppearance;
    winrt::weak_ref<xaml::FrameworkElement> element;
    xaml::DependencyProperty property{nullptr};
    winrt::Windows::Foundation::IInspectable old{nullptr};
    media::Brush latest{nullptr};
    std::vector<ChromeOverride> chrome;
    std::unique_ptr<SelectionEffects> selection;
    bool taskbarMenu = false, windowedMenu = false;
    RECT openingBounds{};
    ULONGLONG firstSampleAfter = 0;
    ULONGLONG nextChromePass = 0;
    ULONGLONG nextOpeningBind = 0;
    ULONGLONG openingBindDeadline = 0;
    std::unique_ptr<glass_optics::Frame> optics;
    std::unique_ptr<glass_optics::SurfaceBlur> frost;
    glass_optics::Backdrop backdrop;
    ULONGLONG nextCapture = 0;
    xaml::ElementTheme originalTheme = xaml::ElementTheme::Default;
    bool changedTheme = false;
    std::vector<TextColor> textColors;
    TextTone textTone;
    ULONGLONG nextTextPass = 0;
    ULONGLONG placementLostAt = 0;
    RECT toneBounds{};
    long sequenceAtOpening = 0;
    ULONGLONG revealDeadline = 0;
    bool openingClear = false;
    bool standbyClear = false;

    bool RecognizeMenu(xaml::FrameworkElement const& item)
    {
        RECT bounds{};
        float scale = 1.f;
        windowedMenu = taskbarMenu && WindowedMenuBounds(item, bounds, scale);
        return windowedMenu || NativeMenu(item);
    }

    // Part::Plate comes only from Locate's existing exact list. Reuse it
    // rather than maintaining a second list of eligible system backplates.
    bool KeepsClearWhileHidden() const noexcept { return part == Part::Plate; }

    void SetOpeningBrush(xaml::FrameworkElement const& item)
    {
        const auto fill = glass_optics::ClearHitFill;
        Set(item, media::SolidColorBrush({static_cast<uint8_t>(fill >> 24),
            static_cast<uint8_t>(fill >> 16), static_cast<uint8_t>(fill >> 8), static_cast<uint8_t>(fill)}));
    }

    void BeginClearOpening(ULONGLONG now)
    {
        standbyClear = false;
        openingClear = true;
        sequenceAtOpening = lastBackdropSequence;
        revealDeadline = now + 240;
        openingBindDeadline = revealDeadline;
    }

    void CoverOpening(xaml::FrameworkElement const& item, ULONGLONG now)
    {
        if (revealDeadline || latest) return;
        // Only the dedicated empty-taskbar command may establish identity
        // before its window is visible. Other menus keep the original gate.
        if (part != Part::Plate && part != Part::DetailPlate && (part != Part::Menu ||
            (!(taskbarMenu && EmptyTaskbarMenu(item)) && !RecognizeMenu(item)))) return;
        SetOpeningBrush(item);
        BeginClearOpening(now);
    }

    void PrepareOpening(ULONGLONG now)
    {
        if (part == Part::Nested || !openingBindDeadline || now >= openingBindDeadline ||
            now < nextOpeningBind || latest.try_as<media::ImageBrush>()) return;
        const auto item = element.get();
        if (!item) return;
        const bool jumpList = item.Name() == L"JumpListRestyledAcrylic";
        // Quick Settings owns its native tile fills, selection, and input states.
        if (part == Part::DetailPlate || item.Name() == L"ControlCenterRegion") return;
        const auto root = TextRoot(item, jumpList);
        if (!root) return;
        if (!selection) selection = std::make_unique<SelectionEffects>();
        selection->Bind(root, jumpList, false);
        selection->nextScan = now + 32;
        nextOpeningBind = now + 32;
    }

    void Set(xaml::FrameworkElement const& item, media::Brush const& brush)
    {
        if (!latest || item.ReadLocalValue(property) != latest) old = item.ReadLocalValue(property);
        latest = brush;
        item.SetValue(property, brush);
        openingClear = false;
    }

    void MatchPanelOutline(xaml::FrameworkElement const& item, ULONGLONG now)
    {
        if (now < nextChromePass) return;
        nextChromePass = now + 150;
        if (chrome.empty())
        {
            const auto suppress = [&](xaml::DependencyProperty const& property,
                winrt::Windows::Foundation::IInspectable const& value) {
                chrome.push_back({property, nullptr, value});
            };
            const auto transparent = media::SolidColorBrush({0,0,0,0});
            constexpr double radius = material_protocol::PanelRadius;
            const auto corners = winrt::box_value(xaml::CornerRadius{radius, radius, radius, radius});
            const auto outer = winrt::box_value(panes::BackgroundSizing::OuterBorderEdge);
            const bool plate = part != Part::Nested;
            if (item.try_as<panes::Grid>())
            {
                suppress(panes::Grid::BorderBrushProperty(), transparent);
                if (plate)
                {
                    suppress(panes::Grid::CornerRadiusProperty(), corners);
                    suppress(panes::Grid::BackgroundSizingProperty(), outer);
                }
            }
            else if (item.try_as<panes::Border>())
            {
                suppress(panes::Border::BorderBrushProperty(), transparent);
                if (plate)
                {
                    suppress(panes::Border::CornerRadiusProperty(), corners);
                    suppress(panes::Border::BackgroundSizingProperty(), outer);
                }
            }
            else if (plate && item.try_as<panes::Control>())
            {
                suppress(panes::Control::BorderBrushProperty(), transparent);
                suppress(panes::Control::CornerRadiusProperty(), corners);
            }
            suppress(xaml::UIElement::ShadowProperty(), nullptr);
        }
        for (auto& paint : chrome) try { paint.Set(item); } catch (...) {}
    }

    bool PaintText(xaml::FrameworkElement const& background, xaml::FrameworkElement const& root, ULONGLONG now,
        bool lightText, float brightness, bool jumpList)
    {
        if (now < nextTextPass) return !textColors.empty();
        nextTextPass = now + (textTone.InOpening(now) ? 0 : 110);
        constexpr winrt::Windows::UI::Color lightInk{255,250,251,253}, darkInk{255,18,24,34};
        const auto panelInk = lightText ? lightInk : darkInk;
        std::erase_if(textColors, [](auto const& style) { return !style.element.get(); });
        const auto apply = [&](xaml::FrameworkElement const& element, xaml::DependencyProperty const& property,
            winrt::Windows::UI::Color value, bool colored) {
            auto found = std::find_if(textColors.begin(), textColors.end(), [&](auto const& style) {
                return style.property == property && style.element.get() == element;
            });
            if (colored)
            {
                if (found != textColors.end()) { found->Restore(); textColors.erase(found); }
                return;
            }
            if (found == textColors.end())
            {
                textColors.push_back({winrt::make_weak(element), property});
                found = std::prev(textColors.end());
            }
            if (!found->applied || element.ReadLocalValue(property) != found->applied)
            {
                found->original = element.ReadLocalValue(property);
                found->applied = media::SolidColorBrush(value);
                element.SetValue(property, found->applied);
            }
            else if (found->applied.Color() != value) found->applied.Color(value);
        };
        const bool quickSettings = background.Name() == L"ControlCenterRegion";
        unsigned visited = 0;
        const auto visit = [&](auto&& self, xaml::DependencyObject const& node, int depth, ForegroundGroup group) -> void {
            if (depth > 30 || ++visited > 2400) return;
            if (auto element = node.try_as<xaml::FrameworkElement>())
            {
                if (depth > 0 && group != ForegroundGroup::Accent)
                {
                    const auto local = LocalForeground(element, brightness, quickSettings);
                    if (local != ForegroundGroup::Panel) group = local;
                }
                const bool colored = group == ForegroundGroup::Accent;
                const auto ink = group == ForegroundGroup::Light ? lightInk :
                    group == ForegroundGroup::Dark ? darkInk : panelInk;
                xaml::DependencyProperty property{nullptr};
                if (element.try_as<panes::TextBlock>()) property = panes::TextBlock::ForegroundProperty();
                else if (element.try_as<panes::RichTextBlock>()) property = panes::RichTextBlock::ForegroundProperty();
                else if (element.try_as<panes::ContentPresenter>()) property = panes::ContentPresenter::ForegroundProperty();
                else if (element.try_as<panes::MenuFlyoutItemBase>() ||
                    (jumpList && winrt::get_class_name(element).starts_with(L"JumpViewUI.") && element.try_as<panes::Control>()))
                    property = panes::Control::ForegroundProperty();
                else if (auto bitmap = element.try_as<panes::BitmapIcon>(); bitmap)
                {
                    if (bitmap.ShowAsMonochrome()) property = panes::IconElement::ForegroundProperty();
                }
                else if (element.try_as<panes::FontIcon>() || element.try_as<panes::SymbolIcon>() || element.try_as<panes::PathIcon>())
                    property = panes::IconElement::ForegroundProperty();
                if (property) apply(element, property, ink, colored);
                if (auto calendar = element.try_as<panes::CalendarView>(); calendar)
                {
                    auto muted = ink;
                    muted.A = 168;
                    apply(element, panes::CalendarView::CalendarItemForegroundProperty(), ink, colored);
                    apply(element, panes::CalendarView::OutOfScopeForegroundProperty(), muted, colored);
                    apply(element, panes::CalendarView::DisabledForegroundProperty(), muted, colored);
                }
            }
            for (int i = 0, count = media::VisualTreeHelper::GetChildrenCount(node); i < count; ++i)
                self(self, media::VisualTreeHelper::GetChild(node, i), depth + 1, group);
        };
        if (root) visit(visit, root, 0, ForegroundGroup::Panel);
        if (jumpList)
        {
            std::erase_if(jumpTextRoots, [](auto const& entry) { return !entry.get(); });
            for (auto const& entry : jumpTextRoots)
                if (auto row = entry.get(); row && row != root && row.IsLoaded() && row.XamlRoot() == background.XamlRoot())
                    visit(visit, row, 0, ForegroundGroup::Panel);
        }
        if (textColors.empty()) nextTextPass = 0;
        return !textColors.empty();
    }

    void Reset(xaml::FrameworkElement const& item)
    {
        revealDeadline = 0;
        if (latest && item.ReadLocalValue(property) == latest)
        {
            if (old == xaml::DependencyProperty::UnsetValue()) item.ClearValue(property);
            else item.SetValue(property, old);
        }
        frost.reset();
        if (selection) selection->Reset();
        windowedMenu = false;
        openingClear = false;
        standbyClear = false;
        openingBounds = {};
        firstSampleAfter = 0;
        nextCapture = 0;
        backdrop.pixels.clear();
        optics.reset();
        for (auto const& paint : chrome) try { paint.Restore(item); } catch (...) {}
        chrome.clear();
        nextChromePass = 0;
        nextOpeningBind = 0;
        openingBindDeadline = 0;
        if (changedTheme) item.RequestedTheme(originalTheme);
        changedTheme = false;
        for (auto const& text : textColors) try { text.Restore(); } catch (...) {}
        textColors.clear();
        textTone = {};
        toneBounds = {};
        nextTextPass = 0;
        placementLostAt = 0;
        latest = nullptr;
    }

    void Paint(bool enabled, Appearance const& appearance, glass_optics::Backdrop const* screen)
    {
        auto item = element.get();
        if (!item) return;
        const auto now = GetTickCount64();
        const bool nativeQuickSettings = part == Part::DetailPlate ||
            (part == Part::Plate && item.Name() == L"ControlCenterRegion");
        const bool earlyPanelBody = enabled && KeepsClearWhileHidden();
        const auto root = enabled && item.IsLoaded() ? item.XamlRoot() : xaml::XamlRoot{nullptr};
        const bool loaded = static_cast<bool>(root);
        const bool visible = loaded && root.IsHostVisible() &&
            (!earlyPanelBody || item.Visibility() == xaml::Visibility::Visible);
        if (earlyPanelBody && loaded && !visible)
        {
            // A warm reopen may reuse the same plate without a new Add callback.
            // Retire old optics while hidden, but leave a clear brush ready for
            // the next compositor frame. Disabled/unloaded paths restore it.
            if (!standbyClear)
            {
                Reset(item);
                SetOpeningBrush(item);
                standbyClear = true;
            }
            return;
        }
        if (!enabled || !visible)
        {
            if (enabled && !standbyClear && revealDeadline && now < revealDeadline && (!latest || openingClear)) return;
            Reset(item);
            return;
        }
        if (standbyClear) BeginClearOpening(now);
        if (part == Part::Menu && !latest && !(taskbarMenu && EmptyTaskbarMenu(item)) &&
            !RecognizeMenu(item)) return;
        CoverOpening(item, now);
        if (part == Part::Menu && taskbarMenu && openingClear && !windowedMenu && EmptyTaskbarMenu(item))
            RecognizeMenu(item); // Preserve the normal windowed bounds once layout is ready.
        PrepareOpening(now);
        if (part == Part::Nested)
        {
            MatchPanelOutline(item, now);
            if (!latest || item.GetValue(property) != latest)
                Set(item, media::SolidColorBrush({0,0,0,0}));
            return;
        }
        if (part == Part::Plate && !usePopupAppearance && !nativeQuickSettings)
        {
            if (appearance.textTone != 0)
            {
                if (!changedTheme) originalTheme = item.RequestedTheme();
                changedTheme = true;
                const auto theme = appearance.textTone == 1 ? xaml::ElementTheme::Dark : xaml::ElementTheme::Light;
                if (theme != item.RequestedTheme()) item.RequestedTheme(theme);
            }
            else if (changedTheme)
            {
                item.RequestedTheme(originalTheme);
                changedTheme = false;
            }
        }
        // Apply a forced tone to our own backdrop tint, never to the native controls.
        const auto dark = nativeQuickSettings && appearance.textTone != 0 ?
            appearance.textTone == 1 : item.ActualTheme() == xaml::ElementTheme::Dark;
        const auto tint = appearance.tint;
        const auto color = tint ? tint & 0xffffffu : usePopupAppearance ? (dark ? 0x152536u : 0xc0cdddu) :
            dark ? 0x23344au : 0xd9e8f5u;
        const auto bodyOpacity = appearance.bodyOpacity || usePopupAppearance ? appearance.bodyOpacity :
            appearance.material == 2 ? 72 : appearance.material == 1 ? 55 : 0;
        const auto alpha = static_cast<unsigned int>(std::lround(bodyOpacity * 2.55f));
        const auto body = alpha ? color | (alpha << 24) : glass_optics::ClearHitFill;
        const auto blur = appearance.blur;
        RECT bounds{};
        float scale = 1;
        const auto placement = ScreenBounds(item, bounds, scale, windowedMenu);
        if (placement != Placement::Visible)
        {
            if (selection) for (auto& entry : selection->items) entry.Hide();
            if (placement == Placement::OccludedByInput)
            {
                // The switcher temporarily owns the hit test. Keep the existing plate without sampling it.
                placementLostAt = 0;
                return;
            }
            if (!placementLostAt) placementLostAt = now;
            else if (now - placementLostAt >= 90 && (!revealDeadline || now >= revealDeadline)) Reset(item);
            return;
        }
        placementLostAt = 0;
        MatchPanelOutline(item, now);
        const bool opening = !latest.try_as<media::ImageBrush>();
        if (opening && !EqualRect(&openingBounds, &bounds))
        {
            openingBounds = bounds;
            // Wait for the native outline and the opening geometry to be committed before sampling the rim.
            firstSampleAfter = now + 34;
        }
        const bool rimCanSample = !opening || now >= firstSampleAfter;
        const bool hasScreen = screen && screen->Contains(bounds);
        const bool freshScreen = hasScreen && lastBackdropSequence != sequenceAtOpening;
        const bool preparingBody = !latest || openingClear;
        const bool waitsForScreen = shell_host::FlyoutHost() && preparingBody && appearance.textTone == 0 &&
            revealDeadline && now < revealDeadline && !freshScreen;
        if (waitsForScreen) return;
        const bool openingInk = preparingBody && appearance.textTone == 0;
        if ((rimCanSample && ((!hasScreen || opening || appearance.textTone == 0) && now >= nextCapture)) ||
            ((rimCanSample || openingInk) && !backdrop.Contains(bounds)))
        {
            auto area = bounds;
            const auto padding = static_cast<LONG>(std::ceil(26.f * scale));
            InflateRect(&area, padding, padding);
            MONITORINFO monitor{sizeof(MONITORINFO)};
            if (GetMonitorInfoW(MonitorFromRect(&bounds, MONITOR_DEFAULTTONEAREST), &monitor))
                IntersectRect(&area, &area, &monitor.rcMonitor);
            backdrop.CaptureSmallRegion(area);
            if (rimCanSample) nextCapture = now + (opening ? 55 : 180);
        }
        const auto useLocal = backdrop.Contains(bounds) && (opening || !hasScreen);
        std::optional<float> brightness;
        if (freshScreen || backdrop.Contains(bounds))
        {
            const auto base = (.2126f * ((body >> 16) & 255) + .7152f * ((body >> 8) & 255) + .0722f * (body & 255)) / 255.f;
            const auto sampled = freshScreen ? screen->MeanBrightness(bounds) :
                backdrop.SurroundingBrightness(bounds, static_cast<int>(std::lround(18.f * scale)));
            brightness = std::lerp(sampled, base, (body >> 24) / 255.f);
        }
        const auto tone = textTone.Update(appearance.textTone, brightness, now, !EqualRect(&toneBounds, &bounds));
        toneBounds = bounds;
        if (tone || nativeQuickSettings)
        {
            POINT mouse{};
            GetCursorPos(&mouse);
            const bool jumpList = item.Name() == L"JumpListRestyledAcrylic";
            const auto root = TextRoot(item, jumpList);
            if (!nativeQuickSettings)
            {
                if (root)
                {
                    if (!selection) selection = std::make_unique<SelectionEffects>();
                    selection->Paint(root, item, bounds, scale, mouse, now, !*tone, jumpList, false);
                }
                // Other panels still coordinate their foreground with the glass.
                if (!PaintText(item, root, now, *tone, brightness.value_or(dark ? .2f : .8f), jumpList) && preparingBody) return;
            }

            if (!opening || now >= firstSampleAfter + 65)
            {
                const auto corner = material_protocol::PanelRadius;
                const auto& opticalBackdrop = hasScreen && !useLocal ? *screen : backdrop;
                if (!optics) optics = std::make_unique<glass_optics::Frame>();
                if (optics->Render(bounds, scale, corner * scale, mouse, glass_optics::Finish::Tracking,
                    {appearance.opacity, appearance.refraction, static_cast<float>(blur), tint, body},
                    opticalBackdrop, true))
                {
                    auto brush = latest.try_as<media::ImageBrush>();
                    if (!brush) { brush = media::ImageBrush(); brush.Stretch(media::Stretch::Fill); Set(item, brush); }
                    if (brush.ImageSource() != optics->Bitmap()) brush.ImageSource(optics->Bitmap());
                    if (item.GetValue(property) != brush) Set(item, brush);
                    if (blur > 0)
                    {
                        if (!frost) frost = std::make_unique<glass_optics::SurfaceBlur>();
                        frost->Apply(item, blur, corner);
                    }
                    else frost.reset();
                    return;
                }
            }
        }
        else if (!latest) return;
        if (openingClear && now < revealDeadline) return;
        if (auto previous = latest.try_as<media::SolidColorBrush>(); !latest || previous)
        {
            const winrt::Windows::UI::Color fallback{static_cast<uint8_t>(std::max(3u, alpha)),
                static_cast<uint8_t>(color >> 16), static_cast<uint8_t>(color >> 8), static_cast<uint8_t>(color)};
            if (!previous || previous.Color() != fallback || item.GetValue(property) != previous)
                Set(item, media::SolidColorBrush(fallback));
        }
    }
};

thread_local std::vector<Style> styles;
thread_local std::vector<winrt::weak_ref<panes::Frame>> quickDetailFrames;
thread_local std::vector<winrt::weak_ref<panes::ContentControl>> quickDetailTemplateBodies;
constexpr std::wstring_view quickDetailTemplateBodyName = L"L2PageTemplateContentControl";

bool IsQuickDetailTemplateBody(panes::ContentControl const& body, panes::Page const& page)
{
    if (!body.IsLoaded() || body.XamlRoot() != page.XamlRoot() ||
        body.Visibility() != xaml::Visibility::Visible ||
        body.ActualWidth() < page.ActualWidth() * .90 ||
        body.ActualHeight() < page.ActualHeight() * .90) return false;
    auto ancestor = media::VisualTreeHelper::GetParent(body);
    for (unsigned depth = 0; ancestor && depth < 12; ++depth,
        ancestor = media::VisualTreeHelper::GetParent(ancestor))
    {
        if (auto owningPage = ancestor.try_as<panes::Page>()) return owningPage == page;
        if (ancestor.try_as<panes::Frame>()) return false;
    }
    return false;
}

struct DetailFill
{
    winrt::weak_ref<xaml::FrameworkElement> element;
    ChromeOverride paint;
    bool seen = false;
};
thread_local std::vector<DetailFill> detailFills;

// Numeric states only: no UI text, device names, or screenshots.
enum DetailTraceBit : unsigned
{
    Ran = 1, Enabled = 2, FrameKnown = 4, FrameVisible = 8,
    PlateKnown = 16, SameRoot = 32, PlateOwnedImage = 64, CoversFrame = 128,
    PageReady = 256, TemplateKnown = 512, TemplateFits = 1024, DirectBodyFits = 2048,
    EligibleFill = 4096, EffectiveClear = 8192, NoBrush = 16384,
    NeutralFill = 32768, AcrylicFill = 65536, OtherFill = 131072,
    RestoreAttempt = 262144, ReadFailure = 524288, LocalClearOnly = 1048576,
    WarmDetailHeld = 2097152, FreshDetailSearch = 4194304, DetailLayerFound = 8388608,
    EarlyRadioIdentified = 16777216, EarlyRadioClear = 33554432,
    RadioBackdropReapplied = 67108864, EarlyRadioHeader = 134217728, EarlyRadioList = 268435456
};
// Use ShellExperienceHost's own package temp, not cross-process
// window writes. The request is short-lived even if its collector exits early.
struct DetailTrace
{
    struct Channel
    {
        wchar_t request[MAX_PATH]{}, output[MAX_PATH]{};
        ULONGLONG nextProbe{};
        unsigned last{};
        bool armed{};
        Channel() noexcept
        {
            wchar_t profile[MAX_PATH]{};
            const auto n = GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH);
            if (!n || n >= MAX_PATH) return;
            constexpr auto location = L"%ls\\AppData\\Local\\Packages\\Microsoft.Windows.ShellExperienceHost_cw5n1h2txyewy\\AC\\Temp\\DesktopGlass-DetailTrace-%lu.%ls";
            const auto pid = GetCurrentProcessId();
            if (_snwprintf_s(request, MAX_PATH, _TRUNCATE, location, profile, pid, L"request") < 0 ||
                _snwprintf_s(output, MAX_PATH, _TRUNCATE, location, profile, pid, L"tsv") < 0)
                request[0] = output[0] = 0;
        }

        void PollRequest() noexcept
        {
            if (!request[0]) return;
            const auto now = GetTickCount64();
            if (now < nextProbe) return;
            nextProbe = now + 250;
            WIN32_FILE_ATTRIBUTE_DATA marker{};
            FILETIME clock{};
            GetSystemTimeAsFileTime(&clock);
            const auto ticks = [](FILETIME const& t) {
                return (static_cast<ULONGLONG>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
            };
            const auto current = ticks(clock);
            const bool found = GetFileAttributesExW(request, GetFileExInfoStandard, &marker) &&
                !(marker.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
            const auto requested = ticks(marker.ftLastWriteTime);
            armed = found && requested <= current && current - requested < 95ULL * 10000000;
            if (!armed) last = 0;
        }

        bool Append(char const* line, DWORD length) noexcept
        {
            if (!armed || !length) return false;
            const auto file = CreateFileW(output, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE |
                FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (file == INVALID_HANDLE_VALUE) { nextProbe = GetTickCount64() + 1000; armed = false; return false; }
            BY_HANDLE_FILE_INFORMATION info{};
            DWORD written{};
            const auto ok = GetFileInformationByHandle(file, &info) &&
                !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                !info.nFileSizeHigh && length <= 65536 && info.nFileSizeLow <= 65536 - length &&
                WriteFile(file, line, length, &written, nullptr) && written == length;
            if (!ok) { nextProbe = GetTickCount64() + 1000; armed = false; }
            CloseHandle(file);
            return ok;
        }

        void Report(unsigned bits) noexcept
        {
            if (!armed || bits == last) return;
            char line[96]{};
            const auto n = sprintf_s(line, "%llu\t%lu\t%07x\r\n",
                GetTickCount64(), GetCurrentThreadId(), bits);
            if (n > 0 && Append(line, static_cast<DWORD>(n))) last = bits;
        }
    };

    static Channel& Local() noexcept { static thread_local Channel channel; return channel; }
    Channel& channel{Local()};
    bool armed{};
    unsigned bits = DetailTraceBit::Ran;
    DetailTrace() noexcept { channel.PollRequest(); armed = channel.armed; }
    void Mark(DetailTraceBit bit) noexcept { if (armed) bits |= bit; }
    ~DetailTrace() noexcept { if (armed) channel.Report(bits); }
};

// A small read-only snapshot of large background-bearing visuals, not the
// Wi-Fi/device list. The output has structural types, not names or labels.
void TraceQuickDetailLayers(DetailTrace& trace, panes::Frame const& frame, panes::Page const& page)
{
    if (!trace.armed) return;
    thread_local winrt::weak_ref<panes::Page> pending, reported;
    thread_local ULONGLONG stableAt{}, lastSnapshot{};
    const auto now = GetTickCount64();
    if (pending.get() != page) { pending = winrt::make_weak(page); stableAt = now + 180; return; }
    if (now < stableAt || (reported.get() == page && now - lastSnapshot < 12000)) return;
    if (page.ActualWidth() < 32 || page.ActualHeight() < 24) return;
    reported = winrt::make_weak(page);
    lastSnapshot = now;

    const auto root = page.XamlRoot();
    const auto w = page.ActualWidth(), h = page.ActualHeight();
    unsigned lines = 0;
    const auto safeType = [](winrt::hstring const& type, char (&out)[96]) {
        unsigned n = 0;
        for (auto c : type)
        {
            if (n >= 95 || !((c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z') ||
                (c >= L'0' && c <= L'9') || c == L'.' || c == L'_')) break;
            out[n++] = static_cast<char>(c);
        }
        if (!n) out[n++] = '?';
        out[n] = 0;
    };
    const auto log = [&](xaml::FrameworkElement const& item, char const* kind, unsigned depth, bool force,
                         bool templateMatches = false) {
        if (lines >= 32 || !trace.channel.armed) return;
        const bool sameRoot = item.XamlRoot() == root;
        const bool visible = item.Visibility() == xaml::Visibility::Visible && item.Opacity() > .05;
        const auto width = item.ActualWidth(), height = item.ActualHeight();
        const bool header = width >= w * .85 && height >= h * .06 && height <= h * .18;
        if (!force && (!sameRoot || !visible || width < w * .58 || (height < h * .55 && !header))) return;
        bool overlaps = false;
        if (sameRoot && visible)
        {
            try
            {
                const auto r = item.TransformToVisual(page).TransformBounds({0.f, 0.f,
                    static_cast<float>(width), static_cast<float>(height)});
                const auto overlapX = std::min(static_cast<double>(r.X + r.Width), w) - std::max(static_cast<double>(r.X), 0.);
                const auto overlapY = std::min(static_cast<double>(r.Y + r.Height), h) - std::max(static_cast<double>(r.Y), 0.);
                overlaps = overlapX >= w * .58 && (overlapY >= h * .55 ||
                    (header && overlapX >= w * .85 && std::abs(r.Y) <= 6.f && overlapY >= height * .9));
            } catch (...) { trace.Mark(DetailTraceBit::ReadFailure); }
        }
        if (!force && !overlaps) return;
        const char* slot = "none";
        xaml::DependencyProperty property{nullptr};
        if (item.try_as<panes::Panel>()) { property = panes::Panel::BackgroundProperty(); slot = "background"; }
        else if (item.try_as<panes::Border>()) { property = panes::Border::BackgroundProperty(); slot = "background"; }
        else if (item.try_as<panes::ContentPresenter>()) { property = panes::ContentPresenter::BackgroundProperty(); slot = "background"; }
        else if (item.try_as<panes::Control>()) { property = panes::Control::BackgroundProperty(); slot = "background"; }
        else if (item.try_as<winrt::Windows::UI::Xaml::Shapes::Rectangle>())
        { property = winrt::Windows::UI::Xaml::Shapes::Shape::FillProperty(); slot = "fill"; }
        const auto value = property ? item.GetValue(property) : winrt::Windows::Foundation::IInspectable{nullptr};
        if (!force && !value) return;
        char node[96]{}, brush[96]{'n','o','n','e'};
        safeType(winrt::get_class_name(item), node);
        if (value) { brush[0] = 0; safeType(winrt::get_class_name(value), brush); }
        int alpha = -1, opacity = -1;
        if (const auto solid = value.try_as<media::SolidColorBrush>()) alpha = solid.Color().A;
        if (const auto b = value.try_as<media::Brush>()) opacity = static_cast<int>(std::lround(b.Opacity() * 100));
        const auto pct = [](double a, double b) {
            return std::isfinite(a) ? static_cast<int>(std::lround(std::clamp(100. * a / b, 0., 999.))) : 0;
        };
        char line[384]{};
        const auto length = sprintf_s(line, "N\t%llu\t%lu\t%s\t%u\t%s\t%s\t%s\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\r\n",
            now, GetCurrentThreadId(), kind, depth, node, slot, brush, alpha, opacity,
            pct(width, w), pct(height, h), static_cast<int>(sameRoot), static_cast<int>(visible),
            static_cast<int>(overlaps), static_cast<int>(templateMatches));
        if (length > 0 && trace.channel.Append(line, static_cast<DWORD>(length))) ++lines;
    };

    log(frame, "frame", 0, true);
    log(page, "page", 0, true);
    if (auto content = page.Content().try_as<xaml::FrameworkElement>())
        log(content, "body", 0, true);
    // Inspect only immediate page-sized siblings of the frame. A sibling
    // may cover the page even when all backgrounds inside it are null.
    if (auto parent = media::VisualTreeHelper::GetParent(frame))
    {
        const auto count = std::min(12, media::VisualTreeHelper::GetChildrenCount(parent));
        for (int i = 0; i < count; ++i)
            if (auto sibling = media::VisualTreeHelper::GetChild(parent, i).try_as<xaml::FrameworkElement>();
                sibling && sibling != frame)
                log(sibling, "sibling", 0, false);
    }
    for (auto const& known : quickDetailTemplateBodies)
    {
        if (lines >= 8) break;
        if (auto item = known.get())
            log(item, "template", 0, true, IsQuickDetailTemplateBody(item, page));
    }
    // Include the list's own scrolling template, not its data items.
    unsigned remaining = 96;
    const auto visit = [&](auto&& self, xaml::DependencyObject const& node, unsigned depth) -> void {
        if (!remaining || !node || depth > 12 || lines >= 32) return;
        --remaining;
        if (auto item = node.try_as<xaml::FrameworkElement>())
        {
            if (item.Visibility() != xaml::Visibility::Visible || item.Opacity() <= .05) return;
            if (depth) log(item, "visual", depth, false);
            if (item.try_as<panes::ItemsPresenter>() || item.try_as<panes::ListViewItem>() ||
                item.try_as<primitives::ButtonBase>() || item.try_as<panes::ToggleSwitch>()) return;
        }
        const auto count = std::min(12, media::VisualTreeHelper::GetChildrenCount(node));
        for (int i = 0; i < count && remaining && lines < 32; ++i)
            self(self, media::VisualTreeHelper::GetChild(node, i), depth + 1);
    };
    visit(visit, frame, 0);
}

// Wi-Fi trace: one A64 border at depth 8, 100% wide and 78% tall.
// Require it to sit three visual levels under the known depth-5 glass Grid.
bool MatchesQuickDetailListBacking(xaml::FrameworkElement const& border, panes::Grid const& layer)
{
    const auto w = layer.ActualWidth(), h = layer.ActualHeight();
    if (!border || w < 32. || h < 24. || !border.IsLoaded() ||
        border.XamlRoot() != layer.XamlRoot() || border.Visibility() != xaml::Visibility::Visible ||
        border.Opacity() <= .05) return false;
    const auto a = border.TransformToVisual(layer).TransformBounds({0.f, 0.f,
        static_cast<float>(border.ActualWidth()), static_cast<float>(border.ActualHeight())});
    return std::isfinite(a.X + a.Y + a.Width + a.Height) &&
        std::abs(a.X) <= 6.f && std::abs(a.X + a.Width - w) <= 6. &&
        a.Height >= .74 * h && a.Height <= .82 * h &&
        a.Y >= .05 * h && a.Y + a.Height <= .97 * h;
}

bool MatchesQuickDetailHeader(xaml::FrameworkElement const& item, panes::Grid const& layer)
{
    const auto w = layer.ActualWidth(), h = layer.ActualHeight();
    if (!item || w < 32. || h < 24. || !item.IsLoaded() || item.XamlRoot() != layer.XamlRoot() ||
        item.Visibility() != xaml::Visibility::Visible || item.Opacity() <= .05) return false;
    const auto a = item.TransformToVisual(layer).TransformBounds({0.f, 0.f,
        static_cast<float>(item.ActualWidth()), static_cast<float>(item.ActualHeight())});
    return std::isfinite(a.X + a.Y + a.Width + a.Height) && std::abs(a.X) <= 6.f &&
        std::abs(a.Y) <= 6.f && std::abs(a.X + a.Width - w) <= 6. &&
        a.Height >= .08 * h && a.Height <= .14 * h;
}

using DetailSlotMatch = bool(*)(xaml::FrameworkElement const&, panes::Grid const&);

bool IsQuickDetailListFill(media::Brush const& value)
{
    const auto brush = value.try_as<media::SolidColorBrush>();
    return brush && brush.Color().A == 64 && brush.Opacity() >= .99;
}

bool IsDetailListBoundary(xaml::DependencyObject const& node)
{
    return node.try_as<panes::ItemsPresenter>() || node.try_as<panes::ListViewItem>() ||
        node.try_as<primitives::ButtonBase>() || node.try_as<panes::ToggleSwitch>();
}

template<typename T>
T FindQuickDetailListSlot(xaml::FrameworkElement const& parent, panes::Grid const& layer,
    unsigned depthLimit, xaml::DependencyProperty const& property,
    DetailSlotMatch matches = MatchesQuickDetailListBacking)
{
    T found{nullptr};
    unsigned remaining = 48;
    bool ambiguous = false;
    const auto visit = [&](auto&& self, xaml::DependencyObject const& node, unsigned depth) -> void {
        if (!node || ambiguous) return;
        if (!remaining) { ambiguous = true; return; }
        --remaining;
        if (depth && IsDetailListBoundary(node)) return;
        if (depth == depthLimit)
        {
            if (auto item = node.try_as<T>(); item &&
                IsQuickDetailListFill(item.GetValue(property).try_as<media::Brush>()) &&
                matches(item, layer))
            {
                if (found && found != item) ambiguous = true;
                else found = item;
            }
            return;
        }
        const auto count = media::VisualTreeHelper::GetChildrenCount(node);
        if (count > 16) { ambiguous = true; return; }
        for (int i = 0; i < count && !ambiguous; ++i)
            self(self, media::VisualTreeHelper::GetChild(node, i), depth + 1);
    };
    visit(visit, parent, 0);
    return ambiguous ? nullptr : found;
}

struct DetailListSlot
{
    winrt::weak_ref<xaml::FrameworkElement> target;
    ChromeOverride paint;

    void Restore()
    {
        if (auto item = target.get()) paint.Restore(item);
        target = {};
        paint = {};
    }

    void Clear(xaml::FrameworkElement const& item, xaml::DependencyProperty const& property)
    {
        if (!IsQuickDetailListFill(item.GetValue(property).try_as<media::Brush>())) return;
        target = winrt::make_weak(item);
        paint = {property, nullptr, media::SolidColorBrush({0,0,0,0})};
        paint.Set(item);
    }

    bool Maintain(xaml::FrameworkElement const& parent, panes::Grid const& layer, unsigned depth,
        DetailSlotMatch matches = MatchesQuickDetailListBacking)
    {
        const auto item = target.get();
        if (!item || !matches(item, layer)) return false;
        auto node = item.as<xaml::DependencyObject>();
        for (unsigned i = 0; i < depth; ++i)
        {
            if (!node || IsDetailListBoundary(node)) return false;
            node = media::VisualTreeHelper::GetParent(node);
        }
        if (node != parent) return false;
        const auto active = item.GetValue(paint.property);
        if ((paint.owned && active == paint.applied) || IsQuickDetailListFill(active.try_as<media::Brush>()))
        {
            paint.Set(item);
            return true;
        }
        return false;
    }
};

struct QuickDetailPresentation
{
    std::unique_ptr<Style> detail;
    winrt::weak_ref<xaml::FrameworkElement> main;
    ChromeOverride mainFill;
    DetailListSlot listBorder, listScroll, listScrollGrid, headerBacking;
    winrt::weak_ref<panes::Frame> activeFrame;
    winrt::weak_ref<panes::Page> activePage;
    ULONGLONG coveredAt = 0, nextHeaderScan = 0, warmDeadline = 0, primeDeadline = 0;
    ULONGLONG nextListScan = 0;
    unsigned listScans = 0;
    bool seen = false, radioWriting = false;
    std::optional<int64_t> radioBackgroundToken;
    winrt::weak_ref<xaml::FrameworkElement> radioPlate;
    xaml::DependencyProperty radioPlateProperty{nullptr};

    bool CoversMain(xaml::FrameworkElement const& item) const
    {
        return main.get() == item && mainFill.applied && item.GetValue(mainFill.property) == mainFill.applied;
    }

    void RestoreMain()
    {
        if (auto item = main.get()) mainFill.Restore(item);
        main = {};
        mainFill = {};
    }

    void RestoreList()
    {
        listScrollGrid.Restore();
        listScroll.Restore();
        listBorder.Restore();
        nextListScan = 0;
        listScans = 0;
    }

    void ClearListBacking(panes::Grid const& layer)
    {
        // Wi-Fi uses a single Border. Other measured details use a
        // ScrollViewer with a matching nested Grid backing its viewport.
        if (listBorder.Maintain(layer, layer, 3)) return;
        if (listScroll.Maintain(layer, layer, 3))
            if (auto scroll = listScroll.target.get(); scroll && listScrollGrid.Maintain(scroll, layer, 2)) return;
        if (listBorder.target.get() || listScroll.target.get() || listScrollGrid.target.get()) RestoreList();
        const auto now = GetTickCount64();
        if (now < nextListScan) return;
        nextListScan = now + (listScans < 3 ? 32 : 350);
        if (listScans < 3) ++listScans;

        const auto borderProp = panes::Border::BackgroundProperty();
        if (auto item = FindQuickDetailListSlot<panes::Border>(layer, layer, 3, borderProp))
        {
            listBorder.Clear(item, borderProp);
            return;
        }
        const auto scrollProp = panes::Control::BackgroundProperty();
        const auto gridProp = panes::Panel::BackgroundProperty();
        if (const auto scroll = FindQuickDetailListSlot<panes::ScrollViewer>(layer, layer, 3, scrollProp))
            if (const auto grid = FindQuickDetailListSlot<panes::Grid>(scroll, layer, 2, gridProp))
            {
                listScrollGrid.Clear(grid, gridProp);
                listScroll.Clear(scroll, scrollProp);
            }
    }

    void ClearHeaderBacking(panes::Grid const& layer)
    {
        if (headerBacking.Maintain(layer, layer, 1, MatchesQuickDetailHeader)) return;
        if (auto item = headerBacking.target.get())
        {
            // The radio Add phase already proved this exact header slot.
            // Do not put A64 back merely because its first layout is pending.
            if (radioBackgroundToken && GetTickCount64() < primeDeadline &&
                item.XamlRoot() == layer.XamlRoot() &&
                media::VisualTreeHelper::GetParent(item) == layer &&
                item.GetValue(headerBacking.paint.property) == headerBacking.paint.applied) return;
            headerBacking.Restore();
        }
        const auto now = GetTickCount64();
        if (now < nextHeaderScan) return;
        nextHeaderScan = now + 48;
        const auto property = panes::ContentPresenter::BackgroundProperty();
        if (auto header = FindQuickDetailListSlot<panes::ContentPresenter>(layer, layer, 1,
                property, MatchesQuickDetailHeader))
            headerBacking.Clear(header, property);
    }

    bool KeepDetailOnMiss(DetailTrace& trace)
    {
        // Never carry a lease into another page or across a detached tree.
        if (!detail || !detail->latest) return false;
        const auto frame = activeFrame.get();
        const auto page = activePage.get();
        const auto layer = detail->element.get();
        if (!frame || !page || !layer || frame.Content() != page ||
            !frame.IsLoaded() || !page.IsLoaded() || !layer.IsLoaded()) return false;
        const auto root = frame.XamlRoot();
        if (!root || page.XamlRoot() != root || layer.XamlRoot() != root ||
            layer.GetValue(detail->property) != detail->latest) return false;
        auto parent = media::VisualTreeHelper::GetParent(layer);
        for (unsigned i = 0; parent && parent != page && i < 7; ++i)
            parent = media::VisualTreeHelper::GetParent(parent);
        if (parent != page) return false;

        const auto now = GetTickCount64();
        const bool hidden = !root.IsHostVisible() || frame.Visibility() != xaml::Visibility::Visible ||
            page.Visibility() != xaml::Visibility::Visible || layer.Visibility() != xaml::Visibility::Visible;
        if (hidden)
        {
            // Match the primary panels' warm-open behavior: retire old
            // optics when hidden, but leave a clear native hit-test brush.
            if (radioBackgroundToken)
            {
                // This page never owns a second optical frame. Its clear
                // backplate may stay prepared while the same tree is hidden.
                trace.Mark(DetailTraceBit::WarmDetailHeld);
                return true;
            }
            if (!detail->standbyClear)
            {
                RestoreMain();
                detail->Reset(layer);
                detail->SetOpeningBrush(layer);
                detail->standbyClear = true;
            }
            warmDeadline = 0;
            trace.Mark(DetailTraceBit::WarmDetailHeld);
            return true;
        }

        if (detail->standbyClear)
        {
            if (!warmDeadline) warmDeadline = now + 350;
            if (now >= warmDeadline) return false;
            trace.Mark(DetailTraceBit::WarmDetailHeld);
            return true;
        }
        // A short visible geometry transition should not restore Acrylic.
        return now < primeDeadline || now - coveredAt <= 96;
    }

    void StopRadioGuard() noexcept
    {
        const auto token = radioBackgroundToken;
        radioBackgroundToken.reset();
        radioPlate = {};
        radioPlateProperty = nullptr;
        if (token && detail) try
        {
            if (auto item = detail->element.get()) item.UnregisterPropertyChangedCallback(detail->property, *token);
        } catch (...) {}
    }

    void OnRadioBackgroundChanged(xaml::DependencyObject const& sender) noexcept
    {
        if (!radioBackgroundToken || radioWriting || !detail) return;
        try
        {
            const auto layer = sender.try_as<panes::Grid>();
            const auto frame = activeFrame.get();
            const auto page = activePage.get();
            const auto plate = radioPlate.get();
            if (!layer || detail->element.get() != layer || !frame || !page || !plate ||
                frame.Content() != page || !layer.Background().try_as<media::AcrylicBrush>()) return;
            const auto root = frame.XamlRoot();
            if (!root || !root.IsHostVisible() || layer.XamlRoot() != root || page.XamlRoot() != root ||
                plate.XamlRoot() != root || frame.Visibility() != xaml::Visibility::Visible) return;
            const auto brush = plate.GetValue(radioPlateProperty).try_as<media::ImageBrush>();
            if (!brush || !brush.ImageSource()) return;
            auto parent = media::VisualTreeHelper::GetParent(layer);
            for (unsigned i = 0; parent && parent != page && i < 7; ++i)
                parent = media::VisualTreeHelper::GetParent(parent);
            if (parent != page) return;
            const auto relay = shell_host::FindRelay();
            if (!relay || shell_host::GetMode(relay) == shell_host::Mode::System) return;

            // Do not re-enter the handler on our own change, and never
            // respond to any property other than the confirmed Acrylic slot.
            radioWriting = true;
            detail->SetOpeningBrush(layer);
            radioWriting = false;
            if (layer.GetValue(detail->property) == detail->latest)
            {
                DetailTrace trace;
                trace.Mark(DetailTraceBit::RadioBackdropReapplied);
            }
        } catch (...) { radioWriting = false; }
    }

    void Reset()
    {
        StopRadioGuard();
        headerBacking.Restore();
        nextHeaderScan = 0;
        RestoreList();
        RestoreMain();
        if (detail) if (auto item = detail->element.get()) detail->Reset(item);
        detail.reset();
        activeFrame = {};
        activePage = {};
        coveredAt = 0;
        warmDeadline = 0;
        primeDeadline = 0;
    }

    bool PrimeRadio(panes::Grid const& layer, panes::ContentPresenter const& heading,
        panes::Frame const& frame, panes::Page const& page, Style const& primary,
        xaml::FrameworkElement const& plate, DetailTrace& trace)
    {
        // This fast path never disables or replaces the primary glass.
        // Start with the identical A3 opening brush used by the normal path.
        Reset();
        const auto image = primary.latest.try_as<media::ImageBrush>();
        if (!image || !image.ImageSource() || plate.GetValue(primary.property) != image ||
            !layer.Background().try_as<media::AcrylicBrush>()) return false;
        detail = std::make_unique<Style>(Style{Part::DetailPlate, false,
            winrt::make_weak(layer.as<xaml::FrameworkElement>()), panes::Panel::BackgroundProperty()});
        const auto now = GetTickCount64();
        detail->CoverOpening(layer, now);
        if (!detail->latest || layer.GetValue(detail->property) != detail->latest)
        {
            Reset();
            return false;
        }
        activeFrame = winrt::make_weak(frame);
        activePage = winrt::make_weak(page);
        radioPlate = winrt::make_weak(plate);
        radioPlateProperty = primary.property;
        try
        {
            radioBackgroundToken = layer.RegisterPropertyChangedCallback(detail->property,
                [this](xaml::DependencyObject const& sender, xaml::DependencyProperty const&) noexcept {
                    OnRadioBackgroundChanged(sender);
                });
        } catch (...) { Reset(); return false; }
        coveredAt = now;
        primeDeadline = now + 240;

        // Clear independently-painted neutral chrome in the same dispatch
        // as the full background, not on the following paint timer.
        headerBacking.Clear(heading, panes::ContentPresenter::BackgroundProperty());
        if (headerBacking.paint.owned &&
            heading.GetValue(headerBacking.paint.property) == headerBacking.paint.applied)
            trace.Mark(DetailTraceBit::EarlyRadioHeader);

        // The list still requires its measured geometry; when the viewport
        // is not arranged yet, allow the very next regular pass to retry.
        ClearListBacking(layer);
        if (listBorder.paint.owned || (listScroll.paint.owned && listScrollGrid.paint.owned))
            trace.Mark(DetailTraceBit::EarlyRadioList);
        else
        {
            nextListScan = 0;
            listScans = 0;
        }
        return true;
    }

    void Present(panes::Grid const& layer, panes::Frame const& frame, panes::Page const& page,
        Style& primary, Appearance const& appearance, glass_optics::Backdrop const* screen)
    {
        const auto plate = primary.element.get();
        if (!plate) return;
        if (!detail || detail->element.get() != layer ||
            (radioBackgroundToken && (activeFrame.get() != frame || activePage.get() != page || radioPlate.get() != plate)))
        {
            Reset();
            detail = std::make_unique<Style>(Style{Part::DetailPlate, false,
                winrt::make_weak(layer.as<xaml::FrameworkElement>()), panes::Panel::BackgroundProperty()});
        }
        // FindQuickDetailPrimary has already verified a glass backplate.
        // Clear native list covers on the first eligible pass, not after
        // the detail's asynchronous optical frame becomes displayable.
        ClearHeaderBacking(layer);
        ClearListBacking(layer);
        if (radioBackgroundToken)
        {
            // Preserve the existing primary glass throughout the entire
            // page. No second optical surface and no hide/swap on entry.
            OnRadioBackgroundChanged(layer);
            seen = true;
            coveredAt = GetTickCount64();
            primeDeadline = 0;
            return;
        }
        detail->Paint(true, appearance, screen);
        activeFrame = winrt::make_weak(frame);
        activePage = winrt::make_weak(page);
        coveredAt = GetTickCount64();
        warmDeadline = 0;
        primeDeadline = 0;
        seen = true;
        const auto brush = detail->latest.try_as<media::ImageBrush>();
        if (!brush || !brush.ImageSource() || layer.GetValue(detail->property) != brush)
        {
            RestoreMain();
            return;
        }
        // Once the detail can display the shared renderer's output, hide
        // the main image. Keep its original frame for immediate restoration.
        if (main.get() != plate)
        {
            RestoreMain();
            main = winrt::make_weak(plate);
            mainFill = {primary.property, nullptr, media::SolidColorBrush({0,0,0,0})};
        }
        mainFill.Set(plate);
        primary.frost.reset();
    }
};
thread_local QuickDetailPresentation quickDetailPresentation;

Style* FindQuickDetailPrimary(xaml::FrameworkElement const& frame, DetailTrace& trace)
{
    const auto root = frame.XamlRoot();
    if (!root || !root.IsHostVisible() || !frame.IsLoaded() ||
        frame.Visibility() != xaml::Visibility::Visible ||
        frame.ActualWidth() < 32 || frame.ActualHeight() < 24) return nullptr;

    trace.Mark(DetailTraceBit::FrameVisible);
    for (auto& entry : styles)
    {
        if (entry.part != Part::Plate) continue;
        if (!trace.armed && !entry.latest.try_as<media::ImageBrush>()) continue;
        const auto plate = entry.element.get();
        if (!plate || plate.Name() != L"ControlCenterRegion") continue;
        trace.Mark(DetailTraceBit::PlateKnown);
        if (plate.XamlRoot() != root) continue;
        trace.Mark(DetailTraceBit::SameRoot);
        if (plate.Visibility() != xaml::Visibility::Visible ||
            !entry.latest.try_as<media::ImageBrush>() || (plate.GetValue(entry.property) != entry.latest && !quickDetailPresentation.CoversMain(plate))) continue;
        trace.Mark(DetailTraceBit::PlateOwnedImage);

        const auto bounds = frame.TransformToVisual(plate).TransformBounds({0.f, 0.f,
            static_cast<float>(frame.ActualWidth()), static_cast<float>(frame.ActualHeight())});
        constexpr float tolerance = 6.f; // DIPs; reject a separate window or an overhanging plate.
        if (std::isfinite(bounds.X + bounds.Y + bounds.Width + bounds.Height) &&
            bounds.X >= -tolerance && bounds.Y >= -tolerance &&
            bounds.X + bounds.Width <= plate.ActualWidth() + tolerance &&
            bounds.Y + bounds.Height <= plate.ActualHeight() + tolerance)
        {
            trace.Mark(DetailTraceBit::CoversFrame);
            return &entry;
        }
    }
    return nullptr;
}

bool CoversQuickDetailPage(panes::Grid const& grid, panes::Page const& page)
{
    const auto w = page.ActualWidth(), h = page.ActualHeight();
    if (w < 32 || h < 24 || !grid.IsLoaded() || grid.XamlRoot() != page.XamlRoot() ||
        grid.Visibility() != xaml::Visibility::Visible || grid.ActualWidth() < .95 * w ||
        grid.ActualHeight() < .95 * h) return false;
    const auto bounds = grid.TransformToVisual(page).TransformBounds({0.f, 0.f,
        static_cast<float>(grid.ActualWidth()), static_cast<float>(grid.ActualHeight())});
    return std::isfinite(bounds.X + bounds.Y + bounds.Width + bounds.Height) &&
        bounds.X <= 6.f && bounds.Y <= 6.f &&
        bounds.X + bounds.Width >= w - 6. && bounds.Y + bounds.Height >= h - 6. &&
        bounds.X >= -6.f && bounds.Y >= -6.f &&
        bounds.X + bounds.Width <= w + 6. && bounds.Y + bounds.Height <= h + 6.;
}

panes::Grid FindQuickDetailAcrylic(panes::Page const& page)
{
    // Measured on the real Wi-Fi view: a full-page Acrylic Grid inside
    // FullScreenPage. Do not clear list templates or arbitrary colored layers.
    if (winrt::get_class_name(page) != L"QuickActions.ControlCenter.FullScreenPage") return nullptr;
    panes::Grid found{nullptr};
    bool ambiguous = false;
    unsigned remaining = 64;
    const auto visit = [&](auto&& self, xaml::DependencyObject const& node, unsigned depth) -> void {
        if (!node || ambiguous || depth > 7) return;
        if (!remaining) { ambiguous = true; return; }
        --remaining;
        if (auto item = node.try_as<xaml::FrameworkElement>())
        {
            if (item.Visibility() != xaml::Visibility::Visible || item.Opacity() <= .05) return;
            if (depth && (item.try_as<panes::Page>() || item.try_as<panes::Frame>() ||
                item.try_as<panes::ItemsControl>() || item.try_as<panes::ListViewItem>() ||
                item.try_as<panes::Button>() || item.try_as<panes::ToggleSwitch>())) return;
            if (const auto grid = item.try_as<panes::Grid>();
                grid && grid.Background().try_as<media::AcrylicBrush>() && CoversQuickDetailPage(grid, page))
            {
                if (found && found != grid) { ambiguous = true; return; }
                found = grid;
            }
        }
        if (depth == 7) return;
        const auto count = media::VisualTreeHelper::GetChildrenCount(node);
        if (count > 16) { ambiguous = true; return; }
        for (int i = 0; i < count && !ambiguous; ++i)
            self(self, media::VisualTreeHelper::GetChild(node, i), depth + 1);
    };
    visit(visit, page, 0);
    return ambiguous ? nullptr : found;
}

struct QuickDetailAcrylicCache
{
    winrt::weak_ref<panes::Page> page;
    winrt::weak_ref<panes::Grid> layer;
    ULONGLONG retryAt{};
    unsigned openingScans{};

    void InvalidateLayer()
    {
        layer = {};
        retryAt = 0;
        openingScans = 0;
    }
};
thread_local QuickDetailAcrylicCache quickDetailAcrylic;

constexpr std::wstring_view radioHeaderName = L"HeaderToggleSwitch";
constexpr std::wstring_view wifiListType = L"QuickActions.WiFiNetworkList";

bool IsKnownRadioDataContext(winrt::Windows::Foundation::IInspectable const& context)
{
    if (!context) return false;
    const auto type = winrt::get_class_name(context);
    return type == L"QuickActions.QA_Wifi" || type == L"QuickActions.QA_Bluetooth";
}

void TryPrimeRadioDetail(xaml::FrameworkElement const& seed)
{
    DetailTrace trace;
    const auto relay = shell_host::FindRelay();
    if (!relay || shell_host::GetMode(relay) == shell_host::Mode::System) return;

    const auto root = seed.XamlRoot();
    if (!root || !root.IsHostVisible() || seed.Visibility() != xaml::Visibility::Visible) return;
    const auto wifiList = winrt::get_class_name(seed) == wifiListType;
    if (!wifiList && (seed.Name() != radioHeaderName || !seed.try_as<panes::ToggleSwitch>())) return;

    bool radio = wifiList;
    panes::Grid layer{nullptr};
    panes::Page page{nullptr};
    // Match the real radio content and its exact backplate structurally,
    // before measuring animated width and height. Never inspect list items.
    auto node = seed.as<xaml::DependencyObject>();
    for (unsigned depth = 0; node && depth < 14; ++depth)
    {
        if (auto item = node.try_as<xaml::FrameworkElement>())
        {
            if (item.XamlRoot() != root) return;
            if (!radio) radio = IsKnownRadioDataContext(item.DataContext());
            if (auto grid = item.try_as<panes::Grid>(); grid && grid.Background().try_as<media::AcrylicBrush>())
            {
                if (layer) return;
                layer = grid;
            }
            if (auto parentPage = item.try_as<panes::Page>())
            {
                if (winrt::get_class_name(parentPage) != L"QuickActions.ControlCenter.FullScreenPage") return;
                page = parentPage;
                break;
            }
        }
        node = media::VisualTreeHelper::GetParent(node);
    }
    if (!radio || !layer || !page || layer.Visibility() != xaml::Visibility::Visible) return;

    // Corroborate the known depth-6 title backing directly under the Acrylic
    // Grid. A nested list acrylic or arbitrary radio-themed page is not a match.
    panes::ContentPresenter heading{nullptr};
    const auto count = media::VisualTreeHelper::GetChildrenCount(layer);
    if (count > 16) return;
    for (int i = 0; i < count; ++i)
        if (auto presenter = media::VisualTreeHelper::GetChild(layer, i).try_as<panes::ContentPresenter>();
            presenter && presenter.XamlRoot() == root && presenter.Visibility() == xaml::Visibility::Visible &&
            IsQuickDetailListFill(presenter.Background()))
        {
            if (heading) return;
            heading = presenter;
        }
    if (!heading) return;

    panes::Frame frame{nullptr};
    for (auto const& known : quickDetailFrames)
        if (auto item = known.get(); item && item.XamlRoot() == root && item.Content() == page &&
            item.Visibility() == xaml::Visibility::Visible)
        {
            if (frame && frame != item) return;
            frame = item;
        }
    if (!frame) return;
    trace.Mark(DetailTraceBit::EarlyRadioIdentified);
    for (auto& primary : styles)
    {
        if (primary.part != Part::Plate) continue;
        const auto plate = primary.element.get();
        if (!plate || plate.Name() != L"ControlCenterRegion" || plate.XamlRoot() != root ||
            plate.Visibility() != xaml::Visibility::Visible) continue;
        const auto image = primary.latest.try_as<media::ImageBrush>();
        if (!image || !image.ImageSource() ||
            (plate.GetValue(primary.property) != image && !quickDetailPresentation.CoversMain(plate))) continue;
        if (quickDetailPresentation.PrimeRadio(layer, heading, frame, page, primary, plate, trace))
        {
            quickDetailAcrylic = {};
            quickDetailAcrylic.page = winrt::make_weak(page);
            quickDetailAcrylic.layer = winrt::make_weak(layer);
            trace.Mark(DetailTraceBit::EarlyRadioClear);
        }
        return;
    }
}

void QueueRadioDetailPrime(xaml::FrameworkElement const& seed)
{
    // Observe already runs on the Shell dispatcher. Defer the narrow write
    // until Add has returned; no template callback or persistent handler.
    const auto weak = winrt::make_weak(seed);
    (void)seed.Dispatcher().RunAsync(winrt::Windows::UI::Core::CoreDispatcherPriority::High, [weak]() noexcept {
        try { if (auto item = weak.get()) TryPrimeRadioDetail(item); } catch (...) {}
    });
}

void PaintQuickDetailFills(bool enabled, Appearance const& appearance, glass_optics::Backdrop const* screen)
{
    DetailTrace trace;
    if (enabled) trace.Mark(DetailTraceBit::Enabled);
    std::erase_if(quickDetailFrames, [](auto const& frame) { return !frame.get(); });
    std::erase_if(quickDetailTemplateBodies, [](auto const& body) { return !body.get(); });
    if (!quickDetailFrames.empty()) trace.Mark(DetailTraceBit::FrameKnown);
    if (!quickDetailTemplateBodies.empty()) trace.Mark(DetailTraceBit::TemplateKnown);
    quickDetailPresentation.seen = false;
    if (quickDetailFrames.empty() && detailFills.empty() && !quickDetailPresentation.detail) return;
    for (auto& entry : detailFills) entry.seen = false;
    if (enabled)
    {
        const auto clear = [&](xaml::FrameworkElement const& item, xaml::DependencyProperty const& property) {
            const auto value = item.GetValue(property);
            auto found = std::find_if(detailFills.begin(), detailFills.end(), [&](auto const& entry) {
                return entry.element.get() == item && entry.paint.property == property;
            });
            const bool neutral = NeutralBrush(value);
            const bool acrylic = !neutral && static_cast<bool>(value.try_as<media::AcrylicBrush>());
            const bool alreadyOurs = found != detailFills.end() && value == found->paint.applied;
            if (!alreadyOurs)
                trace.Mark(!value ? DetailTraceBit::NoBrush : neutral ? DetailTraceBit::NeutralFill :
                    acrylic ? DetailTraceBit::AcrylicFill : DetailTraceBit::OtherFill);
            if (!neutral && !acrylic && !alreadyOurs) return;
            trace.Mark(DetailTraceBit::EligibleFill);
            if (found == detailFills.end())
            {
                detailFills.push_back({winrt::make_weak(item), {property, nullptr, media::SolidColorBrush({0,0,0,0})}});
                found = std::prev(detailFills.end());
            }
            found->paint.Set(item);
            found->seen = true;
            if (trace.armed)
            {
                if (item.GetValue(property) == found->paint.applied) trace.Mark(DetailTraceBit::EffectiveClear);
                else if (item.ReadLocalValue(property) == found->paint.applied) trace.Mark(DetailTraceBit::LocalClearOnly);
            }
        };
        for (auto const& entry : quickDetailFrames) try
        {
            const auto frame = entry.get();
            auto* primary = frame ? FindQuickDetailPrimary(frame, trace) : nullptr;
            if (!primary) continue;
            const auto page = frame.Content().try_as<panes::Page>();
            if (!page || !page.IsLoaded() || page.XamlRoot() != frame.XamlRoot() ||
                page.Visibility() != xaml::Visibility::Visible) continue;
            trace.Mark(DetailTraceBit::PageReady);
            if (trace.armed) try { TraceQuickDetailLayers(trace, frame, page); }
                catch (...) { trace.Mark(DetailTraceBit::ReadFailure); }
            auto& acrylic = quickDetailAcrylic;
            if (acrylic.page.get() != page)
            {
                acrylic = {};
                acrylic.page = winrt::make_weak(page);
            }
            auto layer = acrylic.layer.get();
            if (layer)
            {
                // A recycled layer must still be under the active Page and
                // occupy the exact same page before any retained write.
                auto parent = media::VisualTreeHelper::GetParent(layer);
                unsigned depth = 0;
                while (parent && parent != page && depth++ < 7)
                    parent = media::VisualTreeHelper::GetParent(parent);
                const auto current = layer.GetValue(panes::Panel::BackgroundProperty());
                const auto& paint = quickDetailPresentation.detail;
                const auto owned = paint && paint->element.get() == layer && current == paint->latest;
                if (parent != page || (!owned && !current.try_as<media::AcrylicBrush>()))
                {
                    layer = nullptr;
                    // An observed target was lost or repainted by the native
                    // template. The next target must not inherit its cooldown.
                    acrylic.InvalidateLayer();
                }
                else if (!CoversQuickDetailPage(layer, page))
                {
                    // Keep an early owned clear brush through the transient
                    // layout; it will be rendered only after exact coverage.
                    layer = nullptr;
                    if (!owned) acrylic.InvalidateLayer();
                }
            }
            const auto now = GetTickCount64();
            if (!layer && !acrylic.layer.get() && now >= acrylic.retryAt)
            {
                if (!acrylic.openingScans) trace.Mark(DetailTraceBit::FreshDetailSearch);
                acrylic.retryAt = now + (acrylic.openingScans < 3 ? 32 : 350);
                if (acrylic.openingScans < 3) ++acrylic.openingScans;
                layer = FindQuickDetailAcrylic(page);
                if (layer)
                {
                    trace.Mark(DetailTraceBit::DetailLayerFound);
                    acrylic.layer = winrt::make_weak(layer);
                }
            }
            if (layer) quickDetailPresentation.Present(layer, frame, page, *primary, appearance, screen);
            // Preserve the existing named outer-slot behavior.
            clear(frame, panes::Control::BackgroundProperty());
            clear(page, panes::Control::BackgroundProperty());
            for (auto const& known : quickDetailTemplateBodies) try
            {
                if (auto body = known.get(); body && IsQuickDetailTemplateBody(body, page))
                {
                    trace.Mark(DetailTraceBit::TemplateFits);
                    clear(body, panes::Control::BackgroundProperty());
                }
            } catch (...) { trace.Mark(DetailTraceBit::ReadFailure); }
            auto body = page.Content().try_as<xaml::FrameworkElement>();
            if (!body || body.XamlRoot() != frame.XamlRoot() ||
                body.ActualWidth() < page.ActualWidth() * .90 ||
                body.ActualHeight() < page.ActualHeight() * .90) continue;
            trace.Mark(DetailTraceBit::DirectBodyFits);
            if (layer && body == layer) continue;
            if (body.try_as<panes::Grid>()) clear(body, panes::Panel::BackgroundProperty());
            else if (body.try_as<panes::Border>()) clear(body, panes::Border::BackgroundProperty());
        } catch (...) { trace.Mark(DetailTraceBit::ReadFailure); } // Fail open.
    }
    if (!quickDetailPresentation.seen)
    {
        bool hold = false;
        if (enabled) try { hold = quickDetailPresentation.KeepDetailOnMiss(trace); } catch (...) {}
        if (!hold)
        {
            // A prior lease ended (navigation or native template rebuild).
            // Start a fresh search on re-entry even if the Page object is reused.
            if (quickDetailPresentation.detail) quickDetailAcrylic.InvalidateLayer();
            quickDetailPresentation.Reset();
        }
    }
    if (!enabled) quickDetailAcrylic = {};
    std::erase_if(detailFills, [&](auto const& entry) {
        if (entry.seen) return false;
        if (auto item = entry.element.get()) try
        {
            trace.Mark(DetailTraceBit::RestoreAttempt);
            entry.paint.Restore(item);
        } catch (...) { trace.Mark(DetailTraceBit::ReadFailure); return false; }
        return true;
    });
}

void PrimeStyle(Style& style, xaml::FrameworkElement const& item)
{
    const auto relay = shell_host::FindRelay();
    if (shell_host::GetMode(relay) != shell_host::Mode::System ||
        (shell_host::TaskbarHost() && shell_host::ReadControl(relay, L"DesktopGlass.StartMaterial.PopupMaterial") > 0))
        style.CoverOpening(item, GetTickCount64());
}

void AddStyle(xaml::FrameworkElement const& item, Part part, bool usePopupAppearance, bool taskbarMenu = false)
{
    const auto existing = std::find_if(styles.begin(), styles.end(),
        [&](auto const& entry) { return entry.element.get() == item; });
    if (existing != styles.end())
    {
        if (taskbarMenu && !existing->latest && EmptyTaskbarMenu(item)) PrimeStyle(*existing, item);
        return;
    }
    xaml::DependencyProperty background{nullptr};
    if (item.try_as<panes::Panel>()) background = panes::Panel::BackgroundProperty();
    else if (item.try_as<panes::Border>()) background = panes::Border::BackgroundProperty();
    else if (item.try_as<panes::Control>()) background = panes::Control::BackgroundProperty();
    if (background)
    {
        styles.push_back({part, usePopupAppearance, winrt::make_weak(item), background});
        styles.back().taskbarMenu = taskbarMenu;
        PrimeStyle(styles.back(), item);
    }
}

}

bool Relevant(Host host, std::wstring_view name, std::wstring_view type)
{
    return Locate(host, name, type) != Part::None ||
        (host == Host::Taskbar && type.ends_with(L".MenuFlyoutItem")) ||
        (host == Host::SystemPanels && (name == L"L2Frame" || name == quickDetailTemplateBodyName ||
            name == radioHeaderName || type == wifiListType));
}

void Observe(Host host, xaml::FrameworkElement const& item)
{
    const auto name = item.Name();
    const auto kind = winrt::get_class_name(item);
    if (host == Host::SystemPanels && (name == radioHeaderName || kind == wifiListType))
    {
        QueueRadioDetailPrime(item);
        return;
    }
    if (host == Host::SystemPanels && name == quickDetailTemplateBodyName)
    {
        if (auto body = item.try_as<panes::ContentControl>(); body &&
            std::none_of(quickDetailTemplateBodies.begin(), quickDetailTemplateBodies.end(),
                [&](auto const& known) { return known.get() == body; }))
            quickDetailTemplateBodies.push_back(winrt::make_weak(body));
        return;
    }
    if (host == Host::SystemPanels && name == L"L2Frame")
    {
        if (auto frame = item.try_as<panes::Frame>(); frame &&
            std::none_of(quickDetailFrames.begin(), quickDetailFrames.end(),
                [&](auto const& existing) { return existing.get() == frame; }))
            quickDetailFrames.push_back(winrt::make_weak(frame));
        return;
    }
    if (host == Host::Taskbar && std::wstring_view(kind).ends_with(L".MenuFlyoutItem"))
    {
        if (!TaskbarSettingsEntry(item.try_as<panes::MenuFlyoutItem>())) return;
        if (auto owner = panes::ItemsControl::ItemsControlFromItemContainer(item).try_as<panes::MenuFlyoutPresenter>())
        {
            if (EmptyTaskbarMenu(owner)) AddStyle(owner, Part::Menu, true, true);
            return;
        }
        auto parent = media::VisualTreeHelper::GetParent(item);
        for (unsigned depth = 0; parent && depth < 10; ++depth, parent = media::VisualTreeHelper::GetParent(parent))
            if (auto presenter = parent.try_as<panes::MenuFlyoutPresenter>())
            {
                if (EmptyTaskbarMenu(presenter)) AddStyle(presenter, Part::Menu, true, true);
                break;
            }
        return;
    }
    const auto part = Locate(host, name, kind);
    if (part == Part::None) return;
    if (part == Part::JumpText)
    {
        if (std::none_of(jumpTextRoots.begin(), jumpTextRoots.end(), [&](auto const& entry) { return entry.get() == item; }))
            jumpTextRoots.push_back(winrt::make_weak(item));
        return;
    }
    if (part == Part::Nested && name != L"CalendarHeaderMinimizedOverlay" && name != L"CalendarControlScrollViewer" &&
        name != L"FocusGrid" && name != L"MediaTransportControlsRoot")
    {
        auto parent = media::VisualTreeHelper::GetParent(item).try_as<xaml::FrameworkElement>();
        if (!parent || parent.Name() != L"L1Grid") return;
    }
    AddStyle(item, part, host != Host::SystemPanels || name == L"JumpListRestyledAcrylic",
        host == Host::Taskbar && part == Part::Menu);
}

void FindMenus(Host host, xaml::XamlRoot const& root)
{
    if (!root || !root.IsHostVisible() ||
        (host == Host::Taskbar && !FindWindowExW(nullptr, nullptr, L"Xaml_WindowedPopupClass", nullptr))) return;
    const auto findPresenters = [host](auto&& self, xaml::DependencyObject const& node, unsigned depth) -> void {
        if (!node || depth > 7) return;
        if (auto item = node.try_as<xaml::FrameworkElement>(); item &&
            (item.try_as<panes::MenuFlyoutPresenter>() || item.try_as<panes::FlyoutPresenter>()))
        {
            Observe(host, item);
            return;
        }
        for (int i = 0, count = media::VisualTreeHelper::GetChildrenCount(node); i < count; ++i)
            self(self, media::VisualTreeHelper::GetChild(node, i), depth + 1);
    };
    for (auto const& popup : media::VisualTreeHelper::GetOpenPopupsForXamlRoot(root))
        if (popup.IsOpen()) findPresenters(findPresenters, popup.Child(), 0);
}

void Update(bool enabled, Appearance const& panel, Appearance const& popup, glass_optics::Backdrop const* screen,
    long backdropSequence)
{
    lastBackdropSequence = backdropSequence;
    std::erase_if(styles, [](auto const& entry) { return !entry.element.get(); });
    const bool flyout = shell_host::FlyoutHost();
    if (flyout && !enabled) quickDetailPresentation.Reset();
    for (auto& entry : styles) try
    {
        if (flyout && enabled)
            if (auto item = entry.element.get(); item && quickDetailPresentation.CoversMain(item)) continue;
        entry.Paint(enabled, entry.usePopupAppearance ? popup : panel, screen);
    } catch (...) {}
    if (flyout) PaintQuickDetailFills(enabled, panel, screen);
}
}
