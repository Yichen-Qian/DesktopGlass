#include <windows.h>
#undef GetCurrentTime
#include "StartXamlTree.h"
#include <winrt/Windows.UI.Xaml.Controls.Primitives.h>

namespace start_xaml {
bool IsNavigationGlyph(xaml::FrameworkElement const& element)
{
    if (element.Name() == L"WindowsUpdatePendingReminder" || element.Name() == L"IconOverlay") return false;
    auto parent = xaml::Media::VisualTreeHelper::GetParent(element);
    for (int level = 0; parent && level < 14; ++level)
    {
        if (auto control = parent.try_as<xaml::FrameworkElement>())
        {
            const auto name = control.Name();
            if (name == L"NavigationPanePlacesListView" || name == L"PowerButton") return true;
        }
        parent = xaml::Media::VisualTreeHelper::GetParent(parent);
    }
    return false;
}

bool InSearchField(xaml::FrameworkElement const& element)
{
    xaml::DependencyObject parent = element;
    for (int level = 0; parent && level < 9; ++level)
    {
        if (auto control = parent.try_as<xaml::FrameworkElement>())
        {
            const auto name = control.Name();
            if (name == L"SearchBoxToggleButton" || name == L"StartMenuSearchBox" || name == L"SearchTextBox" ||
                name == L"SearchBoxControl" || std::wstring_view(winrt::get_class_name(control)).ends_with(L".SearchBoxToggleButton"))
                return true;
        }
        parent = xaml::Media::VisualTreeHelper::GetParent(parent);
    }
    return false;
}

bool IsExpandedFolder(xaml::FrameworkElement const& control)
{
    const auto className = winrt::get_class_name(control);
    return std::wstring_view(className).ends_with(L".ExpandedFolderList") || control.Name() == L"StartFolderModal";
}

bool IsExpandedPlate(xaml::Controls::Border const& border)
{
    using xaml::Media::VisualTreeHelper;
    const auto parent = VisualTreeHelper::GetParent(border).try_as<xaml::FrameworkElement>();
    const auto folder = parent && parent.Name() == L"Root" ? VisualTreeHelper::GetParent(parent).try_as<xaml::FrameworkElement>() : parent;
    return folder && IsExpandedFolder(folder) && !border.Child() &&
        (border.Name().empty() || border.Name() == L"FolderBackground");
}

xaml::FrameworkElement AllAppsRow(xaml::FrameworkElement const& element)
{
    xaml::FrameworkElement row{nullptr};
    xaml::DependencyObject parent = element;
    for (int depth = 0; parent && depth < 14; ++depth)
    {
        if (auto control = parent.try_as<xaml::FrameworkElement>())
        {
            const auto className = winrt::get_class_name(control);
            const std::wstring_view type(className);
            if (type.ends_with(L".AllAppsGridListViewItem") || type.ends_with(L".AllAppsZoomListViewItem") ||
                type.ends_with(L".AllAppsListViewItem")) return control;
            if (!row && (control.try_as<xaml::Controls::ListViewItem>() || control.try_as<xaml::Controls::GridViewItem>()))
                row = control;
            const auto name = control.Name();
            if (row && (name == L"AllAppsGrid" || name == L"AppsList" || name == L"ZoomAppsList" || name == L"AllAppsRoot"))
                return row;
        }
        parent = xaml::Media::VisualTreeHelper::GetParent(parent);
    }
    return nullptr;
}

bool StartActionName(std::wstring_view name)
{
    return name == L"ExpandedFolderNameTextBox" || name == L"ShowAllAppsButton" || name == L"CloseAllAppsButton" ||
        name == L"ViewSelectionButton";
}

bool InStartAction(xaml::FrameworkElement const& element)
{
    xaml::DependencyObject parent = element;
    for (int depth = 0; parent && depth < 7; ++depth)
    {
        if (const auto control = parent.try_as<xaml::FrameworkElement>(); control && StartActionName(control.Name())) return true;
        parent = xaml::Media::VisualTreeHelper::GetParent(parent);
    }
    return false;
}

xaml::Controls::Button AppGroupHeading(xaml::FrameworkElement const& part)
{
    if (part.Name() != L"Border" || !part.try_as<xaml::Controls::Border>()) return nullptr;
    const auto parent = xaml::Media::VisualTreeHelper::GetParent(part).try_as<xaml::Controls::Button>();
    return parent && parent.Name() == L"Header" && AllAppsRow(parent) ? parent : nullptr;
}

bool InAlphabetIndex(xaml::FrameworkElement const& part)
{
    return static_cast<bool>(FindAncestor(part, [](auto const& element) {
        const auto name = element.Name();
        const auto className = winrt::get_class_name(element);
        return name == L"ZoomedOutPresenter" || name == L"ZoomAppsList" ||
            std::wstring_view(className).ends_with(L".AllAppsZoomListViewItem");
    }));
}

std::pair<xaml::FrameworkElement, glass_optics::GlintShape> SelectionTarget(xaml::FrameworkElement const& part)
{
    using glass_optics::GlintShape;
    const auto name = part.Name();
    if (name == L"BorderBackground")
        return {AllAppsRow(part), GlintShape::ListRow};
    if (const auto heading = AppGroupHeading(part))
        return {heading, GlintShape::ListRow};

    if (name == L"BackgroundBorder" || name == L"PointerOverBackground" || name == L"HoverBackground")
    {
        auto owner = FindAncestor(part, [](auto const& control) {
            const auto type = winrt::get_class_name(control);
            return control.template try_as<xaml::Controls::GridViewItem>() ||
                std::wstring_view(type).ends_with(L".NavigationPaneButton") ||
                (std::wstring_view(type).ends_with(L".AppListViewItem") && IsNavigationGlyph(control));
        });
        return {owner, owner.try_as<xaml::Controls::GridViewItem>() ? GlintShape::Tile : GlintShape::Button};
    }

    if (name == L"BorderElement" || (name == L"ContentPresenter" && part.try_as<xaml::Controls::ContentPresenter>()))
    {
        auto owner = FindAncestor(part, [&](auto const& control) {
            const auto target = control.Name();
            return name == L"BorderElement" ? target == L"ExpandedFolderNameTextBox" || target == L"SearchBoxToggleButton" ||
                target == L"StartMenuSearchBox" :
                target == L"ShowAllAppsButton" || target == L"CloseAllAppsButton" || target == L"ViewSelectionButton";
        });
        return {owner, owner && owner.Name() != L"ExpandedFolderNameTextBox" && name == L"BorderElement" ?
            GlintShape::Search : GlintShape::Button};
    }

    if (part.try_as<xaml::Controls::Primitives::ListViewItemPresenter>()) return {AllAppsRow(part), GlintShape::ListRow};
    return {nullptr, GlintShape::None};
}
}
