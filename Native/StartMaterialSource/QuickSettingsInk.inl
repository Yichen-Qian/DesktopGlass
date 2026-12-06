// Own only foreground brush leases. Discovery comes from the read-only tree module.
class QuickSettingsInk
{
    static constexpr winrt::Windows::UI::Color light{255,250,251,253}, dark{255,18,24,34};
    std::vector<TextColor> labels;

    struct InkPath
    {
        bool visibleInk{}, activeTileStrip{}, slider{}, volume{}, darkSurface{}, underRow{}, wifiRow{};
    };

    static bool NeutralInk(media::Brush const& foreground)
    {
        const auto solid = foreground.try_as<media::SolidColorBrush>();
        if (!solid || solid.Opacity() < .55) return false;
        const auto c = solid.Color();
        return c.A >= 148 && (std::max)({c.R,c.G,c.B}) - (std::min)({c.R,c.G,c.B}) <= 28;
    }
    void Ink(xaml::FrameworkElement const& element, xaml::DependencyProperty const& prop,
        winrt::Windows::UI::Color color, std::vector<xaml::FrameworkElement>& kept)
    {
        auto found = std::find_if(labels.begin(), labels.end(), [&](auto const& l) {
            return l.property == prop && l.element.get() == element;
        });
        const auto current = element.ReadLocalValue(prop);
        if (found != labels.end() && current == found->applied)
        {
            color.A = found->applied.Color().A;
            if (found->applied.Color() != color) found->applied.Color(color);
            kept.push_back(element);
            return;
        }
        if (current != xaml::DependencyProperty::UnsetValue() && !current.try_as<media::SolidColorBrush>()) return;
        const auto foreground = element.GetValue(prop).try_as<media::SolidColorBrush>();
        if (!NeutralInk(foreground)) return;
        color.A = foreground.Color().A;
        const auto brush = media::SolidColorBrush(color);
        brush.Opacity(foreground.Opacity());
        element.SetValue(prop, brush);
        if (found == labels.end()) labels.push_back({winrt::make_weak(element), prop, current, brush});
        else { found->original = current; found->applied = brush; }
        kept.push_back(element);
    }
    static bool LightOnFill(media::Brush const& fill, bool fallback)
    {
        const auto brush = fill.try_as<media::SolidColorBrush>();
        if (!brush) return fallback;
        const auto c = brush.Color();
        const auto alpha = c.A * brush.Opacity() / 255.;
        if (alpha < .45) return fallback;
        const auto surface = (.2126*c.R + .7152*c.G + .0722*c.B) / 255.;
        // Blend towards the same panel polarity used for unfilled chrome.
        // Keep local opaque button fills readable, not uniformly white.
        return std::lerp(fallback ? .26 : .74, surface, alpha) < .50;
    }

    static bool ResolveSurfaceInk(xaml::FrameworkElement const& element, bool fallback)
    {
        if (const auto presenter = element.try_as<panes::ContentPresenter>())
            return LightOnFill(presenter.Background(), fallback);
        if (const auto border = element.try_as<panes::Border>())
            return LightOnFill(border.Background(), fallback);
        if (const auto panel = element.try_as<panes::Panel>())
            return LightOnFill(panel.Background(), fallback);
        return fallback;
    }

    void PaintElementInk(xaml::FrameworkElement const& e, winrt::hstring const& name,
        InkPath const& path, bool detail, std::vector<xaml::FrameworkElement>& kept)
    {
        const auto color = path.activeTileStrip || path.darkSurface ? light : dark;
        xaml::DependencyProperty property{nullptr};
        if (auto label = e.try_as<panes::TextBlock>())
        {
            const auto family = label.FontFamily() ? label.FontFamily().Source() : winrt::hstring{};
            const auto font = std::wstring_view(family);
            if (!path.slider || (path.volume && (font.find(L"Segoe Fluent Icons") != std::wstring_view::npos ||
                font.find(L"Segoe MDL2 Assets") != std::wstring_view::npos)))
                property = panes::TextBlock::ForegroundProperty();
        }
        else if (!path.slider && e.try_as<panes::RichTextBlock>()) property = panes::RichTextBlock::ForegroundProperty();
        else if (!path.slider && e.try_as<panes::ContentPresenter>()) property = panes::ContentPresenter::ForegroundProperty();
        else if (auto bitmap = e.try_as<panes::BitmapIcon>())
        {
            if (bitmap.ShowAsMonochrome()) property = panes::IconElement::ForegroundProperty();
        }
        else if (e.try_as<panes::IconElement>()) property = panes::IconElement::ForegroundProperty();
        else if (!path.slider && e.try_as<xaml::Shapes::Path>() &&
            e.ActualWidth() >= 6 && e.ActualWidth() <= 30 && e.ActualHeight() >= 6 && e.ActualHeight() <= 30)
            property = xaml::Shapes::Shape::FillProperty();
        else if (path.volume && path.slider && name == L"HorizontalTrackRect" && e.try_as<xaml::Shapes::Rectangle>())
            property = xaml::Shapes::Shape::FillProperty();
        if (property) Ink(e, property, color, kept);

        // WLAN list template can supply ink from these slots even
        // though the page title already follows the pane ink.
        if (detail && path.underRow && e.try_as<primitives::ListViewItemPresenter>())
        {
            Ink(e, primitives::ListViewItemPresenter::SelectedForegroundProperty(), color, kept);
            Ink(e, primitives::ListViewItemPresenter::PointerOverForegroundProperty(), color, kept);
        }
    }

    template<typename BindRowRim>
    void PaintBluetoothRows(xaml::FrameworkElement const& start, xaml::XamlRoot const& root,
        bool lightInk, std::vector<xaml::FrameworkElement>& kept, BindRowRim const& bindRowRim)
    {
        const auto route = quick_settings_tree::FindBluetoothLists(start, root);
        if (route.lists.empty()) return;
        unsigned budget = 1000;
        const auto visit = [&](auto&& self, xaml::DependencyObject const& node, unsigned depth,
            bool inRow, unsigned rowDepth, bool useLight) -> void {
            if (!node || !budget || depth > 34 || (inRow && rowDepth > 18)) return;
            --budget;
            if (auto e = node.try_as<xaml::FrameworkElement>())
            {
                if (!e.IsLoaded() || e.XamlRoot() != root || e.Visibility() != xaml::Visibility::Visible ||
                    e.try_as<panes::ToggleSwitch>() || e.try_as<primitives::RangeBase>() ||
                    e.try_as<panes::TextBox>() || e.try_as<panes::ComboBox>() || e.try_as<panes::PasswordBox>())
                    return;
                if (const auto c = e.try_as<panes::Control>(); c && !c.IsEnabled()) return;
                if (!inRow && quick_settings_tree::IsBluetoothDeviceRow(e))
                {
                    if (e.ActualHeight() <= 0) return;
                    bindRowRim(e);
                    inRow = true;
                    rowDepth = 0;
                }
                if (inRow)
                {
                    // Preserve action buttons, pairing controls and links.
                    if (e.try_as<primitives::ButtonBase>()) return;
                    useLight = ResolveSurfaceInk(e, useLight);
                    const auto tone = useLight ? light : dark;
                    if (e.try_as<panes::TextBlock>()) Ink(e, panes::TextBlock::ForegroundProperty(), tone, kept);
                    else if (e.try_as<panes::RichTextBlock>())
                        Ink(e, panes::RichTextBlock::ForegroundProperty(), tone, kept);
                    else if (e.try_as<panes::ContentPresenter>())
                        Ink(e, panes::ContentPresenter::ForegroundProperty(), tone, kept);
                    if (e.try_as<primitives::ListViewItemPresenter>())
                    {
                        Ink(e, primitives::ListViewItemPresenter::SelectedForegroundProperty(), tone, kept);
                        Ink(e, primitives::ListViewItemPresenter::PointerOverForegroundProperty(), tone, kept);
                    }
                }
            }
            for (int i = 0, n = media::VisualTreeHelper::GetChildrenCount(node); i < n && budget; ++i)
                self(self, media::VisualTreeHelper::GetChild(node, i), depth + 1, inRow,
                    inRow ? rowDepth + 1 : 0, useLight);
        };
        for (auto const& list : route.lists) visit(visit, list, 0, false, 0, lightInk);
    }

    template<typename BindRowRim>
    void PaintForeground(xaml::FrameworkElement const& start, xaml::FrameworkElement const& plate,
        bool detail, bool lightInk, std::vector<xaml::FrameworkElement>& kept, BindRowRim const& bindRowRim)
    {
        const auto root = plate.XamlRoot();
        unsigned budget = 1550;
        const auto visit = [&](auto&& self, xaml::DependencyObject const& node, unsigned depth,
            InkPath path) -> void {
            if (!node || !budget || depth > 34) return;
            --budget;
            if (auto e = node.try_as<xaml::FrameworkElement>())
            {
                if (!e.IsLoaded() || e.XamlRoot() != root || e.Visibility() != xaml::Visibility::Visible ||
                    (depth && e.try_as<panes::Frame>()) || (!detail && e.try_as<panes::Page>()) ||
                    e.try_as<panes::TextBox>() || e.try_as<panes::PasswordBox>() || e.try_as<panes::ComboBox>())
                    return;
                const auto control = e.try_as<panes::Control>();
                if (control && !control.IsEnabled()) return;
                // The switch itself carries state (track/thumb); leave it alone.
                if (e.try_as<panes::ToggleSwitch>()) return;
                const auto name = e.Name();
                const auto cls = winrt::get_class_name(e);
                if ((!path.wifiRow && detail && cls == L"NetworkUX.View.SettingsListViewItem") ||
                    (path.wifiRow && e.try_as<panes::HyperlinkButton>())) return;
                path.volume = path.volume || cls == L"QuickActions.AsyncVolumeSlider" || name == L"VolumeL2Button" ||
                    (control && xaml::Automation::AutomationProperties::GetAutomationId(control) == L"Microsoft.QuickAction.Volume");
                path.slider = path.slider || static_cast<bool>(e.try_as<primitives::RangeBase>());
                path.underRow = path.underRow || static_cast<bool>(e.try_as<panes::ListViewItem>());
                path.visibleInk = path.visibleInk || name == L"L1Grid" || path.volume || path.underRow;

                if (const auto b = e.try_as<primitives::ButtonBase>())
                {
                    if (!detail && (cls == L"QuickActions.AccessibleToggleButton" ||
                        xaml::Automation::AutomationProperties::GetAutomationId(b) == L"Microsoft.QuickAction.Cast"))
                    {
                        path.visibleInk = true;
                        if (const auto toggle = b.try_as<primitives::ToggleButton>())
                            if (const auto selected = toggle.IsChecked()) path.activeTileStrip = selected.Value();
                    }
                    if (!detail && !path.visibleInk && !path.slider) return;
                    // Source for templated audio controls and buttons with no
                    // separately exposed monochrome glyph.
                    if ((!path.slider || path.volume) && (path.visibleInk || detail))
                    {
                        auto localTone = path.darkSurface;
                        if (media::VisualTreeHelper::GetChildrenCount(b) == 1)
                            if (const auto presenter = media::VisualTreeHelper::GetChild(b, 0).try_as<panes::ContentPresenter>())
                                localTone = LightOnFill(presenter.Background(), localTone);
                        Ink(e, panes::Control::ForegroundProperty(),
                            (path.activeTileStrip || localTone) ? light : dark, kept);
                    }
                }

                path.darkSurface = ResolveSurfaceInk(e, path.darkSurface);

                if (path.visibleInk || detail)
                {
                    PaintElementInk(e, name, path, detail, kept);
                }
            }
            for (int i = 0, n = media::VisualTreeHelper::GetChildrenCount(node); i < n && budget; ++i)
                self(self, media::VisualTreeHelper::GetChild(node, i), depth + 1, path);
        };
        // The primary ControlCenterRegion itself is verified. Cover its footer
        // even when the audio strip is a sibling of L1Grid on this Windows build.
        visit(visit, start, 0, {.visibleInk = !detail, .darkSurface = lightInk});
        if (!detail) return;
        const auto list = quick_settings_tree::FindWifiList(start, root);
        if (!list) return;
        // Virtualized rows sit below the page walk's depth limit. Start a
        // separate bounded walk here, then reuse tone selection per row.
        unsigned listBudget = 640;
        budget = 720;
        const auto rows = [&](auto&& self, xaml::DependencyObject const& node, unsigned depth) -> void {
            if (!node || !listBudget || !budget || depth > 26) return;
            --listBudget;
            if (auto e = node.try_as<xaml::FrameworkElement>())
            {
                if (!e.IsLoaded() || e.XamlRoot() != root || e.Visibility() != xaml::Visibility::Visible)
                    return;
                if (winrt::get_class_name(e) == L"NetworkUX.View.SettingsListViewItem")
                {
                    if (auto row = e.try_as<panes::ListViewItem>(); row && row.IsEnabled() && row.ActualHeight() > 0)
                    {
                        bindRowRim(e);
                        visit(visit, row, 0, {.visibleInk = true, .darkSurface = lightInk, .underRow = true, .wifiRow = true});
                    }
                    return;
                }
            }
            for (int i = 0, n = media::VisualTreeHelper::GetChildrenCount(node); i < n && listBudget && budget; ++i)
                self(self, media::VisualTreeHelper::GetChild(node, i), depth + 1);
        };
        rows(rows, list, 0);
    }

public:
    template<typename BindRowRim>
    void Apply(xaml::FrameworkElement const& start, xaml::FrameworkElement const& plate,
        xaml::XamlRoot const& xamlRoot, bool detail, bool lightInk,
        std::vector<xaml::FrameworkElement>& kept, BindRowRim const& bindRowRim)
    {
        PaintForeground(start, plate, detail, lightInk, kept, bindRowRim);
        if (detail) PaintBluetoothRows(start, xamlRoot, lightInk, kept, bindRowRim);
    }

    void Prune(std::vector<xaml::FrameworkElement> const& keptLabels)
    {
        std::erase_if(labels, [&](auto const& label) {
            auto item = label.element.get();
            if (item && std::find(keptLabels.begin(), keptLabels.end(), item) != keptLabels.end()) return false;
            try { label.Restore(); } catch (...) {}
            return true;
        });
    }

    void Reset() noexcept
    {
        for (auto const& label : labels) try { label.Restore(); } catch (...) {}
        labels.clear();
    }
};
