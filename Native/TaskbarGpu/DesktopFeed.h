#pragma once
#include "OutputRoute.h"
#include <atomic>
#include <cstdint>
#include <string>

namespace desktop_feed {
// Only the controller writes. Each child opens the NT handles for reading
// using the random per-output capability provided by its parent.
struct State {
    std::atomic<UINT64> current{}, heartbeat{};
    std::atomic<UINT64> timestamp[2]{};
    std::atomic<HRESULT> failure{};
    RECT screen{};
    UINT64 monitor{};
    LUID adapter{};
    DXGI_MODE_ROTATION rotation{};
};
static_assert(std::atomic<UINT64>::is_always_lock_free && std::atomic<HRESULT>::is_always_lock_free);
inline std::wstring base(const wchar_t* id) {
    return std::wstring(L"Local\\DesktopGlass.Frame.") + id;
}
struct File {
    HANDLE handle{};
    State* data{};
    ~File(){if(data)UnmapViewOfFile(data);if(handle)CloseHandle(handle);}
};
}
