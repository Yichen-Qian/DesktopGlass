# DesktopGlass 2.0

DesktopGlass 是 Windows 11 x64 的托盘应用，为支持的系统菜单和面板提供液态玻璃材质，保留 Windows 原生交互。2.0 重点改善任务栏空白处右键、日历／通知和快速设置的材质呈现；Wi-Fi、蓝牙及本轮实测的其他快速设置详情页通过了视觉复测。

## 下载与运行

从 [DesktopGlass 2.0 发布页](https://github.com/Yichen-Qian/DesktopGlass/releases/tag/v2.0.0) 下载 `DesktopGlass.exe`，放到当前账户可写的文件夹后双击运行。发行包内嵌 .NET 桌面运行时和原生组件，不需另装运行时；首次运行会在程序旁生成 `Material` 文件夹。

已在 Windows 11 x64（22631）上验证。其他 Windows 构建、ARM64、第三方外观工具与安全策略的兼容性尚未全面验证；不承诺覆盖所有系统菜单和小组件。

外观设置存放在 `%LOCALAPPDATA%\DesktopGlass\settings.json`。如需迁移，请先退出两台电脑上的 DesktopGlass 再复制该文件。开机启动可在应用设置里启用。

## 构建

需要 .NET 8 SDK、Visual Studio 2022 的 x64 C++ 构建工具和 Windows SDK。

```powershell
pwsh -File .\Native\Build-DesktopGlass.ps1 -OutputDirectory .\artifacts\release -Verify
```

`-Verify` 同时编译并运行原生材质测试。`Native` 包含运行时代码、应用图标、清单和构建脚本。输出目录必须是新的或空的。

## 代码入口

- `Program.cs` 启动托盘程序，`TrayApp.cs` 管理配置、设置窗口和退出。
- `ShellEffects.cs` 调度任务栏及托盘显示层，`StartMaterialSession.cs` 连接系统面板。小组件相关旧实现仍保留在源码中，但尚未接入正常运行路径，属于待完成覆盖项。
- `GlassOptics.cpp` 为各面板计算折射与高光。 `NativeMaterial.cs` 校验和部署一份共享原生组件，`MaterialProtocol.json` 提供 C# 和 C++ 共用的协议版本与面板圆角。
- `DesktopGlassDiagnostics.cs` 提供构建后的 `--check` 验证入口。
