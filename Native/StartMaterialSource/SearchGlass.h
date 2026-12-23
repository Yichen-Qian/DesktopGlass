#pragma once

#include "SearchMenuRim.h"
#include "StartGlint.h"
#include <memory>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>

namespace search_glass {

struct Surface
{
    winrt::weak_ref<winrt::Windows::UI::Xaml::Controls::WebView> view;

    winrt::Windows::UI::Xaml::Controls::WebView::DOMContentLoaded_revoker documentLoaded;

    glass_optics::Backdrop const* live{};
    bool direct{}, wasDirect{};
    bool MovePointer(int x, int y) noexcept;
    int Radius() const noexcept {return rim.Radius();}
    bool MenuBounds(Viewport view, RECT& box) const noexcept {return rim.Bounds(view,box);}
    void ObserveMenu(winrt::Windows::UI::Xaml::Controls::WebView const& web);
    void Apply(bool enabled, bool lightText, int blur, int tint, int pointerX, int pointerY, int menuTint, int menuTransparency, int menuTone,
        int menuRefraction, int menuBlur, GlassFrameReader const& frames, Viewport viewport, bool newDocument = false);

private:
    MenuRim rim;
    glass_optics::Glint hover{};
    RECT hit{};
    bool homeStyle{}, lastHosted{}, light{};
    int radius{};
    POINT painted{-1,-1};
    winrt::Windows::Foundation::Point offset{};
    bool arranged{};
    bool ShowPointer(winrt::Windows::UI::Xaml::Controls::WebView const& web, int x, int y) noexcept;
    void ReadTarget(std::wstring_view response, bool menu) noexcept;
    void ClearPointer() noexcept { hover.Detach(); hit={}; }

    std::shared_ptr<bool> changed = std::make_shared<bool>(false);
    winrt::Windows::UI::Xaml::Controls::WebView::ScriptNotify_revoker menuChanged;

    winrt::Windows::Foundation::IAsyncOperation<winrt::hstring> update{nullptr};
    bool wasEnabled = false;
    bool lastLightText = false;
    int lastBlur = 0;
    int lastTint = 0;
    int lastMenuTint = 0, lastMenuTransparency = -1, lastMenuTone = -1, lastMenuBlur = -1;
    int lastRate = -1, lastPointerX = -1, lastPointerY = -1;
    unsigned long long nextRefresh = 0;
};

}
