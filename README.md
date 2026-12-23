# DesktopGlass

DesktopGlass 为 Windows 11 的任务栏、菜单与系统面板换上实时玻璃材质。玻璃会随桌面背景变化，可调整颜色、模糊、边缘透明度和折射。菜单仍由 Windows 打开，原生按钮和操作方式不变。

## 支持哪些窗口

| 窗口 | 玻璃覆盖 |
| --- | --- |
| 任务栏和隐藏托盘 | 任务栏本体、隐藏图标弹窗 |
| 开始菜单和搜索 | 开始菜单本体、展开的应用文件夹、开始菜单电源菜单、Windows 搜索面板 |
| 任务栏右键菜单 | 任务栏空白处的右键菜单、应用图标右键打开的跳转列表 |
| 日历和通知 | 点击任务栏日期／时间打开的日历、通知面板 |
| 快速设置 | 主面板，以及 Wi-Fi、蓝牙、声音输出等已适配的详情页 |
| 输入法 | 「拼」左键打开的输入法选择器、「中／英」右键菜单及其子菜单，从 2.0.4 起支持 |

目前 GitHub 最新发布为 **2.0.7**。已在 Windows 11 x64（22631）验证；其他系统版本、第三方美化工具和系统更新可能影响部分窗口，不承诺覆盖所有系统弹层或小组件。

## 构建与运行

从 [Releases](https://github.com/Yichen-Qian/DesktopGlass/releases) 下载 MSI 或免安装 ZIP。ZIP 解压到可写目录，保留应用与其随附 DLL，双击 `DesktopGlass.exe`。首次运行会生成 `Material` 目录，发行包不需要另装 .NET。 请保留 TaskbarSplit 目录及其中的文件。

自行构建需 Windows 11 x64、PowerShell 7、.NET 8 SDK、Visual Studio 2022 的 x64 C++ 工具和 Windows SDK。在仓库根目录执行：

```powershell
dotnet run --project .\Tests\DesktopGlass.Tests.csproj -c Release
pwsh -File .\Native\Build-DesktopGlass.ps1 -OutputDirectory .\artifacts\release -Verify
```

`-Verify` 编译并运行原生材质回归。输出目录必须是新目录或空目录。生成 MSI 与 ZIP：

```powershell
dotnet tool install wix --version 4.0.6 --tool-path .\artifacts\package-tools
.\artifacts\package-tools\wix.exe extension add WixToolset.UI.wixext/4.0.6
pwsh -File .\Packaging\Package-DesktopGlass.ps1 -DesktopGlassExe .\artifacts\release\DesktopGlass.exe -OutputDirectory .\artifacts\packages -Wix .\artifacts\package-tools\wix.exe
```

产品源码在 `Native/`，独立回归在 `Tests/`，架构见 [ARCHITECTURE.md](ARCHITECTURE.md)。

## 版本改动

### 2.0.7

- 折射统一使用全局 30、60 或 120 FPS 档位。流光跟随指针移动，上限分别为 30、60、60 FPS。实际更新率取决于硬件、显示和窗口合成。
- 缩短开始菜单、搜索、日历和快速设置等主面板进入连续折射的等待时间。改善日历和快速设置开场字色，让声音输出设备和空间音效列表跟随面板字色，并保留快速设置编辑模式中取消固定按钮的图标对比度。
- 搜索页内右键菜单可以单独调整附加模糊。设为 0 时沿用搜索主页的模糊。
- 部分主面板开启模糊时会尝试通过 Windows 图形捕获，实时读取其下方完整覆盖该区域的单个窗口。系统可能显示采集边框。帧用于本机显示，不保存背景图像。多个窗口拼接或无法取得有效单窗口时沿用系统合成背景。
- 升级前请正常退出正在运行的 DesktopGlass。旧组件如果仍驻留在 Windows 外壳宿主中，可注销并重新登录后启动新版。已测试环境为 Windows 11 23H2 x64，其他版本及多屏、HDR 环境仍待验证。

### 2.0.6

- 任务栏上沿可按设置实时折射，下沿保留圆角、亮边和流光，不再持续采集背景。打开隐藏托盘时，未遮挡的上沿继续更新。
- 分离折射更新频率与模糊、折射强度等外观设置。可在设置中调整帧率，实际效果取决于屏幕刷新率和背景变化。
- 在 Windows 11 23H2 x64、4K SDR、125% 缩放、165 Hz 的单屏环境验证了日历、快速设置和任务栏上沿的动态更新。其他硬件和系统版本不作同等表现承诺。
- MSI 可选择安装目录，免安装 ZIP 随附渲染所需文件。

### 2.0.4

- 缩短开始菜单、搜索加载态和日历首开时原生底色露出的时间。
- 任务栏图标右键菜单先沿用任务栏字色，再按菜单实际背景校准；修正打开输入法菜单时其他面板的材质闪烁。
- 「拼」和「中／英」菜单接入玻璃材质；整理输入法开合与列表底板逻辑，移除临时诊断。

### 2.0.3

- 细化快速设置的玻璃、随背景变化的字色和图标颜色，以及磁贴与详情列表的流光选中边框。
- 补齐音量栏和详情页的样式处理，保留系统原生交互。

### 2.0.2

- 改善快速设置磁贴、返回按钮、音量按钮及 Wi-Fi／蓝牙列表的玻璃和流光。
- 发行包加入任务栏 GPU 渲染组件，不可用时保留原有回退。

### 2.0.1

- 复用有大小上限的背景帧缓冲，减少采集分配。
- 移除为验收临时加入的采集入口和文件探针，保留既有玻璃样式。

### 2.0.0

- 扩展到任务栏右键、日历／通知和快速设置等系统弹层，改进原生底色的处理。
- 开始提供 Windows MSI 和免安装 ZIP 两种发行包。

### 1.0

- 首次整理共用液态玻璃材质与光学效果，为任务栏、开始菜单及应用文件夹、隐藏托盘等主要区域提供可独立调节的外观。
