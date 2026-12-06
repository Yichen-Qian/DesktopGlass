#pragma once

#include <cstdint>
#include <optional>

namespace popup_glass {

class TextTone
{
    std::optional<bool> light;
    std::optional<std::uint64_t> crossing;
    std::uint64_t openingUntil = 0;
    int preference = 0;

public:
    std::optional<bool> Update(int preferred, std::optional<float> brightness, std::uint64_t now, bool moved)
    {
        if (preferred != preference)
        {
            *this = {};
            preference = preferred;
        }
        if (preferred) return preferred == 1;
        if (!light && brightness)
        {
            light = *brightness < .50f;
            openingUntil = now + 320;
        }
        if (!light || !brightness || moved || InOpening(now) || (*light ? *brightness < .56f : *brightness > .45f))
            crossing.reset();
        else if (!crossing) crossing = now;
        else if (now - *crossing >= 110)
        {
            light = !*light;
            crossing.reset();
        }
        return light;
    }

    bool InOpening(std::uint64_t now) const noexcept { return now < openingUntil; }
};
}
