// Left-click input switcher: own only the measured native acrylic Grid.
constexpr unsigned BrushArgb(winrt::Windows::UI::Color value) noexcept
{
    return (unsigned(value.A) << 24) | (unsigned(value.R) << 16) | (unsigned(value.G) << 8) | unsigned(value.B);
}

HWND FindThreadSwitcher() noexcept
{
    const auto thread = GetCurrentThreadId();
    thread_local const bool tray = GetWindowThreadProcessId(FindWindowW(L"Shell_TrayWnd", nullptr), nullptr) == thread;
    if (tray) return nullptr;
    thread_local HWND expected{};
    thread_local ULONGLONG retry{};
    const auto exact = [thread](HWND window) {
        DWORD pid{};
        wchar_t name[64]{};
        return window && GetWindowThreadProcessId(window, &pid) == thread && pid == GetCurrentProcessId() &&
            GetClassNameW(window, name, ARRAYSIZE(name)) && name == SwitcherPickerClass;
    };
    if (exact(expected)) return expected;
    const auto now = GetTickCount64();
    if (now < retry) return nullptr;
    retry = now + 24;
    HWND found = nullptr;
    for (HWND window = nullptr;
        (window = FindWindowExW(nullptr, window, SwitcherPickerClass.data(), nullptr));)
    {
        if (!exact(window)) continue;
        if (found) return nullptr;
        found = window;
    }
    return expected = found;
}

xaml::FrameworkElement FindSwitcher(xaml::DependencyObject const& node, unsigned depth, unsigned& remaining)
{
    if (!node || depth > 6 || !remaining) return nullptr;
    --remaining;
    if (auto item = node.try_as<xaml::FrameworkElement>(); item &&
        winrt::get_class_name(item) == SwitcherControlType) return item;
    for (int i = 0, count = media::VisualTreeHelper::GetChildrenCount(node); i < count && remaining; ++i)
        if (auto hit = FindSwitcher(media::VisualTreeHelper::GetChild(node, i), depth + 1, remaining)) return hit;
    return nullptr;
}

template<class T, class Accept>
T UniqueSwitcherChild(xaml::DependencyObject const& parent, Accept accept)
{
    T found{nullptr};
    const auto count = media::VisualTreeHelper::GetChildrenCount(parent);
    if (count > 12) return nullptr;
    for (int i = 0; i < count; ++i)
    {
        if (auto node = media::VisualTreeHelper::GetChild(parent, i).try_as<T>(); node && accept(node))
        {
            if (found) return nullptr;
            found = node;
        }
    }
    return found;
}

panes::Grid FindSwitcherPlate(xaml::FrameworkElement const& seed, panes::Grid const& previous,
    winrt::Windows::Foundation::IInspectable const& applied, bool requireLayout = true)
{
    const auto flat = UniqueSwitcherChild<panes::ContentControl>(seed,
        [](auto const& node) { return node.Name() == L"FlatContent"; });
    if (!flat) return nullptr;
    const auto presenter = UniqueSwitcherChild<panes::ContentPresenter>(flat, [](auto const&) { return true; });
    if (!presenter) return nullptr;
    return UniqueSwitcherChild<panes::Grid>(presenter, [&](panes::Grid const& item) {
        const auto brush = item.Background();
        const auto acrylic = bool(brush.try_as<media::AcrylicBrush>());
        if (!requireLayout) return item.Name().empty() && acrylic;
        return item.IsLoaded() && item.Visibility() == xaml::Visibility::Visible &&
            SwitcherPlateCandidate(item.Name(), acrylic || (item == previous && brush == applied),
                item.ActualWidth(), item.ActualHeight(), seed.ActualWidth(), seed.ActualHeight());
    });
}

bool SwitcherBounds(HWND window, xaml::FrameworkElement const& seed, panes::Grid const& plate,
    RECT& bounds, float& scale)
{
    RECT client{};
    POINT origin{};
    const auto root = seed.XamlRoot();
    if (!root || plate.XamlRoot() != root || !root.IsHostVisible() ||
        !GetClientRect(window, &client) || !ClientToScreen(window, &origin)) return false;
    scale = static_cast<float>(root.RasterizationScale());
    if (!std::isfinite(scale) || scale < .5f || scale > 4.f ||
        std::abs(seed.ActualWidth() * scale - client.right) > 4. ||
        std::abs(seed.ActualHeight() * scale - client.bottom) > 4.) return false;
    const auto area = plate.TransformToVisual(seed).TransformBounds({0, 0,
        static_cast<float>(plate.ActualWidth()), static_cast<float>(plate.ActualHeight())});
    if (!SwitcherPlateFits(area.X * scale, area.Y * scale, area.Width * scale, area.Height * scale,
        client.right, client.bottom)) return false;
    bounds = {origin.x + std::lround(area.X * scale), origin.y + std::lround(area.Y * scale),
        origin.x + std::lround((area.X + area.Width) * scale),
        origin.y + std::lround((area.Y + area.Height) * scale)};
    return true;
}

struct SwitcherPlateSession
{
    HWND window{}, attempted{};
    sub_rim::HostedBinding trial;
    bool lastGpuRim{};
    winrt::weak_ref<xaml::FrameworkElement> seed;
    winrt::weak_ref<panes::Grid> target;
    xaml::DispatcherTimer timer{nullptr};
    winrt::event_token token{};
    ChromeOverride plateOverride, listOverride, pickerBorder;
    glass_optics::SurfaceBlur pickerBlur;
    ChromeOverride openingOverride;
    winrt::weak_ref<panes::Grid> openingTarget;
    ULONGLONG openingUntil{};
    unsigned openingTreeAttempts{}, openingRepaints{}, openingListTreeAttempts{};
    bool writingOpeningList{}, listNeedsLayoutCheck{}, listWatchAttempted{};
    std::optional<int64_t> listBackgroundToken;
    winrt::weak_ref<panes::Grid> listWatchTarget;
    unsigned long long listWatchGeneration{};
    unsigned long long openingWatchGeneration{};
    std::optional<int64_t> openingBackgroundToken;
    bool openingWriting{};
    winrt::weak_ref<panes::Grid> listTarget;
    std::unique_ptr<SelectionEffects> pickerSelection;
    glass_optics::Backdrop backdrop;
    std::unique_ptr<glass_optics::Frame> optics;
    RECT lastBounds{};
    POINT lastPointer{};
    std::optional<glass_optics::Settings> lastSettings;
    ULONGLONG deadline{}, nextCapture{}, boundAt{}, closingSince{};
    bool wasVisible{};
    ForegroundBrushes pickerText;
    TextTone pickerTone;
    std::optional<float> pickerBrightness;
    ULONGLONG nextPickerInk{};
    std::optional<bool> lastPickerInk;


    void RestoreListBacking() noexcept
    {
        try { if (const auto list = listTarget.get()) listOverride.Restore(list); } catch (...) {}
        if (pickerSelection) pickerSelection->Reset();
        pickerSelection.reset();
        listTarget = {};
        listOverride = {};
        listNeedsLayoutCheck = false;
    }

    void PaintPickerInk(panes::Grid const& plate, Appearance const& appearance, ULONGLONG now,
        bool moved, bool opening) noexcept
    {
        try
        {
            const auto inherited = TextTone::SharedInk(appearance.textTone, static_cast<int>(shell_host::GetTaskbarTone()));
            const auto brightness = opening ? std::nullopt : pickerBrightness;
            const auto tone = pickerTone.Update(appearance.textTone, brightness, now, moved, inherited,
                !brightness && bool(inherited));
            if (!tone || (tone == lastPickerInk && now < nextPickerInk && !pickerText.Empty())) return;
            pickerText.RemoveExpired();
            unsigned visited = 0;
            VisitPopupForeground(pickerText, plate, *tone, brightness.value_or(*tone ? .2f : .8f),
                false, false, visited);
            lastPickerInk = tone;
            nextPickerInk = now + 110;
        } catch (...) {}
    }

    void ResetPickerInk() noexcept
    {
        pickerText.Reset();
        pickerTone = {};
        pickerBrightness.reset();
        lastPickerInk.reset();
        nextPickerInk = 0;
    }

    // The watch requires a native local write even after layout; a regular
    // refresh may also recognize the effective brush or our existing override.
    template<class AllowPreLayout>
    static bool ListBackingFits(panes::Grid const& plate, panes::Grid const& list,
        media::SolidColorBrush const& brush, unsigned argb, AllowPreLayout allowPreLayout, bool requireNativeLocal)
    {
        const auto isLocal = [&] { return list.ReadLocalValue(panes::Panel::BackgroundProperty()) == brush; };
        if (requireNativeLocal && !isLocal()) return false;
        const auto name = list.Name();
        const auto w = list.ActualWidth(), h = list.ActualHeight();
        const auto pw = plate.ActualWidth(), ph = plate.ActualHeight();
        if (list.IsLoaded() && SwitcherListBacking(name, argb, w, h, pw, ph)) return true;
        return allowPreLayout() && (requireNativeLocal || isLocal()) &&
            SwitcherUnarrangedListBacking(name, argb, true, w, h, pw, ph);
    }

    void ClearListBacking(panes::Grid const& plate)
    {
        const auto previous = listTarget.get();
        const auto earlyOverlay = openingOverride.owned && !plateOverride.applied && openingTarget.get() == plate
            ? UniqueSwitcherChild<panes::Grid>(plate, [](auto const& node) { return node.Name() == L"OverlayPanel"; })
            : panes::Grid{nullptr};
        const auto list = UniqueSwitcherChild<panes::Grid>(plate, [&](panes::Grid const& node) {
            if (node.Visibility() != xaml::Visibility::Visible) return false;
            const auto brush = node.Background().try_as<media::SolidColorBrush>();
            if (!brush || brush.Opacity() < .99) return false;
            const auto argb = (node == previous && brush == listOverride.applied) ? 0x40ffffffu : BrushArgb(brush.Color());
            const auto allowPreLayout = [&] { return earlyOverlay == node && node.XamlRoot() == plate.XamlRoot(); };
            return ListBackingFits(plate, node, brush, argb, allowPreLayout, false);
        });
        ApplyListBacking(plate, list);
    }

    void ApplyListBacking(panes::Grid const& plate, panes::Grid const& list)
    {
        if (list != listTarget.get()) RestoreListBacking();
        if (!list) return;
        if (!listOverride.applied)
        {
            listTarget = winrt::make_weak(list);
            listOverride = {panes::Panel::BackgroundProperty(), nullptr, media::SolidColorBrush({0, 0, 0, 0})};
        }
        listOverride.Set(list);
        listNeedsLayoutCheck = !list.IsLoaded() || !SwitcherListBacking(list.Name(), 0x40ffffffu,
            list.ActualWidth(), list.ActualHeight(), plate.ActualWidth(), plate.ActualHeight());
    }


    void PaintPickerSelection(panes::Grid const& plate, RECT const& bounds, float scale, POINT pointer,
        ULONGLONG now, bool lightSurface)
    {
        const auto list = listTarget.get();
        if (!list || list.Background() != listOverride.applied) return;
        if (!pickerSelection) pickerSelection = std::make_unique<SelectionEffects>();
        pickerSelection->Paint(list, plate, bounds, scale, pointer, now, lightSurface,
            false, false, SelectionScope::InputSwitcher);
    }
    bool HoldPickerForClosing(panes::Grid const& prior, ULONGLONG now)
    {
        const auto owned = prior && plateOverride.owned && plateOverride.applied &&
            prior.ReadLocalValue(plateOverride.property) == plateOverride.applied;
        if (!owned || !plateOverride.applied.try_as<media::ImageBrush>()) return false;
        if (!closingSince) closingSince = now;
        return KeepSwitcherGlassWhileClosing(owned, now - closingSince);
    }

    void SuppressPickerNativeBorder(panes::Grid const& plate) noexcept
    {
        try {
            const auto active = plate.BorderBrush();
            if (pickerBorder.applied && active == pickerBorder.applied) return;
            const auto corners = plate.CornerRadius();
            const auto t = plate.BorderThickness();
            const auto solid = active.try_as<media::SolidColorBrush>();
            const auto acrylic = active.try_as<media::AcrylicBrush>();
            const auto argb = solid ? BrushArgb(solid.Color()) : acrylic ? BrushArgb(acrylic.TintColor()) : 0u;
            if (!ConfirmedSwitcherNativeStroke(argb,
                corners.TopLeft, corners.TopRight, corners.BottomRight, corners.BottomLeft,
                t.Left, t.Top, t.Right, t.Bottom)) return;
            if (!pickerBorder.applied)
                pickerBorder = {panes::Grid::BorderBrushProperty(), nullptr, media::SolidColorBrush({0, 0, 0, 0})};
            pickerBorder.Set(plate);
        } catch (...) {}
    }

    static bool Enabled(HWND relay)
    {
        return relay && (shell_host::GetMode(relay) != shell_host::Mode::System ||
            shell_host::ReadControl(relay, L"DesktopGlass.StartMaterial.PopupMaterial") > 0);
    }

    void StopOpeningWatch() noexcept
    {
        // Invalidate an outstanding handler before restoring or replacing the brush.
        const auto subscription = std::exchange(openingBackgroundToken, std::nullopt);
        ++openingWatchGeneration;
        if (subscription) try
        {
            if (const auto plate = openingTarget.get())
                plate.UnregisterPropertyChangedCallback(openingOverride.property, *subscription);
        } catch (...) {}
    }

    void OnOpeningBackgroundChanged(xaml::DependencyObject const& sender,
        unsigned long long generation) noexcept
    {
        if (!openingBackgroundToken || generation != openingWatchGeneration || openingWriting ||
            !openingOverride.owned || plateOverride.applied ||
            !PickerOpeningGuardPending(openingRepaints, GetTickCount64(), openingUntil)) return;
        try
        {
            const auto plate = sender.try_as<panes::Grid>();
            const auto root = seed.get();
            if (!plate || openingTarget.get() != plate || !root || !window ||
                FindThreadSwitcher() != window || !IsWindowVisible(window) ||
                !Enabled(shell_host::FindRelay())) return;
            DWORD cloaked{};
            if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked) return;
            const auto xamlRoot = root.XamlRoot();
            if (!xamlRoot || !xamlRoot.IsHostVisible() || plate.XamlRoot() != xamlRoot ||
                plate.Visibility() != xaml::Visibility::Visible) return;
            const auto brush = plate.Background().try_as<media::AcrylicBrush>();
            if (!brush || !IsConfirmedPickerOpeningAcrylic(
                plate.ReadLocalValue(openingOverride.property).try_as<media::AcrylicBrush>() == brush,
                BrushArgb(brush.TintColor())) ||
                FindSwitcherPlate(root, nullptr, nullptr, false) != plate) return;

            openingWriting = true;
            ++openingRepaints;
            // Save the latest native local value through ChromeOverride so the
            // existing handoff and close paths still restore the native value.
            openingOverride.Set(plate);
            openingWriting = false;
        } catch (...) { openingWriting = false; }
    }

    void StopOpeningListWatch() noexcept
    {
        const auto subscription = std::exchange(listBackgroundToken, std::nullopt);
        ++listWatchGeneration;
        if (subscription) try
        {
            if (auto list = listWatchTarget.get())
                list.UnregisterPropertyChangedCallback(panes::Panel::BackgroundProperty(), *subscription);
        } catch (...) {}
        listWatchTarget = {};
    }

    void OnOpeningListBackgroundChanged(xaml::DependencyObject const& sender,
        unsigned long long generation) noexcept
    {
        const auto now = GetTickCount64();
        if (!listBackgroundToken || generation != listWatchGeneration || writingOpeningList ||
            !openingOverride.owned || plateOverride.applied || now >= openingUntil) return;
        try
        {
            const auto list = sender.try_as<panes::Grid>();
            const auto plate = openingTarget.get();
            if (!list || list != listWatchTarget.get() || !plate || FindThreadSwitcher() != window ||
                !IsWindowVisible(window) || !Enabled(shell_host::FindRelay())) return;
            DWORD cloaked{};
            if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked) return;
            const auto root = plate.XamlRoot();
            if (!root || !root.IsHostVisible() || list.XamlRoot() != root ||
                media::VisualTreeHelper::GetParent(list) != plate || list.Visibility() != xaml::Visibility::Visible ||
                plate.Visibility() != xaml::Visibility::Visible ||
                plate.ReadLocalValue(openingOverride.property) != openingOverride.applied) return;
            const auto property = panes::Panel::BackgroundProperty();
            const auto brush = list.Background().try_as<media::SolidColorBrush>();
            if (!brush || brush.Opacity() < .99 ||
                !ListBackingFits(plate, list, brush, BrushArgb(brush.Color()), [] { return true; }, true)) return;

            writingOpeningList = true;
            ApplyListBacking(plate, list);
            const auto owned = listOverride.owned && list.ReadLocalValue(property) == listOverride.applied;
            if (owned) StopOpeningListWatch();
            writingOpeningList = false;
        } catch (...) { writingOpeningList = false; }
    }

    void ArmOpeningListWatch(panes::Grid const& plate) noexcept
    {
        if (listWatchAttempted) return;
        try
        {
            const auto list = UniqueSwitcherChild<panes::Grid>(plate,
                [](auto const& node) { return node.Name() == L"OverlayPanel"; });
            if (!list || list.XamlRoot() != plate.XamlRoot() || list.Visibility() != xaml::Visibility::Visible ||
                list.Background()) return;
            listWatchAttempted = true;
            const auto generation = ++listWatchGeneration;
            listWatchTarget = winrt::make_weak(list);
            listBackgroundToken = list.RegisterPropertyChangedCallback(panes::Panel::BackgroundProperty(),
                [this, generation](xaml::DependencyObject const& sender, xaml::DependencyProperty const&) noexcept {
                    OnOpeningListBackgroundChanged(sender, generation);
                });
        } catch (...) { StopOpeningListWatch(); }
    }

    void ReleaseOpeningPlate() noexcept
    {
        StopOpeningListWatch();
        StopOpeningWatch();
        if (openingOverride.applied) pickerBlur.Clear();
        if (openingOverride.applied) RestoreListBacking();
        if (openingOverride.applied) ResetPickerInk();
        try { if (auto plate = openingTarget.get()) openingOverride.Restore(plate); } catch (...) {}
        openingTarget = {};
        openingOverride = {};
    }

    void TryClearOpeningList(xaml::FrameworkElement const& root, ULONGLONG now) noexcept
    {
        if (!openingOverride.owned || !openingOverride.applied || plateOverride.applied ||
            writingOpeningList || now >= openingUntil || !IsWindowVisible(window))
        {
            return;
        }
        writingOpeningList = true;
        try
        {
            const auto plate = openingTarget.get();
            const auto xamlRoot = root.XamlRoot();
            if (plate && xamlRoot && xamlRoot.IsHostVisible() && plate.XamlRoot() == xamlRoot &&
                plate.Visibility() == xaml::Visibility::Visible)
            {
                if (plate.ReadLocalValue(openingOverride.property) != openingOverride.applied)
                {
                    RestoreListBacking();
                    ResetPickerInk();
                }
                else
                {
                    const auto list = listTarget.get();
                    if (listNeedsLayoutCheck || !list || list.ReadLocalValue(listOverride.property) != listOverride.applied)
                    {
                        ArmOpeningListWatch(plate);
                        // A temporary pre-layout override is rechecked as soon as dimensions exist.
                        ClearListBacking(plate);
                        if (const auto cleared = listTarget.get(); cleared && listOverride.owned &&
                            cleared.ReadLocalValue(listOverride.property) == listOverride.applied)
                        {
                            if (listBackgroundToken) StopOpeningListWatch();
                        }
                    }
                    const auto relay = shell_host::FindRelay();
                    if (Enabled(relay))
                        PaintPickerInk(plate, shell_host::ReadMenuAppearance(relay, shell_host::MenuGroup::Picker), now, false, true);
                }
            }
            else
            {
                RestoreListBacking();
                ResetPickerInk();
            }
        } catch (...) {}
        writingOpeningList = false;
    }

    void TryPrimePicker(xaml::FrameworkElement const& root, ULONGLONG now)
    {
        if (openingUntil || plateOverride.applied) return;
        // Use exactly the same InputSwitcher / FlatContent / presenter branch as
        // the arranged path, but only substitute its unique acrylic Grid.
        const auto plate = FindSwitcherPlate(root, nullptr, nullptr, false);
        if (!plate) return;
        if (plate.Visibility() != xaml::Visibility::Visible)
            return;
        const auto xamlRoot = root.XamlRoot();
        if (!xamlRoot || plate.XamlRoot() != xamlRoot)
            return;
        if (const auto relay = shell_host::FindRelay())
            pickerBlur.PrimeMenu(plate, shell_host::ReadMenuAppearance(relay, shell_host::MenuGroup::Picker).blur, material_protocol::PanelRadius);
        constexpr auto fill = glass_optics::ClearHitFill;
        openingUntil = now + 260;
        openingTarget = winrt::make_weak(plate);
        openingOverride = {panes::Panel::BackgroundProperty(), nullptr,
            media::SolidColorBrush({static_cast<uint8_t>(fill >> 24), 0, 0, 0})};
        openingOverride.Set(plate);
        if (openingOverride.owned) try
        {
            openingRepaints = 0;
            const auto generation = ++openingWatchGeneration;
            openingBackgroundToken = plate.RegisterPropertyChangedCallback(openingOverride.property,
                [this, generation](xaml::DependencyObject const& sender, xaml::DependencyProperty const&) noexcept {
                    OnOpeningBackgroundChanged(sender, generation);
                });
        } catch (...) {}
    }

    void BindPickerGlass(panes::Grid const& plate)
    {
        if (!openingOverride.owned || !openingOverride.applied ||
            openingTarget.get() != plate || openingOverride.property != plateOverride.property ||
            plate.ReadLocalValue(openingOverride.property) != openingOverride.applied)
        {
            ReleaseOpeningPlate();
            plateOverride.Set(plate);
            return;
        }

        // Transfer the saved native value, not the visible brush. Restoring
        // and then setting it would insert an Acrylic write into the opening.
        StopOpeningListWatch();
        StopOpeningWatch();
        plateOverride.original = openingOverride.original;
        plateOverride.owned = true;
        plate.SetValue(plateOverride.property, plateOverride.applied);
        openingTarget = {};
        openingOverride = {};
    }

    void ReleasePlate() noexcept
    {
        pickerBlur.Clear();
        trial.Clear(); lastGpuRim = false; ReleaseOpeningPlate();
        ResetPickerInk();
        RestoreListBacking();
        if (const auto plate = target.get())
        {
            try { pickerBorder.Restore(plate); } catch (...) {}
            try { plateOverride.Restore(plate); } catch (...) {}
        }
        pickerBorder = {};
        target = {};
        plateOverride = {};
        backdrop = {};
        optics.reset();
        lastSettings.reset();
        lastBounds = {};
        nextCapture = boundAt = closingSince = 0;
    }

    void Stop() noexcept
    {
        glass_optics::StopAuxiliaryGlints();
        try
        {
            if (auto running = std::exchange(timer, nullptr))
            {
                running.Stop();
                running.Tick(token);
            }
        } catch (...) {}
        ReleasePlate();
        seed = {};
        window = nullptr;
    }

    void Tick() noexcept
    {
        try
        {
            const auto now = GetTickCount64();
            auto root = seed.get();
            if (!root || FindThreadSwitcher() != window)
            {
                attempted = nullptr;
                Stop();
                return;
            }
            const auto relay = shell_host::FindRelay();
            // Only discover controls on this timer. Motion between scans is
            // dispatched by CompositionTarget, including on a static backdrop.
            glass_optics::AuxiliaryGlintPass pass(shell_host::ReadControl(relay,
                L"DesktopGlass.StartMaterial.MotionRate"));
            const bool enabled = Enabled(relay);
            const auto visible = IsWindowVisible(window);
            if (!enabled || (!visible && wasVisible) || (!target.get() && now >= deadline))
            {
                if (!visible && wasVisible) attempted = nullptr;
                Stop();
                return;
            }
            DWORD cloaked{};
            if (visible && SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked)
            {
                Stop();
                return;
            }
            if (openingOverride.applied && now >= openingUntil)
            {
                ReleaseOpeningPlate();
            }
            TryPrimePicker(root, now);
            if (!visible) return;
            TryClearOpeningList(root, now);
            wasVisible = true;
            const auto prior = target.get();
            const auto plate = FindSwitcherPlate(root, prior ? prior : openingTarget.get(),
                prior ? plateOverride.applied : openingOverride.applied);
            float scale{};
            RECT bounds{};
            if (!plate || !SwitcherBounds(window, root, plate, bounds, scale))
            {
                // Do not bind a backdrop image until the window and XAML geometry agree.
                // Native close can collapse the XAML geometry before hiding
                // the HWND. Keep the last image without sampling or repainting.
                trial.Clear();
                if (prior && !HoldPickerForClosing(prior, now)) Stop();
                return;
            }
            closingSince = 0;
            if (prior && prior != plate) { Stop(); return; }
            const auto appearance = shell_host::ReadMenuAppearance(relay, shell_host::MenuGroup::Picker);
            pickerBlur.Apply(plate, appearance.blur, material_protocol::PanelRadius, true);
            const auto dark = plate.ActualTheme() == xaml::ElementTheme::Dark;
            const auto alpha = static_cast<unsigned int>(std::lround(appearance.bodyOpacity * 2.55f));
            const auto body = alpha ? PanelBodyColor(appearance, dark, true) | (alpha << 24) : glass_optics::ClearHitFill;
            const glass_optics::Settings settings{appearance.opacity, appearance.refraction,
                static_cast<float>(appearance.blur), appearance.tint, body};
            const auto gpuRim = trial.Update(relay, window, bounds, sub_rim::Role::Pinyin,pickerBlur.RimPlane(plate));
            const auto moved = !EqualRect(&bounds, &lastBounds);
            const auto updateSample = moved || now >= nextCapture || !backdrop.Contains(bounds);
            if (updateSample)
            {
                nextCapture = now + 180;
                if (!MeasurePopupRim(backdrop, bounds, scale))
                {
                    // The opening brush has a bounded lifetime; an already bound
                    // image is kept only while it can still be placed.
                    if (prior && moved) Stop();
                    return;
                }
            }
            // Calibrate from the first fresh sample after the glass is bound.
            // Before that, keep the shared taskbar tone instead of guessing from the rim.
            if (prior && updateSample)
                pickerBrightness = MixBodyBrightness(PopupRimBrightness(backdrop, bounds, scale), body, body >> 24);
            auto pointer = glass_optics::GlintPoint();
            const auto owned = prior && plate.ReadLocalValue(plateOverride.property) == plateOverride.applied;
            if (owned && !updateSample && gpuRim == lastGpuRim && lastSettings == settings && EqualRect(&bounds, &lastBounds) &&
                pointer.x == lastPointer.x && pointer.y == lastPointer.y && now - boundAt >= 420)
            {
                ClearListBacking(plate);
                PaintPickerInk(plate, appearance, now, moved, false);
                PaintPickerSelection(plate, bounds, scale, pointer, now, !dark);
                return;
            }
            if (!optics) optics = std::make_unique<glass_optics::Frame>();
            if (!optics->Render(bounds, scale, material_protocol::PanelRadius * scale, pointer,
                    gpuRim ? glass_optics::Finish::PointerOnly : glass_optics::Finish::Tracking, settings, backdrop, true))
            {
                if (prior && moved) Stop();
                return;
            }
            auto image = plateOverride.applied.try_as<media::ImageBrush>();
            if (!image)
            {
                image = media::ImageBrush();
                image.Stretch(media::Stretch::Fill);
                plateOverride = {panes::Panel::BackgroundProperty(), nullptr, image};
                target = winrt::make_weak(plate);
                boundAt = now;
            }
            if (image.ImageSource() != optics->Bitmap()) image.ImageSource(optics->Bitmap());
            BindPickerGlass(plate);
            pickerBlur.AboveBlur(image);
            SuppressPickerNativeBorder(plate);
            ClearListBacking(plate);
            if (!prior) nextPickerInk = 0;
            PaintPickerInk(plate, appearance, now, moved, false);
            PaintPickerSelection(plate, bounds, scale, pointer, now, !dark);
            lastBounds = bounds;
            lastPointer = pointer;
            lastSettings = settings;
            lastGpuRim = gpuRim;
        } catch (...) { Stop(); }
    }

    void RetryOpeningFromTree(HWND candidate, xaml::FrameworkElement const& item)
    {
        const auto now = GetTickCount64();
        const auto prime = PickerTreeRetryPending(candidate == window && bool(timer), openingUntil != 0,
            bool(plateOverride.applied), openingTreeAttempts, now, deadline);
        const auto checkList = candidate == window && timer && openingOverride.owned &&
            !plateOverride.applied && !writingOpeningList && now < openingUntil && openingListTreeAttempts < 12;
        if (!prime && !checkList)
        {
            return;
        }

        const auto root = seed.get();
        if (!root) return;
        const auto pickerRoot = root.XamlRoot();
        if (!pickerRoot || pickerRoot != item.XamlRoot())
        {
            return;
        }
        DWORD cloaked{};
        if (IsWindowVisible(window) &&
            SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked) return;
        if (!Enabled(shell_host::FindRelay())) return;

        // Use the existing same-thread retry, without rendering or waiting for capture here.
        if (prime)
        {
            ++openingTreeAttempts;
            TryPrimePicker(root, now);
        }
        if (checkList || prime)
        {
            ++openingListTreeAttempts;
            TryClearOpeningList(root, now);
        }
    }

    void Observe(HWND candidate, xaml::FrameworkElement const& item)
    {
        if (!candidate || !item || !item.Dispatcher().HasThreadAccess()) return;
        if (candidate == attempted)
        {
            RetryOpeningFromTree(candidate, item);
            return;
        }
        unsigned remaining = 40;
        auto root = FindSwitcher(item, 0, remaining);
        if (!root)
        {
            const auto xamlRoot = item.XamlRoot();
            remaining = 40;
            if (xamlRoot && xamlRoot.Content()) root = FindSwitcher(xamlRoot.Content(), 0, remaining);
        }
        if (!root) return;
        Stop();
        window = attempted = candidate;
        seed = winrt::make_weak(root);
        wasVisible = false;
        openingUntil = 0;
        openingTreeAttempts = openingListTreeAttempts = 0;
        listWatchAttempted = false;
        deadline = GetTickCount64() + 2400;
        timer = xaml::DispatcherTimer{};
        timer.Interval(std::chrono::milliseconds(32));
        token = timer.Tick([this](auto const&, auto const&) noexcept { Tick(); });
        timer.Start();
        if (Enabled(shell_host::FindRelay()))
        {
            const auto now = GetTickCount64();
            TryPrimePicker(root, now);
            if (IsWindowVisible(window))
            {
                DWORD cloaked{};
                if (FAILED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) || !cloaked)
                    TryClearOpeningList(root, now);
            }
        }
    }
};
thread_local SwitcherPlateSession switcherPlate;
