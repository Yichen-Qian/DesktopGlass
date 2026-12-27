// Test-only translation unit, with local relay values and no Shell host.
#include <windows.h>
#undef GetCurrentTime
#include <windows.ui.xaml.hosting.desktopwindowxamlsource.h>
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include <winrt/Windows.UI.Xaml.Documents.h>
#include "PopupGlass.cpp"
#include <iostream>

namespace shell_host {
HWND FindRelay() { return reinterpret_cast<HWND>(1); }
Mode GetMode(HWND) { return Mode::ClearLight; }
bool FlyoutHost() { return true; }
bool TaskbarHost() { return false; }
bool ActiveSearchPage() noexcept { return false; }
Tone GetTaskbarTone() { return Tone::Auto; }
int ReadControl(HWND, wchar_t const*) { return 0; }
popup_glass::Appearance ReadMenuAppearance(HWND h, MenuGroup) { return ReadPopupAppearance(h, true); }
popup_glass::Appearance ReadPopupAppearance(HWND, bool)
{
    return {.08f,.8f,30,0,4,0,0,false,false};
}
}

void Pump()
{
    MSG msg{};
    for(int i=0;i<36;i++) {
        for(int j=0;j<64 && PeekMessageW(&msg,nullptr,0,0,PM_REMOVE);j++) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        Sleep(2);
    }
}

int main()
{
    using namespace popup_glass;
    try
    {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        auto manager=xaml::Hosting::WindowsXamlManager::InitializeForCurrentThread();
        auto window=CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW,L"STATIC",L"DesktopGlass.OpeningFixture",
            WS_POPUP,0,0,600,500,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        if(!window) winrt::throw_last_error();
        xaml::Hosting::DesktopWindowXamlSource island;
        auto native=island.as<IDesktopWindowXamlSourceNative>();
        winrt::check_hresult(native->AttachToWindow(window));
        HWND child{};
        winrt::check_hresult(native->get_WindowHandle(&child));
        SetWindowPos(child,nullptr,0,0,600,500,SWP_NOACTIVATE|SWP_NOZORDER);
        panes::Grid root;
        island.Content(root);
        Pump();
        int failed=0;
        {
            // A label can have a neutral local brush on its unit, independent of the number.
            namespace doc=xaml::Documents;
            const int before=failed;
            panes::TextBlock value;
            doc::Run number, unit, accent, linkText;
            doc::Span span;
            doc::Hyperlink link;
            number.Text(L"30"); unit.Text(L" minutes"); accent.Text(L"!"); linkText.Text(L"link");
            media::SolidColorBrush black({182,0,0,0}), blue({255,10,80,255});
            black.Opacity(.75);
            unit.Foreground(black); accent.Foreground(blue); linkText.Foreground(black);
            span.Inlines().Append(unit); link.Inlines().Append(linkText);
            value.Inlines().Append(number); value.Inlines().Append(span);
            value.Inlines().Append(accent); value.Inlines().Append(link);
            root.Children().Append(value);
            const auto original=number.ReadLocalValue(doc::TextElement::ForegroundProperty());
            ForegroundBrushes text;
            auto paint=[&](bool light) {
                unsigned visited=0;
                VisitPopupForeground(text,value,light,.3f,false,false,visited);
            };
            paint(true);
            auto brush=unit.Foreground().as<media::SolidColorBrush>();
            if (brush.Color().R<240 || brush.Color().A!=182 || brush.Opacity()!=.75) ++failed;
            if (accent.Foreground()!=blue || linkText.Foreground()!=black || black.Color().R!=0) ++failed;
            if (number.ReadLocalValue(doc::TextElement::ForegroundProperty())!=original) ++failed;
            paint(false);
            if (unit.Foreground().as<media::SolidColorBrush>().Color().R!=ForegroundBrushes::Dark.R) ++failed;
            text.Reset();
            if (unit.Foreground()!=black) ++failed;
            paint(true);
            unit.Foreground(blue);
            text.Reset();
            if (unit.Foreground()!=blue) ++failed;
            root.Children().Clear();
            std::cout << "inline foreground failures=" << failed-before << std::endl;
        }
        {
            panes::Grid plate;
            plate.Name(L"ControlCenterRegion");
            root.Children().Append(plate);
            auto arrange = [&] {
                root.Measure({500,400}); root.Arrange({0,0,500,400}); root.UpdateLayout(); Pump();
            };
            arrange();
            if (quickSettingsDecoration.PrimeLabels(plate,true)) ++failed;
            panes::TextBlock label;
            label.Text(L"Example");
            media::SolidColorBrush original({255,10,10,10});
            label.Foreground(original);
            plate.Children().Append(label);
            if (!quickSettingsDecoration.PrimeLabels(plate,true) ||
                label.Foreground().as<media::SolidColorBrush>().Color().R < 240) ++failed;
            arrange();
            auto red = [&] { return label.Foreground().as<media::SolidColorBrush>().Color().R; };
            if (!quickSettingsDecoration.PrimeLabels(plate,true) || red()<240) ++failed;
            label.Foreground(original);
            if (!quickSettingsDecoration.LabelsChanged()) ++failed;
            if (!quickSettingsDecoration.PrimeLabels(plate,true) || red()<240) ++failed;
            if (!quickSettingsDecoration.PrimeLabels(plate,false) || red()>40) ++failed;
            quickSettingsDecoration.Reset();
            if (label.Foreground()!=original || IsWindowVisible(window)) ++failed;
            panes::Grid tiles; tiles.Name(L"L1Grid");
            panes::Button tile;
            panes::StackPanel parts;
            panes::TextBlock faint, accent, faded;
            media::SolidColorBrush disabled({92,0,0,0}), accentColor({92,0,96,180}), muted({255,0,0,0});
            muted.Opacity(.36);
            faint.Text(L"Loading"); faint.Foreground(disabled);
            faded.Text(L"Muted"); faded.Foreground(muted);
            accent.Text(L"Accent"); accent.Foreground(accentColor);
            parts.Children().Append(faint); parts.Children().Append(faded); parts.Children().Append(accent);
            tile.Content(parts); tile.IsEnabled(false);
            tiles.Children().Append(tile); plate.Children().Append(tiles); arrange();
            const int prior = failed;
            quickSettingsDecoration.PrimeLabels(plate,true);
            auto a=faint.Foreground().as<media::SolidColorBrush>();
            auto b=faded.Foreground().as<media::SolidColorBrush>();
            if (a.Color().R<240 || a.Color().A!=92 || b.Color().R<240 ||
                std::abs(b.Opacity()-.36)>.001 || tile.IsEnabled() || accent.Foreground()!=accentColor) ++failed;
            quickSettingsDecoration.Reset();
            if(faint.Foreground()!=disabled || faded.Foreground()!=muted || tile.IsEnabled()) ++failed;
            tile.IsEnabled(true); arrange();
            quickSettingsDecoration.PrimeLabels(plate,true);
            if(faint.Foreground().as<media::SolidColorBrush>().Color().R<240) ++failed;
            faint.Foreground(original);
            quickSettingsDecoration.PrimeLabels(plate,true);
            if(faint.Foreground().as<media::SolidColorBrush>().Color().A!=255) ++failed;
            quickSettingsDecoration.Reset();
            if(faint.Foreground()!=original || faded.Foreground()!=muted || accent.Foreground()!=accentColor) ++failed;
            std::cout<<"Faint neutral label, disabled tile, native alpha, enabled replacement: failures="<<(failed-prior)<<std::endl;
            panes::Button unpin;
            xaml::Automation::AutomationProperties::SetAutomationId(unpin,L"UnpinButton");
            panes::FontIcon pin;
            pin.Glyph(L"\\"); pin.Foreground(original);
            unpin.Content(pin);
            tiles.Children().Append(unpin);
            arrange();
            quickSettingsDecoration.PrimeLabels(plate,true);
            if (pin.Foreground()!=original) ++failed;
            quickSettingsDecoration.Reset();
            root.Children().Clear();
            panes::Frame frame;
            panes::Page page;
            panes::StackPanel layout;
            panes::ListView devices, spatial;
            devices.Name(L"ListWithOutputGroupTitle");
            panes::TextBlock device, effect;
            device.Foreground(original); effect.Foreground(original);
            device.Text(L"Output"); effect.Text(L"Spatial");
            devices.Items().Append(device); spatial.Items().Append(effect);
            panes::GridView sections;
            panes::StackPanel spatialSection;
            spatialSection.Name(L"SpatialFormat");
            spatialSection.Children().Append(spatial);
            panes::ListView unrelated;
            panes::TextBlock other;
            other.Text(L"Other"); other.Foreground(original);
            unrelated.Items().Append(other);
            layout.Children().Append(devices);
            layout.Children().Append(spatialSection);
            layout.Children().Append(unrelated);
            xaml::UIElement content = layout;
            for (int i=0; i<18; ++i) {
                panes::Border wrapper; wrapper.Child(content); content=wrapper;
            }
            sections.Items().Append(content);
            page.Content(sections); frame.Content(page);
            root.Children().Append(frame); arrange();
            QuickSettingsInk test;
            std::vector<xaml::FrameworkElement> kept;
            auto bind=[&](bool light) {
                kept.clear();
                test.Apply(frame,frame,frame.XamlRoot(),true,light,kept,[](auto const&){});
                test.Prune(kept);
            };
            const auto route=quick_settings_tree::FindDeviceLists(frame,frame.XamlRoot());
            if (!route.audio || route.bluetooth || route.lists.size()!=2) ++failed;
            bind(true);
            for (auto e : {device,effect})
                if (e.Foreground().as<media::SolidColorBrush>().Color().R<240) ++failed;
            bind(false);
            for (auto e : {device,effect})
                if (e.Foreground().as<media::SolidColorBrush>().Color().R>40) ++failed;
            test.Reset();
            if (other.Foreground()!=original) ++failed;
            if(device.Foreground()!=original || effect.Foreground()!=original) ++failed;
            std::cout<<"Unpin, audio output and spatial rows, restore: failures="<<failed<<std::endl;
            std::cout<<"Empty -> loaded -> template replacement -> dark -> restore, failures="<<failed<<std::endl;
            root.Children().Clear();
        }
        for(const auto name:{L"CalendarCenterGrid",L"NotificationCenterGrid",L"ControlCenterRegion"})
        for(int round=0;round<2;round++)
        {
            panes::Grid plate;
            plate.Name(name);
            media::SolidColorBrush original({255,245,245,245});
            plate.Background(original);
            plate.Children().Append(panes::TextBlock());
            Observe(Host::SystemPanels,plate);
            bool untouched=plate.Background()==original;
            root.Children().Append(plate);
            root.Measure({500,400});root.Arrange({0,0,500,400});root.UpdateLayout();
            Pump();
            auto& style=styles.back();
            bool attached=style.frost && style.openingClear &&
#ifndef BASELINE
                style.frost->Strength()==30 &&
#endif
                plate.Background()!=original && plate.Children().Size()==2 && root.Children().Size()==1;
            std::wcout << name << " pass=" << round+1 << " beforeLayoutIntact=" << untouched <<
               " openingBlur=" << attached << " width=" << plate.ActualWidth() << std::endl;
            style.Reset(plate);
            if(!untouched || !attached || plate.Background()!=original || plate.Children().Size()!=1) failed++;
            styles.clear();
            root.Children().Clear();
        }
#ifndef BASELINE
        panes::MenuFlyoutPresenter menu;
        panes::MenuFlyoutItem a,b;
        a.Text(L"Unpin from Start");
        b.Text(L"Uninstall");
        menu.Items().Append(a);menu.Items().Append(b);
        const auto app=IsStartAppPresenter(menu);
        Observe(Host::Start,menu,true);
        const bool applied=styles.size()==1 && styles.front().startApp && styles.front().openingClear &&
            styles.front().UsesMenuBody() && styles.front().usePopupAppearance && !styles.front().startPowerMenu;
        std::cout<<"early app owns shared menu material="<<applied<<std::endl;
        if(!applied)failed++;
        if(!styles.empty())styles.front().Reset(menu);
        styles.clear();
        a.Text(L"Other");
        Observe(Host::Start,menu,true);
        if(!styles.empty())failed++;
        a.Text(L"从“开始”屏幕取消固定");b.Text(L"以管理员身份运行");
        if(!IsStartAppPresenter(menu))failed++;
        // Start app-folder children have no taskbar command for some shell objects.
        {
            auto child = [&](const char* name, std::initializer_list<const wchar_t*> labels, bool expected) {
                panes::MenuFlyoutPresenter p;
                for (auto label : labels) {
                    panes::MenuFlyoutItem row;
                    row.Text(label);
                    p.Items().Append(row);
                }
                for (auto host : {Host::Taskbar,Host::SystemPanels,Host::Start}) {
                    Observe(host,p,host==Host::Start);
                    const bool matched=styles.size()==1 && styles.front().startApp &&
                        styles.front().openingClear && styles.front().usePopupAppearance &&
                        styles.front().UsesMenuBody();
                    // Explorer can keep a provisional style for an unclassified presenter.
                    if (matched != (expected && host==Host::Start) ||
                        (host!=Host::Start && !styles.empty() && (styles.front().startApp || styles.front().contextHost))) {
                        std::cout<<"FAIL "<<name<<" host="<<int(host)<<std::endl;
                        ++failed;
                    }
                    for (auto& style : styles) style.Reset(p);
                    styles.clear();
                }
            };
            child("This PC",{L"右移",L"从应用文件夹中删除",L"从“开始”屏幕取消固定",L"打开文件位置"},true);
            child("Control Panel",{L"移到前面",L"左移",L"右移",L"从应用文件夹中删除",L"从“开始”屏幕取消固定",
                  L"打开文件位置",L"从任务栏取消固定"},true);
            child("no move",{L"从应用文件夹中删除",L"从“开始”屏幕取消固定"},true);
            child("no pin",{L"左移",L"从应用文件夹中删除"},true);
            child("english",{L"Remove from app folder",L"Unpin from Start"},true);
            child("unrelated",{L"打开文件位置",L"从应用文件夹中删除"},false);
            child("desktop shortcut",{L"打开文件位置",L"从“开始”屏幕取消固定"},true);
            child("missing pin",{L"打开文件位置",L"卸载"},false);
            child("extra",{L"其他",L"从应用文件夹中删除",L"移动",L"右移",L"添加到桌面"},true);
            child("generic",{L"打开文件位置",L"右移"},false);
            child("repeated",{L"从应用文件夹中删除",L"从应用文件夹中删除"},false);
            panes::MenuFlyoutPresenter parent;
            panes::MenuFlyoutItem move,remove;
            panes::MenuFlyoutSubItem nested;
            move.Text(L"右移");remove.Text(L"从应用文件夹中删除");
            nested.Items().Append(remove);
            parent.Items().Append(move);parent.Items().Append(nested);
            if(IsStartAppPresenter(parent))++failed;
        }
        {
            auto verify=[&](Host host,const wchar_t* first,const wchar_t* second,
                const wchar_t* id,const wchar_t* id2) {
                panes::MenuFlyoutPresenter p;
                panes::MenuFlyoutItem x,y;
                x.Text(first);y.Text(second);
                xaml::Automation::AutomationProperties::SetAutomationId(x,id);
                xaml::Automation::AutomationProperties::SetAutomationId(y,id2);
                p.Items().Append(x);if(*second)p.Items().Append(y);
                for(auto target:{Host::Start,Host::Taskbar,Host::SystemPanels})
                    if(ContextCommands(target,p)!=(host==target))failed++;
                Observe(host,p,host==Host::Start);
                auto entry=std::find_if(styles.begin(),styles.end(),[&](auto& e){return e.element.get()==p;});
                if(entry==styles.end()||entry->contextHost!=host||!entry->UsesMenuBody()||!entry->openingClear)failed++;
                if(entry!=styles.end()){entry->Reset(p);styles.erase(entry);}
            };
            {
                panes::MenuFlyoutPresenter extended;
                panes::MenuFlyoutSubItem more;
                extended.Items().Append(more);
                for(int k=0;k<17;++k) {
                    panes::MenuFlyoutItem extra;
                    extra.Text(L"Other"); extended.Items().Append(extra);
                }
                panes::MenuFlyoutItem x,y;
                x.Text(L"网络和 Internet 设置");y.Text(L"诊断网络问题");
                extended.Items().Append(x);extended.Items().Append(y);
                if(!ContextCommands(Host::Taskbar,extended) || ContextCommands(Host::Start,extended))++failed;
                x.Text(L"更新并关机");y.Text(L"更新并重启");
                if(!StartPowerMenu(extended) || IsStartAppPresenter(extended))++failed;
                x.Text(L"断开连接");y.Text(L"属性");
                x.Name(L"ContextMenuWiFiDisconnect");y.Name(L"ContextMenuWiFiProperties");
                if(!ContextCommands(Host::SystemPanels,extended)||ContextCommands(Host::Taskbar,extended))++failed;
            }
            verify(Host::Taskbar,L"诊断网络问题",L"网络和 Internet 设置",L"",L"");
            verify(Host::Taskbar,L"调整日期和时间",L"通知设置",L"",L"");
            verify(Host::Taskbar,L"打开音量合成器",L"声音设置",L"",L"");
            verify(Host::Start,L"“开始”菜单设置",L"",L"",L"");
            verify(Host::Start,L"右移",L"",L"",L"");
            verify(Host::Start,L"Move right",L"",L"",L"");
            panes::MenuFlyoutPresenter notFolder;
            panes::MenuFlyoutItem unrelated,move;
            move.Text(L"右移");
            unrelated.Text(L"其他操作");
            notFolder.Items().Append(move);
            notFolder.Items().Append(unrelated);
            if(ContextCommands(Host::Start,notFolder))failed++;
            notFolder.Items().RemoveAt(0);
            if(ContextCommands(Host::Start,notFolder))failed++;
            verify(Host::Start,L"移到前面",L"左移",L"",L"");
            verify(Host::SystemPanels,L"编辑快速设置",L"",L"EditButton",L"");
            verify(Host::SystemPanels,L"编辑快速设置",L"转到设置",L"EditButton",L"SecondaryInvokeButton");
            verify(Host::SystemPanels,L"转到通知设置",L"",L"GoToNotificationSettingsMenuItem",L"");
            verify(Host::SystemPanels,L"转到通知设置",L"关闭通知",L"GoToNotificationSettingsMenuItem",L"TurnOffNotificationsMenuItem");
            verify(Host::SystemPanels,L"断开连接",L"属性",L"ContextMenuWiFiDisconnect",L"ContextMenuWiFiProperties");
            panes::MenuFlyoutPresenter notification;
            panes::MenuFlyoutSubItem branch;
            notification.Items().Append(branch);
            panes::MenuFlyoutItem settings;
            settings.Name(L"GoToNotificationSettingsMenuItem");
            notification.Items().Append(settings);
            if(!ContextCommands(Host::SystemPanels,notification) || ContextCommands(Host::Start,notification))failed++;
            std::cout<<"Menu model host checks failures="<<failed<<std::endl;
        }
        panes::Grid plate, layer;
        plate.Name(L"ControlCenterRegion");
        media::ImageBrush image;
        image.ImageSource(media::Imaging::WriteableBitmap(40,40));
        plate.Background(image);
        auto acrylic=media::AcrylicBrush();
        layer.Background(acrylic);
        Style primary{Part::Plate,false,winrt::make_weak(plate.as<xaml::FrameworkElement>()),panes::Panel::BackgroundProperty()};
        primary.latest=image;
        primary.frost=std::make_unique<glass_optics::SurfaceBlur>();
        auto saved=primary.frost.get();
        panes::Frame frame;
        panes::Page page;
        QuickDetailPresentation model;
        for(int i=0;i<30;i++){
           model.Present(layer,frame,page,primary);
           if(!model.detail||layer.Background()==acrylic||plate.Background()!=image||saved!=primary.frost.get()||model.detail->optics)failed++;
           model.Reset();
           if(layer.Background()!=acrylic||plate.Background()!=image||model.detail)failed++;
        }
        std::cout<<"30 detail cycles, primary image and blur ownership retained; failures="<<failed<<std::endl;

        a.Text(L"Shut down"); b.Text(L"Restart");
        const auto power=StartPowerMenu(menu) && !IsStartAppPresenter(menu);
        std::cout << "app recognized=" << app << " power excluded=" << power << std::endl;
        if(!app || !power || IsWindowVisible(window)) failed++;
        if(plateOpeningRender) {media::CompositionTarget::Rendering(*plateOpeningRender);plateOpeningRender.reset();}
        plateOpeningWatches={};
#else
        if(calendarOpeningRender) {media::CompositionTarget::Rendering(*calendarOpeningRender);calendarOpeningRender.reset();}
        calendarOpeningWatches={};
#endif
        island.Content(nullptr);island.Close();DestroyWindow(window);
        manager.Close();
        std::cout << "failures=" << failed << std::endl;
        return failed?1:0;
    }
    catch(winrt::hresult_error const& ex) { std::wcerr << std::hex << ex.code().value << L" " << ex.message().c_str() << std::endl; }
    return 1;
}