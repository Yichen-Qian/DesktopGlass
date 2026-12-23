#pragma once
#include <atomic>
#include <cstdint>

// The managed controller packs appearance into one aligned, x64 atomic word.
struct PanelAppearance
{
    unsigned opacity, blur, refraction;
    std::uint32_t tint;
    unsigned topMargin;

    static constexpr PanelAppearance Decode(std::uint64_t word) noexcept
    {
        return {unsigned(word >> 12) & 127, unsigned(word) & 31,
            unsigned(word >> 5) & 127, static_cast<std::uint32_t>(word >> 32), unsigned(word >> 19) & 63};
    }

    constexpr bool Valid() const noexcept { return opacity <= 100 && blur <= 30 && refraction <= 100 && (!topMargin || (topMargin >= 3 && topMargin <= 40)); }
};

class PanelAppearanceReader
{
    HANDLE map{};
    std::uint64_t* word{};
public:
    explicit PanelAppearanceReader(const wchar_t* token)
    {
        wchar_t name[96]{};
        swprintf_s(name, L"Local\\DesktopGlass.Split.%s.Appearance", token);
        map = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
        if (map) word = static_cast<std::uint64_t*>(MapViewOfFile(map, FILE_MAP_READ, 0, 0, sizeof(*word)));
    }
    ~PanelAppearanceReader()
    {
        if (word) UnmapViewOfFile(word);
        if (map) CloseHandle(map);
    }
    PanelAppearanceReader(const PanelAppearanceReader&) = delete;
    PanelAppearanceReader& operator=(const PanelAppearanceReader&) = delete;
    bool Ready() const noexcept { return word != nullptr; }
    std::uint64_t Word() const noexcept
    {
        static_assert(std::atomic_ref<std::uint64_t>::is_always_lock_free);
        return std::atomic_ref(*word).load(std::memory_order_acquire);
    }
};

inline bool panelAppearanceSelfTest()
{
    constexpr auto value = PanelAppearance::Decode(0xff1234560006429eull);
    constexpr auto blank = PanelAppearance::Decode(0ull);
    constexpr auto broken = PanelAppearance::Decode(31);
    constexpr auto paired = PanelAppearance::Decode(0xff123456006e429eull);
    return paired.Valid() && paired.topMargin == 13 && paired.tint == value.tint &&
        PanelAppearance::Decode(3ull << 19).Valid() && !PanelAppearance::Decode(2ull << 19).Valid() && value.Valid() && value.opacity == 100 && value.blur == 30 &&
        value.refraction == 20 && value.tint == 0xff123456 &&
        blank.Valid() && blank.opacity == 0 && blank.blur == 0 && blank.refraction == 0 && !broken.Valid();
}
