#include <windows.h>
#undef GetCurrentTime
#include <ocidl.h>
#include <xamlom.h>
#include <dwmapi.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Xaml.Automation.Peers.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Controls.Primitives.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.Xaml.Media.Animation.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Shapes.h>
#include <winrt/Windows.UI.Core.h>
#include "GlassOptics.h"
#include "StartGlint.h"
#include "BackdropBlur.h"
#include "PopupGlass.h"
#include "SearchGlass.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace xaml = winrt::Windows::UI::Xaml;
namespace foundation = winrt::Windows::Foundation;
namespace animation = xaml::Media::Animation;

namespace {

constexpr CLSID classId{0x2b5bb2a6, 0x2e33, 0x4db1, {0x9c, 0x03, 0x3b, 0x97, 0x84, 0xd0, 0xe8, 0x63}};
constexpr wchar_t startControlTitle[] = L"DesktopGlass.StartMaterial.Control" DG_MATERIAL_SUFFIX;
constexpr wchar_t searchControlTitle[] = L"DesktopGlass.SearchMaterial.Control" DG_MATERIAL_SUFFIX;
constexpr wchar_t taskbarControlTitle[] = L"DesktopGlass.TaskbarMaterial.Control" DG_MATERIAL_SUFFIX;
constexpr wchar_t flyoutControlTitle[] = L"DesktopGlass.FlyoutMaterial.Control" DG_MATERIAL_SUFFIX;
constexpr wchar_t frameClass[] = L"DesktopGlass.EdgePixels" DG_MATERIAL_SUFFIX;
constexpr wchar_t modeProperty[] = L"DesktopGlass.StartMaterial.Mode";
constexpr wchar_t startRelativePath[] =
    L"\\SystemApps\\Microsoft.Windows.StartMenuExperienceHost_cw5n1h2txyewy\\StartMenuExperienceHost.exe";
constexpr wchar_t searchRelativePath[] =
    L"\\SystemApps\\MicrosoftWindows.Client.CBS_cw5n1h2txyewy\\SearchHost.exe";
constexpr wchar_t taskbarRelativePath[] = L"\\explorer.exe";
constexpr wchar_t flyoutRelativePath[] = L"\\SystemApps\\ShellExperienceHost_cw5n1h2txyewy\\ShellExperienceHost.exe";
const int moduleAnchor = 0;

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

enum class Mode { System, ClearLight, Acrylic, Lens, Highlight, Tracking };
enum class Role { Background, Overlay, Label, ChromeFill, FolderPanel, FolderPreview, Decoration, PanelRadius,
    FolderStroke, GlassStroke, GlassShadow, AllAppsFill, AlphabetFill, ScrollTrack, ScrollThumb,
    TaskbarBody, TaskbarStroke, TrayPanel };
enum class Tone { Auto, Light, Dark };

constexpr winrt::Windows::UI::Color light{255, 250, 251, 253};
constexpr winrt::Windows::UI::Color dark{255, 18, 24, 34};
constexpr unsigned int panelHitFill = 0x03000000;

bool Glass(Mode mode) { return mode >= Mode::Lens; }

bool Folder(Role role) { return role == Role::FolderPanel || role == Role::FolderPreview; }
bool InsetMaterial(Role role) { return Folder(role) || role == Role::ScrollTrack || role == Role::ScrollThumb || role == Role::TrayPanel; }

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
        std::clamp(body - 1, 0, 100), std::clamp(material - 1, 0, 4), text, static_cast<unsigned int>(tint)};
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

bool PanelBounds(xaml::FrameworkElement const& border, HWND relay, RECT& bounds, float& scale)
{
    if (!border || border.Visibility() != xaml::Visibility::Visible) return false;
    auto root = border.XamlRoot();
    if (!root || !root.IsHostVisible()) return false;
    scale = static_cast<float>(root.RasterizationScale());
    if (!std::isfinite(scale) || scale < .5f || scale > 4) return false;
    const auto width = ReadControl(relay, L"DesktopGlass.StartMaterial.Width");
    const auto height = ReadControl(relay, L"DesktopGlass.StartMaterial.Height");
    const auto left = ReadControl(relay, L"DesktopGlass.StartMaterial.X");
    const auto top = ReadControl(relay, L"DesktopGlass.StartMaterial.Y");
    if (width < 32 || width > (TaskbarHost() ? 8192 : 2048) || height < 24 || height > 2048 ||
        std::abs(width - border.ActualWidth() * scale) > 16 * scale ||
        std::abs(height - border.ActualHeight() * scale) > 16 * scale ||
        left < -100000 || left > 100000 || top < -100000 || top > 100000) return false;
    bounds = {left, top, left + width, top + height};
    return ReadControl(relay, L"DesktopGlass.StartMaterial.Width") == width &&
        MonitorFromRect(&bounds, MONITOR_DEFAULTTONULL);
}

bool OverflowBounds(xaml::Controls::Border const& border, RECT& bounds, float& scale)
{
    if (!border || !border.IsLoaded() || border.Visibility() != xaml::Visibility::Visible) return false;
    const auto root = border.XamlRoot();
    if (!root || !root.IsHostVisible() || !root.Content()) return false;
    scale = static_cast<float>(root.RasterizationScale());
    if (!std::isfinite(scale) || scale < .5f || scale > 4) return false;
    const auto size = root.Size();
    const auto area = border.TransformToVisual(root.Content()).TransformBounds({0,0,
        static_cast<float>(border.ActualWidth()), static_cast<float>(border.ActualHeight())});
    if (area.Width < 65 || area.Height < 40 || !std::isfinite(area.X + area.Y + area.Width + area.Height)) return false;

    HWND window = nullptr;
    while ((window = FindWindowExW(nullptr, window, L"TopLevelWindowForOverflowXamlIsland", nullptr)))
    {
        DWORD owner = 0, cloaked = 0;
        GetWindowThreadProcessId(window, &owner);
        RECT windowRect{};
        if (owner != GetCurrentProcessId() || !IsWindowVisible(window) ||
            FAILED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) || cloaked ||
            !GetWindowRect(window, &windowRect) ||
            std::abs(windowRect.right - windowRect.left - size.Width * scale) > 4 * scale ||
            std::abs(windowRect.bottom - windowRect.top - size.Height * scale) > 4 * scale) continue;
        bounds = {windowRect.left + std::lround(area.X * scale), windowRect.top + std::lround(area.Y * scale),
            windowRect.left + std::lround((area.X + area.Width) * scale), windowRect.top + std::lround((area.Y + area.Height) * scale)};
        return true;
    }
    return false;
}

bool IsNavigationGlyph(xaml::FrameworkElement const& element)
{
    if (element.Name() == L"WindowsUpdatePendingReminder" || element.Name() == L"IconOverlay") return false;
    auto parent = xaml::Media::VisualTreeHelper::GetParent(element);
    for (int level = 0; parent && level < 14; ++level)
    {
        if (auto control = parent.try_as<xaml::FrameworkElement>())
        {
            const auto name = control.Name();
            if (name == L"NavigationPanePlacesListView" || name == L"PowerButton") return true;
        }
        parent = xaml::Media::VisualTreeHelper::GetParent(parent);
    }
    return false;
}

bool InSearchField(xaml::FrameworkElement const& element)
{
    xaml::DependencyObject parent = element;
    for (int level = 0; parent && level < 9; ++level)
    {
        if (auto control = parent.try_as<xaml::FrameworkElement>())
        {
            const auto name = control.Name();
            if (name == L"SearchBoxToggleButton" || name == L"StartMenuSearchBox" || name == L"SearchTextBox" ||
                name == L"SearchBoxControl" || std::wstring_view(winrt::get_class_name(control)).ends_with(L".SearchBoxToggleButton"))
                return true;
        }
        parent = xaml::Media::VisualTreeHelper::GetParent(parent);
    }
    return false;
}

template <typename Predicate>
xaml::FrameworkElement FindAncestor(xaml::DependencyObject element, Predicate matches)
{
    for (int depth = 0; element && depth < 32; ++depth)
    {
        const auto control = element.try_as<xaml::FrameworkElement>();
        if (control && matches(control)) return control;
        element = xaml::Media::VisualTreeHelper::GetParent(element);
    }
    return nullptr;
}

bool IsExpandedFolder(xaml::FrameworkElement const& control)
{
    const auto className = winrt::get_class_name(control);
    return std::wstring_view(className).ends_with(L".ExpandedFolderList") || control.Name() == L"StartFolderModal";
}

bool IsExpandedPlate(xaml::Controls::Border const& border)
{
    using xaml::Media::VisualTreeHelper;
    const auto parent = VisualTreeHelper::GetParent(border).try_as<xaml::FrameworkElement>();
    const auto folder = parent && parent.Name() == L"Root" ? VisualTreeHelper::GetParent(parent).try_as<xaml::FrameworkElement>() : parent;
    return folder && IsExpandedFolder(folder) && !border.Child() &&
        (border.Name().empty() || border.Name() == L"FolderBackground");
}

xaml::FrameworkElement AllAppsRow(xaml::FrameworkElement const& element)
{
    xaml::FrameworkElement row{nullptr};
    xaml::DependencyObject parent = element;
    for (int depth = 0; parent && depth < 14; ++depth)
    {
        if (auto control = parent.try_as<xaml::FrameworkElement>())
        {
            const auto className = winrt::get_class_name(control);
            const std::wstring_view type(className);
            if (type.ends_with(L".AllAppsGridListViewItem") || type.ends_with(L".AllAppsZoomListViewItem") ||
                type.ends_with(L".AllAppsListViewItem")) return control;
            if (!row && (control.try_as<xaml::Controls::ListViewItem>() || control.try_as<xaml::Controls::GridViewItem>()))
                row = control;
            const auto name = control.Name();
            if (row && (name == L"AllAppsGrid" || name == L"AppsList" || name == L"ZoomAppsList" || name == L"AllAppsRoot"))
                return row;
        }
        parent = xaml::Media::VisualTreeHelper::GetParent(parent);
    }
    return nullptr;
}

bool StartActionName(std::wstring_view name)
{
    return name == L"ExpandedFolderNameTextBox" || name == L"ShowAllAppsButton" || name == L"CloseAllAppsButton" ||
        name == L"ViewSelectionButton";
}

bool InStartAction(xaml::FrameworkElement const& element)
{
    xaml::DependencyObject parent = element;
    for (int depth = 0; parent && depth < 7; ++depth)
    {
        if (const auto control = parent.try_as<xaml::FrameworkElement>(); control && StartActionName(control.Name())) return true;
        parent = xaml::Media::VisualTreeHelper::GetParent(parent);
    }
    return false;
}

xaml::Controls::Button AppGroupHeading(xaml::FrameworkElement const& part)
{
    if (part.Name() != L"Border" || !part.try_as<xaml::Controls::Border>()) return nullptr;
    const auto parent = xaml::Media::VisualTreeHelper::GetParent(part).try_as<xaml::Controls::Button>();
    return parent && parent.Name() == L"Header" && AllAppsRow(parent) ? parent : nullptr;
}

bool InAlphabetIndex(xaml::FrameworkElement const& part)
{
    return static_cast<bool>(FindAncestor(part, [](auto const& element) {
        const auto name = element.Name();
        const auto className = winrt::get_class_name(element);
        return name == L"ZoomedOutPresenter" || name == L"ZoomAppsList" ||
            std::wstring_view(className).ends_with(L".AllAppsZoomListViewItem");
    }));
}

std::pair<xaml::FrameworkElement, glass_optics::GlintShape> SelectionTarget(xaml::FrameworkElement const& part)
{
    using glass_optics::GlintShape;
    const auto name = part.Name();
    if (name == L"BorderBackground")
        return {AllAppsRow(part), GlintShape::ListRow};
    if (const auto heading = AppGroupHeading(part))
        return {heading, GlintShape::ListRow};

    if (name == L"BackgroundBorder" || name == L"PointerOverBackground" || name == L"HoverBackground")
    {
        auto owner = FindAncestor(part, [](auto const& control) {
            const auto type = winrt::get_class_name(control);
            return control.template try_as<xaml::Controls::GridViewItem>() ||
                std::wstring_view(type).ends_with(L".NavigationPaneButton") ||
                (std::wstring_view(type).ends_with(L".AppListViewItem") && IsNavigationGlyph(control));
        });
        return {owner, owner.try_as<xaml::Controls::GridViewItem>() ? GlintShape::Tile : GlintShape::Button};
    }

    if (name == L"BorderElement" || (name == L"ContentPresenter" && part.try_as<xaml::Controls::ContentPresenter>()))
    {
        auto owner = FindAncestor(part, [&](auto const& control) {
            const auto target = control.Name();
            return name == L"BorderElement" ? target == L"ExpandedFolderNameTextBox" || target == L"SearchBoxToggleButton" ||
                target == L"StartMenuSearchBox" :
                target == L"ShowAllAppsButton" || target == L"CloseAllAppsButton" || target == L"ViewSelectionButton";
        });
        return {owner, owner && owner.Name() != L"ExpandedFolderNameTextBox" && name == L"BorderElement" ?
            GlintShape::Search : GlintShape::Button};
    }

    if (part.try_as<xaml::Controls::Primitives::ListViewItemPresenter>()) return {AllAppsRow(part), GlintShape::ListRow};
    return {nullptr, GlintShape::None};
}

glass_optics::Settings InsetSettings(HWND relay, bool tray, bool darkBase)
{
    const auto read = [&](wchar_t const* key, int fallback, int maximum = 100) {
        const auto value = ReadControl(relay, key);
        return value ? std::clamp(value - 1, 0, maximum) : fallback;
    };
    const auto tint = static_cast<unsigned int>(ReadControl(relay, L"DesktopGlass.StartMaterial.InsetTint"));
    const auto color = tint ? tint & 0xFFFFFFu : darkBase ? 0x152536u : tray ? 0xC0CDDDu : 0xE7EFF8u;
    const auto bodyAlpha = read(L"DesktopGlass.StartMaterial.InsetBodyOpacity", tray ? 27 : 48);
    return {
        1.f - read(L"DesktopGlass.StartMaterial.InsetTransparency", 64) / 100.f,
        read(L"DesktopGlass.StartMaterial.InsetRefraction", tray ? 74 : 78) / 100.f,
        static_cast<float>(read(L"DesktopGlass.StartMaterial.InsetBlur", 0, 30)),
        tint, color | static_cast<unsigned int>(std::lround(bodyAlpha * 2.55f)) << 24};
}

POINT RimPointer(RECT bounds, POINT point, float reach)
{
    const auto margin = static_cast<LONG>(std::ceil(reach));
    const RECT inside{bounds.left + margin, bounds.top + margin, bounds.right - margin, bounds.bottom - margin};
    InflateRect(&bounds, margin, margin);
    return PtInRect(&bounds, point) && !PtInRect(&inside, point) ? point : POINT{-100000, -100000};
}

struct Property
{
    struct StateKey
    {
        winrt::weak_ref<animation::ObjectKeyFrame> frame;
        foundation::IInspectable original;
    };

    winrt::weak_ref<xaml::FrameworkElement> element;
    xaml::DependencyProperty property;
    Role role;
    bool navigationGlyph = false;
    bool searchDescendant = false;
    foundation::IInspectable original{nullptr};
    foundation::IInspectable applied{nullptr};
    std::unique_ptr<glass_optics::Frame> optics;
    std::unique_ptr<glass_optics::SurfaceBlur> blurLayer;
    Tone labelTone = Tone::Auto;
    LONG insetSequence = 0;
    RECT insetBounds{};
    glass_optics::Settings insetSettings{};
    POINT insetPointer{};
    std::vector<StateKey> stateKeys;
    bool observedStates = false;

    void Restore(xaml::FrameworkElement const& control)
    {
        for (auto const& record : stateKeys)
        {
            try {
                if (auto frame = record.frame.get(); frame && frame.Value() == applied) frame.Value(record.original);
            } catch (...) {}
        }
        stateKeys.clear();
        observedStates = false;
        if (applied && control.ReadLocalValue(property) == applied)
        {
            if (original == xaml::DependencyProperty::UnsetValue()) control.ClearValue(property);
            else control.SetValue(property, original);
        }
        applied = nullptr;
        original = nullptr;
        optics.reset();
        blurLayer.reset();
        labelTone = Tone::Auto;
        insetSequence = 0;
    }

    void KeepStateBrush(xaml::FrameworkElement const& control)
    {
        if (observedStates) return;
        const auto name = control.Name();
        const auto action = role == Role::AlphabetFill ||
            (name == L"ContentPresenter" && control.try_as<xaml::Controls::ContentPresenter>() && InStartAction(control));
        const auto scroll = role == Role::ScrollTrack || role == Role::ScrollThumb;
        if (!action && !scroll) return;
        observedStates = true;

        auto replace = [&](auto&& replace, animation::Timeline const& timeline) -> void {
            if (auto tree = timeline.try_as<animation::Storyboard>())
            {
                for (auto const& child : tree.Children()) replace(replace, child);
                return;
            }
            auto keyed = timeline.try_as<animation::ObjectAnimationUsingKeyFrames>();
            if (!keyed) return;
            const auto target = animation::Storyboard::GetTargetName(keyed);
            const auto propertyPath = animation::Storyboard::GetTargetProperty(keyed);
            const std::wstring_view path(propertyPath);
            if ((!target.empty() && target != name) || (target.empty() && scroll) ||
                !(action ? path == L"Background" || path.ends_with(L".Background)") || path.ends_with(L".Background") :
                    path == L"Fill" || path.ends_with(L".Fill)") || path.ends_with(L".Fill"))) return;
            for (auto const& frame : keyed.KeyFrames())
            {
                auto value = frame.Value();
                if (!value || value == applied || !value.try_as<xaml::Media::Brush>()) continue;
                try {
                    frame.Value(applied);
                    stateKeys.push_back({winrt::make_weak(frame), value});
                } catch (...) {}
            }
        };
        for (xaml::DependencyObject node = control; node; node = xaml::Media::VisualTreeHelper::GetParent(node))
        {
            auto root = node.try_as<xaml::FrameworkElement>();
            if (!root) continue;
            for (auto const& group : xaml::VisualStateManager::GetVisualStateGroups(root))
            {
                for (auto const& state : group.States())
                    if (auto storyboard = state.Storyboard()) replace(replace, storyboard);
                for (auto const& transition : group.Transitions())
                    if (auto storyboard = transition.Storyboard()) replace(replace, storyboard);
            }
            if (action || root.try_as<xaml::Controls::Primitives::ScrollBar>()) break;
        }
    }

    void SetLabel(xaml::FrameworkElement const& control, Tone tone)
    {
        if (searchDescendant && !InSearchField(control)) return;
        if (tone == Tone::Auto) { Restore(control); return; }
        if (applied && control.ReadLocalValue(property) == applied)
        {
            if (tone != labelTone) applied.as<xaml::Media::SolidColorBrush>().Color(tone == Tone::Light ? light : dark);
        }
        else
        {
            original = control.ReadLocalValue(property);
            applied = xaml::Media::SolidColorBrush(tone == Tone::Light ? light : dark);
            control.SetValue(property, applied);
        }
        labelTone = tone;
    }

    void Update(Mode mode, Tone tone)
    {
        auto control = element.get();
        if (!control) return;
        Restore(control);
        if (mode == Mode::System) return;
        if (searchDescendant && !InSearchField(control)) return;
        if ((role == Role::PanelRadius || role == Role::GlassStroke || role == Role::GlassShadow) && !Glass(mode)) return;
        if (role == Role::Label)
        {
            if (tone != Tone::Auto && (!navigationGlyph || IsNavigationGlyph(control))) SetLabel(control, tone);
            return;
        }

        original = control.ReadLocalValue(property);
        if (role == Role::Overlay) applied = winrt::box_value(xaml::Visibility::Collapsed);
        else if (role == Role::Decoration || role == Role::GlassShadow) applied = winrt::box_value(0.0);
        else if (role == Role::PanelRadius) applied = winrt::box_value(xaml::CornerRadius{
            material_protocol::PanelRadius, material_protocol::PanelRadius, material_protocol::PanelRadius, material_protocol::PanelRadius});
        else if (InsetMaterial(role) || (role == Role::Background && Glass(mode)))
        {
            xaml::Media::ImageBrush brush;
            brush.Stretch(xaml::Media::Stretch::Fill);
            optics = std::make_unique<glass_optics::Frame>();
            applied = brush;
        }
        else if (mode == Mode::ClearLight || role == Role::ChromeFill || role == Role::FolderStroke ||
            role == Role::GlassStroke || role == Role::AllAppsFill || role == Role::AlphabetFill ||
            role == Role::TaskbarStroke ||
            (role == Role::TaskbarBody && mode != Mode::Acrylic))
            applied = xaml::Media::SolidColorBrush({static_cast<uint8_t>(role == Role::Background ? panelHitFill >> 24 : 0), 0, 0, 0});
        else
        {
            xaml::Media::AcrylicBrush brush;
            brush.BackgroundSource(xaml::Media::AcrylicBackgroundSource::Backdrop);
            brush.TintColor({255, 240, 243, 248});
            brush.TintOpacity(0.24);
            brush.TintLuminosityOpacity(winrt::box_value(0.44).as<foundation::IReference<double>>());
            brush.FallbackColor({255, 233, 237, 244});
            applied = brush;
        }
        control.SetValue(property, applied);
    }

    void KeepMaterial(Mode mode)
    {
        auto control = element.get();
        if (!control || !control.IsLoaded()) return;
        if ((role == Role::PanelRadius || role == Role::GlassStroke || role == Role::GlassShadow) && !Glass(mode)) return;
        if (!applied) { Update(mode, Tone::Auto); return; }
        if (InsetMaterial(role) || role == Role::ChromeFill || role == Role::AlphabetFill) KeepStateBrush(control);

        auto effective = control.GetValue(property);
        if (role == Role::Overlay)
        {
            if (winrt::unbox_value_or(effective, xaml::Visibility::Visible) == xaml::Visibility::Collapsed) return;
        }
        else if (role == Role::Decoration || role == Role::GlassShadow)
        {
            if (winrt::unbox_value_or(effective, 1.0) == 0) return;
        }
        else if (role == Role::PanelRadius)
        {
            if (winrt::unbox_value_or(effective, xaml::CornerRadius{}).TopLeft == material_protocol::PanelRadius) return;
        }
        else if (effective == applied) return;

        // The Start template can replace local values during a theme switch. Preserve its latest value for exit.
        auto current = control.ReadLocalValue(property);
        if (current != applied) original = current;
        control.SetValue(property, applied);
    }

    void PaintGlass(HWND relay, Mode mode, glass_optics::Backdrop const& source)
    {
        if (role != Role::Background || !optics) return;
        auto border = element.get().try_as<xaml::Controls::Border>();
        if (!border || border.ReadLocalValue(property) != applied) return;
        float scale = 1;
        RECT bounds{};
        if (!PanelBounds(border, relay, bounds, scale)) return;
        POINT pointer{};
        GetCursorPos(&pointer);
        const auto testPointer = ReadControl(relay, L"DesktopGlass.StartMaterial.TestPointer");
        if (testPointer == 1 || testPointer == 2)
        {
            const auto width = bounds.right - bounds.left;
            pointer = {bounds.left + (testPointer == 1 ? width / 5 : width * 4 / 5), bounds.top + 3};
        }
        const auto finish = static_cast<glass_optics::Finish>(static_cast<int>(mode) - static_cast<int>(Mode::Lens));
        const auto transparency = ReadControl(relay, L"DesktopGlass.StartMaterial.Transparency");
        const auto refraction = ReadControl(relay, L"DesktopGlass.StartMaterial.Refraction");
        const auto blur = ReadControl(relay, L"DesktopGlass.StartMaterial.Blur");
        const glass_optics::Settings settings{
            transparency ? 1 - (std::clamp(transparency, 1, 101) - 1) / 100.f : .66f,
            refraction ? (std::clamp(refraction, 1, 101) - 1) / 100.f : .8f,
            static_cast<float>(std::clamp(blur, 1, 31) - 1),
            static_cast<unsigned int>(ReadControl(relay, L"DesktopGlass.StartMaterial.Tint")), panelHitFill};
        ApplyBlur(border, settings.blur, static_cast<float>(border.CornerRadius().TopLeft));
        auto image = applied.as<xaml::Media::ImageBrush>();
        if (optics->Render(bounds, scale, static_cast<float>(border.CornerRadius().TopLeft) * scale,
            pointer, finish, settings, source) && image.ImageSource() != optics->Bitmap()) image.ImageSource(optics->Bitmap());
    }

    void PaintInset(HWND relay, xaml::FrameworkElement const& panel, RECT panelBounds, float scale,
        glass_optics::Backdrop const& source, LONG sequence, Tone tone, POINT cursor)
    {
        if (!InsetMaterial(role) || !optics) return;
        auto control = element.get();
        if (!control || !control.IsLoaded() || control.XamlRoot() != panel.XamlRoot() ||
            control.ReadLocalValue(property) != applied || !control.ActualWidth() || !control.ActualHeight() ||
            FindAncestor(control, [](auto const& parent) { return parent.Visibility() != xaml::Visibility::Visible; })) return;
        const auto size = control.TransformToVisual(panel).TransformBounds({0, 0,
            static_cast<float>(control.ActualWidth()), static_cast<float>(control.ActualHeight())});
        if (!std::isfinite(size.X + size.Y + size.Width + size.Height)) return;
        const RECT bounds{panelBounds.left + std::lround(size.X * scale), panelBounds.top + std::lround(size.Y * scale),
            panelBounds.left + std::lround((size.X + size.Width) * scale), panelBounds.top + std::lround((size.Y + size.Height) * scale)};
        if (bounds.left < panelBounds.left - 2 || bounds.top < panelBounds.top - 2 ||
            bounds.right > panelBounds.right + 2 || bounds.bottom > panelBounds.bottom + 2) return;

        const auto expanded = role == Role::FolderPanel;
        const auto preview = role == Role::FolderPreview;
        const bool darkBase = tone == Tone::Light || (tone == Tone::Auto && control.ActualTheme() == xaml::ElementTheme::Dark);
        const auto opacity = preview ? 22 : role == Role::ScrollThumb ? 65 : 12;
        const auto color = role == Role::ScrollThumb ? (darkBase ? 0xE0E9F5u : 0x415A73u) :
            (darkBase ? 0x152536u : 0xE7EFF8u);
        const auto body = color | static_cast<unsigned int>(std::lround(opacity * 2.55f)) << 24;
        const auto settings = expanded ? InsetSettings(relay, false, darkBase) :
            glass_optics::Settings{.55f, preview ? .87f : .72f, .5f, 0, body};
        const auto pointer = expanded ? RimPointer(bounds, cursor, 78.f * scale) : POINT{};
        const auto radius = expanded ? material_protocol::PanelRadius : preview ? 5.f : size.Width * .5f;
        if (expanded) ApplyBlur(control, settings.blur, radius);
        if (sequence == insetSequence && settings == insetSettings && EqualRect(&bounds, &insetBounds) &&
            pointer.x == insetPointer.x && pointer.y == insetPointer.y) return;
        const auto finish = expanded ? glass_optics::Finish::Tracking : glass_optics::Finish::Highlight;
        if (!optics->Render(bounds, scale, radius * scale, pointer, finish, settings, source)) return;
        auto image = applied.as<xaml::Media::ImageBrush>();
        if (image.ImageSource() != optics->Bitmap()) image.ImageSource(optics->Bitmap());
        insetSequence = sequence;
        insetBounds = bounds;
        insetSettings = settings;
        insetPointer = pointer;
    }

    void ApplyBlur(xaml::FrameworkElement const& control, float amount, float radius)
    {
        if (amount <= 0) { blurLayer.reset(); return; }
        if (!blurLayer) blurLayer = std::make_unique<glass_optics::SurfaceBlur>();
        blurLayer->Apply(control, static_cast<int>(amount), radius);
    }
};

void BindTaskbarElement(xaml::FrameworkElement const& control);

// Each XAML thread owns its original values and restores them on its dispatcher.
struct ThreadStyle
{
    xaml::DispatcherTimer timer;
    std::vector<Property> properties;
    std::vector<glass_optics::Glint> glints;
    search_glass::Surface searchPage;
    winrt::weak_ref<xaml::Controls::Border> searchPanel;
    winrt::weak_ref<xaml::FrameworkElement> startPanel;
    winrt::weak_ref<xaml::FrameworkElement> taskbarPanel;
    winrt::weak_ref<xaml::FrameworkElement> taskbarRoot;
    winrt::handle taskbarTargetMap;
    winrt::handle trayTargetMap;
    ULONGLONG nextTaskbarTargets = 0;
    ULONGLONG nextTrayTargets = 0;
    winrt::weak_ref<xaml::Controls::Border> trayPanel;
    glass_optics::Backdrop trayBackdrop;
    glass_optics::SurfaceBlur taskbarBlur;
    ULONGLONG nextTraySample = 0;
    Mode mode = Mode::System;
    Tone preferredTone = Tone::Auto;
    ULONGLONG nextSample = 0;
    ULONGLONG nextTextRefresh = 0;
    glass_optics::Backdrop backdrop;
    winrt::handle mapping;
    void* mappedPixels = nullptr;
    LONG lastGlassSequence = 0;
    bool folderWasOpen = false;
    Tone folderTone = Tone::Auto;
    ULONGLONG folderToneSince = 0;
    void RenewTaskbarControls(xaml::FrameworkElement const& root)
    {
        if (!root || !root.IsLoaded() || !root.XamlRoot()) return;
        std::vector<xaml::FrameworkElement> elements;
        const auto visit = [&](auto&& visit, xaml::DependencyObject const& node, int depth) -> void {
            if (depth > 24) return;
            if (auto control = node.try_as<xaml::FrameworkElement>())
                elements.push_back(control);
            for (int i = 0, total = xaml::Media::VisualTreeHelper::GetChildrenCount(node); i < total; ++i)
                visit(visit, xaml::Media::VisualTreeHelper::GetChild(node, i), depth + 1);
        };
        visit(visit, root, 0);
        for (auto const& element : elements) BindTaskbarElement(element);
    }

    void PublishTaskbarTargets(xaml::FrameworkElement const& frame, RECT bounds, float scale, bool tray = false)
    {
        auto& next = tray ? nextTrayTargets : nextTaskbarTargets;
        auto& mapping = tray ? trayTargetMap : taskbarTargetMap;
        if (GetTickCount64() < next) return;
        next = GetTickCount64() + 160;
        constexpr int capacity = 128;
        struct Map { volatile LONG sequence; LONG count; RECT bounds; RECT targets[capacity]; };
        if (!mapping)
            mapping.attach(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Map),
                tray ? L"Local\\DesktopGlass.TrayTargets" DG_MATERIAL_SUFFIX : L"Local\\DesktopGlass.TaskbarTargets" DG_MATERIAL_SUFFIX));
        if (!mapping) return;
        std::array<RECT, capacity> targets{};
        int count = 0;
        for (auto const& glint : glints)
        {
            const auto item = glint.element.get();
            if (glint.tray != tray || !item || !item.IsLoaded() || item.XamlRoot() != frame.XamlRoot() ||
                item.Visibility() != xaml::Visibility::Visible || count == capacity) continue;
            auto outline = glint.background.get();
            if (!outline || !outline.IsLoaded() || outline.ActualWidth() < 12 || outline.ActualHeight() < 12)
                outline = item;
            const auto box = outline.TransformToVisual(frame).TransformBounds({0,0,
                static_cast<float>(outline.ActualWidth()), static_cast<float>(outline.ActualHeight())});
            if (!std::isfinite(box.X + box.Y + box.Width + box.Height) || box.Width < 12 || box.Height < 12 ||
                box.X < 0 || box.X + box.Width > frame.ActualWidth() + 1 ||
                box.Y < 0 || box.Y + box.Height > frame.ActualHeight() + 1) continue;
            const RECT absolute{bounds.left + std::lround(box.X * scale), bounds.top + std::lround(box.Y * scale),
                bounds.left + std::lround((box.X + box.Width) * scale), bounds.top + std::lround((box.Y + box.Height) * scale)};
            if (std::none_of(targets.begin(), targets.begin() + count, [&](auto const& entry) { return EqualRect(&entry, &absolute); }))
                targets[count++] = absolute;
        }
        const auto data = static_cast<Map*>(MapViewOfFile(mapping.get(), FILE_MAP_WRITE, 0, 0, sizeof(Map)));
        if (!data) return;
        InterlockedIncrement(&data->sequence);
        data->count = count;
        data->bounds = bounds;
        std::copy_n(targets.data(), count, data->targets);
        InterlockedIncrement(&data->sequence);
        UnmapViewOfFile(data);
    }

    void ReadGlassFrame()
    {
        constexpr size_t capacity = 8 + 16 + 4ull * 2200 * 2200;
        if (!mappedPixels)
        {
            mapping.attach(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                static_cast<DWORD>(capacity), frameClass));
            if (!mapping) return;
            mappedPixels = MapViewOfFile(mapping.get(), FILE_MAP_READ, 0, 0, capacity);
            if (!mappedPixels) { mapping.close(); return; }
        }
        auto header = static_cast<volatile LONG const*>(mappedPixels);
        const auto sequence = header[0];
        if (!sequence || (sequence & 1) || sequence == lastGlassSequence) return;
        MemoryBarrier();
        const auto bytes = header[1];
        if (bytes < 16 || static_cast<size_t>(bytes) > capacity - 8) return;
        const auto* data = static_cast<unsigned char const*>(mappedPixels) + 8;
        glass_optics::Backdrop captured;
        if (!captured.Read(data, static_cast<size_t>(bytes))) return;
        MemoryBarrier();
        if (sequence != header[0]) return;
        backdrop = std::move(captured);
        lastGlassSequence = sequence;
    }

    void CloseGlassFrame() noexcept
    {
        if (mappedPixels) UnmapViewOfFile(mappedPixels);
        mappedPixels = nullptr;
        mapping.close();
        backdrop.pixels.clear();
        lastGlassSequence = 0;
    }

    void RefreshLabels()
    {
        if (mode == Mode::System || preferredTone == Tone::Auto) return;
        for (auto& property : properties)
        {
            if (property.role != Role::Label) continue;
            try
            {
                auto control = property.element.get();
                if (control && (!property.navigationGlyph || IsNavigationGlyph(control)))
                {
                    const auto tone = folderWasOpen && folderTone != Tone::Auto && FindAncestor(control, IsExpandedFolder)
                        ? folderTone : preferredTone;
                    property.SetLabel(control, tone);
                }
            }
            catch (...) {}
        }
    }

    void PaintSurfaces(HWND relay)
    {
        if (TaskbarHost())
        {
            constexpr wchar_t ready[] = L"DesktopGlass.StartMaterial.TaskbarReady";
            const auto background = taskbarPanel.get();
            const auto frame = taskbarRoot.get();
            const auto panel = frame && frame.IsLoaded() ? frame : background;
            RECT position{};
            float scale = 1;
            if (mode != Mode::System && PanelBounds(panel, relay, position, scale))
            {
                const auto blur = std::clamp(ReadControl(relay, L"DesktopGlass.StartMaterial.Blur") - 1, 0, 30);
                const auto blurConnected = taskbarBlur.Apply(background, blur);
                if (blurConnected)
                    SetPropW(relay, L"DesktopGlass.StartMaterial.TaskbarBlur", reinterpret_cast<HANDLE>(static_cast<INT_PTR>(blur)));
                else RemovePropW(relay, L"DesktopGlass.StartMaterial.TaskbarBlur");
                const auto tint = static_cast<unsigned int>(ReadControl(relay, L"DesktopGlass.StartMaterial.Tint"));
                const auto color = tint ? tint : preferredTone == Tone::Light ? 0x19283Bu : 0xE6EFF9u;
                const auto opacity = tint ? static_cast<uint8_t>(22) : static_cast<uint8_t>(4);
                const winrt::Windows::UI::Color fill{opacity, static_cast<uint8_t>(color >> 16),
                    static_cast<uint8_t>(color >> 8), static_cast<uint8_t>(color)};
                for (auto& property : properties)
                {
                    if (property.role != Role::TaskbarBody || property.element.get() != background || !property.applied) continue;
                    if (const auto brush = property.applied.try_as<xaml::Media::SolidColorBrush>(); brush && brush.Color() != fill)
                        brush.Color(fill);
                    if (const auto brush = property.applied.try_as<xaml::Media::AcrylicBrush>(); brush)
                    {
                        const winrt::Windows::UI::Color opaque{255, fill.R, fill.G, fill.B};
                        if (brush.TintColor() != opaque) brush.TintColor(opaque);
                    }
                    if (background.GetValue(property.property) == property.applied)
                        SetPropW(relay, ready, reinterpret_cast<HANDLE>(1));
                }
                PublishTaskbarTargets(panel, position, scale);
            }
            else
            {
                taskbarBlur.Clear();
                taskbarTargetMap.close();
                RemovePropW(relay, ready);
                for (auto& glint : glints) if (!glint.tray) glint.Hide();
            }
            PaintTray(relay);
            return;
        }
        if (SearchHost())
        {
            auto panel = searchPanel.get();
            RECT position{};
            float scale = 1;
            int webX = -1, webY = -1;
            if (mode != Mode::System && PanelBounds(panel, relay, position, scale))
            {
                POINT pointer{};
                GetCursorPos(&pointer);
                const auto x = (pointer.x - position.left) / scale;
                const auto y = (pointer.y - position.top) / scale;
                if (auto web = searchPage.view.get(); web && web.IsLoaded())
                {
                    const auto origin = web.TransformToVisual(panel).TransformPoint({0, 0});
                    webX = static_cast<int>(std::lround(x - origin.X));
                    webY = static_cast<int>(std::lround(y - origin.Y));
                }
                for (auto& glint : glints)
                    try { glint.Paint(panel, {x, y}); }
                    catch (...) { glint.Hide(); }
            }
            else for (auto& glint : glints) glint.Detach();
            searchPage.Apply(mode != Mode::System, preferredTone == Tone::Light,
                std::clamp(ReadControl(relay, L"DesktopGlass.StartMaterial.Blur") - 1, 0, 30),
                ReadControl(relay, L"DesktopGlass.StartMaterial.Tint"), webX, webY);
            return;
        }
        for (auto const& property : properties)
        {
            if (mode == Mode::System) break;
            if (property.role != Role::Background) continue;
            auto border = property.element.get().try_as<xaml::Controls::Border>();
            float scale = 1;
            RECT bounds{};
            if (!PanelBounds(border, relay, bounds, scale)) continue;
            POINT cursor{};
            GetCursorPos(&cursor);
            if (ReadControl(relay, L"DesktopGlass.StartMaterial.GlintTest"))
                cursor = {bounds.left + ReadControl(relay, L"DesktopGlass.StartMaterial.GlintX"),
                    bounds.top + ReadControl(relay, L"DesktopGlass.StartMaterial.GlintY")};
            bool modalOpen = false;
            RECT folderBounds{};
            for (auto& inset : properties)
            {
                if (!InsetMaterial(inset.role)) continue;
                try {
                    const auto control = inset.element.get();
                    const bool open = inset.role == Role::FolderPanel && control && control.IsLoaded() && control.XamlRoot() == border.XamlRoot() &&
                        control.ActualWidth() > 0 &&
                        !FindAncestor(control, [](auto const& parent) { return parent.Visibility() != xaml::Visibility::Visible; });
                    const auto insetTone = open && folderTone != Tone::Auto ? folderTone : preferredTone;
                    inset.PaintInset(relay, border, bounds, scale, backdrop, lastGlassSequence, insetTone, cursor);
                    if (open) { modalOpen = true; folderBounds = inset.insetBounds; }
                } catch (...) {}
            }
            if (modalOpen && folderBounds.right > folderBounds.left && backdrop.Contains(folderBounds) &&
                !ReadControl(relay, L"DesktopGlass.StartMaterial.TextTone"))
            {
                const auto brightness = backdrop.MeanBrightness(folderBounds);
                const auto now = GetTickCount64();
                if (folderTone == Tone::Auto) folderTone = brightness < .50f ? Tone::Light : Tone::Dark;
                else if (folderTone == Tone::Light ? brightness >= .56f : brightness <= .45f)
                {
                    if (!folderToneSince) folderToneSince = now;
                else if (now - folderToneSince >= 145)
                    {
                        folderTone = folderTone == Tone::Light ? Tone::Dark : Tone::Light;
                        folderToneSince = 0;
                    }
                }
                else folderToneSince = 0;
            }
            else { folderTone = Tone::Auto; folderToneSince = 0; }
            if (modalOpen != folderWasOpen)
            {
                folderWasOpen = modalOpen;
                for (auto& glint : glints) glint.Hide();
                return;
            }
            for (auto& glint : glints)
            {
                try {
                    if (modalOpen && !FindAncestor(glint.element.get(), IsExpandedFolder)) { glint.Hide(); continue; }
                    glint.Paint(border, {(cursor.x - bounds.left) / scale, (cursor.y - bounds.top) / scale});
                }
                catch (...) { glint.Hide(); }
            }
            return;
        }
        folderWasOpen = false;
        folderTone = Tone::Auto;
        folderToneSince = 0;
        for (auto& glint : glints) glint.Detach();
    }

    void PaintTaskbarGlints(xaml::FrameworkElement const& panel, RECT bounds, float scale, POINT pointer, bool tray = false)
    {
        for (auto& glint : glints)
            try {
                if (auto target = glint.element.get(); glint.tray == tray && target && target.XamlRoot() == panel.XamlRoot())
                    glint.Paint(panel, {(pointer.x - bounds.left) / scale, (pointer.y - bounds.top) / scale});
            } catch (...) { glint.Hide(); }
    }

    void PaintTray(HWND relay)
    {
        const auto panel = trayPanel.get();
        float scale = 1.f;
        RECT bounds{};
        if (mode == Mode::System || !OverflowBounds(panel, bounds, scale))
        {
            nextTraySample = 0;
            trayBackdrop.pixels.clear();
            trayTargetMap.close();
            for (auto& glint : glints) if (glint.tray) glint.Hide();
            return;
        }
        const auto now = GetTickCount64();
        if (now >= nextTraySample || !trayBackdrop.Contains(bounds))
        {
            RenewTaskbarControls(panel.XamlRoot().Content().try_as<xaml::FrameworkElement>());
            RECT region = bounds;
            InflateRect(&region, 26, 26);
            MONITORINFO monitor{sizeof(MONITORINFO)};
            if (GetMonitorInfoW(MonitorFromRect(&bounds, MONITOR_DEFAULTTONEAREST), &monitor))
                IntersectRect(&region, &region, &monitor.rcMonitor);
            trayBackdrop.CaptureSmallRegion(region);
            nextTraySample = now + 145;
        }
        POINT pointer{};
        GetCursorPos(&pointer);
        for (auto& property : properties)
        {
            if (property.role != Role::TrayPanel || property.element.get() != panel || !property.optics || !property.applied) continue;
            const bool darkBase = preferredTone == Tone::Light ||
                (preferredTone == Tone::Auto && panel.ActualTheme() == xaml::ElementTheme::Dark);
            const auto settings = InsetSettings(relay, true, darkBase);
            property.ApplyBlur(panel, settings.blur, material_protocol::PanelRadius);
            const auto image = property.applied.try_as<xaml::Media::ImageBrush>();
            if (image && property.optics->Render(bounds, scale, material_protocol::PanelRadius * scale, pointer, glass_optics::Finish::Tracking,
                settings, trayBackdrop) && image.ImageSource() != property.optics->Bitmap())
                image.ImageSource(property.optics->Bitmap());
        }
        PublishTaskbarTargets(panel, bounds, scale, true);
    }

    ThreadStyle()
    {
        timer.Interval(std::chrono::milliseconds(180));
        timer.Tick([this](auto const&, auto const&) {
            const auto relay = FindRelay();
            const auto next = GetMode(relay);
            const auto tone = GetTone(relay);
            if (mode != next || preferredTone != tone)
            {
                for (auto& property : properties)
                {
                    if (mode == next && property.role != Role::Label) continue;
                    try { property.Update(next, tone); } catch (...) {}
                }
                mode = next;
                if (mode == Mode::System) CloseGlassFrame();
                preferredTone = tone;
                nextSample = 0;
                timer.Interval(std::chrono::milliseconds(mode == Mode::System ? 180 : 34));
            }
            const auto now = GetTickCount64();
            const auto housekeeping = now >= nextSample;
            if (housekeeping)
            {
                nextSample = now + 400;
                std::erase_if(properties, [](auto const& value) { return !value.element.get(); });
                std::erase_if(glints, [](auto& value) {
                    if (value.element.get()) return false;
                    value.Detach();
                    return true;
                });
                if (mode != Mode::System && TaskbarHost())
                    try { RenewTaskbarControls(taskbarRoot.get()); } catch (...) {}
                if (mode != Mode::System)
                    try { if (auto panel = startPanel.get()) popup_glass::FindStartMenus(panel.XamlRoot()); } catch (...) {}
                if (mode != Mode::System)
                    for (auto& property : properties)
                    {
                        if (property.role == Role::Label || property.role == Role::ChromeFill || property.role == Role::Decoration ||
                            property.role == Role::AlphabetFill ||
                            property.role == Role::AllAppsFill) continue;
                        try { property.KeepMaterial(mode); } catch (...) {}
                    }
            }
            if (now >= nextTextRefresh)
            {
                nextTextRefresh = now + 115;
                RefreshLabels();
            }
            if (mode != Mode::System && !TaskbarHost())
                try { ReadGlassFrame(); } catch (...) {}
            if (mode != Mode::System || housekeeping)
            {
                try {
                    if (!FlyoutHost()) PaintSurfaces(relay);
                    if (!SearchHost()) popup_glass::Update(mode != Mode::System,
                        ReadPopupAppearance(relay, false), ReadPopupAppearance(relay, true), TaskbarHost() ? nullptr : &backdrop);
                } catch (...) { for (auto& glint : glints) glint.Hide(); }
            }
            if (mode != Mode::System)
                for (auto& property : properties)
                {
                    if (!InsetMaterial(property.role) && property.role != Role::ChromeFill && property.role != Role::Decoration &&
                        property.role != Role::AlphabetFill &&
                        property.role != Role::AllAppsFill) continue;
                    try { property.KeepMaterial(mode); } catch (...) {}
                }
            if (Glass(mode))
            {
                for (auto& property : properties)
                {
                    try { property.PaintGlass(relay, mode, backdrop); } catch (...) {}
                }
            }
        });
        timer.Start();
    }

    ~ThreadStyle()
    {
        timer.Stop();
        CloseGlassFrame();
    }
};

thread_local std::unique_ptr<ThreadStyle> styles;

void BindTaskbarElement(xaml::FrameworkElement const& control)
{
    const auto nameText = control.Name();
    const std::wstring_view name(nameText);
    const auto typeName = winrt::get_class_name(control);
    const std::wstring_view type(typeName);
    const bool frame = name == L"TaskbarFrame";
    const bool searchOwner = type == L"Taskbar.SearchBoxButton" || type == L"Taskbar.SearchBoxLaunchListButton";
    const bool taskIcon = type == L"Taskbar.TaskListButton" || type == L"Taskbar.ExperienceToggleButton" || searchOwner;
    const bool trayIcon = type == L"SystemTray.NotifyIconView";
    const bool body = name == L"BackgroundFill" || name == L"BackgroundStroke";
    const bool popup = name == L"OverflowFlyoutBackgroundBorder";
    const bool searchPill = name == L"SearchPillBackgroundElement";
    const bool selection = name == L"BackgroundElement" || name == L"BackgroundBorder" || searchPill;
    const bool searchPanel = name == L"ExperienceToggleButtonRootPanel" || name == L"SearchBoxButton" ||
        name == L"SearchBoxButtonRootPanel" || type.ends_with(L".SearchButtonRootGrid");
    const bool text = name == L"LabelControl" || name == L"TimeInnerTextBlock" || name == L"DateInnerTextBlock" ||
        name == L"InnerTextBlock" || name == L"SearchBoxTextBlock" || name == L"BatteryTextBlock";
    const bool maybeWeatherText = name.empty() && type.ends_with(L".TextBlock");
    if (!frame && !taskIcon && !trayIcon && !body && !popup && !selection && !text && !maybeWeatherText && !searchPanel) return;

    const auto taskbar = FindAncestor(control, [](auto const& e) {
        const auto kind = winrt::get_class_name(e);
        return e.Name() == L"TaskbarFrame" || kind == L"SystemTray.SystemTrayFrame" ||
            kind == L"SystemTray.NotificationAreaOverflow";
    });
    if (!taskbar) return;
    if (maybeWeatherText && !FindAncestor(control, [](auto const& e) { return e.Name() == L"LargeTicker2"; })) return;
    if (!styles) styles = std::make_unique<ThreadStyle>();
    if (taskbar.Name() == L"TaskbarFrame") styles->taskbarRoot = winrt::make_weak(taskbar);

    auto add = [&](xaml::DependencyProperty const& property, Role role) {
        for (auto const& existing : styles->properties)
            if (existing.element.get() == control && existing.property == property) return;
        Property record{winrt::make_weak(control), property, role};
        const auto relay = FindRelay();
        record.Update(GetMode(relay), GetTone(relay));
        styles->properties.push_back(std::move(record));
    };
    if (body && control.try_as<xaml::Shapes::Rectangle>())
    {
        if (name == L"BackgroundFill") styles->taskbarPanel = winrt::make_weak(control);
        add(xaml::Shapes::Shape::FillProperty(), name == L"BackgroundFill" ? Role::TaskbarBody : Role::TaskbarStroke);
    }
    if (popup)
    {
        if (auto border = control.try_as<xaml::Controls::Border>())
        {
            styles->trayPanel = winrt::make_weak(border);
            add(xaml::Controls::Border::BackgroundProperty(), Role::TrayPanel);
            add(xaml::Controls::Border::BorderBrushProperty(), Role::FolderStroke);
        }
    }
    if ((text || maybeWeatherText) && control.try_as<xaml::Controls::TextBlock>())
        add(xaml::Controls::TextBlock::ForegroundProperty(), Role::Label);
    const bool search = searchOwner || ((searchPanel || selection) && FindAncestor(control, [](auto const& node) {
        const auto name = node.Name();
        return name == L"SearchBoxButton" || name == L"SearchBoxLaunchListButton" || name == L"SearchBoxButtonRootPanel";
    }));
    if (taskIcon && std::none_of(styles->glints.begin(), styles->glints.end(), [&](auto const& entry) {
        return entry.element.get() == control;
    })) styles->glints.push_back({winrt::make_weak(control), search ? glass_optics::GlintShape::Search :
        glass_optics::GlintShape::Button, {}});
    if (trayIcon && winrt::get_class_name(taskbar) == L"SystemTray.NotificationAreaOverflow" &&
        std::none_of(styles->glints.begin(), styles->glints.end(), [&](auto const& entry) {
            return entry.element.get() == control;
        })) styles->glints.push_back({winrt::make_weak(control), glass_optics::GlintShape::Button, {}, true});
    if (!selection) return;

    auto border = control.try_as<xaml::Controls::Border>();
    if (!border) return;
    auto owner = FindAncestor(control, [](auto const& e) {
        const auto type = winrt::get_class_name(e);
        constexpr std::wstring_view classes[]{L"Taskbar.TaskListButton", L"Taskbar.ExperienceToggleButton", L"Taskbar.SearchBoxButton",
            L"SearchUx.SearchUI.SearchButtonRootGrid", L"Taskbar.SearchBoxLaunchListButton",
            L"Taskbar.AugmentedEntryPointButton", L"SystemTray.NotifyIconView", L"SystemTray.OmniButton",
            L"SystemTray.ChevronIconView", L"SystemTray.IconView", L"SystemTray.StackListViewItem"};
        return std::any_of(std::begin(classes), std::end(classes), [&](auto candidate) { return type == candidate; });
    });
    if (!owner) return;
    if (searchPill || !border.Child()) add(xaml::UIElement::OpacityProperty(), Role::Decoration);
    else add(xaml::Controls::Border::BackgroundProperty(), Role::ChromeFill);
    const auto item = std::find_if(styles->glints.begin(), styles->glints.end(), [&](auto const& entry) {
        return entry.element.get() == owner;
    });
    const auto reach = search ? glass_optics::GlintShape::Search : glass_optics::GlintShape::Button;
    const auto tray = static_cast<bool>(FindAncestor(owner, [](auto const& element) {
        return winrt::get_class_name(element) == L"SystemTray.NotificationAreaOverflow";
    }));
    if (item == styles->glints.end()) styles->glints.push_back({winrt::make_weak(owner), reach, winrt::make_weak(control), tray});
    else if (searchPill || !item->background.get() || !item->background.get().IsLoaded())
        item->background = winrt::make_weak(control);
}


bool IsLabel(std::wstring_view name)
{
    constexpr std::wstring_view labels[]{L"DisplayName", L"AppDisplayName", L"PinnedListHeaderText",
        L"TopLevelSuggestionsListHeaderText", L"NoSuggestionsWithoutSettingsLink",
        L"NoSuggestionsWithSettingsLink", L"UserTileNameText", L"FolderNameTextBlock",
        L"SubFolderNameTextBlock", L"AllAppsHeading", L"AllListHeadingText"};
    for (auto label : labels) if (name == label) return true;
    return false;
}

struct Site : winrt::implements<Site, IObjectWithSite, IVisualTreeServiceCallback2, IVisualTreeServiceCallback>
{
    winrt::com_ptr<IUnknown> site;
    winrt::com_ptr<IXamlDiagnostics> diagnostics;

    HRESULT STDMETHODCALLTYPE SetSite(IUnknown* value) noexcept override
    {
        if (!value) return S_OK;
        try
        {
            site.copy_from(value);
            diagnostics = site.as<IXamlDiagnostics>();
            auto self = get_strong();
            if (!TrySubmitThreadpoolCallback([](PTP_CALLBACK_INSTANCE, void* context) {
                winrt::com_ptr<Site> site;
                site.attach(static_cast<Site*>(context));
                try {
                    const auto callback = static_cast<IVisualTreeServiceCallback2*>(site.get());
                    if (TaskbarHost()) site->diagnostics.as<IVisualTreeService3>()->AdviseVisualTreeChange(callback);
                    else site->diagnostics.as<IVisualTreeService>()->AdviseVisualTreeChange(callback);
                }
                catch (...) {}
            }, self.get(), nullptr)) return HRESULT_FROM_WIN32(GetLastError());
            self.detach();
            return S_OK;
        }
        catch (...) { return winrt::to_hresult(); }
    }

    HRESULT STDMETHODCALLTYPE GetSite(REFIID iid, void** value) noexcept override
    {
        if (!value) return E_POINTER;
        *value = nullptr;
        return site ? site->QueryInterface(iid, value) : E_FAIL;
    }

    HRESULT STDMETHODCALLTYPE OnElementStateChanged(InstanceHandle, VisualElementState, LPCWSTR) noexcept override
    {
        return S_OK;
    }

    void BindTaskbar(VisualElement const& data)
    {
        const std::wstring_view name(data.Name ? data.Name : L"");
        const std::wstring_view type(data.Type ? data.Type : L"");
        constexpr std::wstring_view names[]{L"TaskbarFrame", L"BackgroundFill", L"BackgroundStroke",
            L"OverflowFlyoutBackgroundBorder", L"BackgroundElement", L"BackgroundBorder", L"SearchPillBackgroundElement", L"LabelControl",
            L"TimeInnerTextBlock", L"DateInnerTextBlock", L"InnerTextBlock", L"SearchBoxTextBlock",
            L"BatteryTextBlock", L"ExperienceToggleButtonRootPanel", L"SearchBoxButton", L"SearchBoxLaunchListButton", L"SearchBoxButtonRootPanel"};
        if (std::find(std::begin(names), std::end(names), name) == std::end(names) &&
            type != L"Taskbar.TaskListButton" && type != L"Taskbar.ExperienceToggleButton" && type != L"SystemTray.NotifyIconView" &&
            !(name.empty() && type.ends_with(L".TextBlock")) && !type.ends_with(L".SearchButtonRootGrid")) return;
        foundation::IInspectable instance;
        winrt::check_hresult(diagnostics->GetIInspectableFromHandle(data.Handle,
            reinterpret_cast<::IInspectable**>(winrt::put_abi(instance))));
        if (auto control = instance.try_as<xaml::FrameworkElement>(); control && control.Dispatcher().HasThreadAccess())
            BindTaskbarElement(control);
    }

    HRESULT STDMETHODCALLTYPE OnVisualTreeChange(ParentChildRelation, VisualElement data,
        VisualMutationType change) noexcept override
    {
        if (change != Add) return S_OK;
        try
        {
            const std::wstring_view name(data.Name ? data.Name : L"");
            const std::wstring_view type(data.Type ? data.Type : L"");
            const auto popupHost = TaskbarHost() ? popup_glass::Host::Taskbar : FlyoutHost() ?
                popup_glass::Host::SystemPanels : popup_glass::Host::Start;
            if ((TaskbarHost() || FlyoutHost()) && popup_glass::Relevant(popupHost, name, type))
            {
                foundation::IInspectable instance;
                winrt::check_hresult(diagnostics->GetIInspectableFromHandle(data.Handle,
                    reinterpret_cast<::IInspectable**>(winrt::put_abi(instance))));
                if (auto control = instance.try_as<xaml::FrameworkElement>(); control && control.Dispatcher().HasThreadAccess())
                {
                    if (!styles) styles = std::make_unique<ThreadStyle>();
                    popup_glass::Observe(popupHost, control);
                }
            }
            if (TaskbarHost()) { BindTaskbar(data); return S_OK; }
            if (FlyoutHost()) return S_OK;
            const auto search = SearchHost();
            const bool placeholder = name == L"PlaceholderText" || name == L"PlaceholderTextContentPresenter";
            const bool label = IsLabel(name) || placeholder;
            const bool glyph = type.ends_with(L".FontIcon") || type.ends_with(L".SymbolIcon");
            const bool folderTitle = name == L"ExpandedFolderNameTextBox";
            const bool startAction = !search && StartActionName(name);
            const bool actionChild = !search && (type.ends_with(L".ContentPresenter") || type.ends_with(L".TextBlock") ||
                type.ends_with(L".Border") || type.ends_with(L".Grid") || glyph);
            // The WebView keeps its native composition. The empty sibling tint must not cover the lens.
            const bool panelBorder = search ? name == L"AppBorder" : name == L"AcrylicBorder";
            const bool searchLayer = search && name == L"LayerBorder";
            const bool overlay = !search && name == L"AcrylicOverlay";
            const bool glassShadow = !search && (name == L"StartDropShadow" || name == L"RootGridDropShadow" || name == L"DropShadow");
            const bool rowPresenter = !search && type.ends_with(L".ListViewItemPresenter");
            const bool fieldBorder = name == L"BorderElement" || (search && name == L"TaskbarSearchBackground");
            const bool selection = !search && (name == L"BackgroundBorder" || name == L"BorderBackground" ||
                name == L"PointerOverBackground" || name == L"HoverBackground");
            const bool folderBorder = !search && type.ends_with(L".Border");
            const bool searchField = search && name == L"SearchTextBox";
            const bool searchGlint = search && name == L"SearchBoxControl";
            const bool startSearchField = !search && name == L"StartMenuSearchBox";
            const bool searchWeb = search && type.ends_with(L".WebView");
            const bool searchPanel = search && name == L"AppBorder";
            const bool fieldGrid = type.ends_with(L".Grid") && (name == L"RootGrid" || name == L"LayoutRoot");
            const bool scrollPart = !search && (name == L"VerticalTrackRect" || name == L"ThumbVisual" ||
                name == L"VerticalThumb" || name == L"VerticalScrollBar" || name == L"VerticalRoot" ||
                name == L"VerticalSmallDecrease" || name == L"VerticalSmallIncrease" ||
                name == L"VerticalLargeIncrease" || name == L"VerticalLargeDecrease");
            if (!panelBorder && !overlay && !glassShadow && !rowPresenter && !fieldBorder && !selection && !fieldGrid && !folderBorder && !searchField &&
                !searchWeb && !searchPanel && !searchLayer && !searchGlint && !startSearchField &&
                !label && !glyph && !folderTitle && !startAction && !actionChild && !scrollPart) return S_OK;

            foundation::IInspectable instance;
            winrt::check_hresult(diagnostics->GetIInspectableFromHandle(data.Handle,
                reinterpret_cast<::IInspectable**>(winrt::put_abi(instance))));
            auto control = instance.try_as<xaml::FrameworkElement>();
            if (!control || !control.Dispatcher().HasThreadAccess()) return S_OK;
            const bool inAction = startAction || (actionChild && InStartAction(control));
            const bool alphabetIndexLabel = !search && (glyph || control.try_as<xaml::Controls::TextBlock>()) && InAlphabetIndex(control);
            const bool groupLabel = !search && name == L"Text" && control.try_as<xaml::Controls::TextBlock>() &&
                FindAncestor(control, [](auto const& element) { return element.Name() == L"Header"; }) &&
                FindAncestor(control, [](auto const& element) { return element.Name() == L"AllAppsRoot"; });
            if (!styles) styles = std::make_unique<ThreadStyle>();
            if (searchWeb)
            {
                if (auto web = control.try_as<xaml::Controls::WebView>()) styles->searchPage.view = winrt::make_weak(web);
                return S_OK;
            }
            if (searchPanel)
            {
                if (auto border = control.try_as<xaml::Controls::Border>()) styles->searchPanel = winrt::make_weak(border);
            }
            if (!search && panelBorder) styles->startPanel = winrt::make_weak(control);
            const auto [selectionOwner, shape] = search ?
                std::pair{searchGlint ? control : nullptr, glass_optics::GlintShape::Search} : SelectionTarget(control);
            if (selectionOwner)
            {
                const auto existing = std::find_if(styles->glints.begin(), styles->glints.end(), [&](auto const& entry) {
                    return entry.element.get() == selectionOwner;
                });
                if (existing == styles->glints.end())
                    styles->glints.push_back({winrt::make_weak(selectionOwner), shape, winrt::make_weak(control)});
                else if (control.try_as<xaml::Controls::Border>() || !existing->background.get())
                    existing->background = winrt::make_weak(control);
            }

            const auto relay = FindRelay();
            auto addProperty = [&](xaml::DependencyProperty const& property, Role role, bool nav = false, bool field = false) {
                for (auto const& existing : styles->properties)
                    if (existing.element.get() == control && existing.property == property) return;
                Property record{winrt::make_weak(control), property, role, nav, field};
                record.Update(GetMode(relay), GetTone(relay));
                styles->properties.emplace_back(std::move(record));
            };
            if ((searchField || startSearchField) && control.try_as<xaml::Controls::Control>())
                addProperty(xaml::Controls::Control::BackgroundProperty(), Role::ChromeFill);
            if (scrollPart && FindAncestor(control, [](auto const& element) { return element.Name() == L"AllAppsRoot"; }))
            {
                if (control.try_as<xaml::Shapes::Rectangle>() && (name == L"VerticalTrackRect" || name == L"ThumbVisual"))
                {
                    addProperty(xaml::Shapes::Shape::FillProperty(), name == L"VerticalTrackRect" ? Role::ScrollTrack : Role::ScrollThumb);
                    addProperty(xaml::Shapes::Shape::StrokeProperty(), Role::ChromeFill);
                }
                else if (control.try_as<xaml::Controls::Control>())
                    addProperty(xaml::Controls::Control::BackgroundProperty(), Role::ChromeFill);
                else if (control.try_as<xaml::Controls::Grid>())
                    addProperty(xaml::Controls::Panel::BackgroundProperty(), Role::ChromeFill);
            }
            if (inAction)
            {
                // Keep the actual Button or TextBox and recolor its template surfaces in place.
                if (startAction && control.try_as<xaml::Controls::Control>())
                    addProperty(xaml::Controls::Control::BackgroundProperty(), Role::ChromeFill);
                else if (control.try_as<xaml::Controls::ContentPresenter>())
                    addProperty(xaml::Controls::ContentPresenter::BackgroundProperty(), Role::ChromeFill);
                else if (control.try_as<xaml::Controls::Border>())
                    addProperty(xaml::Controls::Border::BackgroundProperty(), Role::ChromeFill);
                else if (control.try_as<xaml::Controls::Panel>())
                    addProperty(xaml::Controls::Panel::BackgroundProperty(), Role::ChromeFill);
            }
            if (const auto border = control.try_as<xaml::Controls::Border>(); border)
            {
                if (!border.Child() && (searchLayer || (search && name == L"TaskbarSearchBackground") ||
                    (name == L"BorderElement" && (inAction || InSearchField(control))) ||
                    (selectionOwner && selectionOwner.Name() != L"Header")))
                    addProperty(xaml::UIElement::OpacityProperty(), Role::Decoration);
                if (!search && AppGroupHeading(border))
                    addProperty(xaml::Controls::Border::BackgroundProperty(), Role::AlphabetFill);
                if (panelBorder)
                {
                    addProperty(xaml::Controls::Border::CornerRadiusProperty(), Role::PanelRadius);
                    addProperty(xaml::Controls::Border::BorderBrushProperty(), Role::GlassStroke);
                }
                if (glassShadow && !border.Child()) addProperty(xaml::UIElement::OpacityProperty(), Role::GlassShadow);
                if (!search && (name == L"FolderPlate" || IsExpandedPlate(border)))
                {
                    addProperty(xaml::Controls::Border::BackgroundProperty(), name == L"FolderPlate" ? Role::FolderPreview : Role::FolderPanel);
                    addProperty(xaml::Controls::Border::BorderBrushProperty(), Role::FolderStroke);
                }
            }
            if (rowPresenter && selectionOwner && control.try_as<xaml::Controls::Primitives::ListViewItemPresenter>())
            {
                // GroupContent overlaps the section letter. Assigning even a clear brush there can steal input.
                using Presenter = xaml::Controls::Primitives::ListViewItemPresenter;
                for (auto const& property : {Presenter::PointerOverBackgroundProperty(), Presenter::PressedBackgroundProperty(),
                    Presenter::SelectedBackgroundProperty(), Presenter::SelectedPointerOverBackgroundProperty(),
                    Presenter::SelectedPressedBackgroundProperty()}) addProperty(property, Role::AllAppsFill);
            }
            if (fieldGrid && InSearchField(control))
                addProperty(xaml::Controls::Panel::BackgroundProperty(), Role::ChromeFill, false, true);

            xaml::DependencyProperty property{nullptr};
            Role role;
            if ((label || inAction || groupLabel || alphabetIndexLabel) && control.try_as<xaml::Controls::TextBlock>())
            {
                role = Role::Label;
                property = xaml::Controls::TextBlock::ForegroundProperty();
            }
            else if ((startAction || searchField) && control.try_as<xaml::Controls::Control>())
            {
                role = Role::Label;
                property = xaml::Controls::Control::ForegroundProperty();
            }
            else if (glyph && control.try_as<xaml::Controls::IconElement>())
            {
                role = Role::Label;
                property = xaml::Controls::IconElement::ForegroundProperty();
            }
            else if (overlay && control.try_as<xaml::Controls::Border>())
            {
                role = Role::Overlay;
                property = xaml::UIElement::VisibilityProperty();
            }
            else if ((panelBorder || fieldBorder) && control.try_as<xaml::Controls::Border>())
            {
                role = panelBorder ? Role::Background : Role::ChromeFill;
                property = xaml::Controls::Border::BackgroundProperty();
            }
            else return S_OK;

            addProperty(property, role, glyph && !inAction && !alphabetIndexLabel,
                (placeholder || name == L"BorderElement") && !inAction);
        }
        catch (...) {}
        return S_OK;
    }

};

struct Factory : winrt::implements<Factory, IClassFactory>
{
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer, REFIID iid, void** value) noexcept override
    {
        if (!value) return E_POINTER;
        *value = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        try { return winrt::make_self<Site>()->QueryInterface(iid, value); }
        catch (...) { return winrt::to_hresult(); }
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL) noexcept override { return S_OK; }
};

}

STDAPI DllGetClassObject(REFCLSID id, REFIID iid, void** value)
{
    if (!value) return E_POINTER;
    *value = nullptr;
    if (id != classId || !IsPanelHost(GetCurrentProcess())) return CLASS_E_CLASSNOTAVAILABLE;
    try { return winrt::make_self<Factory>()->QueryInterface(iid, value); }
    catch (...) { return winrt::to_hresult(); }
}

extern "C" __declspec(dllexport) HRESULT __stdcall ConnectStartMaterial(DWORD processId)
{
    DWORD ownSession = 0, targetSession = 0;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &ownSession) ||
        !ProcessIdToSessionId(processId, &targetSession) || ownSession != targetSession) return E_ACCESSDENIED;
    winrt::handle process{OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId)};
    if (!process || !IsPanelHost(process.get())) return E_ACCESSDENIED;

    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&moduleAnchor), &self)) return HRESULT_FROM_WIN32(GetLastError());
    wchar_t path[1024]{};
    auto length = GetModuleFileNameW(self, path, static_cast<DWORD>(std::size(path)));
    if (!length || length >= std::size(path)) return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);

    auto xamlLibrary = LoadLibraryExW(L"Windows.UI.Xaml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!xamlLibrary) return HRESULT_FROM_WIN32(GetLastError());
    auto initialize = reinterpret_cast<decltype(&InitializeXamlDiagnosticsEx)>(
        GetProcAddress(xamlLibrary, "InitializeXamlDiagnosticsEx"));
    HRESULT result = HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    if (initialize)
    {
        const bool taskbar = MatchesHost(process.get(), taskbarRelativePath);
        for (unsigned index = 1; index <= (taskbar ? 20u : 8u); ++index)
        {
            auto endpoint = L"VisualDiagConnection" + std::to_wstring(index);
            if (taskbar)
            {
                HRESULT attempt = E_FAIL;
                std::thread connect([&] { attempt = initialize(endpoint.c_str(), processId, L"", path, classId, nullptr); });
                connect.join();
                if (attempt == E_ACCESSDENIED) { result = attempt; break; }
                if (SUCCEEDED(attempt) || FAILED(result)) result = attempt;
            }
            else
            {
                result = initialize(endpoint.c_str(), processId, L"", path, classId, nullptr);
                if (result != HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) break;
            }
        }
    }
    FreeLibrary(xamlLibrary);
    return result;
}
