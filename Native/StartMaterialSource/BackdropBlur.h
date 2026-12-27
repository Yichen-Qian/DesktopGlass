#pragma once

#include <memory>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Media.h>

namespace glass_optics {

struct BackdropReceiver;
struct NestedBlur;
class SurfaceBlur
{
    std::shared_ptr<BackdropReceiver> receiver;
    std::shared_ptr<NestedBlur> nested;
    winrt::weak_ref<winrt::Windows::UI::Xaml::FrameworkElement> owner;
    winrt::weak_ref<winrt::Windows::UI::Xaml::Controls::Panel> slotParent;
    winrt::Windows::UI::Xaml::Controls::Canvas underlay{nullptr};
    winrt::Windows::UI::Composition::SpriteVisual visual{nullptr};
    winrt::Windows::UI::Composition::CompositionEffectBrush brush{nullptr};
    winrt::Windows::UI::Composition::CompositionRoundedRectangleGeometry outline{nullptr};
    // Windowed popups need their own ordered blur / optics pair inside the template.
    winrt::Windows::UI::Xaml::Controls::Canvas blurHost{nullptr};
    winrt::Windows::UI::Xaml::Controls::Border face{nullptr};
    winrt::Windows::UI::Xaml::Media::ImageBrush front{nullptr}, original{nullptr};
    int pixels = 0;
    winrt::Windows::UI::Xaml::FrameworkElement::SizeChanged_revoker quickSizeChanged;
    std::shared_ptr<int> quickSizeLifetime;
    void SyncGeometry(winrt::Windows::UI::Xaml::FrameworkElement const& background,
        winrt::Windows::UI::Xaml::FrameworkElement const& host, bool inside,
        float width, float height, float radius);
    winrt::Windows::UI::Xaml::FrameworkElement::LayoutUpdated_revoker layout;
    std::shared_ptr<int> remaining;
    void CancelLayout() noexcept;

public:
    void FollowParent(SurfaceBlur const*) noexcept;
    void Follow(HWND,RECT) noexcept;
    ~SurfaceBlur() { Clear(); }
    bool Apply(winrt::Windows::UI::Xaml::FrameworkElement const& background, int strength, float radius = 0, bool inside = false);
    void PrimeMenu(winrt::Windows::UI::Xaml::FrameworkElement const& item, int strength, float radius) noexcept;
    winrt::Windows::UI::Xaml::FrameworkElement RimPlane(
        winrt::Windows::UI::Xaml::FrameworkElement const& fallback) const {
        return face ? face.as<winrt::Windows::UI::Xaml::FrameworkElement>() : fallback;
    }
    int Strength() const noexcept { return visual ? pixels : 0; }
    void SetLayerOpacity(float opacity) noexcept;
    void AboveBlur(winrt::Windows::UI::Xaml::Media::ImageBrush const& image) noexcept;
    void Clear() noexcept;
};

}
