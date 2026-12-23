#pragma once
#include <windows.h>
#include <cstdint>
#include <utility>
#include <initializer_list>
#include <cwchar>

namespace sub_rim {
inline constexpr auto planeKey=L"DesktopGlass.SubRim.LocalSurface";
enum class Role : unsigned { Pinyin, Ime, ImeChild, Overflow, Folder, Menu, Jump, Inset };
struct Keys { wchar_t const* bounds; wchar_t const* armed; wchar_t const* ready; wchar_t const* owner; };
#define SUB_RIM_KEYS(name) { L"DesktopGlass.SubRim." name L".Bounds", L"DesktopGlass.SubRim." name L".Armed", \
    L"DesktopGlass.SubRim." name L".Ready", L"DesktopGlass.SubRim." name L".Owner" }
inline constexpr Keys keys[]{ SUB_RIM_KEYS(L"Pinyin"), SUB_RIM_KEYS(L"Ime"), SUB_RIM_KEYS(L"ImeChild"),
    SUB_RIM_KEYS(L"Overflow"), SUB_RIM_KEYS(L"Folder"), SUB_RIM_KEYS(L"Menu"), SUB_RIM_KEYS(L"Jump"), SUB_RIM_KEYS(L"Inset") };
#undef SUB_RIM_KEYS
// Single atomic property. Reject coordinates outside the wire range before narrowing.
constexpr LONG Edge(std::uint64_t word, unsigned shift) noexcept {
    return LONG(((word >> shift) & 0xffffu) ^ 0x8000u) - 32768;
}
constexpr RECT Unpack(std::uint64_t word) noexcept {
    return {Edge(word,0),Edge(word,16),Edge(word,32),Edge(word,48)};
}
constexpr std::uint64_t Pack(RECT const& r) noexcept {
    if(r.left < -32768 || r.top < -32768 || r.right > 32767 || r.bottom > 32767 ||
       r.right <= r.left || r.bottom <= r.top) return 0;
    const auto bits=[](LONG n){return std::uint64_t(n)&0xffffu;};
    return bits(r.left) | (bits(r.top)<<16) | (bits(r.right)<<32) | (bits(r.bottom)<<48);
}
static_assert(Unpack(Pack({-3840,-2160,-20,600})).left==-3840);
static_assert(!Pack({-32769,1,1,2}));
static_assert(Pack({1,2,3,4}) == 0x0004000300020001ULL);
static_assert(Pack({4,2,3,4}) == 0);

// Two independent panels (media/control center or notifications/calendar)
// may be hosted by one HWND. Submenus and inset tiles retain their own slots.
struct PanelSlot { const wchar_t* bounds; const wchar_t* surface; };
inline constexpr PanelSlot panels[]{
    {L"DesktopGlass.MainRim.0.Bounds",L"DesktopGlass.MainRim.0.Surface"},
    {L"DesktopGlass.MainRim.1.Bounds",L"DesktopGlass.MainRim.1.Surface"}
};
constexpr bool Fits(std::uint64_t word, RECT r) noexcept {
    if(!word || !Pack(r))return false;
    // Independent UIA and XAML rounding can differ by a physical pixel.
    const auto sameEdge=[](LONG x,LONG y){return x-y>=-1 && x-y<=1;};
    const auto a=Unpack(word);
    return sameEdge(a.left,r.left) && sameEdge(a.top,r.top) && sameEdge(a.right,r.right) && sameEdge(a.bottom,r.bottom);
}
static_assert(Fits(Pack({3000,1500,3700,2000}),{3000,1500,3701,2001}));
static_assert(!Fits(Pack({3000,1500,3700,2000}),{3000,1000,3700,1498}));
static_assert(Fits(Pack({-200,-50,-30,100}),{-200,-51,-30,100}));
static_assert(!Fits(0,{0,0,1,1}));
inline const wchar_t* PanelKey(HWND w,RECT r) noexcept {
    for(const auto& slot:panels)
        if(Fits(reinterpret_cast<std::uint64_t>(GetPropW(w,slot.bounds)),r))return slot.surface;
    return nullptr;
}

// Never attach a parent surface to the child HWND that covers its centre.
inline HWND PanelWindow(RECT r) noexcept {
    const POINT mid{r.left+(r.right-r.left)/2,r.top+(r.bottom-r.top)/2};
    const auto center=GetAncestor(WindowFromPoint(mid),GA_ROOT);
    const auto local=[](HWND w,const wchar_t* expected){
        DWORD owner{};
        wchar_t type[64]{};
        return w && GetWindowThreadProcessId(w,&owner) && owner==GetCurrentProcessId() &&
            IsWindowVisible(w) && GetClassNameW(w,type,64) && !wcscmp(type,expected);
    };
    constexpr auto core=L"Windows.UI.Core.CoreWindow";
    if(local(center,core))return center;
    if(!local(center,L"Xaml_WindowedPopupClass") ||
       !GetPropW(center,keys[static_cast<unsigned>(Role::Menu)].bounds))return nullptr;
    for(int i:{1,3})for(int j:{1,3}){
        POINT p{r.left+i*(r.right-r.left)/4,r.top+j*(r.bottom-r.top)/4};
        const auto w=GetAncestor(WindowFromPoint(p),GA_ROOT);
        RECT host{};
        if(local(w,core) && GetWindowThreadProcessId(w,nullptr)==GetCurrentThreadId() &&
           GetWindowRect(w,&host) && r.left>=host.left-1 && r.top>=host.top-1 &&
           r.right<=host.right+1 && r.bottom<=host.bottom+1)return w;
    }
    return nullptr;
}

inline constexpr auto insetKey=L"DesktopGlass.SubRim.Inset.Surface";
inline constexpr auto insetCount=L"DesktopGlass.SubRim.Inset.Count";
inline constexpr auto insetRadius=L"DesktopGlass.SubRim.Inset.Radius";
inline constexpr unsigned maxBoxes=32;
inline RECT GetBox(HWND w,unsigned i) noexcept {
    wchar_t key[64]{};
    swprintf_s(key,L"DesktopGlass.SubRim.Inset.%u",i);
    const auto v=reinterpret_cast<std::uint64_t>(GetPropW(w,key));
    return Unpack(v);
}

inline bool Armed(HWND relay, Role role) noexcept
{
    return relay && GetPropW(relay,keys[static_cast<unsigned>(role)].armed);
}

// Visibility stays with the native component; the controller may only
// release a frame when the native HWND and exact optical bounds still match.
struct Binding {
    HWND hwnd{};
    Role role{};
    std::uint64_t stamp{};
    Binding() = default;
    Binding(Binding const&) = delete;
    Binding& operator=(Binding const&) = delete;
    Binding(Binding&& o) noexcept : hwnd(std::exchange(o.hwnd,nullptr)), role(o.role), stamp(std::exchange(o.stamp,0)) {}
    Binding& operator=(Binding&& o) noexcept {
        if(this!=&o){ Clear(); hwnd=std::exchange(o.hwnd,nullptr); role=o.role; stamp=std::exchange(o.stamp,0); }
        return *this;
    }
    ~Binding(){ Clear(); }
    void Clear() noexcept {
        auto const& k=keys[static_cast<unsigned>(role)];
        if (hwnd && stamp && GetPropW(hwnd,k.bounds)==reinterpret_cast<HANDLE>(stamp))
            RemovePropW(hwnd,k.bounds);
        hwnd=nullptr; stamp=0;
    }
    bool Update(HWND relay,HWND window,RECT const& r, Role slot) noexcept {
        auto const& k=keys[static_cast<unsigned>(slot)];
        const auto next = window && Armed(relay,slot) ? Pack(r) : 0;
        if(!next){Clear();return false;}
        if(hwnd!=window||role!=slot||stamp!=next){
            Clear();
            if(!SetPropW(window,k.bounds,reinterpret_cast<HANDLE>(next))) return false;
            hwnd=window; role=slot; stamp=next;
        }
        return GetPropW(relay,k.owner)==reinterpret_cast<HANDLE>(window) &&
            GetPropW(relay,k.ready)==reinterpret_cast<HANDLE>(stamp);
    }
};
}
