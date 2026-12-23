// Quick Settings decoration is deliberately independent of the tile and backplate
// leases. Reuse the existing glass rim; never call the menu template-state scrubber.
#include "QuickSettingsTree.inl"
#include "QuickSettingsInk.inl"

class QuickSettingsDecoration
{
    winrt::weak_ref<xaml::FrameworkElement> scope;
    winrt::weak_ref<xaml::FrameworkElement> backButton, backFill;
    ChromeOverride back;
    std::vector<SelectionChrome> interaction;
    media::SolidColorBrush interactionClear{nullptr};
    QuickSettingsInk foreground;
    std::vector<glass_optics::Glint> rims;
    std::vector<winrt::weak_ref<panes::Control>> footerButtons;
    static constexpr ULONGLONG rebindIntervalMs = 140;
    ULONGLONG due{};
    bool detailScope{}, lastInk{};

    void ClearBack() noexcept
    {
        try { if (auto fill = backFill.get()) back.Restore(fill); } catch (...) {}
        back.owned = false;
        back.original = nullptr;
        backFill = {};
        backButton = {};
    }
public:
    // Use the existing leases, including local tile/disabled/accent rules.
    // No plate, control fills or selection visuals are created in this pass.
    bool LabelsChanged() const { return !detailScope && foreground.Changed(); }
    bool PrimeLabels(xaml::FrameworkElement const& plate, bool light)
    {
        if (detailScope && scope.get()) return false;
        HIGHCONTRASTW contrast{sizeof(HIGHCONTRASTW)};
        if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) ||
            (contrast.dwFlags & HCF_HIGHCONTRASTON)) return false;
        if (scope.get() != plate)
        {
            Reset();
            scope = winrt::make_weak(plate);
            detailScope = false;
        }
        return foreground.Prime(plate, light);
    }

    void Hide() noexcept { for (auto& rim : rims) rim.Hide(); }
    void Reset() noexcept
    {
        Hide();
        ClearBack();
        ClearInteractionPaint();
        for (auto& rim : rims) rim.Detach();
        foreground.Reset();
        rims.clear();
        footerButtons.clear();
        scope = {};
        due = 0;
    }
private:
    void Bind(xaml::FrameworkElement const& start, xaml::FrameworkElement const& plate,
        bool detail, bool lightInk)
    {
        const auto xamlRoot = plate.XamlRoot();
        std::vector<xaml::FrameworkElement> keptLabels, keptRims;
        footerButtons.clear();
        panes::Button candidate{nullptr};
        bool ambiguousBack{};
        const auto rim = [&](xaml::FrameworkElement const& control, xaml::FrameworkElement const& surface,
            glass_optics::GlintShape shape = glass_optics::GlintShape::Button) {
            if (!control.IsLoaded() || control.XamlRoot() != xamlRoot ||
                control.ActualWidth() < 22 || control.ActualHeight() < 22) return;
            keptRims.push_back(control);
            auto found = std::find_if(rims.begin(), rims.end(), [&](auto const& entry) { return entry.element.get() == control; });
            if (found != rims.end())
            {
                found->shape = shape;
                found->background = surface ? winrt::make_weak(surface) : winrt::weak_ref<xaml::FrameworkElement>{};
                return;
            }
            rims.push_back({winrt::make_weak(control), shape,
                surface ? winrt::make_weak(surface) : winrt::weak_ref<xaml::FrameworkElement>{}});
        };
        unsigned budget = 760;
        const auto visit = [&](auto&& self, xaml::DependencyObject const& node, unsigned depth,
            bool l1, bool tile, bool row) -> void {
            if (!node || !budget || depth > 32) return;
            --budget;
            if (auto e = node.try_as<xaml::FrameworkElement>())
            {
                if (e.Visibility() != xaml::Visibility::Visible || !e.IsLoaded() || e.XamlRoot() != xamlRoot) return;
                if (depth && (e.try_as<panes::Frame>() || (!detail && e.try_as<panes::Page>()))) return;
                l1 = l1 || e.Name() == L"L1Grid";
                if (auto control = e.try_as<panes::Control>(); control && !control.IsEnabled()) return;
                if ((detail && e.try_as<primitives::RangeBase>()) || e.try_as<panes::ToggleSwitch>() ||
                    e.try_as<panes::TextBox>() || e.try_as<panes::PasswordBox>() ||
                    e.try_as<panes::ComboBox>()) return;

                if (!detail && l1 && !tile)
                    tile = static_cast<bool>(e.try_as<panes::GridViewItem>());
                if (detail)
                    if (auto item = e.try_as<panes::ListViewItem>())
                    {
                        row = true;

                        rim(e, nullptr);
                    }
                if (auto b = e.try_as<primitives::ButtonBase>())
                {
                    if (!detail && !tile && footerButtons.size() < 8 &&
                        quick_settings_tree::IsFooterButton(b.as<panes::Control>(), plate))
                    {
                        auto control = b.as<panes::Control>();
                        footerButtons.push_back(winrt::make_weak(control));
                        rim(e, quick_settings_tree::FooterSurface(control));
                        return;
                    }
                    if (detail && !row && e.Name() == L"BackButton")
                    {
                        if (auto backControl = e.try_as<panes::Button>(); backControl &&
                            e.ActualWidth() >= 24 && e.ActualWidth() <= 68 &&
                            e.ActualHeight() >= 24 && e.ActualHeight() <= 68)
                        {
                            const auto pos = e.TransformToVisual(plate).TransformPoint({0,0});
                            if (pos.X >= -2 && pos.X <= 90 && pos.Y >= -2 && pos.Y <= 95)
                            {
                                if (candidate && candidate != backControl) ambiguousBack = true;
                                candidate = backControl;
                            }
                        }
                        return;
                    }
                    if (!detail && l1 && tile &&
                        winrt::get_class_name(b) == L"QuickActions.AccessibleToggleButton")
                    {
                        if (auto p = quick_settings_tree::ButtonSurface(b)) rim(e, p);
                        // Native checked/disabled/split glyph states remain owned by Windows.
                    }
                    return;
                }
            }
            for (int i = 0, n = media::VisualTreeHelper::GetChildrenCount(node); i < n && budget; ++i)
                self(self, media::VisualTreeHelper::GetChild(node, i), depth + 1, l1, tile, row);
        };
        visit(visit, start, 0, false, false, false);
        if (!detail)
        {
            const auto audio = quick_settings_tree::FindAudioButtons(start, plate);
            for (auto const& button : {audio.mute, audio.output})
            {
                if (!button || !button.IsEnabled()) continue;
                const auto control = button.as<panes::Control>();
                footerButtons.push_back(winrt::make_weak(control));
                rim(control, quick_settings_tree::AudioButtonSurface(button));
            }
        }
        const auto bindRowRim = [&](xaml::FrameworkElement const& row) {
            rim(row, quick_settings_tree::DetailRowSurface(row), glass_optics::GlintShape::ListRow);
        };
        foreground.Apply(start, plate, xamlRoot, detail, lightInk, keptLabels, bindRowRim);
        if (candidate && !ambiguousBack)
        {
            const auto target = candidate.as<xaml::FrameworkElement>();
            const auto part = quick_settings_tree::ButtonSurface(candidate.as<primitives::ButtonBase>());
            rim(target, part);
            if (backButton.get() != target || backFill.get() != part) ClearBack();
            if (part)
            {
                backButton = winrt::make_weak(target);
                backFill = winrt::make_weak(part.as<xaml::FrameworkElement>());
            }
        }
        else ClearBack();
        foreground.Prune(keptLabels);
        std::erase_if(rims, [&](auto& entry) {
            auto item = entry.element.get();
            if (item && std::find(keptRims.begin(), keptRims.end(), item) != keptRims.end()) return false;
            entry.Detach();
            return true;
        });
    }
    static bool WhiteInteractionFill(winrt::Windows::Foundation::IInspectable const& value)
    {
        const auto brush = value.try_as<media::SolidColorBrush>();
        if (!brush || brush.Opacity() < .025) return false;
        const auto c = brush.Color();
        return c.A >= 8 && (std::min)({c.R,c.G,c.B}) >= 220 &&
            (std::max)({c.R,c.G,c.B}) - (std::min)({c.R,c.G,c.B}) <= 14;
    }
    void ClearInteractionPaint() noexcept
    {
        for (auto const& entry : interaction) try {
            if (auto item = entry.element.get()) entry.paint.Restore(item);
        } catch (...) {}
        interaction.clear();
    }
    void ClearIfWhite(xaml::FrameworkElement const& item, xaml::DependencyProperty const& prop,
        std::vector<std::pair<xaml::FrameworkElement, xaml::DependencyProperty>>& keep, bool footer = false)
    {
        if (!item || !prop) return;
        const auto qualifies = [footer](winrt::Windows::Foundation::IInspectable const& v) {
            return footer ? NeutralBrush(v) : WhiteInteractionFill(v);
        };
        const auto local = item.ReadLocalValue(prop);
        auto found = std::find_if(interaction.begin(), interaction.end(), [&](auto const& entry) {
            return entry.element.get() == item && entry.paint.property == prop;
        });
        if (found != interaction.end() && local == found->paint.applied)
        {
            // Respect a native nonwhite state that took over the same slot.
            const auto current = item.GetValue(prop);
            if (current == found->paint.applied || qualifies(current))
                keep.emplace_back(item, prop);
            return;
        }
        if (!qualifies(item.GetValue(prop)) ||
            (local != xaml::DependencyProperty::UnsetValue() && !local.try_as<media::SolidColorBrush>())) return;
        if (!interactionClear) interactionClear = media::SolidColorBrush({0,255,255,255});
        if (found == interaction.end())
        {
            interaction.push_back({winrt::make_weak(item), {prop, nullptr, interactionClear}});
            found = std::prev(interaction.end());
        }
        found->paint.Set(item);
        keep.emplace_back(item, prop);
    }
    void PaintTileInteraction(xaml::FrameworkElement const& plate, bool refreshOuter)
    {
        std::vector<std::pair<xaml::FrameworkElement, xaml::DependencyProperty>> keep;
        const auto root = plate.XamlRoot();
        std::vector<xaml::FrameworkElement> outer;
        for (auto const& weak : footerButtons)
            if (const auto control = weak.get(); control && control.IsEnabled() && control.IsLoaded() &&
                control.XamlRoot() == root && control.Visibility() == xaml::Visibility::Visible &&
                control.FocusState() != xaml::FocusState::Keyboard)
            {
                const auto rim = std::find_if(rims.begin(), rims.end(), [&](auto const& entry) {
                    return entry.element.get() == control;
                });
                if (rim != rims.end())
                    if (auto surface = rim->background.get(); surface && surface.IsLoaded() && surface.XamlRoot() == root)
                    {
                        if (surface.try_as<panes::ContentPresenter>())
                            ClearIfWhite(surface, panes::ContentPresenter::BackgroundProperty(), keep, true);
                        else if (surface.try_as<panes::Border>())
                            ClearIfWhite(surface, panes::Border::BackgroundProperty(), keep, true);
                    }
                ClearIfWhite(control, panes::Control::BackgroundProperty(), keep, true);
            }
        for (auto const& entry : rims)
        {
            const auto btn = entry.element.get().try_as<primitives::ToggleButton>();
            const auto part = entry.background.get().try_as<panes::ContentPresenter>();
            if (!btn || !part || !btn.IsLoaded() || btn.XamlRoot() != root || !btn.IsEnabled() || !part.IsLoaded() ||
                part.XamlRoot() != root || btn.Visibility() != xaml::Visibility::Visible ||
                part.Name() != L"ContentPresenter" || media::VisualTreeHelper::GetParent(part) != btn ||
                winrt::get_class_name(btn) != L"QuickActions.AccessibleToggleButton") continue;
            const auto state = btn.IsChecked();
            if (state && !state.Value() && (btn.IsPointerOver() || btn.IsPressed()) &&
                btn.FocusState() != xaml::FocusState::Keyboard)
                ClearIfWhite(part, panes::ContentPresenter::BackgroundProperty(), keep);

            if (!refreshOuter) continue;
            auto node = media::VisualTreeHelper::GetParent(btn);
            for (unsigned i = 0; node && i < 18; ++i, node = media::VisualTreeHelper::GetParent(node))
                if (auto tile = node.try_as<panes::GridViewItem>())
                {
                    if (tile.IsSelected() || !tile.IsEnabled() || !tile.IsLoaded() || tile.XamlRoot() != root ||
                        tile.FocusState() == xaml::FocusState::Keyboard ||
                        media::VisualTreeHelper::GetChildrenCount(tile) != 1) break;
                    const auto child = media::VisualTreeHelper::GetChild(tile, 0);
                    const auto surface = child.try_as<xaml::FrameworkElement>();
                    if (!surface || surface.XamlRoot() != root ||
                        std::find(outer.begin(), outer.end(), surface) != outer.end()) break;
                    outer.push_back(surface);
                    // These are separate template slots, not the toggle's checked
                    // fill. Clear only exact neutral white and never Selected*.
                    if (auto row = child.try_as<primitives::ListViewItemPresenter>())
                    {
                        ClearIfWhite(row, primitives::ListViewItemPresenter::PointerOverBackgroundProperty(), keep);
                        ClearIfWhite(row, primitives::ListViewItemPresenter::PressedBackgroundProperty(), keep);
                    }
                    else if (auto grid = child.try_as<primitives::GridViewItemPresenter>())
                    {
                        ClearIfWhite(grid, primitives::GridViewItemPresenter::PointerOverBackgroundProperty(), keep);
                    }
                    break;
                }
        }
        std::erase_if(interaction, [&](auto const& entry) {
            auto item = entry.element.get();
            if (!item) return true;
            if (!refreshOuter && (item.try_as<primitives::ListViewItemPresenter>() ||
                item.try_as<primitives::GridViewItemPresenter>())) return false;
            if (std::find(keep.begin(), keep.end(), std::pair{item, entry.paint.property}) != keep.end()) return false;
            try { entry.paint.Restore(item); } catch (...) {}
            return true;
        });
    }


    void RemoveBackFill() noexcept
    {
        try {
            const auto button = backButton.get().try_as<panes::Button>();
            const auto part = backFill.get().try_as<panes::ContentPresenter>();
            if (!button || !part || !button.IsLoaded() || !part.IsLoaded() || !button.IsEnabled() ||
                button.IsPressed() || button.FocusState() == xaml::FocusState::Keyboard)
            {
                if (part) back.Restore(part);
                back.owned = false;
                return;
            }
            if (media::VisualTreeHelper::GetParent(part) != button) { ClearBack(); return; }
            if (!back.property) back.property = panes::ContentPresenter::BackgroundProperty();
            if (!back.applied) back.applied = media::SolidColorBrush({0,0,0,0});
            const auto local = part.ReadLocalValue(back.property);
            if (back.owned && local == back.applied) return;
            const auto fill = part.Background();
            if ((local == xaml::DependencyProperty::UnsetValue() || local.try_as<media::SolidColorBrush>()) &&
                NeutralBrush(fill)) back.Set(part);
        } catch (...) {}
    }
    void PaintRims(xaml::FrameworkElement const& plate, RECT const& bounds,
        float scale, bool lightInk)
    {
        auto mouse = glass_optics::GlintPoint();
        const winrt::Windows::Foundation::Numerics::float2 pointer{
            (mouse.x - bounds.left) / scale, (mouse.y - bounds.top) / scale};
        for (auto& entry : rims) try
        {
            auto item = entry.element.get();
            auto control = item.try_as<panes::Control>();
            if (!item || (control && !control.IsEnabled())) { entry.Hide(); continue; }
            auto row = item.try_as<primitives::SelectorItem>();
            auto button = item.try_as<primitives::ButtonBase>();
            entry.Paint(plate, pointer, (row && row.IsSelected()) || (button && button.IsPointerOver()) ||
                (control && control.FocusState() == xaml::FocusState::Keyboard), !lightInk);
        } catch (...) { entry.Hide(); }
    }

public:
    void Paint(xaml::FrameworkElement const& plate, xaml::FrameworkElement const& start, bool detail,
        std::optional<bool> ink, RECT const& bounds, float scale, ULONGLONG now, bool opening = false)
    {
        HIGHCONTRASTW contrast{sizeof(HIGHCONTRASTW)};
        if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) ||
            (contrast.dwFlags & HCF_HIGHCONTRASTON)) { Reset(); return; }
        if (scope.get() != start || detailScope != detail)
        {
            Reset();
            scope = winrt::make_weak(start);
            detailScope = detail;
        }
        if (!opening || detail) foreground.EndOpening();
        const auto lightInk = ink.value_or(plate.ActualTheme() == xaml::ElementTheme::Dark);
        const bool refresh = now >= due || lastInk != lightInk;
        if (refresh)
        {
            due = now + (opening ? 34 : rebindIntervalMs);
            lastInk = lightInk;
            Bind(start, plate, detail, lightInk);
        }
        if (detail) RemoveBackFill();
        else PaintTileInteraction(plate, refresh);
        PaintRims(plate, bounds, scale, lightInk);
    }
};
thread_local QuickSettingsDecoration quickSettingsDecoration;
