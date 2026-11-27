# DesktopGlass

DesktopGlass 是一个 Windows 11 托盘应用。它给任务栏、开始菜单、搜索、展开文件夹、隐藏托盘、小组件和系统弹层应用同一套液态玻璃边缘。四组设置可以分别调节，原生菜单保留自己的交互。

## 在另一台电脑上运行

将 `DesktopGlass.exe` 复制到另一台 Windows 11 x64 电脑上的可写目录并运行。发行版内嵌 .NET 桌面运行时、图标和材质 DLL。程序首次运行时会写出材质 DLL，因此目录需要可写。

完整效果已在 Windows 11 x64、内部版本 22631 上实测。程序按当前屏幕、DPI、任务栏方向及系统窗口定位。开始菜单、搜索和系统弹层依赖 Windows 自带的 XAML 控件树，小组件依赖当前系统组件的窗口及绘制行为。Windows 版本、Web Experience Pack 版本、第三方外观工具或安全策略变化，都可能影响具体面板。Windows ARM64、Windows 10 及其他 Windows 11 构建尚未实测。

每个账户的外观设置和保存的配置位位于 `%LOCALAPPDATA%\DesktopGlass\settings.json`。迁移前先关闭两台电脑上的 DesktopGlass，再复制该文件。开机启动需要在目标电脑的设置里启用。

## 构建

需要 .NET 8 SDK、Visual Studio 2022 的 x64 C++ 构建工具和 Windows SDK。

```powershell
pwsh -File .\Native\Build-DesktopGlass.ps1 -OutputDirectory .\artifacts\release
```

`Native` 包含运行时代码、应用图标、清单和构建脚本。历史 HTML 原型和截图保留在本地工作目录。

## 代码入口

- `Program.cs` 启动托盘程序，`TrayApp.cs` 管理配置、设置窗口和退出。
- `ShellEffects.cs` 调度显示层，`StartMaterialSession.cs` 连接系统面板，`WidgetEffect.cs` 协调小组件内容和原生窗口恢复。
- `GlassOptics.cpp` 为各面板计算折射与高光。`NativeMaterial.cs` 校验和部署一份共享原生组件，`MaterialProtocol.json` 提供 C# 和 C++ 共用的协议版本与面板圆角。
- `DesktopGlassDiagnostics.cs` 提供构建后的 `--check` 验证入口。
