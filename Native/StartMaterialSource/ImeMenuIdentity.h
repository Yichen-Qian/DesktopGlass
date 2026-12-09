#pragma once
#include <string_view>
namespace popup_glass
{
constexpr unsigned ImeSubmenuLabel(std::wstring_view text) noexcept
{
    const auto prefix = [&](std::wstring_view name) {
        if (!text.starts_with(name)) return false;
        const auto tail = text.substr(name.size());
        return tail.empty() || (tail.size() >= 3 &&
            ((tail.front() == L'(' && tail.back() == L')') ||
             (tail.front() == L'\uff08' && tail.back() == L'\uff09')));
    };
    if (prefix(L"\u5168\u534a\u89d2")) return 1;
    if (prefix(L"\u5b57\u7b26\u96c6")) return 2;
    return 0;
}
constexpr bool ConfirmedImeMenu(unsigned labels, bool hasToggle, bool taskbarSettings) noexcept
{
    return labels == 3 && hasToggle && !taskbarSettings;
}
}