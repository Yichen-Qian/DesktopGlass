// Own only foreground brush leases. Discovery comes from the read-only tree module.
class QuickSettingsInk
{
    static constexpr auto light = ForegroundBrushes::Light, dark = ForegroundBrushes::Dark;
    ForegroundBrushes labels, loadingLabels;

    // The native tile can be disabled or use a dimmed label until state
    // arrives. Keep its alpha and brush opacity. Never take over the tile
    // state, an accent, an animation binding, or the normal label's lease.
    void PrimeFaintLabel(panes::TextBlock const& text, bool useLight)
    {
        const auto prop = panes::TextBlock::ForegroundProperty();
        loadingLabels.Apply(text, prop, useLight ? light : dark, true,
            [&](auto const& local, auto& color) -> std::optional<double> {
                if (local != xaml::DependencyProperty::UnsetValue() &&
                    !local.template try_as<media::SolidColorBrush>()) return {};
                const auto brush = text.Foreground().try_as<media::SolidColorBrush>();
                if (!brush || NeutralInk(brush)) return {};
                const auto c = brush.Color();
                if (!c.A || brush.Opacity() <= 0 ||
                    (std::max)({c.R,c.G,c.B}) - (std::min)({c.R,c.G,c.B}) > 28) return {};
                color.A = c.A;
                return brush.Opacity();
            });
    }

    struct InkPath
    {
        bool tileGrid{}, disabled{}, visibleInk{}, activeTileStrip{}, slider{}, volume{}, darkSurface{}, underRow{}, wifiRow{}, offSwitch{};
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
        const auto useNativeOpacity = [&](auto const& local, auto& ink) -> std::optional<double> {
            if (local != xaml::DependencyProperty::UnsetValue() && !local.template try_as<media::SolidColorBrush>()) return {};
            const auto foreground = element.GetValue(prop).try_as<media::SolidColorBrush>();
            if (!NeutralInk(foreground)) return {};
            ink.A = foreground.Color().A;
            return foreground.Opacity();
        };
        if (labels.Apply(element, prop, color, true, useNativeOpacity)) kept.push_back(element);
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
        if (path.offSwitch && e.try_as<xaml::Shapes::Shape>()) {
            if (name==L"SwitchKnob" || name==L"Knob") property=xaml::Shapes::Shape::FillProperty();
            else if (name==L"OuterBorder") property=xaml::Shapes::Shape::StrokeProperty();
        }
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
    void PaintDeviceRows(xaml::FrameworkElement const& start, xaml::XamlRoot const& root,
        bool lightInk, std::vector<xaml::FrameworkElement>& kept, BindRowRim const& bindRowRim)
    {
        const auto route = quick_settings_tree::FindDeviceLists(start, root);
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
                if (!inRow && quick_settings_tree::IsDeviceRow(e))
                {
                    if (e.ActualHeight() <= 0) return;
                    if (route.bluetooth) bindRowRim(e);
                    inRow = true;
                    rowDepth = 0;
                }
                if (inRow)
                {
                    // Preserve action buttons, pairing controls and links.
                    if (e.try_as<primitives::ButtonBase>()) return;
                    useLight = ResolveSurfaceInk(e, useLight);
                    const auto tone = useLight ? light : dark;
                    if (route.audio)
                    {
                        if (e.try_as<panes::ListViewItem>())
                            Ink(e, panes::Control::ForegroundProperty(), tone, kept);
                        PaintElementInk(e, e.Name(), {.darkSurface=useLight, .underRow=true}, true, kept);
                    }
                    else if (e.try_as<panes::TextBlock>()) Ink(e, panes::TextBlock::ForegroundProperty(), tone, kept);
                    else if (e.try_as<panes::RichTextBlock>())
                        Ink(e, panes::RichTextBlock::ForegroundProperty(), tone, kept);
                    else if (e.try_as<panes::ContentPresenter>())
                        Ink(e, panes::ContentPresenter::ForegroundProperty(), tone, kept);
                    if (!route.audio && e.try_as<primitives::ListViewItemPresenter>())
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
        bool detail, bool lightInk, std::vector<xaml::FrameworkElement>& kept, BindRowRim const& bindRowRim,
        bool priming = false)
    {
        const auto root = plate.XamlRoot();
        unsigned budget = 1550;
        const auto visit = [&](auto&& self, xaml::DependencyObject const& node, unsigned depth,
            InkPath path) -> void {
            if (!node || !budget || depth > 34) return;
            --budget;
            if (auto e = node.try_as<xaml::FrameworkElement>())
            {
                // Initial layout can have attached template children whose Loaded
                // event has not fired. Still require the exact live XAML root.
                if ((!priming && !e.IsLoaded()) || !root || e.XamlRoot() != root || e.Visibility() != xaml::Visibility::Visible ||
                    (depth && e.try_as<panes::Frame>()) || (!detail && e.try_as<panes::Page>()) ||
                    e.try_as<panes::TextBox>() || e.try_as<panes::PasswordBox>() || e.try_as<panes::ComboBox>())
                    return;
                const auto control = e.try_as<panes::Control>();
                // The unpin glyph and its round backing are a native contrast
                // pair, including hover and pressed states. Do not recolor either.
                if (!detail && e.try_as<panes::Button>() && (e.Name() == L"UnpinButton" ||
                    xaml::Automation::AutomationProperties::GetAutomationId(e) == L"UnpinButton")) return;
                path.tileGrid |= priming && e.Name() == L"L1Grid";
                if (control && !control.IsEnabled())
                {
                    if (!path.tileGrid) return;
                    path.disabled = true;
                }
                if (const auto toggle=e.try_as<panes::ToggleSwitch>()) {
                    if (!detail || !toggle.IsEnabled() || toggle.IsOn()) return;
                    path.offSwitch=true;
                }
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
                    if (!path.disabled && (!path.slider || path.volume) && (path.visibleInk || detail))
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

                if (path.tileGrid && !path.slider)
                    if (const auto label = e.try_as<panes::TextBlock>())
                        PrimeFaintLabel(label, path.activeTileStrip || path.darkSurface);
                if (!path.disabled && (path.visibleInk || detail))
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
        // A large expanded row must not consume the traversal budget for
        // all later items. Keep list discovery bounded independently.
        const auto rows = [&](auto&& self, xaml::DependencyObject const& node, unsigned depth) -> void {
            if (!node || !listBudget || depth > 26) return;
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
                        budget = 720;
                        const bool localLight = ResolveSurfaceInk(e,lightInk);
                        Ink(row, panes::Control::ForegroundProperty(), localLight ? light : dark, kept);
                        visit(visit, row, 0, {.visibleInk = true, .darkSurface = lightInk, .underRow = true, .wifiRow = true});
                    }
                    return;
                }
            }
            for (int i = 0, n = media::VisualTreeHelper::GetChildrenCount(node); i < n && listBudget; ++i)
                self(self, media::VisualTreeHelper::GetChild(node, i), depth + 1);
        };
        rows(rows, list, 0);
    }

public:
    bool Prime(xaml::FrameworkElement const& plate, bool lightInk)
    {
        std::vector<xaml::FrameworkElement> kept;
        // A new visual state can change an inherited foreground without
        // replacing a local value. Re-read the native value before re-priming.
        EndOpening();
        PaintForeground(plate, plate, false, lightInk, kept, [](auto const&){}, true);
        return !kept.empty() || !loadingLabels.Empty();
    }

    template<typename BindRowRim>
    void Apply(xaml::FrameworkElement const& start, xaml::FrameworkElement const& plate,
        xaml::XamlRoot const& xamlRoot, bool detail, bool lightInk,
        std::vector<xaml::FrameworkElement>& kept, BindRowRim const& bindRowRim)
    {
        PaintForeground(start, plate, detail, lightInk, kept, bindRowRim);
        if (detail) PaintDeviceRows(start, xamlRoot, lightInk, kept, bindRowRim);
    }

    void Prune(std::vector<xaml::FrameworkElement> const& keptLabels) { labels.Prune(keptLabels); }
    bool Changed() const { return labels.Changed() || loadingLabels.Changed(); }
    void EndOpening() noexcept { loadingLabels.Reset(); }
    void Reset() noexcept { EndOpening(); labels.Reset(); }
};
