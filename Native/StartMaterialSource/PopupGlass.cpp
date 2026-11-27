#include <windows.h>
#undef GetCurrentTime
#include <dwmapi.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Controls.Primitives.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include "PopupGlass.h"
#include "GlassOptics.h"
#include "BackdropBlur.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace xaml = winrt::Windows::UI::Xaml;
namespace panes = xaml::Controls;
namespace media = xaml::Media;

namespace popup_glass {
namespace {
enum class Part { None, Plate, Nested, Menu, JumpText };
thread_local std::vector<winrt::weak_ref<xaml::FrameworkElement>> jumpTextRoots;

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
    for (int i = 0, count = media::VisualTreeHelper::GetChildrenCount(node); i < count; ++i)
        if (NativeMenu(media::VisualTreeHelper::GetChild(node, i), depth + 1)) return true;
    return false;
}

bool ScreenBounds(xaml::FrameworkElement const& item, RECT& bounds, float& scale)
{
    const auto root = item.XamlRoot();
    if (!root || !root.Content() || !root.IsHostVisible()) return false;
    scale = static_cast<float>(root.RasterizationScale());
    const auto size = root.Size();
    const auto area = item.TransformToVisual(root.Content()).TransformBounds({0,0,
        static_cast<float>(item.ActualWidth()), static_cast<float>(item.ActualHeight())});
    if (!std::isfinite(area.X + area.Y + area.Width + area.Height) || area.Width < 32 || area.Height < 24) return false;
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
        GetWindowThreadProcessId(WindowFromPoint(center), &visibleOwner);
        if (visibleOwner == owner) return true;
    }
    return false;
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

bool HasColoredBackground(xaml::FrameworkElement const& item)
{
    media::Brush background{nullptr};
    if (auto border = item.try_as<panes::Border>()) background = border.Background();
    else if (auto panel = item.try_as<panes::Panel>()) background = panel.Background();
    else if (auto control = item.try_as<panes::Control>()) background = control.Background();
    const auto brush = background.try_as<media::SolidColorBrush>();
    if (!brush) return false;
    const auto color = brush.Color();
    return color.A >= 150 && brush.Opacity() >= .6 &&
        std::max({color.R, color.G, color.B}) - std::min({color.R, color.G, color.B}) >= 36;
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

struct Style
{
    Part part;
    bool usePopupAppearance;
    winrt::weak_ref<xaml::FrameworkElement> element;
    xaml::DependencyProperty property{nullptr};
    winrt::Windows::Foundation::IInspectable old{nullptr};
    media::Brush latest{nullptr};
    std::unique_ptr<glass_optics::Frame> optics;
    std::unique_ptr<glass_optics::SurfaceBlur> frost;
    glass_optics::Backdrop backdrop;
    ULONGLONG nextCapture = 0;
    xaml::ElementTheme originalTheme = xaml::ElementTheme::Default;
    bool changedTheme = false;
    std::vector<TextColor> textColors;
    bool hasTextTone = false, lightText = false;
    ULONGLONG nextTextPass = 0, toneSince = 0;
    RECT toneBounds{};

    void Set(xaml::FrameworkElement const& item, media::Brush const& brush)
    {
        if (!latest || item.ReadLocalValue(property) != latest) old = item.ReadLocalValue(property);
        latest = brush;
        item.SetValue(property, brush);
    }

    void PaintText(xaml::FrameworkElement const& background, RECT bounds, ULONGLONG now, int preferred, unsigned int body,
        glass_optics::Backdrop const* screen)
    {
        if (now < nextTextPass || (!backdrop.Contains(bounds) && !(screen && screen->Contains(bounds)))) return;
        nextTextPass = now + 110;
        const auto base = (.2126f * ((body >> 16) & 255) + .7152f * ((body >> 8) & 255) + .0722f * (body & 255)) / 255.f;
        const auto brightness = screen && screen->Contains(bounds) ? screen->MeanBrightness(bounds) :
            std::lerp(backdrop.SurroundingBrightness(bounds), base, (body >> 24) / 255.f);
        if (preferred != 0)
        {
            lightText = preferred == 1;
            hasTextTone = false;
        }
        else if (!hasTextTone || !EqualRect(&toneBounds, &bounds))
        {
            lightText = brightness < .50f;
            hasTextTone = true;
            toneBounds = bounds;
            toneSince = 0;
        }
        else if (lightText ? brightness >= .56f : brightness <= .45f)
        {
            if (!toneSince) toneSince = now;
            else if (now - toneSince >= 110) { lightText = !lightText; toneSince = 0; }
        }
        else toneSince = 0;

        const bool jumpList = part == Part::Plate && usePopupAppearance;
        const auto root = TextRoot(background, jumpList);
        const winrt::Windows::UI::Color ink = lightText ? winrt::Windows::UI::Color{255,250,251,253} :
            winrt::Windows::UI::Color{255,18,24,34};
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
        unsigned visited = 0;
        const auto visit = [&](auto&& self, xaml::DependencyObject const& node, int depth, bool colored) -> void {
            if (depth > 30 || ++visited > 2400) return;
            if (auto element = node.try_as<xaml::FrameworkElement>())
            {
                colored = colored || (depth > 0 && HasColoredBackground(element));
                xaml::DependencyProperty property{nullptr};
                if (element.try_as<panes::TextBlock>()) property = panes::TextBlock::ForegroundProperty();
                else if (element.try_as<panes::RichTextBlock>()) property = panes::RichTextBlock::ForegroundProperty();
                else if (element.try_as<panes::ContentPresenter>()) property = panes::ContentPresenter::ForegroundProperty();
                else if (element.try_as<panes::MenuFlyoutItem>() ||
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
                self(self, media::VisualTreeHelper::GetChild(node, i), depth + 1, colored);
        };
        if (root) visit(visit, root, 0, false);
        if (jumpList)
        {
            std::erase_if(jumpTextRoots, [](auto const& entry) { return !entry.get(); });
            for (auto const& entry : jumpTextRoots)
                if (auto row = entry.get(); row && row != root && row.IsLoaded() && row.XamlRoot() == background.XamlRoot())
                    visit(visit, row, 0, false);
        }
    }

    void Paint(bool enabled, Appearance const& appearance, glass_optics::Backdrop const* screen)
    {
        auto item = element.get();
        if (!item || !item.IsLoaded()) return;
        if (!enabled)
        {
            if (latest && item.ReadLocalValue(property) == latest)
            {
                if (old == xaml::DependencyProperty::UnsetValue()) item.ClearValue(property);
                else item.SetValue(property, old);
            }
            frost.reset();
            if (changedTheme) item.RequestedTheme(originalTheme);
            changedTheme = false;
            for (auto const& text : textColors) try { text.Restore(); } catch (...) {}
            textColors.clear();
            hasTextTone = false;
            latest = nullptr;
            return;
        }
        if (part == Part::Menu && !latest && !NativeMenu(item)) return;
        if (part == Part::Nested)
        {
            if (!latest || item.GetValue(property) != latest)
                Set(item, media::SolidColorBrush({0,0,0,0}));
            return;
        }
        if (part == Part::Plate && !usePopupAppearance)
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
        const auto dark = item.ActualTheme() == xaml::ElementTheme::Dark;
        const auto tint = appearance.tint;
        const auto color = tint ? tint & 0xffffffu : usePopupAppearance ? (dark ? 0x152536u : 0xc0cdddu) :
            dark ? 0x23344au : 0xd9e8f5u;
        // Large stock panels have native text and controls over the plate, so keep a small tint in Glass.
        const auto bodyOpacity = appearance.bodyOpacity || usePopupAppearance ? appearance.bodyOpacity :
            appearance.material == 2 ? 72 : appearance.material == 1 ? 55 : appearance.material == 0 ? 0 : 30;
        const auto alpha = static_cast<unsigned int>(std::lround(bodyOpacity * 2.55f));
        const auto body = color | (alpha << 24);
        const auto blur = appearance.blur;
        RECT bounds{};
        float scale = 1;
        if (ScreenBounds(item, bounds, scale))
        {
            const auto now = GetTickCount64();
            if (now >= nextCapture || !backdrop.Contains(bounds))
            {
                auto area = bounds;
                InflateRect(&area, 24, 24);
                MONITORINFO screen{sizeof(MONITORINFO)};
                if (GetMonitorInfoW(MonitorFromRect(&bounds, MONITOR_DEFAULTTONEAREST), &screen))
                    IntersectRect(&area, &area, &screen.rcMonitor);
                backdrop.CaptureSmallRegion(area);
                nextCapture = now + 180;
            }
            PaintText(item, bounds, now, appearance.textTone, body, screen);
            POINT mouse{};
            GetCursorPos(&mouse);
            const auto corner = material_protocol::PanelRadius;
            const auto& opticalBackdrop = screen && screen->Contains(bounds) ? *screen : backdrop;
            if (!optics) optics = std::make_unique<glass_optics::Frame>();
            if (optics->Render(bounds, scale, corner * scale, mouse, glass_optics::Finish::Tracking,
                {appearance.opacity, appearance.refraction, static_cast<float>(blur), tint, body},
                opticalBackdrop))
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
}

bool Relevant(Host host, std::wstring_view name, std::wstring_view type) { return Locate(host, name, type) != Part::None; }

void Observe(Host host, xaml::FrameworkElement const& item)
{
    const auto name = item.Name();
    const auto kind = winrt::get_class_name(item);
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
    if (std::any_of(styles.begin(), styles.end(), [&](auto const& entry) { return entry.element.get() == item; })) return;
    xaml::DependencyProperty background{nullptr};
    if (item.try_as<panes::Panel>()) background = panes::Panel::BackgroundProperty();
    else if (item.try_as<panes::Border>()) background = panes::Border::BackgroundProperty();
    else if (item.try_as<panes::Control>()) background = panes::Control::BackgroundProperty();
    const auto usePopupAppearance = host != Host::SystemPanels || name == L"JumpListRestyledAcrylic";
    if (background) styles.push_back({part, usePopupAppearance, winrt::make_weak(item), background});
}

void FindStartMenus(xaml::XamlRoot const& root)
{
    if (!root || !root.IsHostVisible()) return;
    const auto findPresenters = [](auto&& self, xaml::DependencyObject const& node, unsigned depth) -> void {
        if (!node || depth > 7) return;
        if (auto item = node.try_as<panes::MenuFlyoutPresenter>())
        {
            Observe(Host::Start, item);
            return;
        }
        for (int i = 0, count = media::VisualTreeHelper::GetChildrenCount(node); i < count; ++i)
            self(self, media::VisualTreeHelper::GetChild(node, i), depth + 1);
    };
    for (auto const& popup : media::VisualTreeHelper::GetOpenPopupsForXamlRoot(root))
        if (popup.IsOpen()) findPresenters(findPresenters, popup.Child(), 0);
}

void Update(bool enabled, Appearance const& panel, Appearance const& popup, glass_optics::Backdrop const* screen)
{
    std::erase_if(styles, [](auto const& entry) { return !entry.element.get(); });
    for (auto& entry : styles) try { entry.Paint(enabled, entry.usePopupAppearance ? popup : panel, screen); } catch (...) {}
}
}
