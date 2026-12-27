#include <windows.h>
#undef GetCurrentTime
#include <dwmapi.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Documents.h>
#include <winrt/Windows.UI.Xaml.Controls.Primitives.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include "PopupGlass.h"
#include "PopupTextTone.h"
#include "ImeMenuIdentity.h"
#include "WinXMenuIdentity.h"
#include "PopupPlacement.h"
#include "PopupTransition.h"
#include "SwitcherPlateIdentity.h"
#include <array>
#include "ShellHost.h"
#include "HostedBinding.h"
#include "GlassOptics.h"
#include "BackdropBlur.h"
#include "StartGlint.h"
#include <winrt/Windows.UI.Xaml.Media.Animation.h>
#include <winrt/Windows.UI.Xaml.Shapes.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace xaml = winrt::Windows::UI::Xaml;
namespace panes = xaml::Controls;
namespace media = xaml::Media;
namespace animation = media::Animation;
namespace primitives = panes::Primitives;

namespace popup_glass {
static bool IsStartAppPresenter(xaml::FrameworkElement const& item);
namespace {
// Only match menu models local to a verified Shell host. Command text alone
// is insufficient for Wi-Fi and notification actions with dynamic labels.
bool ContextCommands(Host host, panes::MenuFlyoutPresenter const& presenter)
{
    if (!presenter) return false;
    const auto items = presenter.Items();
    const auto count = items.Size();
    if (!count || count > MenuScanLimit) return false;
    // UIA can synthesize an AutomationId from x:Name. The notification
    // template also keeps collapsed actions and submenus in Items.
    if (host == Host::SystemPanels)
    {
        const auto menuId = xaml::Automation::AutomationProperties::GetAutomationId(presenter);
        const bool notification = menuId == L"NotificationMenuFlyout" || presenter.Name() == L"NotificationMenuFlyout";
        for (const auto& entry : items)
        {
            auto action = entry.try_as<panes::MenuFlyoutItem>();
            if (!action) continue;
            const auto id = xaml::Automation::AutomationProperties::GetAutomationId(action);
            const auto label = action.Text();
            if (id == L"GoToNotificationSettingsMenuItem" || action.Name() == L"GoToNotificationSettingsMenuItem" ||
                ((notification || count <= 6) && (label == L"转到通知设置" || label == L"Go to notification settings")))
                return true;
        }
    }
    unsigned moves = 0, wifi = 0, startActions = 0;
    bool startSettings = false, otherStartAction = false;
    bool clock = false, notifications = false, network = false, diagnose = false,
        sound = false, mixer = false, edit = false;
    for (const auto& entry : items)
    {
        auto action = entry.try_as<panes::MenuFlyoutItem>();
        if (!action)
        {
            // A separator, toggle or additional branch does not invalidate a
            // recognized pair. Never borrow identity from its nested commands.
            if (host == Host::Start && !entry.try_as<panes::MenuFlyoutSeparator>()) otherStartAction = true;
            continue;
        }
        const auto label = action.Text();
        const std::wstring_view text(label);
        if (host == Host::Start)
        {
            ++startActions;
            if (text == L"“开始”菜单设置" || text == L"开始菜单设置" || text == L"Start settings")
                startSettings = true;
            else if (auto move = StartMove(text)) moves |= move;
            else otherStartAction = true; // App commands have a separate owner.
        }
        else if (host == Host::Taskbar)
        {
            clock |= text == L"调整日期和时间" || text == L"Adjust date and time";
            notifications |= text == L"通知设置" || text == L"Notification settings";
            network |= text == L"网络和 Internet 设置" || text == L"Network and Internet settings";
            diagnose |= text == L"诊断网络问题" || text == L"Diagnose network problems";
            sound |= text == L"声音设置" || text == L"Sound settings";
            mixer |= text == L"打开音量合成器" || text == L"Open volume mixer";
        }
        else
        {
            auto id = xaml::Automation::AutomationProperties::GetAutomationId(action);
            if (id.empty()) id = action.Name();
            if (id == L"EditButton" && (text == L"编辑快速设置" || text == L"Edit quick settings")) edit = true;
            if (id == L"ContextMenuWiFiConnect" || id == L"ContextMenuWiFiDisconnect") wifi |= 1;
            if (id == L"ContextMenuWiFiProperties" || id == L"ContextMenuWiFiDelete") wifi |= 2;
        }
    }
    // Start offers only Move right for the first pinned folder.
    if (host == Host::Start)
        return !otherStartAction && ((startSettings && !moves) ||
            (!startSettings && ((startActions == 1 && moves == 4) || (moves && (moves & (moves - 1))))));
    return (clock && notifications) || (network && diagnose) ||
        (sound && mixer) || edit || wifi == 3;
}

enum class Part { None, Plate, Nested, Menu, JumpText, DetailPlate };
thread_local std::vector<winrt::weak_ref<xaml::FrameworkElement>> jumpTextRoots;
thread_local long lastBackdropSequence = 0;

// The calendar/notification region may replace its clear opening brush at
// first layout. Reassert it only during the existing short reveal window.
enum class PlateOpening : unsigned { Calendar, Notifications, Quick };

std::optional<PlateOpening> PlateOpeningKind(xaml::FrameworkElement const& item) noexcept
{
    try
    {
        if (!shell_host::FlyoutHost()) return std::nullopt;
        const auto name = item.Name();
        if (name == L"ControlCenterRegion") return PlateOpening::Quick;
        if (name == L"CalendarCenterGrid") return PlateOpening::Calendar;
        if (name == L"NotificationCenterGrid") return PlateOpening::Notifications;
    } catch (...) {}
    return std::nullopt;
}

void RecoverPlateOpening(xaml::FrameworkElement const& item, ULONGLONG now) noexcept;

void BindOpeningInk(xaml::FrameworkElement const& item, ULONGLONG now);

struct PlateOpeningWatch
{
    winrt::weak_ref<xaml::FrameworkElement> target;
    xaml::DependencyProperty property{nullptr};
    winrt::weak_ref<media::Brush> clearBrush;
    ULONGLONG deadline{};
};
thread_local std::array<PlateOpeningWatch, 3> plateOpeningWatches;
thread_local std::optional<winrt::event_token> plateOpeningRender;

void WatchPlateOpening(PlateOpening kind, xaml::FrameworkElement const& item,
    xaml::DependencyProperty const& property, media::Brush const& brush) noexcept
{
    try
    {
        auto& watch = plateOpeningWatches[static_cast<unsigned>(kind)];
        // Reused hosts can replace a plate on a later opening. Refresh the
        // brush without extending the current opening indefinitely.
        if (watch.target.get() != item || GetTickCount64() >= watch.deadline)
            watch.deadline = GetTickCount64() + 320;
        watch.target = winrt::make_weak(item);
        watch.property = property;
        watch.clearBrush = winrt::make_weak(brush);
        if (plateOpeningRender) return;
        plateOpeningRender = media::CompositionTarget::Rendering([](auto const&, auto const&) noexcept
        {
            const auto now = GetTickCount64();
            bool watching = false;
            for (auto const& entry : plateOpeningWatches)
            {
                if (!entry.deadline || now >= entry.deadline) continue;
                try
                {
                    const auto target = entry.target.get();
                    if (!target) continue;
                    watching = true;
                    const auto root = target.XamlRoot();
                    if (!target.IsLoaded() || !root || !root.IsHostVisible() ||
                        target.Visibility() != xaml::Visibility::Visible) continue;
                    BindOpeningInk(target, now);
                    const auto value = target.GetValue(entry.property).try_as<media::Brush>();
                    if (value && value == entry.clearBrush.get()) continue;
                    const auto solid = value.try_as<media::SolidColorBrush>();
                    if (solid && solid.Color().A <= (glass_optics::ClearHitFill >> 24)) continue;
                    if (value.try_as<media::ImageBrush>()) continue;
                    RecoverPlateOpening(target, now);
                } catch (...) {}
            }
            if (!watching && plateOpeningRender)
            {
                try { media::CompositionTarget::Rendering(*plateOpeningRender); } catch (...) {}
                plateOpeningRender.reset();
            }
        });
    } catch (...) {}
}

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
    if (entries.Size() > MenuScanLimit) return false;
    for (auto const& entry : entries)
        if (TaskbarSettingsEntry(entry.try_as<panes::MenuFlyoutItem>())) return true;
    return false;
}

bool ImeRoot(panes::MenuFlyoutPresenter const& presenter)
{
    if (!presenter) return false;
    const auto entries = presenter.Items();
    if (entries.Size() > MenuScanLimit) return false;
    // Match the two observed branch models plus the native toggle, not
    // the common popup class, arbitrary coordinates, or item count.
    unsigned labels = 0;
    bool toggle = false;
    for (auto const& entry : entries)
    {
        if (auto branch = entry.try_as<panes::MenuFlyoutSubItem>(); branch)
            labels |= ImeSubmenuLabel(branch.Text());
        if (entry.try_as<panes::ToggleMenuFlyoutItem>()) toggle = true;
    }
    return ConfirmedImeMenu(labels, toggle, EmptyTaskbarMenu(presenter));
}

bool SameImeBranch(panes::MenuFlyoutPresenter const& child, panes::MenuFlyoutSubItem const& branch)
{
    const auto visible = child.Items();
    const auto model = branch.Items();
    const auto count = visible.Size();
    if (!count || count > MenuScanLimit || count != model.Size()) return false;
    for (uint32_t i = 0; i < count; ++i)
        if (visible.GetAt(i) != model.GetAt(i).as<winrt::Windows::Foundation::IInspectable>()) return false;
    return true;
}

bool ImePopupPlacement(xaml::FrameworkElement const& item, RECT& bounds, float& scale, bool& recognized, HWND& matched, bool& child);
enum class PowerCommand { Other, Shutdown, Restart };

PowerCommand IsPowerCommand(panes::MenuFlyoutItem const& item)
{
    if (!item) return PowerCommand::Other;
    const auto label = item.Text();
    if (label == L"Shut down" || label == L"关机" || label == L"關機" ||
        label == L"更新并关机" || label == L"更新並關機" || label == L"Update and shut down") return PowerCommand::Shutdown;
    if (label == L"Restart" || label == L"重启" || label == L"重新启动" || label == L"重新啟動" ||
        label == L"更新并重启" || label == L"更新并重新启动" || label == L"更新並重新啟動" || label == L"Update and restart")
        return PowerCommand::Restart;
    return PowerCommand::Other;
}

bool StartPowerMenu(xaml::FrameworkElement const& item)
{
    const auto presenter = item.try_as<panes::MenuFlyoutPresenter>();
    if (!presenter) return false;
    const auto entries = presenter.Items();
    if (entries.Size() < 2 || entries.Size() > MenuScanLimit) return false;
    bool shutdown = false, restart = false;
    for (auto const& entry : entries)
    {
        const auto command = IsPowerCommand(entry.try_as<panes::MenuFlyoutItem>());
        shutdown |= command == PowerCommand::Shutdown;
        restart |= command == PowerCommand::Restart;
    }
    return shutdown && restart;
}

bool IsJumpList(xaml::FrameworkElement const& item)
{
    return item.Name() == L"JumpListRestyledAcrylic";
}

bool WinXMenu(xaml::FrameworkElement const& item)
{
    const auto presenter = item.try_as<panes::MenuFlyoutPresenter>();
    if (!presenter) return false;
    const auto entries = presenter.Items();
    if (entries.Size() < 3 || entries.Size() > MenuScanLimit) return false;
    unsigned found = 0;
    for (auto const& entry : entries)
    {
        if (auto branch = entry.try_as<panes::MenuFlyoutSubItem>())
            found |= WinXLabel(std::wstring_view(branch.Text()), true);
        else if (auto command = entry.try_as<panes::MenuFlyoutItem>())
            found |= WinXLabel(std::wstring_view(command.Text()), false);
    }
    return ConfirmedWinX(found, entries.Size());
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

// A dismiss window can intercept the entire calendar host, not just the
// rectangle of the keyboard chooser. Do not feed that transient window to the
// calendar backdrop sampler or mistake it for the calendar closing.
bool InputSwitcherOverlaps(RECT const& host)
{
    constexpr wchar_t const* classes[]{L"Shell_InputSwitchDismissOverlay", L"Shell_InputSwitchTopLevelWindow"};
    for (auto name : classes)
    {
        HWND overlay = nullptr;
        while ((overlay = FindWindowExW(nullptr, overlay, name, nullptr)))
        {
            RECT bounds{}, overlap{};
            DWORD cloaked = 0;
            if (IsWindowVisible(overlay) && InputSwitcherOwnsHit(overlay) &&
                (!(SUCCEEDED(DwmGetWindowAttribute(overlay, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)))) || !cloaked) &&
                GetWindowRect(overlay, &bounds) && IntersectRect(&overlap, &host, &bounds)) return true;
        }
    }
    return false;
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

bool WindowedMenuBounds(xaml::FrameworkElement const& item, RECT& bounds, float& scale,
    bool ime = false, RECT const* parent = nullptr, HWND parentWindow = nullptr, HWND* matched = nullptr, bool startApp = false)
{
    const auto root = item.XamlRoot();
    if (!root) return false;
    scale = static_cast<float>(root.RasterizationScale());
    const auto width = static_cast<LONG>(std::lround(item.ActualWidth() * scale));
    const auto height = static_cast<LONG>(std::lround(item.ActualHeight() * scale));
    if (width < 32 || height < 24) return false;
    HWND next = nullptr;
    LONG best = LONG_MAX;
    HWND winner = nullptr;
    const auto nearParent = [&](RECT const& popup) {
        const auto margin = static_cast<LONG>(std::lround(36.f * scale));
        if (!parent) return false;
        return popup.top < parent->bottom && popup.bottom > parent->top &&
            std::min(std::abs(popup.left - parent->right), std::abs(popup.right - parent->left)) <= margin;
    };
    while ((next = FindWindowExW(nullptr, next, L"Xaml_WindowedPopupClass", nullptr)))
    {
        DWORD cloaked = 0;
        RECT outer{};
        DWORD owner = 0;
        const auto thread = GetWindowThreadProcessId(next, &owner);
        if (!thread || owner != GetCurrentProcessId() || !IsWindowVisible(next) ||
            !GetWindowRect(next, &outer) ||
            (SUCCEEDED(DwmGetWindowAttribute(next, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) ||
            (parent ? !nearParent(outer) : (startApp ? thread != GetCurrentThreadId() : (!ime && !AdjacentToTaskbar(outer, thread, scale))))) continue;
        if (ime)
        {
            // This exception to the input overlay filter is only for a
            // confirmed IME presenter on this same Shell UI thread.
            if (thread != GetCurrentThreadId() || next == parentWindow) continue;
            const auto popupOwner = GetWindow(next, GW_OWNER);
            wchar_t ownerClass[64]{};
            GetClassNameW(popupOwner, ownerClass, ARRAYSIZE(ownerClass));
            const std::wstring_view cls(ownerClass);
            DWORD trayOwner = 0;
            const auto trayThread = GetWindowThreadProcessId(popupOwner, &trayOwner);
            const bool ownedByTray = trayOwner == owner && trayThread == thread &&
                (cls == L"Shell_TrayWnd" || cls == L"Shell_SecondaryTrayWnd");
            // The tray can slide off-screen while its owned IME menu
            // remains visible. Validate the owner without its position.
            if (!ownedByTray && !(parentWindow && popupOwner == parentWindow)) continue;
        }
        const auto x = outer.right - outer.left - width;
        const auto y = outer.bottom - outer.top - height;
        // Windowed XAML menus include a shadow gutter on all four sides.
        if (x < -2 || y < -2 || x > 40 * scale || y > 40 * scale) continue;
        const POINT center{(outer.left + outer.right) / 2, (outer.top + outer.bottom) / 2};
        if (GetAncestor(WindowFromPoint(center), GA_ROOT) != next || (!ime && HasInputMenuOverlay(thread))) continue;
        if ((ime || startApp) && winner) return false;
        const auto score = std::abs(x - y);
        if (score >= best) continue;
        best = score;
        winner = next;
        bounds = {outer.left + x / 2, outer.top + y / 2, outer.left + x / 2 + width, outer.top + y / 2 + height};
    }
    if (matched) *matched = winner;
    return winner != nullptr;
}

bool IsQuickPlate(winrt::hstring const& name) noexcept
{
    return name == L"ControlCenterRegion" || name == L"MediaTransportControlsRegion";
}

Placement ScreenBounds(xaml::FrameworkElement const& item, RECT& bounds, float& scale, bool windowedMenu,
    HWND* jumpHost = nullptr)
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
    const bool quickSettings = IsQuickPlate(name);
    const bool calendar = name == L"CalendarCenterGrid" || name == L"NotificationCenterGrid";
    const bool jumpList = IsJumpList(item);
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
        const bool inputOwnsHit = (quickSettings || calendar || jumpList) &&
            InputSwitcherOwnsHit(GetAncestor(hit, GA_ROOT));
        const bool inputOverlap = !inputOwnsHit &&
            ((calendar && InputSwitcherOverlaps(window)) || (jumpList && InputSwitcherOverlaps(bounds)));
        const auto resolved = ResolvePopupHit(calendar || jumpList, quickSettings,
            visibleOwner == owner, inputOwnsHit, inputOverlap);
        if (resolved == Placement::Visible)
        {
            if (jumpHost && GetAncestor(hit, GA_ROOT) == next) *jumpHost = next;
            return resolved;
        }
        if (resolved == Placement::OccludedByInput) placement = resolved;
        // Hit testing answers who is on top, not whether our menu closed.
        // Only keep a plate on its previously hit, still visible, non-cloaked
        // host. A new window of the same size cannot inherit this permission.
        else if (jumpHost && *jumpHost == next && visibleOwner && visibleOwner != owner)
            placement = Placement::CoveredJump;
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
    winrt::weak_ref<xaml::DependencyObject> element;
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

// Callers choose eligible controls and whether to preserve native opacity.
class ForegroundBrushes
{
    std::vector<TextColor> entries;

    auto Find(xaml::DependencyObject const& element, xaml::DependencyProperty const& property)
    {
        return std::find_if(entries.begin(), entries.end(), [&](auto const& entry) {
            return entry.property == property && entry.element.get() == element;
        });
    }

public:
    static constexpr winrt::Windows::UI::Color Light{255,250,251,253}, Dark{255,18,24,34};

    bool Empty() const noexcept { return entries.empty(); }

    bool Changed() const
    {
        for (const auto& e : entries)
            if (auto item = e.element.get(); !item || item.ReadLocalValue(e.property) != e.applied) return true;
        return false;
    }

    void RemoveExpired()
    {
        std::erase_if(entries, [](auto const& entry) { return !entry.element.get(); });
    }

    void Remove(xaml::DependencyObject const& element, xaml::DependencyProperty const& property)
    {
        if (auto found = Find(element, property); found != entries.end())
        {
            found->Restore();
            entries.erase(found);
        }
    }

    template<typename AllowNewBrush>
    bool Apply(xaml::DependencyObject const& element, xaml::DependencyProperty const& property,
        winrt::Windows::UI::Color color, bool preserveAlpha, AllowNewBrush const& allowNewBrush)
    {
        auto found = Find(element, property);
        const auto current = element.ReadLocalValue(property);
        if (found != entries.end() && found->applied && current == found->applied)
        {
            if (preserveAlpha) color.A = found->applied.Color().A;
            if (found->applied.Color() != color) found->applied.Color(color);
            return true;
        }

        const auto opacity = allowNewBrush(current, color);
        if (!opacity) return false;
        const auto brush = media::SolidColorBrush(color);
        if (*opacity != 1.) brush.Opacity(*opacity);
        element.SetValue(property, brush);
        if (found == entries.end()) entries.push_back({winrt::make_weak(element), property, current, brush});
        else { found->original = current; found->applied = brush; }
        return true;
    }

    void Apply(xaml::DependencyObject const& element, xaml::DependencyProperty const& property,
        winrt::Windows::UI::Color color)
    {
        Apply(element, property, color, false, [](auto const&, auto&) -> std::optional<double> { return 1.; });
    }

    void Prune(std::vector<xaml::FrameworkElement> const& kept)
    {
        std::erase_if(entries, [&](auto const& entry) {
            const auto node = entry.element.get();
            if (node && std::find(kept.begin(), kept.end(), node) != kept.end()) return false;
            try { entry.Restore(); } catch (...) {}
            return true;
        });
    }

    void Reset() noexcept
    {
        for (auto const& entry : entries) try { entry.Restore(); } catch (...) {}
        entries.clear();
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

void PreparePanelOutline(xaml::FrameworkElement const& item, std::vector<ChromeOverride>& chrome, bool plate)
{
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

enum class SelectionScope { Default, InputSwitcher };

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

    void Bind(xaml::FrameworkElement const& root, bool jumpList, bool quickSettings,
        SelectionScope scope = SelectionScope::Default)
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

        if (scope == SelectionScope::InputSwitcher)
        {
            unsigned remaining = 240;
            const auto visitRows = [&](auto&& self, xaml::DependencyObject const& node, unsigned depth) -> void {
                if (!node || depth > 12 || !remaining) return;
                --remaining;
                if (depth)
                    if (auto row = node.try_as<xaml::FrameworkElement>(); row && row.IsLoaded() &&
                        row.Visibility() == xaml::Visibility::Visible &&
                        SwitcherListRow(bool(row.try_as<panes::ListViewItem>() || row.try_as<primitives::ToggleButton>()),
                            row.ActualWidth(), row.ActualHeight(), root.ActualWidth(), root.ActualHeight()))
                    {
                        if (std::none_of(items.begin(), items.end(),
                            [&](auto const& entry) { return entry.element.get() == row; }))
                            items.push_back({winrt::make_weak(row), glass_optics::GlintShape::Button, {}});
                        return; // Never attach to the radio indicator or text inside the row.
                    }
                for (int n = 0, count = media::VisualTreeHelper::GetChildrenCount(node); n < count && remaining; ++n)
                    self(self, media::VisualTreeHelper::GetChild(node, n), depth + 1);
            };
            visitRows(visitRows, root, 0);
            return; // Native row resources, state brushes and selection setters remain untouched.
        }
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
        POINT mouse, ULONGLONG now, bool lightSurface, bool jumpList, bool quickSettings,
        SelectionScope scope = SelectionScope::Default)
    {
        if (now >= nextScan)
        {
            nextScan = now + (quickSettings ? 100 : 160);
            Bind(root, jumpList, quickSettings, scope);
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
                auto selected = (row && row.IsSelected()) || (control && control.FocusState() == xaml::FocusState::Keyboard);
                if (scope == SelectionScope::InputSwitcher)
                    if (const auto toggle = element.try_as<primitives::ToggleButton>())
                        if (const auto state = toggle.IsChecked(); state && state.Value()) selected = true;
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

struct QuickTileIdleFill
{
    std::vector<winrt::weak_ref<primitives::ToggleButton>> owned;
    media::SolidColorBrush clear{{0, 255, 255, 255}};
    ULONGLONG next{};
    xaml::ElementTheme theme{xaml::ElementTheme::Default};
    bool parked{};
    ~QuickTileIdleFill() { Reset(); }

    static bool ObservedWhite(media::Brush const& brush)
    {
        const auto solid = brush.try_as<media::SolidColorBrush>();
        if (!solid) return false;
        const auto c = solid.Color();
        return c.A == 0xb3 && c.R == 255 && c.G == 255 && c.B == 255 && solid.Opacity() == 1;
    }

    void Restore(primitives::ToggleButton const& button) const noexcept
    {
        try {
            const auto property = panes::Control::BackgroundProperty();
            if (button && button.ReadLocalValue(property) == clear) button.ClearValue(property);
        } catch (...) {}
    }

    void Reset() noexcept
    {
        for (const auto& entry : owned) Restore(entry.get());
        owned.clear();
        next = 0;
    }

    void Update(xaml::FrameworkElement const& plate, bool keepOnly = false, bool transitionPass = false)
    {
        const auto now = GetTickCount64();
        if (!transitionPass && now < next && parked == keepOnly) return;
        parked = keepOnly;
        next = now + 55;
        HIGHCONTRASTW contrast{sizeof(HIGHCONTRASTW)};
        if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) ||
            (contrast.dwFlags & HCF_HIGHCONTRASTON))
        {
            Reset();
            next = now + 250;
            return;
        }
        const auto root = plate.IsLoaded() ? plate.XamlRoot() : xaml::XamlRoot{nullptr};
        const auto currentTheme = plate.ActualTheme();
        if (!root || theme != currentTheme)
        {
            Reset();
            theme = currentTheme;
            next = now + 55;
            if (!root || keepOnly) return;
        }
        const auto property = panes::Control::BackgroundProperty();
        if (keepOnly)
        {
            // A temporary cover or warm close is not ownership loss. Do not
            // discover or write to covered controls. Retire detached objects.
            std::erase_if(owned, [&](auto const& entry) {
                auto btn = entry.get();
                if (btn && btn.IsLoaded() && btn.IsEnabled() && btn.XamlRoot() == root &&
                    btn.ReadLocalValue(property) == clear) return false;
                Restore(btn);
                return true;
            });
            return;
        }
        std::vector<primitives::ToggleButton> keep;
        const auto inspect = [&](panes::GridViewItem const& tile) {
            if (tile.IsSelected() || !tile.IsEnabled() || !tile.IsLoaded() || tile.ActualWidth() < 66 ||
                tile.ActualWidth() > 160 || tile.ActualHeight() < 55 || tile.ActualHeight() > 132) return;
            primitives::ToggleButton main{nullptr}, arrow{nullptr};
            bool ambiguous = false;
            unsigned nodes = 0;
            const auto visit = [&](auto&& self, xaml::DependencyObject const& node, unsigned depth) -> void {
                if (!node || ambiguous) return;
                if (depth > 28 || ++nodes > 180) { ambiguous = true; return; }
                if (auto e = node.try_as<xaml::FrameworkElement>())
                {
                    if (e.Visibility() != xaml::Visibility::Visible || e.try_as<panes::Page>() ||
                        e.try_as<panes::Frame>()) return;
                    if (auto button = e.try_as<primitives::ToggleButton>())
                    {
                        if (std::wstring_view(winrt::get_class_name(button)) != L"QuickActions.AccessibleToggleButton")
                            { ambiguous = true; return; }
                        if (e.Name() == L"SplitL2Button")
                        {
                            if (arrow) ambiguous = true;
                            else arrow = button;
                        }
                        else
                        {
                            const auto id = xaml::Automation::AutomationProperties::GetAutomationId(e);
                            if (main || !std::wstring_view(id).starts_with(L"Microsoft.QuickAction.") ||
                                id == L"Microsoft.QuickAction.Cast") ambiguous = true;
                            else main = button;
                        }
                        return;
                    }
                }
                for (int i = 0, n = media::VisualTreeHelper::GetChildrenCount(node); i < n && !ambiguous; ++i)
                    self(self, media::VisualTreeHelper::GetChild(node, i), depth + 1);
            };
            visit(visit, tile, 0);
            if (!main || ambiguous) return;
            if (!arrow && main.ActualWidth() < tile.ActualWidth() * .75) return;
            if (arrow && (media::VisualTreeHelper::GetParent(main) != media::VisualTreeHelper::GetParent(arrow) ||
                main.ActualWidth() + arrow.ActualWidth() < tile.ActualWidth() * .75)) return;
            const auto eligible = [&](primitives::ToggleButton const& btn) -> bool {
                const auto state = btn.IsChecked();
                if (!state || !btn.IsEnabled() || !btn.IsLoaded() || btn.XamlRoot() != root ||
                    btn.ActualWidth() < 22 || btn.ActualWidth() > 160 ||
                    btn.ActualHeight() < 28 || btn.ActualHeight() > 72) return false;
                if (media::VisualTreeHelper::GetChildrenCount(btn) != 1) return false;
                const auto presenter = media::VisualTreeHelper::GetChild(btn, 0).try_as<panes::ContentPresenter>();
                if (!presenter || presenter.Name() != L"ContentPresenter" ||
                    std::abs(presenter.ActualWidth() - btn.ActualWidth()) > 2 ||
                    std::abs(presenter.ActualHeight() - btn.ActualHeight()) > 2) return false;
                const auto local = btn.ReadLocalValue(property);
                // Preserve the presenter's native template binding and state setters. Only the
                // verified default source property can be overridden, never the presenter itself.
                const auto painted = presenter.Background();
                if (local == clear)
                {
                    // Pointer/press/focus state brushes belong to the template.
                    // Don't clear our default merely because one takes over.
                    if (!state.Value()) return true;
                    // Keep only if the selected native brush can still show;
                    // fail back to the native default on an unknown template.
                    const auto selected = painted.try_as<media::SolidColorBrush>();
                    if (!selected) return false;
                    const auto c = selected.Color();
                    return c.A >= 220 && (std::max)({c.R,c.G,c.B}) - (std::min)({c.R,c.G,c.B}) >= 40;
                }
                return !state.Value() && !btn.IsPressed() && !btn.IsPointerOver() &&
                    btn.FocusState() != xaml::FocusState::Keyboard &&
                    local == xaml::DependencyProperty::UnsetValue() && ObservedWhite(btn.Background()) &&
                    ObservedWhite(painted);
            };
            if (!eligible(main) || (arrow && !eligible(arrow))) return;
            const auto apply = [&](primitives::ToggleButton const& btn) {
                keep.push_back(btn);
                if (btn.ReadLocalValue(property) == clear) return;
                owned.push_back(winrt::make_weak(btn));
                btn.Background(clear);
            };
            apply(main);
            if (arrow) apply(arrow);
        };
        unsigned total{}, tiles{};
        const auto scan = [&](auto&& self, xaml::DependencyObject const& node, unsigned depth, bool l1) -> void {
            if (!node || depth > 23 || ++total > 450 || tiles >= 18) return;
            if (auto e = node.try_as<xaml::FrameworkElement>())
            {
                if (e.Name() == L"L2Frame" || e.try_as<panes::Frame>() || (l1 && e.try_as<panes::Page>()) ||
                    e.Visibility() != xaml::Visibility::Visible) return;
                l1 = l1 || e.Name() == L"L1Grid";
                if (l1) if (auto tile = e.try_as<panes::GridViewItem>()) { ++tiles; inspect(tile); return; }
            }
            for (int i = 0, n = media::VisualTreeHelper::GetChildrenCount(node); i < n && total < 450 && tiles < 18; ++i)
                self(self, media::VisualTreeHelper::GetChild(node, i), depth + 1, l1);
        };
        scan(scan, plate, 0, false);
        std::erase_if(owned, [&](auto const& entry) {
            if (auto btn = entry.get()) {
                if (std::find(keep.begin(), keep.end(), btn) != keep.end()) return false;
                Restore(btn);
            }
            return true;
        });
    }
};

#include "QuickSettingsDecoration.inl"

bool MeasurePopupRim(glass_optics::Backdrop& backdrop, RECT const& bounds, float scale)
{
    auto area = bounds;
    const auto padding = static_cast<LONG>(std::ceil(26.f * scale));
    InflateRect(&area, padding, padding);
    MONITORINFO monitor{sizeof(MONITORINFO)};
    if (GetMonitorInfoW(MonitorFromRect(&bounds, MONITOR_DEFAULTTONEAREST), &monitor))
        IntersectRect(&area, &area, &monitor.rcMonitor);
    return backdrop.CaptureSmallRegion(area) && backdrop.Contains(bounds);
}

// A successful screen copy in the Start host can still yield an RGB-zero
// exterior. Do not turn that missing image into a translucent black lens.
// Ignore alpha, menu text and the old rim. Even a dark nonzero sample counts.
bool PowerExterior(glass_optics::Backdrop const& frame, RECT bounds, float scale) noexcept
{
    if (!frame.Contains(bounds)) return false;
    const auto color = [&](LONG x, LONG y)
    {
        if (!PtInRect(&frame.bounds, {x, y})) return false;
        const auto p = frame.Pixel(x, y);
        return p[0] || p[1] || p[2];
    };
    for (const auto distance : {2.f, 10.f})
    {
        const auto pad = std::lround(distance * scale);
        for (auto y = bounds.top; y < bounds.bottom; y += 4)
            if (color(bounds.left - pad, y) || color(bounds.right - 1 + pad, y)) return true;
        for (auto x = bounds.left; x < bounds.right; x += 4)
            if (color(x, bounds.top - pad) || color(x, bounds.bottom - 1 + pad)) return true;
    }
    return false;
}

const glass_optics::Backdrop* PowerSource(glass_optics::Backdrop const& local,
    glass_optics::Backdrop const* fresh, RECT bounds, float scale) noexcept
{
    if (PowerExterior(local, bounds, scale)) return &local;
    if (fresh && PowerExterior(*fresh, bounds, scale)) return fresh;
    return nullptr;
}

unsigned int PanelBodyColor(Appearance const& appearance, bool dark, bool popup) noexcept
{
    if (appearance.tint) return appearance.tint & 0xffffffu;
    if (popup) return dark ? 0x152536u : 0xc0cdddu;
    return dark ? 0x23344au : 0xd9e8f5u;
}

float MixBodyBrightness(float sampled, unsigned int rgb, unsigned int alpha) noexcept;
float PopupRimBrightness(glass_optics::Backdrop const& backdrop, RECT const& bounds, float scale) noexcept;

// Inline runs are not visual children. Only lease their explicit neutral brushes.
// Inherited runs follow TextBlock. Native links, bindings and accent ink stay native.
void VisitInlineForeground(ForegroundBrushes& colors, xaml::Documents::InlineCollection const& inlines,
    winrt::Windows::UI::Color ink, bool accent)
{
    namespace doc = xaml::Documents;
    const auto property = doc::TextElement::ForegroundProperty();
    for (auto const& part : inlines)
    {
        if (part.try_as<doc::Hyperlink>()) continue;
        auto span = part.try_as<doc::Span>();
        if (!span && !part.try_as<doc::Run>()) continue;
        if (accent) colors.Remove(part, property);
        else if (part.ReadLocalValue(property) != xaml::DependencyProperty::UnsetValue())
            colors.Apply(part, property, ink, true, [](auto const& local, auto& color) -> std::optional<double> {
                const auto brush = local.template try_as<media::SolidColorBrush>();
                if (!brush || brush.Opacity() <= 0) return {};
                const auto c = brush.Color();
                if (!c.A || (std::max)({c.R,c.G,c.B}) - (std::min)({c.R,c.G,c.B}) > 28) return {};
                color.A = c.A;
                return brush.Opacity();
            });
        if (span) VisitInlineForeground(colors, span.Inlines(), ink, accent);
    }
}

void VisitPopupForeground(ForegroundBrushes& textColors, xaml::DependencyObject const& node,
    bool lightText, float brightness, bool quickSettings, bool jumpList, unsigned& visited,
    int depth = 0, ForegroundGroup group = ForegroundGroup::Panel)
{
    constexpr auto lightInk = ForegroundBrushes::Light, darkInk = ForegroundBrushes::Dark;
    const auto panelInk = lightText ? lightInk : darkInk;
    const auto apply = [&](xaml::FrameworkElement const& element, xaml::DependencyProperty const& property,
        winrt::Windows::UI::Color value, bool colored) {
        if (colored) textColors.Remove(element, property);
        else textColors.Apply(element, property, value);
    };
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
        const auto label = element.try_as<panes::TextBlock>();
        if (label) property = panes::TextBlock::ForegroundProperty();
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
        if (label) VisitInlineForeground(textColors, label.Inlines(), ink, colored);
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
        VisitPopupForeground(textColors, media::VisualTreeHelper::GetChild(node, i),
            lightText, brightness, quickSettings, jumpList, visited, depth + 1, group);
}

#include "InputSwitcherGlass.inl"

float MixBodyBrightness(float sampled, unsigned int rgb, unsigned int alpha) noexcept
{
    const auto base = (.2126f * ((rgb >> 16) & 255) + .7152f * ((rgb >> 8) & 255) + .0722f * (rgb & 255)) / 255.f;
    return std::lerp(sampled, base, alpha / 255.f);
}

float PopupRimBrightness(glass_optics::Backdrop const& backdrop, RECT const& bounds, float scale) noexcept
{
    return backdrop.SurroundingBrightness(bounds, static_cast<int>(std::lround(18.f * scale)));
}

void QueueJumpForeground(xaml::FrameworkElement const& item, ULONGLONG now) noexcept;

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
    std::unique_ptr<QuickTileIdleFill> quickTileIdleFill;
    bool taskbarMenu = false, windowedMenu = false, startPowerMenu = false;
    bool confirmedTaskbarContext = false, confirmedWinX = false, startApp = false;
    std::optional<Host> contextHost;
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
    ForegroundBrushes textColors;
    TextTone textTone;
    std::optional<bool> quickInk;
    RECT quickBounds{};
    float quickScale{};
    ULONGLONG nextOpeningInk = 0, openingInkUntil = 0;
    ULONGLONG nextTextPass = 0;
    ULONGLONG placementLostAt = 0;
    RECT toneBounds{};
    long sequenceAtOpening = 0;
    ULONGLONG revealDeadline = 0;
    bool openingClear = false;
    bool standbyClear = false;
    xaml::FrameworkElement::LayoutUpdated_revoker firstLayout;
    ULONGLONG layoutDeadline = 0;
    std::optional<bool> jumpOpeningInk;
    bool jumpInkMeasured = false;
    JumpVisibility jumpVisibility;
    HWND jumpHost{};
    bool imePaint = false, imePrimed = false;
    sub_rim::Binding imeTrial;
    sub_rim::HostedBinding menuRim;
    std::unique_ptr<sub_rim::GridPlate> mainPlate;
    struct BranchTheme
    {
        winrt::weak_ref<panes::MenuFlyoutSubItem> item;
        xaml::ElementTheme original, applied;
    };
    std::vector<BranchTheme> branchThemes;

    // The expanded visual state takes its foreground from the branch's theme.
    // Keep the presenter's own theme (and therefore the glass tint) unchanged.
    void MatchImeBranches(xaml::FrameworkElement const& background, bool lightInk)
    {
        const auto menu = background.try_as<panes::MenuFlyoutPresenter>();
        if (!ImeRoot(menu)) return;
        const auto theme = lightInk ? xaml::ElementTheme::Dark : xaml::ElementTheme::Light;
        for (auto const& entry : menu.Items())
        {
            const auto branch = entry.try_as<panes::MenuFlyoutSubItem>();
            if (!branch || !ImeSubmenuLabel(branch.Text())) continue;
            const auto current = branch.RequestedTheme();
            if (current == theme) continue;
            auto found = std::find_if(branchThemes.begin(), branchThemes.end(),
                [&](auto const& saved) { return saved.item.get() == branch; });
            if (found == branchThemes.end())
                branchThemes.push_back({winrt::make_weak(branch), current, theme});
            else
            {
                if (current != found->applied) found->original = current;
                found->applied = theme;
            }
            branch.RequestedTheme(theme);
        }
    }
    ULONGLONG imeMissingAt = 0;

    bool RecognizeMenu(xaml::FrameworkElement const& item)
    {
        RECT bounds{};
        float scale = 1.f;
        // Geometry only locates an already identified popup. IME has its own verified path.
        if (taskbarMenu && !confirmedTaskbarContext && !confirmedWinX && !imePaint && !imePrimed)
            return false;
        windowedMenu = taskbarMenu && WindowedMenuBounds(item, bounds, scale);
        return contextHost || startApp || startPowerMenu || confirmedTaskbarContext || confirmedWinX || imePaint || imePrimed || NativeMenu(item);
    }

    bool KeepsClearWhileHidden() const noexcept
    {
        return part == Part::Plate || contextHost || startApp || startPowerMenu || confirmedTaskbarContext || confirmedWinX;
    }

    bool OwnsEarlyMaterial(xaml::FrameworkElement const& item) const
    {
        // Detail handoffs intentionally keep the primary underlay; do not attach a second body.
        if (part == Part::Menu) return contextHost || startApp || startPowerMenu || confirmedTaskbarContext || confirmedWinX;
        return part == Part::Plate && PlateOpeningKind(item).has_value();
    }

    bool UsesMenuBody() const noexcept
    {
        return contextHost || startApp || startPowerMenu || confirmedTaskbarContext || confirmedWinX || imePaint || imePrimed;
    }

    // The first layout can precede both a usable HWND and screen-space bounds.
    // A panel-local blur rides the slide animation, even before the first poll.
    bool InsidePlate(xaml::FrameworkElement const& item) const
    {
        if (part != Part::Plate || !MovingPlate(item.Name())) return false;
        if (item.try_as<panes::Grid>()) return true;
        auto border = item.try_as<panes::Border>();
        return border && border.Child().try_as<panes::Grid>();
    }

    bool EnsureBodyBlur(xaml::FrameworkElement const& item, int blur)
    {
        if (blur <= 0) { frost.reset(); return true; }
        if (!frost) frost = std::make_unique<glass_optics::SurfaceBlur>();
        return frost->Apply(item, blur, material_protocol::PanelRadius, UsesMenuBody() || InsidePlate(item));
    }

    static unsigned int PopupBody(Appearance const& appearance, bool dark, bool popup) noexcept
    {
        const auto opacity = appearance.bodyOpacity;
        const auto alpha = static_cast<unsigned int>(std::lround(opacity * 2.55f));
        return alpha ? PanelBodyColor(appearance, dark, popup) | (alpha << 24) : glass_optics::ClearHitFill;
    }

    bool SetOpeningBrush(xaml::FrameworkElement const& item)
    {
        auto fill = glass_optics::ClearHitFill;
        if (OwnsEarlyMaterial(item) || UsesMenuBody())
        {
            const auto relay = shell_host::FindRelay();
            if (!relay) return false;
            const auto appearance = IsJumpList(item) ? shell_host::ReadMenuAppearance(relay, shell_host::MenuGroup::Jump) :
                (imePrimed || imePaint) ? shell_host::ReadMenuAppearance(relay, shell_host::MenuGroup::Ime) :
                shell_host::ReadPopupAppearance(relay, usePopupAppearance);
            if (UsesMenuBody() && appearance.blur > 0)
            {
                if (!frost) frost = std::make_unique<glass_optics::SurfaceBlur>();
                frost->PrimeMenu(item, appearance.blur, material_protocol::PanelRadius);
            }
            else if (!EnsureBodyBlur(item, appearance.blur)) return false;
            const auto dark = item.Name() == L"ControlCenterRegion" && appearance.textTone != 0
                ? appearance.textTone == 1 : item.ActualTheme() == xaml::ElementTheme::Dark;
            fill = PopupBody(appearance, dark, usePopupAppearance);
        }
        Set(item, media::SolidColorBrush({static_cast<uint8_t>(fill >> 24),
            static_cast<uint8_t>(fill >> 16), static_cast<uint8_t>(fill >> 8), static_cast<uint8_t>(fill)}));
        if (part == Part::Plate)
            if (const auto panel = PlateOpeningKind(item))
                WatchPlateOpening(*panel, item, property, latest);
        return true;
    }

    void BeginClearOpening(xaml::FrameworkElement const& item, ULONGLONG now)
    {
        standbyClear = false;
        openingClear = true;
        sequenceAtOpening = lastBackdropSequence;
        nextOpeningInk = 0;
        if (part == Part::Plate)
            if (const auto kind = PlateOpeningKind(item))
            {
                // A standby brush can be much older than this activation.
                // Re-arm once for this reveal, not on each paint.
                openingInkUntil = now + 420;
                plateOpeningWatches[static_cast<unsigned>(*kind)].deadline = openingInkUntil;
                WatchPlateOpening(*kind, item, property, latest);
            }
        revealDeadline = now + 240;
        openingBindDeadline = revealDeadline;
        if (IsJumpList(item))
        {
            jumpOpeningInk.reset();
            jumpInkMeasured = false;
            QueueJumpForeground(item, now);
        }
    }

    void CoverOpening(xaml::FrameworkElement const& item, ULONGLONG now)
    {
        if (revealDeadline || latest) return;
        // The power and empty-taskbar menu models can identify their presenters
        // before visibility, without modifying other Start flyouts.
        if (part != Part::Plate && part != Part::DetailPlate && (part != Part::Menu ||
            (!(taskbarMenu && EmptyTaskbarMenu(item)) && !RecognizeMenu(item)))) return;
        if (!SetOpeningBrush(item)) return;
        BeginClearOpening(item, now);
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
        PreparePanelOutline(item, chrome, part != Part::Nested);
    }

    std::optional<bool> JumpOpeningInk(int preferred)
    {
        if (preferred) return TextTone::SharedInk(preferred, 0);
        if (!jumpOpeningInk)
            jumpOpeningInk = TextTone::SharedInk(0, static_cast<int>(shell_host::GetTaskbarTone()));
        return jumpOpeningInk;
    }

    void PrimeSharedJumpInk(xaml::FrameworkElement const& plate, Appearance const& appearance, ULONGLONG now)
    {
        if (!openingClear || jumpInkMeasured) return;
        const auto tone = JumpOpeningInk(appearance.textTone);
        const auto root = TextRoot(plate, true);
        if (!tone || !root || root.Name() != L"JumpListGrid") return;
        nextTextPass = 0;
        PaintText(plate, root, now, *tone, *tone ? .2f : .8f, true);
    }

    bool PrimeJumpForeground(xaml::FrameworkElement const& plate, Appearance const& appearance, ULONGLONG now)
    {
        if (!openingClear) return true;
        if (appearance.textTone == 0 && JumpOpeningInk(0))
        {
            // The rendering callback can bind newly materialized rows, but
            // an opening backdrop must not veto an available inherited tone.
            PrimeSharedJumpInk(plate, appearance, now);
            return false;
        }
        const auto root = TextRoot(plate, true);
        if (!root || root.Name() != L"JumpListGrid" || !plate.IsLoaded())
        {
            PrimeSharedJumpInk(plate, appearance, now);
            return false;
        }
        const auto dark = plate.ActualTheme() == xaml::ElementTheme::Dark;
        RECT bounds{};
        float scale = 1.f;
        std::optional<float> brightness;
        if (appearance.textTone == 0)
        {
            if (ScreenBounds(plate, bounds, scale, false) != Placement::Visible ||
                (!backdrop.Contains(bounds) && !MeasurePopupRim(backdrop, bounds, scale)))
            {
                PrimeSharedJumpInk(plate, appearance, now);
                return false;
            }
            const auto alpha = static_cast<unsigned int>(std::max(3l, std::lround(appearance.bodyOpacity * 2.55f)));
            brightness = MixBodyBrightness(PopupRimBrightness(backdrop, bounds, scale),
                PanelBodyColor(appearance, dark, true), alpha);
        }
        const auto tone = textTone.Update(appearance.textTone, brightness, now, !EqualRect(&toneBounds, &bounds),
            JumpOpeningInk(appearance.textTone));
        toneBounds = bounds;
        if (!tone) return false;
        nextTextPass = 0;
        jumpInkMeasured = PaintText(plate, root, now, *tone, brightness.value_or(dark ? .2f : .8f), true);
        return jumpInkMeasured;
    }

    bool PaintText(xaml::FrameworkElement const& background, xaml::FrameworkElement const& root, ULONGLONG now,
        bool lightText, float brightness, bool jumpList)
    {
        if (now < nextTextPass) return !textColors.Empty();
        nextTextPass = now + (textTone.InOpening(now) ? 0 : 110);
        textColors.RemoveExpired();
        const bool quickSettings = background.Name() == L"ControlCenterRegion";
        if (imePaint) MatchImeBranches(background, lightText);
        unsigned visited = 0;
        if (root) VisitPopupForeground(textColors, root, lightText, brightness, quickSettings, jumpList, visited);
        if (jumpList)
        {
            std::erase_if(jumpTextRoots, [](auto const& entry) { return !entry.get(); });
            for (auto const& entry : jumpTextRoots)
                if (auto row = entry.get(); row && row != root && row.IsLoaded() && row.XamlRoot() == background.XamlRoot())
                    VisitPopupForeground(textColors, row, lightText, brightness, quickSettings, jumpList, visited);
        }
        if (textColors.Empty()) nextTextPass = 0;
        return !textColors.Empty();
    }

    void Reset(xaml::FrameworkElement const& item, bool preserveQuickTiles = false)
    {
        imeTrial.Clear();
        menuRim.Clear();
        mainPlate.reset();
        revealDeadline = 0;
        // Do not let IME foreground outlive our plate on a native fallback.
        if (imePaint) textColors.Reset();
        for (auto const& saved : branchThemes)
            if (const auto branch = saved.item.get(); branch && branch.RequestedTheme() == saved.applied)
                branch.RequestedTheme(saved.original);
        branchThemes.clear();
        if (latest && item.ReadLocalValue(property) == latest)
        {
            if (old == xaml::DependencyProperty::UnsetValue()) item.ClearValue(property);
            else item.SetValue(property, old);
        }
        frost.reset();
        if (selection) selection->Reset();
        if (!preserveQuickTiles) quickTileIdleFill.reset();
        windowedMenu = false;
        openingClear = false;
        standbyClear = false;
        imePaint = imePrimed = false;
        imeMissingAt = 0;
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
        textColors.Reset();
        textTone = {};
        quickInk.reset();
        openingInkUntil = 0;
        quickScale = 0;
        toneBounds = {};
        nextTextPass = 0;
        placementLostAt = 0;
        jumpHost = nullptr;
        latest = nullptr;
    }

    void UpdateQuickTiles(xaml::FrameworkElement const& item, bool keepOnly = false, bool transitionPass = false) noexcept
    {
        try {
            if (part != Part::Plate || item.Name() != L"ControlCenterRegion") return;
            if (!quickTileIdleFill && !keepOnly) quickTileIdleFill = std::make_unique<QuickTileIdleFill>();
            if (quickTileIdleFill) quickTileIdleFill->Update(item, keepOnly, transitionPass);
        } catch (...) { quickTileIdleFill.reset(); }
    }

    void Paint(bool enabled, Appearance const& appearance, glass_optics::Backdrop const* screen, StartBackdrop start = {})
    {
        auto item = element.get();
        if (!item) return;
        // A recycled presenter must qualify again before inheriting a popup style.
        if (enabled && ((startApp && !IsStartAppPresenter(item)) ||
            (contextHost && !ContextCommands(*contextHost, item.try_as<panes::MenuFlyoutPresenter>()))))
        {
            if (latest) Reset(item);
            startApp = false;
            contextHost.reset();
            return;
        }
        const auto now = GetTickCount64();
        const bool nativeQuickSettings = part == Part::DetailPlate ||
            (part == Part::Plate && item.Name() == L"ControlCenterRegion");
        const bool jumpList = IsJumpList(item);
        if (jumpList && enabled && jumpVisibility.suspended)
        {
            RECT restored{};
            float scale{};
            if (!item.IsLoaded() || item.Visibility() != xaml::Visibility::Visible ||
                !jumpVisibility.CanResume(ScreenBounds(item, restored, scale, false))) return;
        }
        const bool earlyPanelBody = enabled && KeepsClearWhileHidden();
        const auto root = enabled && item.IsLoaded() ? item.XamlRoot() : xaml::XamlRoot{nullptr};
        const bool loaded = static_cast<bool>(root);
        RECT imeBounds{};
        float imeScale = 1.f;
        bool imeRecognized = false, imeChild = false; HWND imeHwnd = nullptr;
        const bool imePlaced = loaded && part == Part::Menu && taskbarMenu &&
            item.Visibility() == xaml::Visibility::Visible &&
            ImePopupPlacement(item, imeBounds, imeScale, imeRecognized, imeHwnd, imeChild);
        const auto imeGpu = enabled && imePlaced &&
            imeTrial.Update(shell_host::FindRelay(), imeHwnd, imeBounds,
                imeChild ? sub_rim::Role::ImeChild : sub_rim::Role::Ime);
        if (!enabled || !imePlaced) imeTrial.Clear();
        const bool visible = imePlaced || (loaded && root.IsHostVisible() &&
            (!earlyPanelBody || item.Visibility() == xaml::Visibility::Visible));
        if (enabled && (imePaint || imePrimed) && !imePlaced)
        {
            if (imePaint)
            {
                if (!imeMissingAt) imeMissingAt = now;
                if (KeepImeDuringClose(now - imeMissingAt)) return;
            }
            else if (now < revealDeadline) return;
            Reset(item);
            return;
        }
        imeMissingAt = 0;
        if (earlyPanelBody && loaded && !visible)
        {
            // A warm reopen may reuse the same plate without a new Add callback.
            // Retire old optics while hidden, but leave a clear brush ready for
            // the next compositor frame. Disabled/unloaded paths restore it.
            if (!standbyClear)
            {
                Reset(item, nativeQuickSettings);
                standbyClear = SetOpeningBrush(item);
            }
            if ((contextHost || startApp || startPowerMenu || confirmedTaskbarContext || confirmedWinX || jumpList) && item.GetValue(property) != latest) SetOpeningBrush(item);
            if (nativeQuickSettings) UpdateQuickTiles(item, true);
            return;
        }
        if (!enabled || !visible)
        {
            if (enabled && !standbyClear && revealDeadline && now < revealDeadline && (!latest || openingClear)) return;
            Reset(item);
            return;
        }

        if (imeRecognized && !imePlaced)
        {
            if (latest) Reset(item);
            return;
        }
        if (imePlaced && !imePaint)
        {
            if (latest && !imePrimed) Reset(item);
            imePaint = true;
            if (!imePrimed || item.GetValue(property) != latest) SetOpeningBrush(item);
            BeginClearOpening(item, now);
        }
        if (standbyClear)
        {
            BeginClearOpening(item, now);
        }
        if (part == Part::Menu && !latest && !(taskbarMenu && EmptyTaskbarMenu(item)) &&
            !RecognizeMenu(item)) return;
        CoverOpening(item, now);
        if (jumpList && openingClear && !jumpInkMeasured) PrimeSharedJumpInk(item, appearance, now);
        if ((contextHost || startApp || startPowerMenu || confirmedTaskbarContext || confirmedWinX || jumpList || imePlaced) && openingClear && item.GetValue(property) != latest)
        {
            // The native template may assign its acrylic after the presenter
            // was observed. Reclaim only the recognized power or Jump List plate.
            SetOpeningBrush(item);
            openingClear = true;
        }
        if (earlyPanelBody && openingClear && !usePopupAppearance && PlateOpeningKind(item))
            BindOpeningInk(item, now);
        if (nativeQuickSettings)
        {
            UpdateQuickTiles(item);
        }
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
        const auto body = PopupBody(appearance, dark, usePopupAppearance);
        const auto color = PanelBodyColor(appearance, dark, usePopupAppearance);
        const auto alpha = body == glass_optics::ClearHitFill ? 0u : body >> 24;
        const auto blur = appearance.blur;
        if (UsesMenuBody()) EnsureBodyBlur(item, blur);
        else if (OwnsEarlyMaterial(item) && !EnsureBodyBlur(item, blur)) return;
        RECT bounds{};
        float scale = 1;
        const auto placement = imePlaced
            ? (bounds = imeBounds, scale = imeScale, Placement::Visible)
            : (contextHost || startApp) && WindowedMenuBounds(item, bounds, scale, false, nullptr, nullptr, nullptr, true)
                ? Placement::Visible
                : ScreenBounds(item, bounds, scale, windowedMenu, jumpList ? &jumpHost : nullptr);
        if (nativeQuickSettings)
        {
            quickBounds = bounds;
            quickScale = placement == Placement::Visible ? scale : 0.f;
        }
        if (part == Part::Plate && (IsQuickPlate(item.Name()) || PlateOpeningKind(item).has_value())) {
            const bool visible = placement == Placement::Visible;
            // Prepare the invisible surface as soon as the verified plate is
            // arranged. Visibility still belongs to the worker's ready handshake.
            if (visible && latest) {
                if(!mainPlate)mainPlate=std::make_unique<sub_rim::GridPlate>();
                mainPlate->Update(item, bounds, appearance.gpuRim || (nativeQuickSettings && appearance.controlOnly));
            } else if (!visible) mainPlate.reset();
            if(frost)frost->Follow(visible && mainPlate && mainPlate->rim.plane ?
                mainPlate->rim.plane->window : nullptr,bounds);
        }
        bool menuGpu = false;
        if (placement == Placement::Visible && !imePlaced &&
            (jumpList || contextHost || startApp || startPowerMenu || confirmedTaskbarContext || confirmedWinX))
        {
            const auto role = jumpList ? sub_rim::Role::Jump : sub_rim::Role::Menu;
            const auto relay = shell_host::FindRelay();
            HWND surface{};
            if (sub_rim::Armed(relay, role))
            {
                const POINT center{(bounds.left+bounds.right)/2,(bounds.top+bounds.bottom)/2};
                surface = GetAncestor(WindowFromPoint(center),GA_ROOT);
                DWORD owner{};
                if (!surface || !GetWindowThreadProcessId(surface,&owner) || owner!=GetCurrentProcessId()) surface=nullptr;
            }
            const bool nested = jumpList || startApp || startPowerMenu || contextHost==Host::Start || contextHost==Host::SystemPanels;
            xaml::FrameworkElement endpoint{nullptr};
            if(nested)endpoint=frost ? frost->RimPlane(item) : item;
            menuGpu = menuRim.Update(relay,surface,bounds,role,endpoint);
        }
        else menuRim.Clear();
        if (jumpList && (placement == Placement::OccludedByInput || placement == Placement::CoveredJump))
        {
            // Keep the last glass, blur and ink. Never sample Search through
            // the menu or release the brush just because Search took the hit.
            if (placement == Placement::CoveredJump && latest && item.GetValue(property) != latest)
            {
                const auto held = latest;
                const auto wasOpening = openingClear;
                Set(item, held);
                openingClear = wasOpening;
            }
            placementLostAt = 0;
            return;
        }
        if (placement != Placement::Visible)
        {
            if (selection) for (auto& entry : selection->items) entry.Hide();
            if (placement == Placement::OccludedByInput)
            {
                // The switcher temporarily covers the panel. Keep the existing plate and ink without sampling it.
                placementLostAt = 0;
                return;
            }
            if (!placementLostAt) placementLostAt = now;
            else if (now - placementLostAt >= 90 && (!revealDeadline || now >= revealDeadline))
            {
                if (jumpList) jumpVisibility.suspended = true;
                Reset(item);
            }
            return;
        }
        placementLostAt = 0;
        if (startPowerMenu && frost)
        {
            const auto& parent = start.bounds;
            const bool covered = parent.left <= bounds.left && parent.top <= bounds.top &&
                parent.right >= bounds.right && parent.bottom >= bounds.bottom;
            frost->SetLayerOpacity(PowerLayerOpacity(start.strength, blur, covered, tint, appearance.bodyOpacity));
        }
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
        // A cached relay frame may belong to a previous popup at the same
        // coordinates. The opening ink must sample this opening's surroundings.
        const bool preparingBody = !latest || openingClear;
        const bool freshScreen = hasScreen && lastBackdropSequence != sequenceAtOpening &&
            !(jumpList && preparingBody);
        // A verified foreground frame may arrive before the plate is bound.
        // It may seed ink, never the optics or the ownership handshake.
        const bool systemPlate = part == Part::Plate && !usePopupAppearance && PlateOpeningKind(item).has_value();
        const bool seedInk = systemPlate && preparingBody && !freshScreen && hasScreen &&
            appearance.textTone == 0 && CurrentInkFrame(reinterpret_cast<UINT_PTR>(
                GetPropW(shell_host::FindRelay(), L"DesktopGlass.StartMaterial.OpeningFrame")), lastBackdropSequence, now);
        const bool waitsForScreen = !jumpList && shell_host::FlyoutHost() && preparingBody && appearance.textTone == 0 &&
            revealDeadline && now < revealDeadline && !freshScreen;
        if (waitsForScreen)
        {
            if (seedInk)
            {
                const auto level = MixBodyBrightness(screen->MeanBrightness(bounds), body, body >> 24);
                const auto ink = textTone.Update(0, level, now, true);
                if (nativeQuickSettings) quickInk = ink;
                else if (ink) PaintText(item, TextRoot(item, false), now, *ink, level, false);
            }
            return;
        }
        const auto inheritedInk = jumpList && (openingClear || !jumpInkMeasured)
            ? JumpOpeningInk(appearance.textTone) : std::nullopt;
        const bool waitingToCalibrate = jumpList && appearance.textTone == 0 && inheritedInk && !jumpInkMeasured;
        const bool needFirstLiveSample = waitingToCalibrate && !opening;
        bool rimSampled = false;
        const bool openingInk = preparingBody && appearance.textTone == 0;
        if (needFirstLiveSample || (rimCanSample && ((!hasScreen || opening || appearance.textTone == 0) && now >= nextCapture)) ||
            ((rimCanSample || openingInk) && !backdrop.Contains(bounds)))
        {
            rimSampled = MeasurePopupRim(backdrop, bounds, scale);
            if (rimCanSample) nextCapture = now + (opening ? 55 : 180);
        }
        // Screen is the Start relay and can contain an old menu at this position.
        const auto powerSource = (startPowerMenu || startApp || contextHost == Host::Start)
            ? PowerSource(backdrop, freshScreen ? screen : nullptr, bounds, scale) : nullptr;
        const auto useLocal = backdrop.Contains(bounds) && (opening || !hasScreen);
        std::optional<float> brightness;
        const bool holdInherited = waitingToCalibrate && (opening || !rimSampled);
        // AppContainer GDI may report success for an all-black copy. Do
        // not latch that fallback as the system plate's automatic text tone.
        if (!holdInherited && (freshScreen || seedInk || (!systemPlate && backdrop.Contains(bounds))))
        {
            // The first correction needs a new sample taken after the glass
            // brush was bound. Do not consume the early rim or an old relay frame.
            const auto sampled = (freshScreen || seedInk) && !needFirstLiveSample
                ? screen->MeanBrightness(bounds) : PopupRimBrightness(backdrop, bounds, scale);
            brightness = MixBodyBrightness(sampled, body, body >> 24);
        }
        const auto tone = textTone.Update(appearance.textTone, brightness, now, !EqualRect(&toneBounds, &bounds),
            inheritedInk, holdInherited);
        toneBounds = bounds;
        if (nativeQuickSettings) quickInk = tone;
        if (tone || nativeQuickSettings || systemPlate)
        {
            auto mouse = glass_optics::GlintPoint();
            const auto root = TextRoot(item, jumpList);
            if (!nativeQuickSettings && tone)
            {
                if (root)
                {
                    if (!selection) selection = std::make_unique<SelectionEffects>();
                    selection->Paint(root, item, bounds, scale, mouse, now, !*tone, jumpList, false);
                }
                // Other panels still coordinate their foreground with the glass.
                if (jumpList && !jumpInkMeasured && (brightness || holdInherited)) nextTextPass = 0;
                const auto fallbackBrightness = holdInherited ? (*tone ? .2f : .8f) : (dark ? .2f : .8f);
                const auto inkReady = PaintText(item, root, now, *tone, brightness.value_or(fallbackBrightness), jumpList);
                if (jumpList && inkReady && (brightness || appearance.textTone != 0)) jumpInkMeasured = true;
                if (!inkReady && preparingBody) return;
            }

            if (!opening || now >= firstSampleAfter + 65)
            {
                const auto corner = material_protocol::PanelRadius;
                const auto& opticalBackdrop = powerSource ? *powerSource :
                    (hasScreen && !useLocal ? *screen : backdrop);
                if (!optics) optics = std::make_unique<glass_optics::Frame>();
                const bool gpuRim = menuGpu || imeGpu || (nativeQuickSettings && appearance.controlOnly) ||
                    (appearance.gpuRim && (nativeQuickSettings || PlateOpeningKind(item).has_value() ||
                        (part == Part::Plate && IsQuickPlate(item.Name()))));
                // With no trustworthy Power pixels keep blur, body and pointer.
                // Re-enter Tracking as soon as either exterior becomes usable.
                const auto finish = gpuRim || ((startPowerMenu || startApp || contextHost == Host::Start) && !powerSource)
                    ? glass_optics::Finish::PointerOnly : glass_optics::Finish::Tracking;
                if (optics->Render(bounds, scale, corner * scale, mouse, finish,
                    {appearance.opacity, appearance.refraction, static_cast<float>(blur), tint, body},
                    opticalBackdrop, true))
                {
                    auto brush = latest.try_as<media::ImageBrush>();
                    if (!brush) { brush = media::ImageBrush(); brush.Stretch(media::Stretch::Fill); Set(item, brush); }
                    if (brush.ImageSource() != optics->Bitmap()) brush.ImageSource(optics->Bitmap());
                    if (item.GetValue(property) != brush) Set(item, brush);
                    if (!UsesMenuBody() && !InsidePlate(item)) EnsureBodyBlur(item, blur);
                    else if (frost) frost->AboveBlur(brush);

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
            {
                Set(item, media::SolidColorBrush(fallback));
            }
        }
    }
};

thread_local std::vector<Style> styles;
panes::MenuFlyoutPresenter FindImeParent(panes::MenuFlyoutPresenter const& presenter)
{
    if (!presenter) return nullptr;
    auto root = presenter.XamlRoot();
    if (!root) return nullptr;
    for (auto const& entry : styles)
    {
        if (!entry.taskbarMenu || entry.part != Part::Menu) continue;
        const auto parent = entry.element.get().try_as<panes::MenuFlyoutPresenter>();
        if (!parent || parent == presenter || !parent.IsLoaded() || parent.XamlRoot() != root || !ImeRoot(parent)) continue;
        for (auto const& node : parent.Items())
            if (const auto branch = node.try_as<panes::MenuFlyoutSubItem>();
                branch && ImeSubmenuLabel(branch.Text()) && SameImeBranch(presenter, branch))
                return parent;
    }
    return nullptr;
}

bool KnownImeMenu(xaml::FrameworkElement const& item)
{
    const auto presenter = item.try_as<panes::MenuFlyoutPresenter>();
    return presenter && (ImeRoot(presenter) || bool(FindImeParent(presenter)));
}

bool ImePopupPlacement(xaml::FrameworkElement const& item, RECT& bounds, float& scale, bool& recognized, HWND& matched, bool& child)
{
    const auto presenter = item.try_as<panes::MenuFlyoutPresenter>();
    if (!presenter) return false;
    if (ImeRoot(presenter))
    {
        recognized = true;
        return WindowedMenuBounds(item, bounds, scale, true, nullptr, nullptr, &matched);
    }
    if (const auto parent = FindImeParent(presenter))
    {
        recognized = true;
        RECT parentBounds{};
        float parentScale = 1.f;
        HWND window = nullptr;
        if (WindowedMenuBounds(parent, parentBounds, parentScale, true, nullptr, nullptr, &window))
            return WindowedMenuBounds(item, bounds, scale, true, &parentBounds, window, &matched) && (child = true);
    }
    return false;
}
// Seed only foreground contrast. Do not wait for a hit-test at the final
// position of a sliding plate, and never infer optical ownership here.
void BindOpeningInk(xaml::FrameworkElement const& item, ULONGLONG now)
{
    auto it = std::find_if(styles.begin(), styles.end(), [&](auto const& e) {
        return e.part == Part::Plate && !e.usePopupAppearance && e.element.get() == item;
    });
    if (it == styles.end() || it->standbyClear || now >= it->openingInkUntil) return;
    const bool quick = PlateOpeningKind(item) == PlateOpening::Quick;
    if (now < it->nextOpeningInk && !(quick && quickSettingsDecoration.LabelsChanged())) return;
    const auto relay = shell_host::FindRelay();
    const auto window = GetForegroundWindow();
    DWORD pid{};
    if (!relay || !window || !GetWindowThreadProcessId(window, &pid) || pid != GetCurrentProcessId() ||
        shell_host::GetMode(relay) == shell_host::Mode::System) return;
    const auto root = item.XamlRoot();
    if (!root || !root.Content() || !root.IsHostVisible() || root.Size().Height <= 0 ||
        item.ActualHeight() <= 0 || item.Visibility() != xaml::Visibility::Visible) return;
    const auto appearance = shell_host::ReadPopupAppearance(relay, false);
    const auto stamp = reinterpret_cast<UINT_PTR>(GetPropW(relay,L"DesktopGlass.StartMaterial.OpeningOwner"));
    const auto bands = reinterpret_cast<UINT_PTR>(GetPropW(relay,L"DesktopGlass.StartMaterial.OpeningBands"));
    const auto box = item.TransformToVisual(root.Content()).TransformBounds({0,0,
        static_cast<float>(item.ActualWidth()), static_cast<float>(item.ActualHeight())});
    auto sample = OpeningLevel(stamp, bands, static_cast<unsigned>(reinterpret_cast<UINT_PTR>(window)),
        now, box.Y/root.Size().Height, (box.Y+box.Height)/root.Size().Height);
    if (!sample && !appearance.textTone && !it->textTone.InOpening(now) && !it->quickInk)
    {
        if (!quick || !it->openingClear) return;
        // Only a short-lived, unambiguous edge sample may bridge the gap to
        // the first measured panel. Never latch it in TextTone or quickInk.
        const auto hintStamp = reinterpret_cast<UINT_PTR>(GetPropW(relay,L"DesktopGlass.StartMaterial.HintOwner"));
        const auto hint = reinterpret_cast<UINT_PTR>(GetPropW(relay,L"DesktopGlass.StartMaterial.HintBands"));
        if (static_cast<unsigned>(now) - static_cast<unsigned>(hintStamp >> 32) > 125) return;
        const auto level = OpeningLevel(hintStamp, hint, static_cast<unsigned>(reinterpret_cast<UINT_PTR>(window)),
            now, box.Y/root.Size().Height, (box.Y+box.Height)/root.Size().Height);
        if (!level) return;
        const auto body = Style::PopupBody(appearance, item.ActualTheme() == xaml::ElementTheme::Dark, false);
        const auto brightness = MixBodyBrightness(*level, body, body >> 24);
        if (brightness < .40f || brightness > .60f)
            quickSettingsDecoration.PrimeLabels(item, InitialLightInk(brightness));
        return;
    }
    if (sample)
    {
        const auto body = Style::PopupBody(appearance, item.ActualTheme() == xaml::ElementTheme::Dark, false);
        sample = MixBodyBrightness(*sample, body, body >> 24);
    }
    const auto tone = it->textTone.Update(appearance.textTone, sample, now, false);
    if (!tone) return;
    if (quick)
    {
        it->quickInk = tone;
        if (!quickSettingsDecoration.PrimeLabels(item, *tone)) return;
    }
    else if (!it->PaintText(item, item, now, *tone, sample.value_or(*tone ? .2f : .8f), false)) return;
    // Calendar only needs the initial bind. Quick Action templates can
    // replace their TextBlocks during the slide and network-state update.
    it->nextOpeningInk = now + (quick ? 15 : 110);
}

void RecoverPlateOpening(xaml::FrameworkElement const& item, ULONGLONG now) noexcept
{
    try
    {
        const auto entry = std::find_if(styles.begin(), styles.end(), [&](auto const& style) {
            return style.part == Part::Plate && style.element.get() == item;
        });
        if (entry == styles.end() || (!entry->openingClear && !entry->standbyClear)) return;
        const auto openingBrush = entry->latest.try_as<media::SolidColorBrush>();
        if (!openingBrush || item.GetValue(entry->property) == openingBrush) return;
        if (entry->openingClear && now >= entry->revealDeadline) return;
        const auto relay = shell_host::FindRelay();
        if (!relay || shell_host::GetMode(relay) == shell_host::Mode::System) return;
        const auto keepOpening = entry->openingClear;
        entry->SetOpeningBrush(item);
        entry->openingClear = keepOpening;
    } catch (...) {}
}
thread_local std::optional<winrt::event_token> jumpForegroundRender;
thread_local winrt::weak_ref<xaml::FrameworkElement> jumpForegroundPlate;
thread_local ULONGLONG jumpForegroundDeadline = 0;

void StopJumpForeground() noexcept
{
    if (auto token = std::exchange(jumpForegroundRender, {}))
        try { media::CompositionTarget::Rendering(*token); } catch (...) {}
    jumpForegroundPlate = {};
    jumpForegroundDeadline = 0;
}

void QueueJumpForeground(xaml::FrameworkElement const& item, ULONGLONG now) noexcept
{
    try
    {
        jumpForegroundPlate = winrt::make_weak(item);
        jumpForegroundDeadline = now + 100;
        if (jumpForegroundRender) return;
        jumpForegroundRender = media::CompositionTarget::Rendering([](auto const&, auto const&) noexcept
        {
            try
            {
                const auto now = GetTickCount64();
                const auto plate = jumpForegroundPlate.get();
                const auto relay = shell_host::FindRelay();
                if (!plate || now >= jumpForegroundDeadline || !relay || shell_host::GetMode(relay) == shell_host::Mode::System)
                {
                    StopJumpForeground();
                    return;
                }
                const auto style = std::find_if(styles.begin(), styles.end(),
                    [&](auto const& entry) { return entry.element.get() == plate; });
                if (style == styles.end() || style->PrimeJumpForeground(plate, shell_host::ReadMenuAppearance(relay, shell_host::MenuGroup::Jump), now))
                    StopJumpForeground();
            } catch (...) { StopJumpForeground(); }
        });
    } catch (...) { StopJumpForeground(); }
}

struct QuickTileTransitionPass
{
    bool detailVisible{};
    unsigned remaining{}, readyEvents{};
    ULONGLONG due{}, expires{};

    constexpr bool Step(bool visible, ULONGLONG now) noexcept
    {
        if (visible != detailVisible)
        {
            detailVisible = visible;
            remaining = 3;
            readyEvents = 3;
            due = now;
            expires = now + 100;
        }
        if (!remaining || now < due) return false;
        if (now > expires) { remaining = 0; return false; }
        --remaining;
        due = now + 12;
        return true;
    }
};
static_assert([] {
    QuickTileTransitionPass state;
    return !state.Step(false, 1) && state.Step(true, 10) &&
        !state.Step(true, 21) && state.Step(true, 22) && state.Step(true, 40) &&
        !state.Step(true, 60) && state.Step(false, 70) && !state.Step(false, 171);
}());
thread_local QuickTileTransitionPass quickTileTransitionPass;

bool IsQuickTileReadyCandidate(std::wstring_view name, std::wstring_view kind) noexcept
{
    return GetTickCount64() < quickTileTransitionPass.expires &&
        quickTileTransitionPass.readyEvents &&
        kind == L"Windows.UI.Xaml.Controls.ContentPresenter" && name == L"ContentPresenter";
}

void RefreshQuickTileTransition(xaml::FrameworkElement const& plate, Style& primary) noexcept
{
    try {
        if (!plate.IsLoaded() || plate.Visibility() != xaml::Visibility::Visible) return;
        const auto root = plate.XamlRoot();
        if (root && root.IsHostVisible()) primary.UpdateQuickTiles(plate, false, true);
    } catch (...) {}
}
void QueueQuickTileReady(xaml::FrameworkElement const& item)
{
    using winrt::Windows::UI::Core::CoreDispatcherPriority;
    const auto belongsToTile = [](xaml::FrameworkElement const& part) -> xaml::FrameworkElement {
        const auto parent = media::VisualTreeHelper::GetParent(part).try_as<primitives::ToggleButton>();
        if (!parent || std::wstring_view(winrt::get_class_name(parent)) != L"QuickActions.AccessibleToggleButton")
            return nullptr;
        bool tile = false, l1 = false;
        auto node = media::VisualTreeHelper::GetParent(parent);
        for (unsigned i = 0; node && i < 28; ++i, node = media::VisualTreeHelper::GetParent(node))
            if (auto e = node.try_as<xaml::FrameworkElement>())
            {
                if (e.Name() == L"L2Frame" || e.try_as<panes::Frame>()) return nullptr;
                tile = tile || static_cast<bool>(e.try_as<panes::GridViewItem>());
                l1 = l1 || (tile && e.Name() == L"L1Grid");
                if (e.Name() == L"ControlCenterRegion") return l1 ? e : nullptr;
            }
        return nullptr;
    };
    if (!belongsToTile(item)) return;
    const auto expires = quickTileTransitionPass.expires;
    --quickTileTransitionPass.readyEvents;
    const auto weak = winrt::make_weak(item);
    // Leave the diagnostics callback before changing a dependency property.
    (void)item.Dispatcher().RunAsync(CoreDispatcherPriority::High, [weak, expires, belongsToTile]() noexcept {
        try {
            if (quickTileTransitionPass.expires != expires || GetTickCount64() >= expires) return;
            const auto control = weak.get();
            if (!control || !control.IsLoaded()) return;
            const auto plate = belongsToTile(control);
            if (!plate || plate.XamlRoot() != control.XamlRoot()) return;
            for (auto& entry : styles)
                if (entry.element.get() == plate)
                {
                    RefreshQuickTileTransition(plate, entry);
                    break;
                }
        } catch (...) {}
    });
}

thread_local std::vector<winrt::weak_ref<panes::Frame>> quickDetailFrames;
thread_local std::vector<winrt::weak_ref<panes::ContentControl>> quickDetailTemplateBodies;
constexpr std::wstring_view quickDetailTemplateBodyName = L"L2PageTemplateContentControl";

#include "QuickTileReturnGate.inl"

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
    DetailListSlot listBorder, listScroll, listScrollGrid, headerBacking;
    winrt::weak_ref<panes::Frame> activeFrame;
    winrt::weak_ref<panes::Page> activePage;
    ULONGLONG coveredAt = 0, nextHeaderScan = 0, primeDeadline = 0;
    ULONGLONG nextListScan = 0;
    unsigned listScans = 0;
    bool seen = false, detailWriting = false;
    std::optional<int64_t> detailBackgroundToken;
    winrt::weak_ref<xaml::FrameworkElement> plateOwner;
    xaml::DependencyProperty plateOwnerProperty{nullptr};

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
            if (detailBackgroundToken && GetTickCount64() < primeDeadline &&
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

    bool KeepDetailOnMiss()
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
        if (hidden) return true;
        // A short visible geometry transition should not restore Acrylic.
        return now < primeDeadline || now - coveredAt <= 96;
    }

    void StopDetailGuard() noexcept
    {
        const auto token = detailBackgroundToken;
        detailBackgroundToken.reset();
        plateOwner = {};
        plateOwnerProperty = nullptr;
        if (token && detail) try
        {
            if (auto item = detail->element.get()) item.UnregisterPropertyChangedCallback(detail->property, *token);
        } catch (...) {}
    }

    void OnDetailBackgroundChanged(xaml::DependencyObject const& sender) noexcept
    {
        if (!detailBackgroundToken || detailWriting || !detail) return;
        try
        {
            const auto layer = sender.try_as<panes::Grid>();
            const auto frame = activeFrame.get();
            const auto page = activePage.get();
            const auto plate = plateOwner.get();
            if (!layer || detail->element.get() != layer || !frame || !page || !plate ||
                frame.Content() != page || !layer.Background().try_as<media::AcrylicBrush>()) return;
            const auto root = frame.XamlRoot();
            if (!root || !root.IsHostVisible() || layer.XamlRoot() != root || page.XamlRoot() != root ||
                plate.XamlRoot() != root || frame.Visibility() != xaml::Visibility::Visible) return;
            const auto brush = plate.GetValue(plateOwnerProperty).try_as<media::ImageBrush>();
            if (!brush || !brush.ImageSource()) return;
            auto parent = media::VisualTreeHelper::GetParent(layer);
            for (unsigned i = 0; parent && parent != page && i < 7; ++i)
                parent = media::VisualTreeHelper::GetParent(parent);
            if (parent != page) return;
            const auto relay = shell_host::FindRelay();
            if (!relay || shell_host::GetMode(relay) == shell_host::Mode::System) return;

            // Do not re-enter the handler on our own change, and never
            // respond to any property other than the confirmed Acrylic slot.
            detailWriting = true;
            detail->SetOpeningBrush(layer);
            detailWriting = false;
        } catch (...) { detailWriting = false; }
    }

    void Reset(bool refreshMainTiles = false)
    {
        headerBacking.Restore();
        nextHeaderScan = 0;
        RestoreList();
        if (refreshMainTiles)
            if (const auto item = plateOwner.get())
                for (auto& entry : styles)
                    if (entry.element.get() == item) { RefreshQuickTileTransition(item, entry); break; }
        StopDetailGuard();
        if (detail) if (auto item = detail->element.get()) detail->Reset(item);
        detail.reset();
        activeFrame = {};
        activePage = {};
        coveredAt = 0;
        primeDeadline = 0;
    }

    bool AttachDetail(panes::Grid const& layer, panes::ContentPresenter const& heading,
        panes::Frame const& frame, panes::Page const& page, Style const& primary,
        xaml::FrameworkElement const& plate)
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
        plateOwner = winrt::make_weak(plate);
        plateOwnerProperty = primary.property;
        try
        {
            detailBackgroundToken = layer.RegisterPropertyChangedCallback(detail->property,
                [this](xaml::DependencyObject const& sender, xaml::DependencyProperty const&) noexcept {
                    OnDetailBackgroundChanged(sender);
                });
        } catch (...) { Reset(); return false; }
        coveredAt = now;
        primeDeadline = now + 240;

        // Clear independently-painted neutral chrome in the same dispatch
        // as the full background, not on the following paint timer.
        if (heading) headerBacking.Clear(heading, panes::ContentPresenter::BackgroundProperty());

        // The list still requires its measured geometry; when the viewport
        // is not arranged yet, allow the very next regular pass to retry.
        ClearListBacking(layer);
        if (!listBorder.paint.owned && !(listScroll.paint.owned && listScrollGrid.paint.owned))
        {
            nextListScan = 0;
            listScans = 0;
        }
        return true;
    }

    void Present(panes::Grid const& layer, panes::Frame const& frame, panes::Page const& page,
        Style& primary)
    {
        const auto plate = primary.element.get();
        if (!plate) return;
        if (!detail || detail->element.get() != layer || activeFrame.get() != frame ||
            activePage.get() != page || plateOwner.get() != plate)
        {
            if (!AttachDetail(layer, nullptr, frame, page, primary, plate)) return;
        }
        // The L2 page supplies its native controls only. The same primary
        // visual keeps updating blur, refraction and ink through navigation.
        OnDetailBackgroundChanged(layer);
        ClearHeaderBacking(layer);
        ClearListBacking(layer);
        seen = true;
        coveredAt = GetTickCount64();
        primeDeadline = 0;
    }
};
thread_local QuickDetailPresentation quickDetailPresentation;

Style* FindQuickDetailPrimary(xaml::FrameworkElement const& frame)
{
    const auto root = frame.XamlRoot();
    if (!root || !root.IsHostVisible() || !frame.IsLoaded() ||
        frame.Visibility() != xaml::Visibility::Visible ||
        frame.ActualWidth() < 32 || frame.ActualHeight() < 24) return nullptr;

    for (auto& entry : styles)
    {
        if (entry.part != Part::Plate) continue;
        if (!entry.latest.try_as<media::ImageBrush>()) continue;
        const auto plate = entry.element.get();
        if (!plate || plate.Name() != L"ControlCenterRegion") continue;
        if (plate.XamlRoot() != root) continue;
        if (plate.Visibility() != xaml::Visibility::Visible ||
            !entry.latest.try_as<media::ImageBrush>() || (plate.GetValue(entry.property) != entry.latest)) continue;

        const auto bounds = frame.TransformToVisual(plate).TransformBounds({0.f, 0.f,
            static_cast<float>(frame.ActualWidth()), static_cast<float>(frame.ActualHeight())});
        constexpr float tolerance = 6.f; // DIPs; reject a separate window or an overhanging plate.
        if (std::isfinite(bounds.X + bounds.Y + bounds.Width + bounds.Height) &&
            bounds.X >= -tolerance && bounds.Y >= -tolerance &&
            bounds.X + bounds.Width <= plate.ActualWidth() + tolerance &&
            bounds.Y + bounds.Height <= plate.ActualHeight() + tolerance)
        {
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
    for (auto& primary : styles)
    {
        if (primary.part != Part::Plate) continue;
        const auto plate = primary.element.get();
        if (!plate || plate.Name() != L"ControlCenterRegion" || plate.XamlRoot() != root ||
            plate.Visibility() != xaml::Visibility::Visible) continue;
        const auto image = primary.latest.try_as<media::ImageBrush>();
        if (!image || !image.ImageSource() ||
            (plate.GetValue(primary.property) != image)) continue;
        if (quickDetailPresentation.AttachDetail(layer, heading, frame, page, primary, plate))
        {
            quickDetailAcrylic = {};
            quickDetailAcrylic.page = winrt::make_weak(page);
            quickDetailAcrylic.layer = winrt::make_weak(layer);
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

void PaintQuickDetailFills(bool enabled, bool opening = false)
{
    std::erase_if(quickDetailFrames, [](auto const& frame) { return !frame.get(); });
    std::erase_if(quickDetailTemplateBodies, [](auto const& body) { return !body.get(); });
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
            if (!neutral && !acrylic && !alreadyOurs) return;
            if (found == detailFills.end())
            {
                detailFills.push_back({winrt::make_weak(item), {property, nullptr, media::SolidColorBrush({0,0,0,0})}});
                found = std::prev(detailFills.end());
            }
            found->paint.Set(item);
            found->seen = true;
        };
        for (auto const& entry : quickDetailFrames) try
        {
            const auto frame = entry.get();
            auto* primary = frame ? FindQuickDetailPrimary(frame) : nullptr;
            if (!primary) continue;
            const auto page = frame.Content().try_as<panes::Page>();
            if (!page || !page.IsLoaded() || page.XamlRoot() != frame.XamlRoot() ||
                page.Visibility() != xaml::Visibility::Visible) continue;
            quickTileReturnGate.Arm(frame, *primary);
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
            if (!layer && !acrylic.layer.get() && (opening || now >= acrylic.retryAt))
            {
                acrylic.retryAt = now + (acrylic.openingScans < 3 ? 32 : 350);
                if (acrylic.openingScans < 3) ++acrylic.openingScans;
                layer = FindQuickDetailAcrylic(page);
                if (layer)
                {
                    acrylic.layer = winrt::make_weak(layer);
                }
            }
            if (layer) quickDetailPresentation.Present(layer, frame, page, *primary);
            // Preserve the existing named outer-slot behavior.
            clear(frame, panes::Control::BackgroundProperty());
            clear(page, panes::Control::BackgroundProperty());
            for (auto const& known : quickDetailTemplateBodies) try
            {
                if (auto body = known.get(); body && IsQuickDetailTemplateBody(body, page))
                {
                    clear(body, panes::Control::BackgroundProperty());
                }
            } catch (...) {}
            auto body = page.Content().try_as<xaml::FrameworkElement>();
            if (!body || body.XamlRoot() != frame.XamlRoot() ||
                body.ActualWidth() < page.ActualWidth() * .90 ||
                body.ActualHeight() < page.ActualHeight() * .90) continue;
            if (layer && body == layer) continue;
            if (body.try_as<panes::Grid>()) clear(body, panes::Panel::BackgroundProperty());
            else if (body.try_as<panes::Border>()) clear(body, panes::Border::BackgroundProperty());
        } catch (...) {} // Fail open.
    }
    if (!quickDetailPresentation.seen)
    {
        bool hold = false;
        if (enabled) try { hold = quickDetailPresentation.KeepDetailOnMiss(); } catch (...) {}
        if (!hold)
        {
            // A prior lease ended (navigation or native template rebuild).
            // Start a fresh search on re-entry even if the Page object is reused.
            if (quickDetailPresentation.detail) quickDetailAcrylic.InvalidateLayer();
            quickDetailPresentation.Reset(enabled);
        }
    }
    if (!enabled) quickDetailAcrylic = {};
    std::erase_if(detailFills, [&](auto const& entry) {
        if (entry.seen) return false;
        if (auto item = entry.element.get()) try
        {
            entry.paint.Restore(item);
        } catch (...) { return false; }
        return true;
    });
}

void PaintQuickSettingsDecoration(bool enabled) noexcept
{
    try {
        if (!enabled) { quickSettingsDecoration.Reset(); return; }
        const auto detail = quickDetailPresentation.activeFrame.get();
        Style* primary = nullptr;
        xaml::FrameworkElement plate{nullptr}, paintRoot{nullptr};
        if (detail && detail.IsLoaded() && detail.Visibility() == xaml::Visibility::Visible)
        {
            primary = FindQuickDetailPrimary(detail);
            if (primary) { plate = primary->element.get(); paintRoot = detail; }
        }
        if (!primary)
        {
            for (auto& entry : styles)
            {
                const auto item = entry.element.get();
                if (entry.part != Part::Plate || entry.usePopupAppearance || !item ||
                    item.Name() != L"ControlCenterRegion" || !item.IsLoaded() ||
                    item.Visibility() != xaml::Visibility::Visible || !item.XamlRoot() ||
                    !item.XamlRoot().IsHostVisible() ||
                    (!entry.quickInk.has_value() && !entry.latest.try_as<media::ImageBrush>())) continue;
                if (primary) { quickSettingsDecoration.Reset(); return; }
                primary = &entry;
                plate = item;
            }
            paintRoot = plate;
        }
        if (!plate || !paintRoot) { quickSettingsDecoration.Reset(); return; }
        if (primary->quickScale <= 0) { quickSettingsDecoration.Hide(); return; }
        // Reuse the primary's existing visibility/placement pass; do not
        // enumerate top-level windows again just for the rim.
        quickSettingsDecoration.Paint(plate, paintRoot, paintRoot != plate, primary->quickInk,
            primary->quickBounds, primary->quickScale, GetTickCount64(), primary->textTone.InOpening(GetTickCount64()));
    } catch (...) { quickSettingsDecoration.Reset(); }
}


void ArmFirstLayout(Style& style, xaml::FrameworkElement const& item)
{
    // Installing the clear brush says nothing about whether the template
    // has created its labels. Keep the first layout callback in both cases.
    if (style.part != Part::Plate || !PlateOpeningKind(item)) return;
    style.layoutDeadline = GetTickCount64() + 320;
    style.firstLayout = item.LayoutUpdated(winrt::auto_revoke,
        [target = winrt::make_weak(item)](auto const&, auto const&) noexcept {
        try
        {
            const auto plate = target.get();
            if (!plate) return;
            auto it = std::find_if(styles.begin(), styles.end(), [&](auto const& e) {
                return e.part == Part::Plate && e.element.get() == plate;
            });
            if (it == styles.end()) return;
            const auto now = GetTickCount64();
            const auto relay = shell_host::FindRelay();
            if (now < it->layoutDeadline && relay &&
                shell_host::GetMode(relay) != shell_host::Mode::System)
            {
                if (plate.ActualWidth() <= 0 || plate.ActualHeight() <= 0 ||
                    plate.Visibility() != xaml::Visibility::Visible) return;
                if (!it->latest) it->CoverOpening(plate, now);
                if (!it->openingClear || it->standbyClear) { it->firstLayout.revoke(); return; }
                BindOpeningInk(plate, now);
                // The first layout can still have an empty template or no
                // sample. Retire this observer only after real label binding.
                // The first successful pass may have found only the footer.
                // Keep observing template layout until the opening deadline.
                if (it->nextOpeningInk && PlateOpeningKind(plate) != PlateOpening::Quick)
                    it->firstLayout.revoke();
                return;
            }
            it->firstLayout.revoke();
        }
        catch (...) {}
    });
}

void PrimeStyle(Style& style, xaml::FrameworkElement const& item)
{
    const auto relay = shell_host::FindRelay();
    if (shell_host::GetMode(relay) != shell_host::Mode::System ||
        (shell_host::TaskbarHost() && shell_host::ReadControl(relay, L"DesktopGlass.StartMaterial.PopupMaterial") > 0))
    {
        const auto now = GetTickCount64();
        if (style.taskbarMenu && !style.latest && KnownImeMenu(item))
        {
            style.imePrimed = true;
            style.SetOpeningBrush(item);
            style.BeginClearOpening(item, now);
        }
        else
        {
            style.CoverOpening(item, now);
            ArmFirstLayout(style, item);
        }
        if (IsJumpList(item) && relay)
            try { style.PrimeSharedJumpInk(item, shell_host::ReadMenuAppearance(relay, shell_host::MenuGroup::Jump), now); } catch (...) {}
    }
}

void AddStyle(xaml::FrameworkElement const& item, Part part, bool usePopupAppearance,
    bool taskbarMenu = false, bool startPowerMenu = false, bool winX = false, bool startApp = false, std::optional<Host> context = {})
{
    const auto existing = std::find_if(styles.begin(), styles.end(),
        [&](auto const& entry) { return entry.element.get() == item; });
    if (existing != styles.end())
    {
        if (context)
        {
            existing->contextHost = context;
            existing->taskbarMenu = false;
            existing->usePopupAppearance = true;
        }
        existing->startPowerMenu |= startPowerMenu;
        existing->startApp |= startApp;
        existing->confirmedWinX |= winX;
        existing->confirmedTaskbarContext |= taskbarMenu && part == Part::Menu && EmptyTaskbarMenu(item);
        if (!existing->latest && (context || startApp || startPowerMenu || winX ||
            (taskbarMenu && (EmptyTaskbarMenu(item) || KnownImeMenu(item))))) PrimeStyle(*existing, item);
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
        styles.back().startPowerMenu = startPowerMenu;
        styles.back().startApp = startApp;
        styles.back().contextHost = context;
        styles.back().confirmedWinX = winX;
        styles.back().confirmedTaskbarContext = taskbarMenu && part == Part::Menu && EmptyTaskbarMenu(item);
        PrimeStyle(styles.back(), item);
        if (part == Part::Plate && !usePopupAppearance && PlateOpeningKind(item))
            BindOpeningInk(item, GetTickCount64());
    }
}

}

HWND InputSwitcherWindow() noexcept
{
    return FindThreadSwitcher();
}

void ObserveInputSwitcher(HWND window, xaml::FrameworkElement const& item)
{
    switcherPlate.Observe(window, item);
}

// Observe navigation on the existing XAML thread, with a bounded pre-render
// retry for templates whose backing Grid is not arranged at Content change.
thread_local std::optional<winrt::event_token> detailOpening;
thread_local ULONGLONG detailDeadline{};
void EndDetailOpening() noexcept
{
    if (auto token = std::exchange(detailOpening, {}))
        try { media::CompositionTarget::Rendering(*token); } catch (...) {}
}
void BeginDetailOpening() noexcept
{
    try
    {
        const auto relay = shell_host::FindRelay();
        if (!relay || shell_host::GetMode(relay) == shell_host::Mode::System) return;
        detailDeadline = GetTickCount64() + 350;
        if (detailOpening) return;
        detailOpening = media::CompositionTarget::Rendering([](auto const&, auto const&) noexcept {
            try
            {
                const auto relay = shell_host::FindRelay();
                if (!relay || shell_host::GetMode(relay) == shell_host::Mode::System ||
                    GetTickCount64() >= detailDeadline) { EndDetailOpening(); return; }
                PaintQuickDetailFills(true, true);
                if (quickDetailPresentation.seen) EndDetailOpening();
            }
            catch (...) { EndDetailOpening(); }
        });
    } catch (...) {}
}
bool Relevant(Host host, std::wstring_view name, std::wstring_view type)
{
    return (host == Host::SystemPanels && IsQuickTileReadyCandidate(name, type)) ||
        Locate(host, name, type) != Part::None ||
        (type.ends_with(L".MenuFlyoutItem") || type.ends_with(L".MenuFlyoutPresenter")) ||
        (host == Host::Taskbar && (type.ends_with(L".MenuFlyoutSubItem") || type.ends_with(L".ToggleMenuFlyoutItem"))) ||
        (host == Host::SystemPanels && (name == L"L2Frame" || name == quickDetailTemplateBodyName ||
            name == radioHeaderName || type == wifiListType || type == L"QuickActions.ControlCenter.FullScreenPage"));
}

void Observe(Host host, xaml::FrameworkElement const& item, bool early)
{

    const auto name = item.Name();
    const auto kind = winrt::get_class_name(item);
    if (host == Host::SystemPanels && IsQuickTileReadyCandidate(name, kind))
    {
        QueueQuickTileReady(item);
        return;
    }
    if (host == Host::SystemPanels && (name == radioHeaderName || kind == wifiListType))
    {
        QueueRadioDetailPrime(item);
        return;
    }
    if (host == Host::SystemPanels && (name == quickDetailTemplateBodyName ||
        kind == L"QuickActions.ControlCenter.FullScreenPage")) BeginDetailOpening();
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
        {
            quickDetailFrames.push_back(winrt::make_weak(frame));
            frame.RegisterPropertyChangedCallback(panes::ContentControl::ContentProperty(),
                [](auto const& sender, auto const&) noexcept {
                    try {
                        panes::Frame f = sender.template try_as<panes::Frame>();
                        if (f && f.Content().try_as<panes::Page>()) BeginDetailOpening();
                    } catch (...) {}
                });
        }
        return;
    }
    {
        auto presenter = item.try_as<panes::MenuFlyoutPresenter>();
        if (item.try_as<panes::MenuFlyoutItem>())
        {
            presenter = panes::ItemsControl::ItemsControlFromItemContainer(item).try_as<panes::MenuFlyoutPresenter>();
            auto node = media::VisualTreeHelper::GetParent(item);
            for (unsigned depth = 0; !presenter && node && depth < 10; ++depth)
            {
                presenter = node.try_as<panes::MenuFlyoutPresenter>();
                if (!presenter) node = media::VisualTreeHelper::GetParent(node);
            }
        }
        if (presenter)
        {
            if (ContextCommands(host, presenter))
            {
                AddStyle(presenter, Part::Menu, true, false, false, false, false, host);
                return;
            }
            if (host == Host::Start && StartPowerMenu(presenter)) { AddStyle(presenter, Part::Menu, true, false, true); return; }
            if (host == Host::Start && IsStartAppPresenter(presenter))
            {
                AddStyle(presenter, Part::Menu, true, false, false, false, true);
                return;
            }
        }
    }
    if (host == Host::Taskbar && item.try_as<panes::MenuFlyoutItemBase>())
    {
        const bool settings = TaskbarSettingsEntry(item.try_as<panes::MenuFlyoutItem>());
        const auto branch = item.try_as<panes::MenuFlyoutSubItem>();
        const bool imeEntry = (branch && ImeSubmenuLabel(branch.Text())) || item.try_as<panes::ToggleMenuFlyoutItem>();
        if (!settings && !imeEntry) return;
        const auto add = [&](panes::MenuFlyoutPresenter const& presenter) {
            if ((settings && EmptyTaskbarMenu(presenter)) || (imeEntry && KnownImeMenu(presenter)))
                AddStyle(presenter, Part::Menu, true, true);
        };
        if (auto owner = panes::ItemsControl::ItemsControlFromItemContainer(item).try_as<panes::MenuFlyoutPresenter>())
        {
            add(owner);
            return;
        }
        auto parent = media::VisualTreeHelper::GetParent(item);
        for (unsigned depth = 0; parent && depth < 10; ++depth, parent = media::VisualTreeHelper::GetParent(parent))
            if (auto presenter = parent.try_as<panes::MenuFlyoutPresenter>())
            {
                add(presenter);
                break;
            }
        return;
    }
    if (host == Host::Taskbar && WinXMenu(item))
    {
        AddStyle(item, Part::Menu, true, true, false, true);
        return;
    }
    const auto part = Locate(host, name, kind);
    if (part == Part::None) return;
    if (part == Part::JumpText)
    {
        if (std::none_of(jumpTextRoots.begin(), jumpTextRoots.end(), [&](auto const& entry) { return entry.get() == item; }))
        {
            jumpTextRoots.push_back(winrt::make_weak(item));
        }
        return;
    }
    if (part == Part::Nested && name != L"CalendarHeaderMinimizedOverlay" && name != L"CalendarControlScrollViewer" &&
        name != L"FocusGrid" && name != L"MediaTransportControlsRoot")
    {
        auto parent = media::VisualTreeHelper::GetParent(item).try_as<xaml::FrameworkElement>();
        if (!parent || parent.Name() != L"L1Grid") return;
    }
    if (host == Host::Start && early) return;
    AddStyle(item, part, host != Host::SystemPanels || name == L"JumpListRestyledAcrylic",
        host == Host::Taskbar && part == Part::Menu);
}

// Only consider native Start app commands in the current root. Never close
// an arbitrary flyout, the power menu, or a menu owned by Search/Explorer.
static bool IsStartAppPresenter(xaml::FrameworkElement const& item)
{
    auto presenter = item.try_as<panes::MenuFlyoutPresenter>();
    if (!presenter || StartPowerMenu(item)) return false;
    const auto items = presenter.Items();
    if (items.Size() < 2 || items.Size() > MenuScanLimit) return false;
    StartMenuEvidence evidence;
    for (auto const& entry : items)
    {
        if (const auto command = entry.try_as<panes::MenuFlyoutItem>())
            evidence.Add(command.Text());
        else if (auto sub = entry.try_as<panes::MenuFlyoutSubItem>(); sub && sub.Items().Size() <= MenuScanLimit)
            for (auto const& child : sub.Items())
                if (auto action = child.try_as<panes::MenuFlyoutItem>()) evidence.nested |= StartAppCommand(action.Text());
    }
    return evidence.IsApp();
}

void FindMenus(Host host, xaml::XamlRoot const& root)
{
    if (!root || (host == Host::Taskbar && !FindWindowExW(nullptr, nullptr, L"Xaml_WindowedPopupClass", nullptr))) return;
    const auto popups = media::VisualTreeHelper::GetOpenPopupsForXamlRoot(root);
    if (!popups.Size()) return;
    const bool search = host == Host::Start && shell_host::ActiveSearchPage();
    if (!search && !root.IsHostVisible()) return;
    const auto findPresenters = [host, search](auto&& self, xaml::DependencyObject const& node, unsigned depth) -> bool {
        if (!node || depth > 7) return false;
        if (const auto item = node.try_as<xaml::FrameworkElement>())
        {
            const bool menu = static_cast<bool>(item.try_as<panes::MenuFlyoutPresenter>());
            if (search && menu) return IsStartAppPresenter(item);
            if (!search && (menu || item.try_as<panes::FlyoutPresenter>()))
            {
                Observe(host, item);
                return false;
            }
        }
        for (int i = 0, count = media::VisualTreeHelper::GetChildrenCount(node); i < count; ++i)
            if (self(self, media::VisualTreeHelper::GetChild(node, i), depth + 1)) return true;
        return false;
    };
    for (auto const& popup : popups)
    {
        if (!popup.IsOpen() || !findPresenters(findPresenters, popup.Child(), 0)) continue;
        // Recheck after walking the model. Do not inject Escape, move focus,
        // or iterate a collection after the native close changes it.
        if (popup.IsOpen() && popup.Child() && popup.Child().XamlRoot() == root &&
            shell_host::ActiveSearchPage()) popup.IsOpen(false);
        break;
    }
}

void Update(bool enabled, Appearance const& panel, Appearance const& popup, glass_optics::Backdrop const* screen,
    long backdropSequence, StartBackdrop start)
{
    lastBackdropSequence = backdropSequence;
    if (!enabled) StopJumpForeground();
    else if (jumpForegroundRender && GetTickCount64() >= jumpForegroundDeadline) StopJumpForeground();
    std::erase_if(styles, [](auto const& entry) { return !entry.element.get(); });
    const bool flyout = shell_host::FlyoutHost();
    // A recycled notification flyout can open with no new item Add events.
    // Resolve it from the live notification root before iterating styles:
    // Observe may append a presenter and invalidate the vector.
    if (flyout && enabled)
    {
        xaml::XamlRoot notificationRoot{nullptr};
        for (const auto& style : styles)
        {
            if (style.part != Part::Plate || style.usePopupAppearance) continue;
            auto panel = style.element.get();
            if (panel && panel.Name() == L"NotificationCenterGrid" && panel.IsLoaded() &&
                panel.XamlRoot() && panel.XamlRoot().IsHostVisible())
            {
                notificationRoot = panel.XamlRoot();
                break;
            }
        }
        if (notificationRoot && FindWindowExW(nullptr, nullptr, L"Xaml_WindowedPopupClass", nullptr))
            try { FindMenus(Host::SystemPanels, notificationRoot); } catch (...) {}
    }
    if (flyout && !enabled) { EndDetailOpening(); quickDetailPresentation.Reset(); }
    for (auto& entry : styles) try
    {
        if (!entry.usePopupAppearance || !enabled)
            entry.Paint(enabled, entry.usePopupAppearance ? popup : panel, screen, start);
        else if (auto item = entry.element.get())
        {
            if (IsJumpList(item))
                entry.Paint(true, shell_host::ReadMenuAppearance(shell_host::FindRelay(), shell_host::MenuGroup::Jump), screen, start);
            else if (entry.taskbarMenu && (entry.imePrimed || entry.imePaint || KnownImeMenu(item)))
                entry.Paint(true, shell_host::ReadMenuAppearance(shell_host::FindRelay(), shell_host::MenuGroup::Ime), screen, start);
            else entry.Paint(true, popup, screen, start);
        }
    } catch (...) {}
    if (flyout)
    {
        quickTileReturnGate.Maintain(enabled);
        PaintQuickDetailFills(enabled);

        if (!enabled) quickTileTransitionPass = {};
        else if (quickTileTransitionPass.Step(quickDetailPresentation.seen, GetTickCount64()))
            for (auto& entry : styles)
                if (auto item = entry.element.get(); item && entry.part == Part::Plate &&
                    item.Name() == L"ControlCenterRegion")
                    RefreshQuickTileTransition(item, entry);
        PaintQuickSettingsDecoration(enabled);
    }
}
}
