#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#undef GetCurrentTime
#include <winrt/Windows.Foundation.h>
#include "GlassOptics.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace glass_optics {

namespace {

const auto linear = [] {
    std::array<float, 256> table{};
    for (size_t index = 0; index < table.size(); ++index)
    {
        const auto value = static_cast<float>(index) / 255;
        table[index] = value <= .04045f ? value / 12.92f : std::pow((value + .055f) / 1.055f, 2.4f);
    }
    return table;
}();

const auto encoded = [] {
    std::array<float, 4097> table{};
    for (size_t index = 0; index < table.size(); ++index)
    {
        const auto value = static_cast<float>(index) / 4096;
        table[index] = 255 * (value <= .0031308f ? value * 12.92f : 1.055f * std::pow(value, 1.f / 2.4f) - .055f);
    }
    return table;
}();

struct BackdropView
{
    RECT bounds;
    unsigned char const* pixels;
    int stride;

    unsigned char const* Pixel(int x, int y) const noexcept
    {
        const auto column = std::clamp<LONG>(x, bounds.left, bounds.right - 1) - bounds.left;
        const auto row = std::clamp<LONG>(y, bounds.top, bounds.bottom - 1) - bounds.top;
        return pixels + static_cast<size_t>(stride) * row + 4 * column;
    }
};

float Sample(BackdropView const& image, float x, float y, int channel)
{
    const auto left = static_cast<int>(std::floor(x));
    const auto top = static_cast<int>(std::floor(y));
    const auto fx = x - left, fy = y - top;
    const auto x0 = std::clamp<LONG>(left, image.bounds.left, image.bounds.right - 1) - image.bounds.left;
    const auto x1 = std::clamp<LONG>(left + 1, image.bounds.left, image.bounds.right - 1) - image.bounds.left;
    const auto y0 = std::clamp<LONG>(top, image.bounds.top, image.bounds.bottom - 1) - image.bounds.top;
    const auto y1 = std::clamp<LONG>(top + 1, image.bounds.top, image.bounds.bottom - 1) - image.bounds.top;
    const auto horizontal = [&](LONG row) {
        const auto bytes = image.pixels + static_cast<size_t>(image.stride) * row + channel;
        return std::lerp(linear[bytes[4 * x0]], linear[bytes[4 * x1]], fx);
    };
    const auto first = horizontal(y0);
    return std::lerp(first, y0 == y1 ? first : horizontal(y1), fy);
}

}

bool Backdrop::Read(void const* data, size_t length)
{
    struct Header { int left, top, width, height; } header{};
    static_assert(sizeof(header) == material_protocol::FrameHeaderBytes);
    if (!data || length < sizeof(header)) return false;
    std::memcpy(&header, data, sizeof(header));
    if (header.width < material_protocol::MinFrameDimension || header.width > material_protocol::MaxFrameDimension ||
        header.height < material_protocol::MinFrameDimension || header.height > material_protocol::MaxFrameDimension ||
        header.left < -100000 || header.left > 100000 || header.top < -100000 || header.top > 100000 ||
        length != sizeof(header) + 4ull * header.width * header.height) return false;
    auto first = static_cast<unsigned char const*>(data) + sizeof(header);
    pixels.assign(first, first + length - sizeof(header));
    bounds = {header.left, header.top, header.left + header.width, header.top + header.height};
    return true;
}

bool Backdrop::CaptureSmallRegion(RECT region)
{
    const auto width = region.right - region.left, height = region.bottom - region.top;
    if (width < material_protocol::MinFrameDimension || width > material_protocol::MaxFrameDimension ||
        height < material_protocol::MinFrameDimension || height > material_protocol::MaxFrameDimension) return false;
    const auto bytes = 4ull * width * height;
    // Reserve before acquiring GDI handles; publish only after a successful copy.
    pixels.reserve(bytes);
    const auto source = GetDC(nullptr);
    if (!source) return false;
    const auto destination = CreateCompatibleDC(source);
    BITMAPINFO format{};
    format.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    format.bmiHeader.biWidth = width;
    format.bmiHeader.biHeight = -height;
    format.bmiHeader.biPlanes = 1;
    format.bmiHeader.biBitCount = 32;
    void* captured = nullptr;
    const auto bitmap = destination ? CreateDIBSection(source, &format, DIB_RGB_COLORS, &captured, nullptr, 0) : nullptr;
    const auto original = bitmap ? SelectObject(destination, bitmap) : nullptr;
    const auto success = captured && original && BitBlt(destination, 0, 0, width, height, source, region.left, region.top, SRCCOPY);
    if (success)
    {
        pixels.resize(bytes);
        std::memcpy(pixels.data(), captured, bytes);
    }
    if (original) SelectObject(destination, original);
    if (bitmap) DeleteObject(bitmap);
    if (destination) DeleteDC(destination);
    ReleaseDC(nullptr, source);
    if (!success) return false;
    bounds = region;
    return true;
}

bool Backdrop::Contains(RECT panel) const noexcept
{
    return !pixels.empty() && bounds.left <= panel.left && bounds.top <= panel.top &&
        bounds.right >= panel.right && bounds.bottom >= panel.bottom;
}

unsigned char const* Backdrop::Pixel(int x, int y) const noexcept
{
    return BackdropView{bounds, pixels.data(), (bounds.right - bounds.left) * 4}.Pixel(x, y);
}

float Backdrop::MeanBrightness(RECT panel) const noexcept
{
    if (!Contains(panel)) return .5f;
    constexpr int columns = 11, rows = 7;
    float brightness = 0;
    for (int y = 0; y < rows; ++y)
    for (int x = 0; x < columns; ++x)
    {
        const auto pixel = Pixel(panel.left + (2 * x + 1) * (panel.right - panel.left) / (2 * columns),
            panel.top + (2 * y + 1) * (panel.bottom - panel.top) / (2 * rows));
        brightness += (.2126f * pixel[2] + .7152f * pixel[1] + .0722f * pixel[0]) / 255.f;
    }
    return brightness / (columns * rows);
}

float Backdrop::SurroundingBrightness(RECT panel, int distance) const noexcept
{
    if (!Contains(panel)) return .5f;
    constexpr int samples = 12;
    float brightness = 0;
    int count = 0;
    const auto add = [&](int x, int y) {
        if (x < bounds.left || x >= bounds.right || y < bounds.top || y >= bounds.bottom) return;
        const auto pixel = Pixel(x, y);
        brightness += (.2126f * pixel[2] + .7152f * pixel[1] + .0722f * pixel[0]) / 255.f;
        count++;
    };
    for (int index = 0; index < samples; ++index)
    {
        const auto x = panel.left + (2 * index + 1) * (panel.right - panel.left) / (2 * samples);
        const auto y = panel.top + (2 * index + 1) * (panel.bottom - panel.top) / (2 * samples);
        add(x, panel.top - distance);
        add(x, panel.bottom + distance);
        add(panel.left - distance, y);
        add(panel.right + distance, y);
    }
    return count ? brightness / count : MeanBrightness(panel);
}

bool RenderPixels(unsigned char* target, int stride, RECT bounds, float scale, float radius, POINT pointer, Finish finish,
    Settings settings, BackdropView const& sample, RECT const* dirty = nullptr, float openingGutter = 0,
    float backdropMix = 1.f, float highlightMix = 1.f)
{
    const auto w = bounds.right - bounds.left;
    const auto h = bounds.bottom - bounds.top;
    if (!target || !sample.pixels || !std::isfinite(scale) || scale < .5f || scale > 4 ||
        w < 2 || h < 2 || stride < w * 4 || sample.bounds.left > bounds.left || sample.bounds.top > bounds.top ||
        sample.bounds.right < bounds.right || sample.bounds.bottom < bounds.bottom ||
        sample.stride < (sample.bounds.right - sample.bounds.left) * 4) return false;
    RECT region{0, 0, w, h};
    if (dirty && !IntersectRect(&region, &region, dirty)) return true;
    const auto straightBand = std::clamp((std::min)(w, h) * .23f, 1.2f * scale, 15.f * scale);
    const auto maximumBand = straightBand * 1.42f;
    const auto bodyAlpha = (settings.bodyTint >> 24) / 255.f;
    const auto body = std::array{
        static_cast<unsigned char>((settings.bodyTint & 255) * bodyAlpha),
        static_cast<unsigned char>(((settings.bodyTint >> 8) & 255) * bodyAlpha),
        static_cast<unsigned char>(((settings.bodyTint >> 16) & 255) * bodyAlpha),
        static_cast<unsigned char>(settings.bodyTint >> 24)};
    radius = std::clamp(radius, .5f, (std::min)(w, h) * .5f - .5f);
    const auto cx = w * .5f;
    const auto cy = h * .5f;
    const auto mouseX = static_cast<float>(pointer.x - bounds.left);
    const auto mouseY = static_cast<float>(pointer.y - bounds.top);
    const auto bell = [](float position, float peak, float spread) {
        const auto offset = (position - peak) / spread;
        return std::exp(-.5f * offset * offset);
    };
    const auto taper = [](float position, float peak, float spread) {
        const auto amount = std::max(0.f, 1 - std::abs(position - peak) / spread);
        return amount * amount;
    };
    const auto strength = .86f + .58f * settings.opacity;
    const auto blurRadius = std::sqrt(settings.blur) * scale;
    const auto rimMargin = static_cast<int>(std::ceil(radius + maximumBand + 1));
    const auto reach = std::clamp((std::min)(w, h) * .64f, 33.f * scale, 98.f * scale);

    for (int y = region.top; y < region.bottom; ++y)
    {
        std::memset(target + static_cast<size_t>(y) * stride + 4 * region.left, 0,
            static_cast<size_t>(region.right - region.left) * 4);
        const bool clearMiddleRow = !bodyAlpha && y >= rimMargin && y < h - rimMargin && w > 2 * rimMargin;
        const auto localY = y + .5f - cy;
        const auto qy = std::abs(localY) - cy + radius;
        const auto oy = (std::max)(0.f, qy);
        const auto dy = y - mouseY;
        bool horizontalLobesReady = false;
        float horizontalLip = 0.f, horizontalReflection = 0.f;
        for (int x = region.left; x < region.right; ++x)
        {
            if (clearMiddleRow && x >= rimMargin && x < w - rimMargin)
            {
                x = w - rimMargin;
                if (x >= region.right) break;
            }
            const auto localX = x + .5f - cx;
            const auto qx = std::abs(localX) - cx + radius;
            const auto offset = static_cast<size_t>(y) * stride + 4 * x;
            if (qx < -maximumBand && qy < -maximumBand)
            {
                if (bodyAlpha) std::memcpy(target + offset, body.data(), body.size());
                continue;
            }
            const auto ox = (std::max)(0.f, qx);
            // The axial case is exactly the nonzero leg; only corners need hypot.
            const auto corner = !ox ? oy : !oy ? ox : std::hypot(ox, oy);
            const auto depth = radius - corner - (std::min)(0.f, (std::max)(qx, qy));
            const auto coverage = std::clamp(depth + .5f, 0.f, 1.f);
            if (coverage <= 0) continue;

            const auto nx = std::copysign(corner > 0 ? ox / corner : (qx > qy ? 1.f : 0.f), localX);
            const auto ny = std::copysign(corner > 0 ? oy / corner : (qy >= qx ? 1.f : 0.f), localY);
            const auto curvature = 4 * nx * nx * ny * ny;
            const auto band = std::lerp(straightBand, maximumBand, curvature);
            if (depth >= band)
            {
                if (bodyAlpha) std::memcpy(target + offset, body.data(), body.size());
                continue;
            }
            const auto relativeDepth = std::max(0.f, depth) / band;
            const auto bevel = 1 - std::sqrt(relativeDepth * (2 - relativeDepth));
            // The refracted image gives way to the body across the shoulder, with a zero slope at the join.
            const auto face = relativeDepth * relativeDepth * (3 - 2 * relativeDepth);
            const auto shoulder = 1 - face;
            const auto top = std::clamp((-ny - .58f) / .42f, 0.f, 1.f);
            const auto bottom = std::clamp((ny - .72f) / .28f, 0.f, 1.f);
            const auto across = (x + .5f) / w;
            const auto key = .38f * taper(across, .29f, .34f) * top * top +
                .16f * taper(across, .79f, .25f) * bottom * bottom;
            const auto dx = x - mouseX;
            const auto distance = (dx * dx + dy * dy) / (reach * reach);
            const auto pointerLight = (finish == Finish::Tracking || finish == Finish::PointerOnly) && distance < 1.f ?
                .78f * (1 - distance) * (1 - distance) : 0.f;
            float lip, innerReflection;
            if (qx <= 0.f && qy >= qx)
            {
                // Along a straight horizontal edge, depth and band are constant for this row.
                if (!horizontalLobesReady)
                {
                    horizontalLip = bell(depth / scale, .7f, .68f);
                    horizontalReflection = shoulder * bell(depth / scale, 2.6f, 1.25f);
                    horizontalLobesReady = true;
                }
                lip = horizontalLip;
                innerReflection = horizontalReflection;
            }
            else
            {
                lip = bell(depth / scale, .7f, .68f);
                innerReflection = shoulder * bell(depth / scale, 2.6f, 1.25f);
            }
            const auto pointerSpec = (lip + .40f * innerReflection) * pointerLight;
            if (finish == Finish::PointerOnly)
            {
                // The scheduled GPU rim owns all backdrop-dependent color, including reflection at zero refraction.
                const auto light = std::min(.92f, pointerSpec * strength) * highlightMix;
                const auto fill = 1.f - light;
                target[offset + 3] = static_cast<unsigned char>(std::lround(255 * coverage * (light + bodyAlpha * fill)));
                for (int channel = 0; channel < 3; ++channel)
                    target[offset + channel] = static_cast<unsigned char>(std::lround(coverage *
                        (encoded[std::lround(.98f * 4096)] * light + body[channel] * fill)));
                continue;
            }
            const auto specular = finish == Finish::Lens ? 0.f : std::min(.92f,
                ((lip + .14f * innerReflection) * key + pointerSpec) * strength) * highlightMix;
            const auto lens = std::clamp((bevel * (2.35f + curvature * .95f) +
                .28f * shoulder) * settings.refraction, 0.f, 1.f);
            const auto reflected = (bevel + .17f * shoulder) * (.13f + .22f * curvature) * strength;
            const auto side = lip * .095f * nx * nx * strength;
            const auto edgeAlpha = std::clamp(specular + backdropMix *
                (lens * (.33f + .22f * settings.opacity) + reflected + side), 0.f, .63f + .30f * specular);
            const auto alpha = coverage * (edgeAlpha + bodyAlpha * (1 - edgeAlpha));
            target[offset + 3] = static_cast<unsigned char>(std::lround(255 * alpha));
            const auto outside = depth + std::max(openingGutter * scale,
                (2.f + 1.1f * bevel * straightBand / scale) * scale);
            const auto rx = bounds.left + x + nx * outside;
            const auto ry = bounds.top + y + ny * outside;
            for (int channel = 0; channel < 3; ++channel)
            {
                // Sample beyond the plate so text and the previous rim cannot enter the refraction.
                const auto displacement = depth + std::max(openingGutter * scale, 1.5f * scale +
                    bevel * settings.refraction * straightBand * (1.22f + .60f * curvature + (1 - channel) * .106f));
                const auto sx = bounds.left + x + nx * displacement;
                const auto sy = bounds.top + y + ny * displacement;
                auto color = Sample(sample, sx, sy, channel);
                if (settings.blur > 0)
                {
                    const auto dx = -ny * blurRadius;
                    const auto dy = nx * blurRadius;
                    for (int direction : {-1, 1})
                        color += Sample(sample, sx + direction * dx, sy + direction * dy, channel);
                    color /= 3;
                }
                color = std::lerp(color, Sample(sample, rx, ry, channel), reflected);
                if (settings.tint >> 24)
                    color = std::lerp(color, linear[(settings.tint >> (channel * 8)) & 255], .24f);
                color *= 1 - side;
                // Before the first composited capture settles, only the untinted glass highlight is visible.
                const auto value = std::clamp(std::lerp(.98f, std::lerp(color, .98f, specular), backdropMix), 0.f, 1.f);
                target[offset + channel] = static_cast<unsigned char>(std::lround(coverage *
                    (encoded[std::lround(value * 4096)] * edgeAlpha + body[channel] * (1 - edgeAlpha))));
            }
        }
    }
    return true;
}

bool Frame::Render(RECT bounds, float scale, float radius, POINT pointer, Finish finish, Settings settings,
    Backdrop const& sample, bool protectOpening)
{
    const auto w = bounds.right - bounds.left;
    const auto h = bounds.bottom - bounds.top;
    if (w < 2 || h < 2 || !sample.Contains(bounds)) return false;
    if (!bitmap || bitmap.PixelWidth() != w || bitmap.PixelHeight() != h)
        bitmap = winrt::Windows::UI::Xaml::Media::Imaging::WriteableBitmap(w, h);
    const auto now = GetTickCount64();
    if (protectOpening && !openedAt) openedAt = now;
    // The first capture may still contain the system shadow from the prior compositor frame.
    const auto openingAge = static_cast<float>(now - openedAt);
    const auto opticalProgress = protectOpening ? std::clamp((openingAge - 170.f) / 240.f, 0.f, 1.f) : 1.f;
    const auto backdropMix = opticalProgress * opticalProgress * (3.f - 2.f * opticalProgress);
    const auto highlightProgress = protectOpening ? std::clamp((openingAge - 25.f) / 225.f, 0.f, 1.f) : 1.f;
    const auto highlightMix = std::lerp(.12f, 1.f, highlightProgress * highlightProgress * (3.f - 2.f * highlightProgress));
    const auto openingGutter = protectOpening ? 22.f * (1.f - backdropMix) : 0.f;
    const auto buffer = bitmap.PixelBuffer();
    if (buffer.Capacity() < static_cast<size_t>(w) * h * 4 ||
        !RenderPixels(buffer.data(), w * 4, bounds, scale, radius, pointer, finish, settings,
            {sample.bounds, sample.pixels.data(), (sample.bounds.right - sample.bounds.left) * 4}, nullptr,
            openingGutter, backdropMix, highlightMix))
        return false;
    bitmap.Invalidate();
    return true;
}

extern "C" int __stdcall RenderDesktopGlass(unsigned char* output, int outputStride, RECT const* plate, float scale,
    float radius, POINT const* pointer, int finish, glass_optics::Settings const* settings, unsigned char const* input,
    int inputStride, RECT const* source, RECT const* dirty) noexcept
{
    if (!plate || !source || !pointer || !settings || finish < 0 || finish > 2) return 0;
    return glass_optics::RenderPixels(output, outputStride, *plate, scale, radius, *pointer,
        static_cast<glass_optics::Finish>(finish), *settings, {*source, input, inputStride}, dirty);
}

}
