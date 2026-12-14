#pragma once

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>

namespace search_glass {

struct Surface
{
    winrt::weak_ref<winrt::Windows::UI::Xaml::Controls::WebView> view;

    winrt::Windows::UI::Xaml::Controls::WebView::DOMContentLoaded_revoker documentLoaded;

    void Apply(bool enabled, bool lightText, int blur, int tint, int pointerX, int pointerY,
        bool newDocument = false);

private:
    winrt::Windows::Foundation::IAsyncOperation<winrt::hstring> update{nullptr};
    bool wasEnabled = false;
    bool lastLightText = false;
    int lastBlur = 0;
    int lastTint = 0;
    int lastPointerX = -1, lastPointerY = -1;
    unsigned long long nextRefresh = 0;
};

}
