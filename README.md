# DesktopGlass 2.0.2

DesktopGlass 是 Windows 11 x64 的托盘应用，为支持的系统菜单和面板提供液态玻璃材质，保留 Windows 原生交互。2.0 重点改善任务栏空白处右键、日历／通知和快速设置的材质呈现；Wi-Fi、蓝牙及本轮实测的其他快速设置详情页通过了视觉复测。

## 下载与运行

从 [DesktopGlass 2.0.2 发布页](https://github.com/Yichen-Qian/DesktopGlass/releases/tag/v2.0.2) 任选一种：

- **Windows 安装包（MSI）**：安装到当前账户的 `%LOCALAPPDATA%\Programs\DesktopGlass`，可从开始菜单启动或从系统设置卸载。升级前请先退出正在运行的 DesktopGlass。
- **免安装版（ZIP）**：解压到可写文件夹，双击 `DesktopGlass.exe`。

两种包都内嵌 .NET 桌面运行时及原生组件。首次运行会在程序旁写出 `Material` 文件夹。卸载或删除程序不清空个人设置。

已在 Windows 11 x64（22631）上验证。其他 Windows 构建、ARM64、第三方外观工具与安全策略的兼容性尚未全面验证；不承诺覆盖所有系统菜单和小组件。

外观设置存放在 `%LOCALAPPDATA%\DesktopGlass\settings.json`。如需迁移，请先退出两台电脑上的 DesktopGlass 再复制该文件。开机启动可在应用设置里启用。

## 构建

需要 .NET 8 SDK、Visual Studio 2022 的 x64 C++ 构建工具和 Windows SDK。

```powershell
pwsh -File .\Native\Build-DesktopGlass.ps1 -OutputDirectory .\artifacts\release -Verify
```

`-Verify` 同时编译并运行原生材质测试。`Native` 包含运行时代码、应用图标、清单和构建脚本。输出目录必须是新的或空的。

使用 [WiX 4.0.6](https://www.nuget.org/packages/wix/4.0.6) 打包 MSI 和 ZIP：

```powershell
dotnet tool install wix --version 4.0.6 --tool-path .\artifacts\package-tools
pwsh -File .\Packaging\Package-DesktopGlass.ps1 -DesktopGlassExe .\artifacts\release\DesktopGlass.exe -OutputDirectory .\artifacts\packages -Wix .\artifacts\package-tools\wix.exe
```

## 2.0.2 的改动

- 快速设置补齐磁贴、返回按钮、音量两键和 Wi-Fi／蓝牙列表的玻璃样式与流光，保留原生交互。
- 拆分控件定位、前景色和流光逻辑，移除运行时临时诊断探针。
- MSI 与 ZIP 同时附带任务栏 GPU 渲染组件，GPU 不可用时仍可回退。

## 2.0.1 改动

保留 2.0 的玻璃样式及交互。采集帧改用有上限的复用缓冲区，移除为验收临时加入的采集入口和文件探针，不改变正式版的渲染算法。

## 代码入口

- `Program.cs` 启动托盘程序，`TrayApp.cs` 管理配置、设置窗口和退出。
- `ShellEffects.cs` 调度任务栏及托盘显示层，`StartMaterialSession.cs` 连接系统面板。小组件相关旧实现仍保留在源码中，但尚未接入正常运行路径，属于待完成覆盖项。
- `GlassOptics.cpp` 为各面板计算折射与高光。 `NativeMaterial.cs` 校验和部署一份共享原生组件，`MaterialProtocol.json` 提供 C# 和 C++ 共用的协议版本与面板圆角。
- 回归测试位于 `Tests`，不会随正式程序运行。架构和测试指令见 [ARCHITECTURE.md](ARCHITECTURE.md)。
