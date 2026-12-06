#pragma once

#include "StartGlint.h"
#include <string_view>
#include <utility>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Media.h>

namespace start_xaml {
namespace xaml = winrt::Windows::UI::Xaml;

template <typename Predicate>
xaml::FrameworkElement FindAncestor(xaml::DependencyObject element, Predicate matches)
{
    for (int depth = 0; element && depth < 32; ++depth)
    {
        const auto control = element.try_as<xaml::FrameworkElement>();
        if (control && matches(control)) return control;
        element = xaml::Media::VisualTreeHelper::GetParent(element);
    }
    return nullptr;
}

bool IsNavigationGlyph(xaml::FrameworkElement const& element);
bool InSearchField(xaml::FrameworkElement const& element);
bool IsExpandedFolder(xaml::FrameworkElement const& control);
bool IsExpandedPlate(xaml::Controls::Border const& border);
bool StartActionName(std::wstring_view name);
bool InStartAction(xaml::FrameworkElement const& element);
xaml::Controls::Button AppGroupHeading(xaml::FrameworkElement const& part);
bool InAlphabetIndex(xaml::FrameworkElement const& part);
std::pair<xaml::FrameworkElement, glass_optics::GlintShape> SelectionTarget(xaml::FrameworkElement const& part);
}
