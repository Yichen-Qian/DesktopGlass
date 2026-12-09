#pragma once

#include <cstdint>
#include <optional>

namespace popup_glass {

constexpr bool InitialLightInk(float brightness) noexcept { return brightness < .50f; }

constexpr bool InkNeedsCorrection(bool lightInk, float brightness) noexcept
{
    return lightInk ? brightness >= .56f : brightness <= .45f;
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
