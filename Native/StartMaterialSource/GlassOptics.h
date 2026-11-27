#pragma once

#include <windows.h>
#include "MaterialProtocol.h"
#include <vector>
#include <winrt/Windows.UI.Xaml.Media.Imaging.h>
#include <winrt/Windows.Storage.Streams.h>

namespace glass_optics {

enum class Finish { Lens, Highlight, Tracking };

struct Settings
{
    float opacity;
    float refraction;
    float blur;
    unsigned int tint;
    unsigned int bodyTint = 0;
    bool operator==(Settings const&) const = default;
};

struct Backdrop
{
    RECT bounds{};
    std::vector<unsigned char> pixels;
    bool Read(void const* data, size_t length);
    bool CaptureSmallRegion(RECT region);
    bool Contains(RECT panel) const noexcept;
    unsigned char const* Pixel(int x, int y) const noexcept;
    float MeanBrightness(RECT panel) const noexcept;
    float SurroundingBrightness(RECT panel) const noexcept;

};

// The frame belongs to the native XAML brush and never covers its child controls.
class Frame
{
public:
    bool Render(RECT bounds, float scale, float radius, POINT pointer, Finish finish, Settings settings,
        Backdrop const& sample);
    winrt::Windows::UI::Xaml::Media::Imaging::WriteableBitmap const& Bitmap() const noexcept { return bitmap; }

private:
    winrt::Windows::UI::Xaml::Media::Imaging::WriteableBitmap bitmap{nullptr};
};

}
