// Read-only XAML discovery. No brushes, animation state or property ownership.
namespace quick_settings_tree
{
    static xaml::FrameworkElement FindWifiList(xaml::FrameworkElement const& start, xaml::XamlRoot const& root)
    {
        unsigned budget = 1200;
        const auto find = [&](auto&& self, xaml::DependencyObject const& node, unsigned depth) -> xaml::FrameworkElement {
            if (!node || !budget || depth > 46) return nullptr;
            --budget;
            if (auto e = node.try_as<xaml::FrameworkElement>())
            {
                if (!e.IsLoaded() || e.XamlRoot() != root || e.Visibility() != xaml::Visibility::Visible)
                    return nullptr;
                if (winrt::get_class_name(e) == L"NetworkUX.View.SettingsListView") return e;
            }
            for (int i = 0, n = media::VisualTreeHelper::GetChildrenCount(node); i < n && budget; ++i)
                if (auto list = self(self, media::VisualTreeHelper::GetChild(node, i), depth + 1)) return list;
            return nullptr;
        };
        return find(find, start, 0);
    }

    struct DeviceLists
    {
        bool bluetooth{}, audio{};
        std::vector<xaml::FrameworkElement> lists;
    };

    static bool IsDeviceRow(xaml::FrameworkElement const& e)
    {
        return e.try_as<panes::ListViewItem>() ||
            winrt::get_class_name(e) == L"DevicesFlowUI.View.NoKeyboardFocusListViewItem";
    }

    static DeviceLists FindDeviceLists(xaml::FrameworkElement const& start, xaml::XamlRoot const& root)
    {
        DeviceLists result;
        const auto frame = start.try_as<panes::Frame>();
        if (!frame) return result;
        const auto page = frame.Content().try_as<panes::Page>();
        if (!page || !page.IsLoaded() || page.XamlRoot() != root ||
            page.Visibility() != xaml::Visibility::Visible) return result;

        // The live Bluetooth detail exposes a stable toggle ID, but the two
        // device lists need not have template names or automation IDs.
        unsigned budget = 1500;
        const auto find = [&](auto&& self, xaml::DependencyObject const& node, unsigned depth,
            bool inGrid, bool audioSection) -> void {
            if (!node || !budget || depth > 48) return;
            --budget;
            if (auto e = node.try_as<xaml::FrameworkElement>())
            {
                if (!e.IsLoaded() || e.XamlRoot() != root || e.Visibility() != xaml::Visibility::Visible ||
                    (depth && e.try_as<panes::Frame>())) return;
                // The sound page hosts its lists inside separate GridView sections.
                // Keep the evidence local to the branch, not sibling tiles.
                inGrid = inGrid || static_cast<bool>(e.try_as<panes::GridView>());
                const bool headerPath = !inGrid && static_cast<bool>(e.try_as<panes::ToggleSwitch>());
                if (headerPath && xaml::Automation::AutomationProperties::GetAutomationId(e) ==
                    L"Microsoft.QuickAction.Bluetooth")
                {
                    result.bluetooth = true;
                    return;
                }
                // Both output and spatial sound use virtualized ListView rows.
                // The spatial list itself may have no ID. Identify the active
                // detail page by its output list or header, never by row text.
                const auto type = winrt::get_class_name(e);
                if (type == L"QuickActions.VolumeEndpointListWinuiFluent" ||
                    type == L"QuickActions.VolumeMixer" || type == L"QuickActions.SpatialFormat" ||
                    e.Name() == L"VolumeEndpointListWinuiFluent" || e.Name() == L"SpatialFormat" ||
                    e.Name() == L"VolumeMixer")
                {
                    audioSection = true;
                    result.audio = true;
                }
                const auto id = (e.try_as<panes::TextBlock>() || e.try_as<panes::ListView>()) ?
                    xaml::Automation::AutomationProperties::GetAutomationId(e) : winrt::hstring{};
                if (e.try_as<panes::TextBlock>() &&
                    (e.Name() == L"OutputGroupTitle" || id == L"OutputGroupTitle" ||
                     e.Name() == L"SpatialGroupTitle" || id == L"SpatialGroupTitle"))
                    result.audio = true;
                if (e.try_as<panes::ListView>())
                {
                    if (e.Name() == L"ListWithOutputGroupTitle" || id == L"ListWithOutputGroupTitle" ||
                        e.Name() == L"ListWithoutOutputGroupTitle" || id == L"ListWithoutOutputGroupTitle")
                    {
                        audioSection = true;
                        result.audio = true;
                    }
                    if ((!inGrid || audioSection) && e.ActualHeight() > 0)
                        result.lists.push_back(e);
                    // The toggle used to authenticate the page must not
                    // come from inside a device row or list template.
                    return;
                }
                if (IsDeviceRow(e)) return;
            }
            for (int i = 0, n = media::VisualTreeHelper::GetChildrenCount(node); i < n && budget; ++i)
                self(self, media::VisualTreeHelper::GetChild(node, i), depth + 1, inGrid, audioSection);
        };
        find(find, page, 0, false, false);
        if (!result.bluetooth && !result.audio) result.lists.clear();
        return result;
    }

    // Realized network/device rows live below the general decoration walk.
    // Prefer the native presenter's bounds/margins, with the row itself as
    // a fallback when the platform uses a different template.
    static xaml::FrameworkElement DetailRowSurface(xaml::FrameworkElement const& row)
    {
        unsigned budget = 28;
        const auto find = [&](auto&& self, xaml::DependencyObject const& node,
            unsigned depth) -> xaml::FrameworkElement {
            if (!node || !budget || depth > 5) return nullptr;
            --budget;
            if (depth)
            {
                if (auto e = node.try_as<xaml::FrameworkElement>())
                {
                    if (!e.IsLoaded() || e.Visibility() != xaml::Visibility::Visible) return nullptr;
                    if (e.try_as<primitives::ListViewItemPresenter>() &&
                        e.ActualWidth() >= 22 && e.ActualHeight() >= 22) return e;
                    if (e.try_as<primitives::ButtonBase>() || e.try_as<primitives::SelectorItem>()) return nullptr;
                }
            }
            for (int i = 0, n = media::VisualTreeHelper::GetChildrenCount(node); i < n && budget; ++i)
                if (auto result = self(self, media::VisualTreeHelper::GetChild(node, i), depth + 1)) return result;
            return nullptr;
        };
        if (auto part = find(find, row, 0)) return part;
        return row;
    }

    static bool IsFooterButton(panes::Control const& control, xaml::FrameworkElement const& plate)
    {
        if (!control || !control.IsEnabled() || control.ActualWidth() < 20 || control.ActualWidth() > 90 ||
            control.ActualHeight() < 20 || control.ActualHeight() > 65) return false;
        const auto pos = control.TransformToVisual(plate).TransformPoint({0, 0});
        const auto width = plate.ActualWidth(), height = plate.ActualHeight();
        if (!std::isfinite(pos.X + pos.Y) || pos.X < -2 || pos.X >= width ||
            pos.Y < (std::max)(height * .56, height - 184.) || pos.Y >= height) return false;
        const auto name = control.Name();
        if (name == L"EditButton" || name == L"ManageQuickActionsButton") return true;
        if (pos.X >= width * .60 && pos.Y >= height - 70.)
        {
            const auto caption = xaml::Automation::AutomationProperties::GetName(control);
            if (caption == L"Settings" || caption == L"All settings" || caption == L"设置" ||
                caption == L"所有设置" || caption == L"编辑快速设置" || caption == L"Edit quick settings")
                return true;
            // Stock settings/edit glyphs offer a second identifier on builds
            // where the accessibility name is supplied by the peer only.
            unsigned budget = 14;
            const auto glyphIn = [&](auto&& self, xaml::DependencyObject const& node, unsigned depth) -> bool {
                if (!node || !budget || depth > 5) return false;
                --budget;
                if (auto glyph = node.try_as<panes::FontIcon>())
                    if (glyph.Glyph() == L"\uE713" || glyph.Glyph() == L"\uE70F") return true;
                for (int i = 0, n = media::VisualTreeHelper::GetChildrenCount(node); i < n && budget; ++i)
                    if (self(self, media::VisualTreeHelper::GetChild(node,i), depth+1)) return true;
                return false;
            };
            return glyphIn(glyphIn, control, 0);
        }
        return false;
    }

    static panes::ContentPresenter FooterSurface(panes::Control const& control)
    {
        panes::ContentPresenter match{nullptr};
        bool ambiguous = false;
        unsigned budget = 16;
        const auto visit = [&](auto&& self, xaml::DependencyObject const& node, unsigned depth) -> void {
            if (!node || !budget || depth > 4 || ambiguous) return;
            --budget;
            if (depth && node.try_as<primitives::ButtonBase>()) return;
            if (auto p = node.try_as<panes::ContentPresenter>(); p && p.Name() == L"ContentPresenter" &&
                std::abs(p.ActualWidth() - control.ActualWidth()) <= 2 &&
                std::abs(p.ActualHeight() - control.ActualHeight()) <= 2)
            {
                if (match && match != p) ambiguous = true;
                match = p;
                return;
            }
            for (int i = 0, n = media::VisualTreeHelper::GetChildrenCount(node); i < n && budget; ++i)
                self(self, media::VisualTreeHelper::GetChild(node, i), depth + 1);
        };
        visit(visit, control, 0);
        return ambiguous ? panes::ContentPresenter{nullptr} : match;
    }


    struct AudioButtons
    {
        panes::Button mute{nullptr}, output{nullptr};
    };

    static AudioButtons FindAudioButtons(xaml::FrameworkElement const& start,
        xaml::FrameworkElement const& plate)
    {
        const auto root = plate.XamlRoot();
        AudioButtons result;
        bool duplicate{};
        unsigned budget = 1400;
        const auto visit = [&](auto&& self, xaml::DependencyObject const& node,
            unsigned depth, bool inGridItem) -> void {
            if (!node || !budget || depth > 48 || duplicate) return;
            --budget;
            if (auto e = node.try_as<xaml::FrameworkElement>())
            {
                if (e.Visibility() != xaml::Visibility::Visible || !e.IsLoaded() || e.XamlRoot() != root ||
                    (depth && e.try_as<panes::Frame>())) return;
                inGridItem = inGridItem || static_cast<bool>(e.try_as<panes::GridViewItem>());
                if (auto button = e.try_as<panes::Button>())
                {
                    if (!inGridItem || e.ActualWidth() < 22 || e.ActualWidth() > 72 ||
                        e.ActualHeight() < 22 || e.ActualHeight() > 65) return;
                    const auto id = xaml::Automation::AutomationProperties::GetAutomationId(e);
                    auto* target = id == L"Microsoft.QuickAction.Volume" ? &result.mute :
                        id == L"VolumeL2Button" || e.Name() == L"VolumeL2Button" ? &result.output : nullptr;
                    if (target)
                    {
                        if (*target && *target != button) duplicate = true;
                        *target = button;
                    }
                    return;
                }
                // A slider's internal buttons are never targets.
                if (e.try_as<primitives::RangeBase>()) return;
            }
            for (int i = 0, n = media::VisualTreeHelper::GetChildrenCount(node); i < n && budget && !duplicate; ++i)
                self(self, media::VisualTreeHelper::GetChild(node, i), depth + 1, inGridItem);
        };
        visit(visit, start, 0, false);
        if (duplicate || !result.mute || !result.output) return {};
        const auto left = result.mute.TransformToVisual(plate).TransformPoint({0, 0});
        const auto right = result.output.TransformToVisual(plate).TransformPoint({0, 0});
        if (!std::isfinite(left.X + left.Y + right.X + right.Y) ||
            std::abs(left.Y - right.Y) > 8 || right.X - left.X < 80) return {};
        return result;
    }

    static xaml::FrameworkElement AudioButtonSurface(panes::Button const& button)
    {
        if (const auto named = FooterSurface(button)) return named;
        xaml::FrameworkElement presenter{nullptr}, border{nullptr};
        bool multiplePresenters{}, multipleBorders{};
        unsigned budget = 24;
        const auto visit = [&](auto&& self, xaml::DependencyObject const& node, unsigned depth) -> void {
            if (!node || !budget || depth > 5) return;
            --budget;
            if (depth && node.try_as<primitives::ButtonBase>()) return;
            if (auto e = node.try_as<xaml::FrameworkElement>(); e &&
                std::abs(e.ActualWidth() - button.ActualWidth()) <= 2 &&
                std::abs(e.ActualHeight() - button.ActualHeight()) <= 2)
            {
                if (e.try_as<panes::ContentPresenter>())
                {
                    if (presenter && presenter != e) multiplePresenters = true;
                    presenter = e;
                }
                else if (e.try_as<panes::Border>() && (e.Name() == L"BackgroundBorder" || e.Name() == L"Background"))
                {
                    if (border && border != e) multipleBorders = true;
                    border = e;
                }
            }
            for (int i = 0, n = media::VisualTreeHelper::GetChildrenCount(node); i < n && budget; ++i)
                self(self, media::VisualTreeHelper::GetChild(node, i), depth + 1);
        };
        visit(visit, button, 0);
        if (presenter && !multiplePresenters) return presenter;
        return multipleBorders ? xaml::FrameworkElement{nullptr} : border;
    }

    static panes::ContentPresenter ButtonSurface(primitives::ButtonBase const& button)
    {
        if (media::VisualTreeHelper::GetChildrenCount(button) != 1) return nullptr;
        const auto p = media::VisualTreeHelper::GetChild(button, 0).try_as<panes::ContentPresenter>();
        if (!p || p.Name() != L"ContentPresenter" ||
            std::abs(p.ActualWidth() - button.ActualWidth()) > 2 ||
            std::abs(p.ActualHeight() - button.ActualHeight()) > 2) return nullptr;
        return p;
    }
}
