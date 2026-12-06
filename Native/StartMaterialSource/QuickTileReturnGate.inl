// Return recognition must follow native visibility, not the periodic detail-seen bit.
struct QuickTileReturnGate
{
    winrt::weak_ref<panes::Frame> frame;
    winrt::weak_ref<xaml::FrameworkElement> plate;
    std::optional<int64_t> visibility;
    std::optional<winrt::event_token> unloaded, rendering;
    ULONGLONG expires{};
    unsigned passes{};

    void DetachRender() noexcept
    {
        if (auto token = std::exchange(rendering, {}))
            try { media::CompositionTarget::Rendering(*token); } catch (...) {}
    }
    void Reset() noexcept
    {
        DetachRender();
        auto v = std::exchange(visibility, {});
        auto u = std::exchange(unloaded, {});
        try {
            if (auto pageFrame = frame.get())
            {
                if (v) try { pageFrame.UnregisterPropertyChangedCallback(xaml::UIElement::VisibilityProperty(), *v); } catch (...) {}
                if (u) try { pageFrame.Unloaded(*u); } catch (...) {}
            }
        } catch (...) {}
        frame = {};
        plate = {};
    }
    void Render() noexcept
    {
        try {
            auto owner = plate.get();
            auto root = owner && owner.IsLoaded() ? owner.XamlRoot() : xaml::XamlRoot{nullptr};
            if (!root || !root.IsHostVisible() || GetTickCount64() > expires) { DetachRender(); return; }
            if (auto pageFrame = frame.get(); pageFrame && pageFrame.IsLoaded() &&
                pageFrame.XamlRoot() == root && pageFrame.Visibility() == xaml::Visibility::Visible)
            {
                DetachRender(); // The detail reappeared; leave its existing presentation alone.
                return;
            }
            if (--passes == 0) DetachRender();
            for (auto& style : styles)
                if (style.part == Part::Plate && style.element.get() == owner)
                {
                    // A stale CoversMain lease must not prevent the native L1
                    // tiles from receiving their verified default before paint.
                    RefreshQuickTileTransition(owner, style);
                    return;
                }
            DetachRender();
        } catch (...) { DetachRender(); }
    }
    void Queue() noexcept
    {
        if (rendering) return;
        try {
            expires = GetTickCount64() + 80;
            passes = 3;
            // A native visibility/Unloaded notification can run in layout.
            // Wait for XAML's pre-render event before touching tile properties.
            rendering = media::CompositionTarget::Rendering([this](auto const&, auto const&) noexcept { Render(); });
        } catch (...) {}
    }
    void Arm(panes::Frame const& detail, Style const& style) noexcept
    {
        try {
            const auto owner = style.element.get();
            if (!owner) return;
            if (frame.get() == detail && plate.get() == owner && visibility && unloaded) return;
            Reset();
            frame = winrt::make_weak(detail);
            plate = winrt::make_weak(owner);
            visibility = detail.RegisterPropertyChangedCallback(xaml::UIElement::VisibilityProperty(),
                [this](xaml::DependencyObject const& sender, xaml::DependencyProperty const&) noexcept {
                    try {
                        if (auto item = sender.try_as<panes::Frame>(); item && item == frame.get() &&
                            item.Visibility() != xaml::Visibility::Visible) Queue();
                    } catch (...) {}
                });
            unloaded = detail.Unloaded([this](auto const&, auto const&) noexcept { Queue(); });
        } catch (...) { Reset(); }
    }
    void Maintain(bool enabled) noexcept
    {
        if (!enabled) { Reset(); return; }
        if (rendering && GetTickCount64() > expires) DetachRender();
        if (!visibility) return;
        try {
            const auto owner = plate.get();
            const auto root = owner && owner.IsLoaded() ? owner.XamlRoot() : xaml::XamlRoot{nullptr};
            if (!root || !root.IsHostVisible()) Reset();
        } catch (...) { Reset(); }
    }
};
thread_local QuickTileReturnGate quickTileReturnGate;
