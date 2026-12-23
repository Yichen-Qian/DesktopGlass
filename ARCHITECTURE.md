# DesktopGlass 2.0.7 架构

`Native/` 是正式产品源码；`src/GlassRuntime/` 是独立实验引擎，不参与构建。WinForms 管理配置、系统面板协调与背景采集，原生组件在相应 Shell 宿主内管理材质生命周期。

| 模块 | 职责 |
| --- | --- |
| `ShellEffects`、`IdleTaskbarFrame` | 任务栏和托盘调度；指针未动且采集/绘制都未到期时跳过空闲帧。 |
| `BackdropCapture`、`BackdropFrame`、`PanelObservation` | 捕获背景、用同一张位图测面板亮度、复用像素缓冲区及转移所有权。只有抓取或取样不成功时走原有回退。 |
| `StartMaterialSession`、`ShellHostConnection`、`GlassFramePublisher` | 宿主连接、几何和材质属性发布，通过版本化的共享内存发布有效像素。 |
| `PopupGlass.cpp`、`InputSwitcherGlass.inl` | 共用面板画刷、字色与流光。输入切换器自身持有窗口和开合状态；轮询和属性回调复用同一套列表底板匹配，回调额外要求原生本地画刷。 |
| `SwitcherPlateIdentity.h`、`PopupTextTone.h` | 身份、几何和开场判据，以及共享的前景预色和实际背景校准，几何和字色回归无需启动 Shell。 |
| `GlassOptics.cpp`、`TaskbarGpu/` | 面板折射和高光、任务栏 GPU 渲染；GPU 不可用时保留既有回退。 |
| `Tests/`、`Packaging/` | 独立回归和打包，不是应用运行入口。 |

运行时只在实际拥有对应画刷时还原原生值。输入切换器的开场关注窗口、布局、属性变化与透明→玻璃交接；保留原有超时、回调注销、关闭延续、圆角、字色和流光。日历/通知保留原来短时的原生底板恢复，快速设置不再运行本轮仅为记录灰层而加入的采样。组件修订号见 Native/MaterialProtocol.json，线协议仍为 72。宿主归属和组件校验通过后才接受对应的画面。

## 折射与字色

- TaskbarSplit 进程按目标显示器选择适配器，首张有效背景就绪后按固定档位计算折射。背景去重只影响帧获取和拷贝。完成次数、提交次数与真实显示需分别衡量。
- BackdropFeed 与 BackdropReceiver 在合适的单窗口背景下为系统模糊提供内容。源窗口不可用或被其他窗口遮挡时恢复原生背景。
- 快速设置主层和详情页由同一面板持有外观设置。原生按钮的图标和填充需要配合处理，编辑模式的取消固定按钮保留系统模板颜色。开场时预估标签明暗，正式采样仍按实际窗口和宿主校验。

采集帧仅发布有效数据，超大帧不进入私有缓冲池。整个链路、整机 CPU 和呈现帧率需要在相同桌面和面板操作序列下另测；缓冲区微基准不能代表用户可见速度。

```powershell
dotnet run --project .\Tests\DesktopGlass.Tests.csproj -c Release -- --benchmark
pwsh -File .\Native\Build-DesktopGlass.ps1 -OutputDirectory .\artifacts\release -Verify
```
