#include "GlassOptics.h"
#include "PopupTransition.h"
namespace {
using namespace popup_glass;
static_assert(MovingPlate(L"ControlCenterRegion") && MovingPlate(L"CalendarCenterGrid") &&
              MovingPlate(L"NotificationCenterGrid") && !MovingPlate(L"JumpListRestyledAcrylic") &&
              !MovingPlate(L"AppBorder") && !MovingPlate(L"MediaTransportControlsRegion"));
static_assert(StartAppMenu(StartAppCommand(L"Unpin from Start") | StartAppCommand(L"Uninstall")));
static_assert(StartAppMenu(StartAppCommand(L"\u56fa\u5b9a\u5230\u4efb\u52a1\u680f") |
                           StartAppCommand(L"\u5378\u8f7d")));
static_assert(!StartAppMenu(StartAppCommand(L"Restart") | StartAppCommand(L"Shut down")));
static_assert(!StartAppMenu(StartAppCommand(L"Uninstall")));
static_assert(!StartAppMenu(StartAppCommand(L"Pin to taskbar") | StartAppCommand(L"Pin to taskbar")));
static_assert(PowerLayerOpacity(30,30,true,0,0) == .5f);
static_assert(PowerLayerOpacity(30,30,false,0,0) == 1.f);
static_assert(PowerLayerOpacity(0,30,true,0,0) == 1.f);
static_assert(PowerLayerOpacity(30,0,true,0,0) == 1.f);
static_assert(PowerLayerOpacity(30,30,true,0xff223344,0) == 1.f);
static_assert(PowerLayerOpacity(30,30,true,0,10) == 1.f);
constexpr bool JumpHandoff()
{
    JumpVisibility gate;
    if (!gate.CanResume(Placement::Visible)) return false;
    gate.suspended = true;
    for (int i=0; i<60; ++i)
        if (gate.CanResume(Placement::Missing) || gate.CanResume(Placement::OccludedByInput)) return false;
    return gate.CanResume(Placement::Visible) && !gate.suspended;
}
static_assert(JumpHandoff());
}
#include "WinXMenuIdentity.h"
static_assert(popup_glass::ConfirmedWinX(15, 16));
static_assert(!popup_glass::ConfirmedWinX(15, 2));
static_assert(popup_glass::ConfirmedWinX(7, 8));
static_assert(popup_glass::ConfirmedWinX(11, 45));
static_assert(!popup_glass::ConfirmedWinX(9, 16));
static_assert(!popup_glass::ConfirmedWinX(14, 16));
static_assert(!popup_glass::ConfirmedWinX(1, 16));
static_assert(popup_glass::WinXLabel(L"Shut down or sign out",true)==1);
static_assert(popup_glass::WinXLabel(L"Shut down or sign out",false)==0);
static_assert(popup_glass::WinXLabel(L"\u8bbe\u5907\u7ba1\u7406\u5668",false)==2);
#include "PopupTextTone.h"
#include "ImeMenuIdentity.h"
#include "PopupPlacement.h"
#include "SwitcherPlateIdentity.h"
static_assert(popup_glass::KeepImeDuringClose(100));
static_assert(!popup_glass::KeepImeDuringClose(180));
using popup_glass::IsConfirmedPickerOpeningAcrylic;
using popup_glass::PickerOpeningGuardPending;
static_assert(IsConfirmedPickerOpeningAcrylic(true, 0xfff3f3f3));
static_assert(!IsConfirmedPickerOpeningAcrylic(false, 0xfff3f3f3));
static_assert(!IsConfirmedPickerOpeningAcrylic(true, 0xff202020));
static_assert(PickerOpeningGuardPending(0, 100, 260));
static_assert(PickerOpeningGuardPending(2, 259, 260));
static_assert(!PickerOpeningGuardPending(3, 100, 260));
static_assert(!PickerOpeningGuardPending(0, 260, 260));
using popup_glass::PickerTreeRetryPending;
static_assert(PickerTreeRetryPending(true, false, false, 0, 10, 11));
static_assert(PickerTreeRetryPending(true, false, false, 47, 10, 11));
static_assert(!PickerTreeRetryPending(true, false, false, 48, 10, 11));
static_assert(!PickerTreeRetryPending(true, false, false, 1, 11, 11));
static_assert(!PickerTreeRetryPending(false, false, false, 0, 10, 11));
static_assert(!PickerTreeRetryPending(true, true, false, 0, 10, 11));
static_assert(!PickerTreeRetryPending(true, false, true, 0, 10, 11));
using popup_glass::KeepSwitcherGlassWhileClosing;
using popup_glass::ConfirmedSwitcherNativeStroke;
static_assert(KeepSwitcherGlassWhileClosing(true, 0));
static_assert(KeepSwitcherGlassWhileClosing(true, 239));
static_assert(!KeepSwitcherGlassWhileClosing(true, 240));
static_assert(!KeepSwitcherGlassWhileClosing(false, 0));
static_assert(ConfirmedSwitcherNativeStroke(0x66757575, 8, 8, 8, 8, 1, 1, 1, 1));
static_assert(!ConfirmedSwitcherNativeStroke(0x66757575, 16, 16, 16, 16, 1, 1, 1, 1));
static_assert(!ConfirmedSwitcherNativeStroke(0xff0078d4, 8, 8, 8, 8, 1, 1, 1, 1));
using popup_glass::SwitcherListRow;
static_assert(SwitcherListRow(true, 340, 48, 358, 155));
static_assert(!SwitcherListRow(false, 340, 48, 358, 155));
static_assert(!SwitcherListRow(true, 20, 48, 358, 155));
static_assert(!SwitcherListRow(true, 340, 155, 358, 155));
using popup_glass::SwitcherListBacking;
static_assert(SwitcherListBacking(L"OverlayPanel", 0x40ffffff, 358, 155, 360, 205));
static_assert(!SwitcherListBacking(L"OverlayPanel", 0xff000000, 358, 155, 360, 205));
static_assert(!SwitcherListBacking(L"", 0x40ffffff, 358, 155, 360, 205));
static_assert(!SwitcherListBacking(L"OverlayPanel", 0x40ffffff, 358, 48, 360, 205));
static_assert(!SwitcherListBacking(L"OverlayPanel", 0x40ffffff, 358, 205, 360, 205));
using popup_glass::SwitcherUnarrangedListBacking;
static_assert(SwitcherUnarrangedListBacking(L"OverlayPanel", 0x40ffffff, true, 0, 0, 0, 0));
static_assert(SwitcherUnarrangedListBacking(L"OverlayPanel", 0x40ffffff, true, 358, 0, 360, 205));
static_assert(!SwitcherUnarrangedListBacking(L"OverlayPanel", 0x40ffffff, false, 0, 0, 0, 0));
static_assert(!SwitcherUnarrangedListBacking(L"Other", 0x40ffffff, true, 0, 0, 0, 0));
static_assert(!SwitcherUnarrangedListBacking(L"OverlayPanel", 0xfff3f3f3, true, 0, 0, 0, 0));
static_assert(!SwitcherUnarrangedListBacking(L"OverlayPanel", 0x40ffffff, true, 0, 48, 360, 205));
static_assert(!SwitcherUnarrangedListBacking(L"OverlayPanel", 0x40ffffff, true, 20, 0, 360, 205));
static_assert(!SwitcherUnarrangedListBacking(L"OverlayPanel", 0x40ffffff, true, -1, 0, 360, 205));
static_assert(!SwitcherUnarrangedListBacking(L"OverlayPanel", 0x40ffffff, true, 358, 155, 360, 205));
using popup_glass::SwitcherPlateCandidate;
using popup_glass::SwitcherPlateFits;
static_assert(SwitcherPlateCandidate(L"", true, 360, 205, 384, 229));
static_assert(!SwitcherPlateCandidate(L"OverlayPanel", true, 358, 155, 384, 229));
static_assert(!SwitcherPlateCandidate(L"", false, 360, 205, 384, 229));
static_assert(!SwitcherPlateCandidate(L"", true, 360, 205, 1920, 1080));
static_assert(!SwitcherPlateCandidate(L"", true, 0, 0, 384, 229));
static_assert(SwitcherPlateFits(15, 15, 450, 256.25, 480, 286));
static_assert(!SwitcherPlateFits(15, 32, 450, 256.25, 480, 286));
static_assert(!SwitcherPlateFits(-150, 15, 450, 256.25, 480, 286));
using popup_glass::ResolvePopupHit;
using popup_glass::Placement;
static_assert(ResolvePopupHit(true, false, false, true, false) == Placement::OccludedByInput);
static_assert(ResolvePopupHit(true, false, true, false, true) == Placement::OccludedByInput);
static_assert(ResolvePopupHit(true, false, true, false, false) == Placement::Visible);
static_assert(ResolvePopupHit(true, false, false, false, false) == Placement::Missing);
static_assert(ResolvePopupHit(false, true, true, true, false) == Placement::Visible);
static_assert(ResolvePopupHit(false, true, false, true, false) == Placement::OccludedByInput);
static_assert(ResolvePopupHit(false, false, false, true, true) == Placement::Missing);
static_assert(popup_glass::ImeSubmenuLabel(L"\u5168\u534a\u89d2(\u534a\u89d2)") == 1);
static_assert(popup_glass::ImeSubmenuLabel(L"\u5b57\u7b26\u96c6\uff08\u7b80\u4f53\uff09") == 2);
static_assert(popup_glass::ImeSubmenuLabel(L"\u5b57\u7b26\u96c6Settings") == 0);
static_assert(!popup_glass::ConfirmedImeMenu(1, true, false));
static_assert(!popup_glass::ConfirmedImeMenu(3, false, false));
static_assert(!popup_glass::ConfirmedImeMenu(3, true, true));
static_assert(popup_glass::ConfirmedImeMenu(3, true, false));
#include "ShellHost.h"
static_assert(!shell_host::SearchPageEnabled(shell_host::Mode::System));
static_assert(shell_host::SearchPageEnabled(shell_host::Mode::ClearLight));
static_assert(!shell_host::SearchPageEnabled(shell_host::Mode::Acrylic));
static_assert(shell_host::SearchPageEnabled(shell_host::Mode::Lens));
static_assert(shell_host::SearchPageEnabled(shell_host::Mode::Highlight));
static_assert(shell_host::SearchPageEnabled(shell_host::Mode::Tracking));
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
    static_assert(material_protocol::FitsFrame(4400,1100) && !material_protocol::FitsFrame(4400,1101));
    static_assert(!material_protocol::FitsFrame(INT_MAX,INT_MAX) && !material_protocol::FitsFrame(31,60));
    for (auto w : {2400,400}) {
        const int h = 2400*400/w;
        std::vector<unsigned char> strip(sizeof(header)+4*w*h);
        int spec[]{-2600,-2400,w,h};
        std::memcpy(strip.data(),spec,sizeof(spec));
        glass_optics::Backdrop copy;
        if (!copy.Read(strip.data(),strip.size()) || copy.bounds.right!=-2600+w ||
            copy.bounds.bottom!=-2400+h || copy.Read(strip.data(),strip.size()-1)) return 1;
    }
    header[2] = material_protocol::MaxFrameDimension + 1;
    std::memcpy(pixels.data(), header, sizeof(header));
    if (backdrop.Read(pixels.data(), pixels.size()) || !EqualRect(&expected, &backdrop.bounds))
        return 2;

    if (popup_glass::TextTone::SharedInk(0, 2) != false ||
        popup_glass::TextTone::SharedInk(0, 1) != true ||
        popup_glass::TextTone::SharedInk(0, 0) ||
        popup_glass::TextTone::SharedInk(1, 2) != true ||
        popup_glass::TextTone::SharedInk(2, 1) != false) return 8;
    static_assert(popup_glass::CurrentInkFrame((100ULL<<32)|2,2,225));
    static_assert(!popup_glass::CurrentInkFrame((100ULL<<32)|2,2,226));
    static_assert(!popup_glass::CurrentInkFrame((100ULL<<32)|2,4,200));
    static_assert(!popup_glass::CurrentInkFrame(0,0,20));
    static_assert(popup_glass::CurrentInkFrame((0xfffffff0ULL<<32)|2,2,0x100000010ULL));
    constexpr auto fgStamp = (100ULL<<32)|7, bands = 0xfefefefe20202020ULL;
    if (popup_glass::OpeningLevel(fgStamp,bands,7,421,0,1) ||
        popup_glass::OpeningLevel(fgStamp,bands,8,200,0,1) ||
        popup_glass::OpeningLevel(fgStamp,bands,7,200,1,1) ||
        popup_glass::OpeningLevel(fgStamp,bands,7,200,0,.5f).value_or(1) > .13f ||
        popup_glass::OpeningLevel(fgStamp,bands,7,200,.5f,1).value_or(0) < .99f) return 81;
    popup_glass::TextTone fromDarkTaskbar;
    if (fromDarkTaskbar.Update(0, {}, 10, false, false) != false ||
        fromDarkTaskbar.Update(0, .48f, 20, false, false) != false) return 9;
    popup_glass::TextTone fromLightTaskbar;
    if (fromLightTaskbar.Update(0, {}, 10, false, true) != true ||
        fromLightTaskbar.Update(0, .53f, 20, false, true) != true) return 10;
    popup_glass::TextTone darkNeedsCorrection, lightNeedsCorrection;
    if (darkNeedsCorrection.Update(0, .14f, 20, false, false) != true ||
        lightNeedsCorrection.Update(0, .86f, 20, false, true) != false) return 11;
    popup_glass::TextTone explicitPopupTone;
    if (explicitPopupTone.Update(1, .86f, 20, false, false) != true ||
        explicitPopupTone.Update(2, .14f, 30, false, true) != false) return 12;

    popup_glass::TextTone heldDarkInk, heldLightInk, noInheritedInk, forcedInk;
    if (heldDarkInk.Update(0, 0.f, 10, false, false, true) != false ||
        heldDarkInk.Update(0, {}, 20, false, false, true) != false ||
        heldDarkInk.Update(0, 0.f, 40, false, false) != false ||
        heldDarkInk.Update(0, .75f, 150, false, false) != false ||
        heldDarkInk.Update(0, .15f, 200, false, false) != false ||
        heldDarkInk.Update(0, .15f, 310, false, false) != true ||
        heldLightInk.Update(0, .95f, 10, false, true, true) != true ||
        heldLightInk.Update(0, .95f, 40, false, true) != true ||
        heldLightInk.Update(0, .95f, 150, false, true) != false ||
        noInheritedInk.Update(0, .90f, 10, false, {}, true) != false ||
        forcedInk.Update(1, .90f, 10, false, false, true) != true) return 13;
    std::cout << "Jump List inherited ink survives opening and transient samples: OK\n";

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
