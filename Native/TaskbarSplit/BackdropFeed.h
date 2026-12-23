#pragma once
#include <windows.h>
#include <thread>
#include <stop_token>
struct IDXGIAdapter;
class BackdropFeed {
    std::jthread producer;
public:
    void Start(HWND host,DWORD pid,RECT area,IDXGIAdapter* adapter) noexcept;
};
