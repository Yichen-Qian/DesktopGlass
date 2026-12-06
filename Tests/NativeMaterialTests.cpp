#include "GlassOptics.h"
#include "PopupTextTone.h"
#include "ShellHost.h"
#include <array>
#include <cstring>
#include <iostream>

int main()
{
    constexpr auto side = material_protocol::MinFrameDimension;
    constexpr auto bytes = material_protocol::FrameHeaderBytes + 4 * side * side;
    std::array<unsigned char, bytes> pixels{};
    int header[]{-30, 45, side, side};
    std::memcpy(pixels.data(), header, sizeof(header));
    pixels.back() = 0xaf;

    glass_optics::Backdrop backdrop;
    RECT expected{-30, 45, -30 + side, 45 + side};
    if (!backdrop.Read(pixels.data(), pixels.size()) || !EqualRect(&expected, &backdrop.bounds) ||
        backdrop.pixels.back() != 0xaf || backdrop.Read(pixels.data(), pixels.size() - 1))
        return 1;
    header[2] = material_protocol::MaxFrameDimension + 1;
    std::memcpy(pixels.data(), header, sizeof(header));
    if (backdrop.Read(pixels.data(), pixels.size()) || !EqualRect(&expected, &backdrop.bounds))
        return 2;

    popup_glass::TextTone tone;
    if (tone.Update(0, {}, 0, false) || tone.Update(0, .18f, 10, false) != true ||
        tone.Update(0, .87f, 26, true) != true || tone.Update(0, .87f, 250, false) != true)
        return 3;
    if (tone.Update(0, .76f, 400, false) != true || tone.Update(0, {}, 520, false) != true ||
        tone.Update(0, .76f, 530, false) != true || tone.Update(0, .76f, 640, false) != false)
        return 4;
    if (tone.Update(1, {}, 650, false) != true || tone.Update(2, {}, 670, false) != false ||
        tone.Update(0, {}, 680, false) || tone.Update(0, .80f, 690, false) != false)
        return 5;
    tone = {};
    if (tone.Update(0, .13f, 700, false) != true) return 6;
    if (shell_host::InitialPollIntervalMs(shell_host::Mode::System, false) != 180 ||
        shell_host::InitialPollIntervalMs(shell_host::Mode::System, true) != 34 ||
        shell_host::InitialPollIntervalMs(shell_host::Mode::ClearLight, false) != 34) return 7;

    std::cout << "Native backdrop payload layout, bounds and rejection: OK\n";
    std::cout << "Popup text opening hold, missed samples, hysteresis and explicit tones: OK\n";
    std::cout << "Popup first-pass polling cadence: OK\n";
}
