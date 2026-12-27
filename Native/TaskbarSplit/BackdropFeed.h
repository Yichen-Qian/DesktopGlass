#pragma once
#include <windows.h>
#include <thread>
#include <optional>
#include <stop_token>
// Diagnostic only. The source can remain alive across several bindings.
// Measure the current uninterrupted wait, never time since worker creation.
class BackdropBindingWatch {
    std::optional<ULONGLONG> waitingSince;
    bool attached=false, previouslyAttached=false, reported=false;
public:
    const char* Observe(ULONGLONG now, bool bound) noexcept {
        if (bound) {
            if (attached) return nullptr;
            waitingSince.reset();
            reported=false;
            previouslyAttached=attached=true;
            return "window_bound";
        }
        if (!waitingSince) waitingSince=now;
        if (attached) {
            attached=false;
            return "window_unbound";
        }
        if (reported || now-*waitingSince<=1500) return nullptr;
        reported=true;
        return previouslyAttached ? "host_rebind_timeout" : "host_not_bound";
    }
};

struct IDXGIAdapter;
class BackdropFeed {
    std::jthread producer;
public:
    void Start(HWND host,DWORD pid,RECT area,IDXGIAdapter* adapter) noexcept;
};
