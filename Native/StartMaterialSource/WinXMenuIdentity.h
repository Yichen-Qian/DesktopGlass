#pragma once
#include <string_view>

namespace popup_glass {
enum WinXPart : unsigned { powerBranch=1, deviceManager=2, diskManagement=4, taskManager=8 };

constexpr unsigned WinXLabel(std::wstring_view text, bool branch) noexcept
{
    if (branch)
        return text == L"Shut down or sign out" || text == L"\u5173\u673a\u6216\u6ce8\u9500" ||
            text == L"\u95dc\u6a5f\u6216\u767b\u51fa" ? powerBranch : 0u;
    if (text == L"Device Manager" || text == L"\u8bbe\u5907\u7ba1\u7406\u5668" || text == L"\u88dd\u7f6e\u7ba1\u7406\u54e1") return deviceManager;
    if (text == L"Disk Management" || text == L"\u78c1\u76d8\u7ba1\u7406" || text == L"\u78c1\u789f\u7ba1\u7406") return diskManagement;
    if (text == L"Task Manager" || text == L"\u4efb\u52a1\u7ba1\u7406\u5668" || text == L"\u5de5\u4f5c\u7ba1\u7406\u54e1") return taskManager;
    return 0;
}

constexpr bool ConfirmedWinX(unsigned parts, unsigned entries) noexcept
{
    // Window class, position and menu size cannot establish ownership by themselves.
    // Custom layouts may omit a utility. Require the actual power branch
    // and two different management commands in the Explorer presenter.
    const auto tools = parts & (deviceManager | diskManagement | taskManager);
    return entries >= 3 && (parts & powerBranch) && (tools & (tools - 1));
}
}