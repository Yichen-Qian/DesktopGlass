#pragma once

#include <cstdint>
#include <optional>

namespace popup_glass {

constexpr bool InitialLightInk(float brightness) noexcept { return brightness < .50f; }

constexpr bool InkNeedsCorrection(bool lightInk, float brightness) noexcept
{
    return lightInk ? brightness >= .56f : brightness <= .45f;
}

// The relay and host share the system uptime. Unsigned subtraction also
// handles the low tick word wrapping during a long-running session.
constexpr bool CurrentInkFrame(std::uint64_t stamp, long sequence, std::uint64_t now) noexcept
{
    return sequence != 0 && static_cast<std::uint32_t>(stamp) == static_cast<std::uint32_t>(sequence) &&
        static_cast<std::uint32_t>(now) - static_cast<std::uint32_t>(stamp >> 32) <= 125;
}

inline std::optional<float> OpeningLevel(std::uint64_t stamp, std::uint64_t bands,
    std::uint32_t host, std::uint64_t now, float top, float bottom) noexcept
{
    if (!host || !bands || static_cast<std::uint32_t>(stamp) != host ||
        static_cast<std::uint32_t>(now) - static_cast<std::uint32_t>(stamp >> 32) > 320 ||
        !(top < bottom && top < 1.f && bottom > 0.f)) return {};
    float weight = 0, total = 0;
    for (int i = 0; i < 8; ++i)
    {
        const float start = top*8 > i ? top*8 : float(i);
        const float end = bottom*8 < i+1 ? bottom*8 : float(i+1);
        if (end <= start) continue;
        weight += end-start;
        total += (end-start) * ((bands >> (i*8)) & 255);
    }
    if (weight <= 0) return {};
    return total / (255*weight);
}

class TextTone
{
    std::optional<bool> light;
    std::optional<std::uint64_t> crossing;
    std::uint64_t openingUntil = 0;
    int preference = 0;

public:
    static std::optional<bool> SharedInk(int preferred, int taskbarTone) noexcept
    {
        const auto tone = preferred ? preferred : taskbarTone;
        if (tone == 1 || tone == 2) return tone == 1;
        return {};
    }

    std::optional<bool> Update(int preferred, std::optional<float> brightness, std::uint64_t now, bool moved,
        std::optional<bool> openingInk = {}, bool holdInherited = false)
    {
        if (preferred != preference)
        {
            *this = {};
            preference = preferred;
        }
        if (preferred) return preferred == 1;
        if (holdInherited && openingInk)
        {
            // Use the inherited tone as the contrast baseline. Once a live
            // sample is available, the normal crossing hysteresis applies.
            light = openingInk;
            crossing.reset();
            return light;
        }
        if (!light && brightness)
        {
            light = openingInk && !InkNeedsCorrection(*openingInk, *brightness) ? *openingInk : InitialLightInk(*brightness);
            openingUntil = now + 320;
        }
        if (!light || !brightness || moved || InOpening(now) || !InkNeedsCorrection(*light, *brightness))
            crossing.reset();
        else if (!crossing) crossing = now;
        else if (now - *crossing >= 110)
        {
            light = !*light;
            crossing.reset();
        }
        return light ? light : openingInk;
    }

    bool InOpening(std::uint64_t now) const noexcept { return now < openingUntil; }
};
}
