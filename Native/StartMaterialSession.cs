using System.Diagnostics;
using System.Runtime.InteropServices;

namespace DesktopGlass;

internal enum ShellArea { Start, Search, Taskbar, Flyouts }

internal sealed class StartMaterialSession : NativeWindow, IDisposable
{
    private const string PropertyPrefix = "DesktopGlass.StartMaterial.";
    private readonly ShellArea area;
    private readonly ShellHostConnection host;
    private bool search => area == ShellArea.Search;
    private bool taskbar => area == ShellArea.Taskbar;
    private bool flyouts => area == ShellArea.Flyouts;
    private readonly System.Windows.Forms.Timer timer = new() { Interval = 240 };
    private Appearance appearance;
    private Appearance? insetAppearance;
    private Appearance? popupAppearance;
    private Task<Process?>? connecting;
    private Task<(ShellWindow? Panel, bool Exposed, ShellWindow[]? Plates)>? readingPanel;
    private Task<PanelObservation>? readingBackdrop;
    private readonly PanelWorkSchedule panelWork = new();
    private PanelWorkSchedule.SampleKey backdropKey;
    private long inkGeneration, backdropInkGeneration;
    private Process? connected;
    private Rectangle? panelBounds;
    private long nextConnectionScan;
    private readonly SurfaceToneTracker automaticTone = new();
    private TextTone publishedTone;
    private readonly GlassFramePublisher glassFrames;
    private readonly string package;
    private Task? insetStream;
    private volatile bool disposedStream;
    private int streamEpoch;

    [DllImport("user32.dll", CharSet = CharSet.Unicode, EntryPoint = "GetPropW")]
    private static extern IntPtr GetInsetRequest(IntPtr window, string property);
    [DllImport("dwmapi.dll")]
    private static extern int DwmFlush();

    // Only DesktopGlass captures. AppContainer GetDC can return a successful
    // copy of black pixels. Never use those to replace the ordinary relay.
    private void TryStream(ShellWindow panel, int rate)
    {
        if (area is not (ShellArea.Start or ShellArea.Search) || rate == 0 ||
            insetStream is { IsCompleted: false } || connected is null) return;
        var pid = (uint)connected.Id;
        var prop = "DesktopGlass.Insets" + NativeMaterial.Suffix;
        var word = GetInsetRequest(panel.Handle, prop).ToInt64();
        if (word == 0) return;
        var box = PickerRimGeometry.Decode(word);
        var wire = MaterialWire.Current;
        if (box.Width < wire.MinFrameDimension || box.Height < wire.MinFrameDimension ||
            box.Width > wire.MaxFrameDimension || box.Height > wire.MaxFrameDimension ||
            !Rectangle.Inflate(panel.Bounds, 30, 30).Contains(box)) return;
        var epoch = Volatile.Read(ref streamEpoch);
        var crop = panel with { Bounds = box };
        insetStream = Task.Run(() =>
        {
            var publisher = new GlassFramePublisher(package, inset: true);
            bool Valid() => !disposedStream && epoch == Volatile.Read(ref streamEpoch) &&
                ShellReader.OwnerProcessId(panel.Handle) == pid &&
                ShellReader.IsVisibleAndUncloaked(panel.Handle) && GetInsetRequest(panel.Handle, prop).ToInt64() == word;
            try
            {
                var period = Stopwatch.Frequency / rate;
                long due = 0;
                while (Valid())
                {
                    var start = Stopwatch.GetTimestamp();
                    if (DwmFlush() != 0 || !Valid()) break;
                    if (Stopwatch.GetElapsedTime(start).TotalMilliseconds < .25) Thread.Sleep(1);
                    var now = Stopwatch.GetTimestamp();
                    if (now < due) continue;
                    due = now - due >= period ? now + period : due + period;
                    using var frame = BackdropCapture.CaptureGlass(crop, false).Frame;
                    if (frame is null || !Valid() || publisher.Publish(frame.Bytes) <= 0) break;
                }
            }
            catch (Exception ex) when (ex is System.ComponentModel.Win32Exception or ExternalException or ArgumentException or IOException)
            { Trace.TraceWarning(ex.Message); }
            finally { publisher.Close(); }
        });
    }
    private readonly Func<int>? panelRate;
    private readonly SplitTaskbarPreview? panelRim, secondPanelRim;
    private PanelTopology priorPlates;
    private readonly PanelTopologyGate panelGate = new();
    private readonly PanelTopologyGate mediaGate = new();
    private readonly SmallSurfaceRimTrial? smallTrial;
    private readonly Func<int>? frameRate;
    private readonly Dictionary<Surface, Appearance> menuStyles = [];
    private int publishedRate = int.MinValue;
    private Appearance? SubsurfaceStyle(RimTrialRole role) => role switch
    {
        RimTrialRole.Overflow or RimTrialRole.Folder => insetAppearance,
        RimTrialRole.Ime or RimTrialRole.ImeChild => menuStyles.GetValueOrDefault(Surface.Ime),
        RimTrialRole.Pinyin => menuStyles.GetValueOrDefault(Surface.Picker),
        RimTrialRole.Inset => search ? popupAppearance : appearance,
        RimTrialRole.Jump => menuStyles.GetValueOrDefault(Surface.Jump),
        _ => popupAppearance
    };

    private int PublishRate()
    {
        var rate = frameRate is null ? 0 : FrameCadence.Normalize(frameRate());
        if (rate != publishedRate && Set("RimRate", rate) && Set("MotionRate", rate == 0 ? 0 : FrameCadence.Glint(rate)))
        {
            publishedRate = rate;
            Interlocked.Increment(ref streamEpoch);
        }
        return rate;
    }
    private enum RimOwner { Native, Group, ControlCenterOnly }
    private RimOwner gpuRim;
    private bool disposed;
    private bool UsesGlass => !taskbar && !flyouts;
    public bool NativeTaskbarReady => taskbar && !disposed && Handle != IntPtr.Zero &&
        GetProp(Handle, PropertyPrefix + "TaskbarReady") != IntPtr.Zero;

    public StartMaterialSession(Appearance appearance, ShellArea area = ShellArea.Start, Appearance? inset = null,
        Appearance? popup = null, Func<int>? panelRate = null)
    {
        this.area = area;
        this.panelRate = area == ShellArea.Taskbar ? null : panelRate;
        if (this.panelRate is not null) panelRim = new(SplitTargetKind.Panel);
        if (area == ShellArea.Flyouts && this.panelRate is not null) secondPanelRim = new(SplitTargetKind.Panel);
        var (packageFamily, hostDirectory, hostName, relay) = area switch
        {
            ShellArea.Taskbar => ("", "", "explorer", "TaskbarMaterial"),
            ShellArea.Search => ("MicrosoftWindows.Client.CBS_cw5n1h2txyewy", "MicrosoftWindows.Client.CBS_cw5n1h2txyewy",
                "SearchHost", "SearchMaterial"),
            ShellArea.Flyouts => ("Microsoft.Windows.ShellExperienceHost_cw5n1h2txyewy", "ShellExperienceHost_cw5n1h2txyewy",
                "ShellExperienceHost", "FlyoutMaterial"),
            _ => ("Microsoft.Windows.StartMenuExperienceHost_cw5n1h2txyewy", "Microsoft.Windows.StartMenuExperienceHost_cw5n1h2txyewy",
                "StartMenuExperienceHost", "StartMaterial")
        };
        host = new(area, packageFamily, hostDirectory, hostName);
        package = packageFamily;
        glassFrames = new(packageFamily);
        this.appearance = appearance;
        insetAppearance = inset;
        popupAppearance = popup;
        SetAppearance(appearance);
        if (!NativeMaterial.IsAvailable) return;
        frameRate = panelRate;
        if (panelRate is not null)
        {
            smallTrial = new(area, (property, word) => SetProp(Handle, property, word));
        }
        var caption = "DesktopGlass." + relay + ".Control" + NativeMaterial.Suffix;
        CreateHandle(new CreateParams { Caption = caption,
            Style = unchecked((int)0x80000000), ExStyle = 0x08000080 });
        PublishMode();
        timer.Tick += (_, _) => Update();
        timer.Start();
    }

    public void SetAppearance(Appearance update)
    {
        if (update.TextTone != appearance.TextTone)
        {
            ++inkGeneration;
            automaticTone.Observe(null, Environment.TickCount64);
        }
        appearance = update;
        timer.Interval = taskbar ? 240 : 125;
        if (connected is not null) PublishMode();
    }

    public void SetInsetAppearance(Appearance update)
    {
        insetAppearance = update;
        if (connected is not null) PublishMode();
    }

    // Dedicated host properties live for the lifetime of this relay HWND.
    public void SetMenuGroup(Surface group, Appearance value)
    {
        if (group is not (Surface.Jump or Surface.Ime or Surface.Picker))
            throw new ArgumentOutOfRangeException(nameof(group));
        menuStyles[group] = value;
        PublishPopupAppearance(group.ToString(), value);
    }

    public void SetPopupAppearance(Appearance update)
    {
        popupAppearance = update;
        if (connected is not null) PublishMode();
    }

    // Only a posted completion can consume this generation. It never updates
    // XAML or the worker from the thread pool. The regular timer remains a backstop.
    private const int DiscoveryComplete = 0x8000 + 217;
    private long confirmingUntil;
    private IntPtr observedHandle;
    private int generation;
    [DllImport("user32.dll", EntryPoint = "PostMessageW")]
    private static extern bool PostWake(IntPtr hwnd, int msg, IntPtr id, IntPtr data);

    private const int ConnectionComplete = DiscoveryComplete + 3;
    private const int PanelActivated = DiscoveryComplete + 1, SampleComplete = DiscoveryComplete + 2;
    private delegate void ForegroundEvent(IntPtr hook, uint kind, IntPtr hwnd, int obj, int child, uint thread, uint time);
    [DllImport("user32.dll")]
    private static extern IntPtr SetWinEventHook(uint first, uint last, IntPtr module,
        ForegroundEvent callback, uint pid, uint thread, uint flags);
    [DllImport("user32.dll")]
    private static extern bool UnhookWinEvent(IntPtr hook);
    private ForegroundEvent? onForeground;
    private IntPtr foregroundHook;
    private long sampleStarted;

    private void WatchActivation()
    {
        if (connected is null || taskbar) return;
        // EVENT_SYSTEM_FOREGROUND, out of context, scoped to the validated host.
        // A notification only advances discovery. It cannot grant ownership.
        onForeground ??= (hook, _, hwnd, _, _, _, _) =>
        {
            if (!disposed && hook == foregroundHook) PostWake(Handle, PanelActivated, hwnd, hook);
        };
        if (flyouts) { openingOwner = (uint)connected.Id; return; }
        foregroundHook = SetWinEventHook(3, 3, 0, onForeground, (uint)connected.Id, 0, 0);
        if (foregroundHook == 0) Trace.TraceWarning($"DesktopGlass {area}: foreground notification unavailable");
    }

    private volatile uint openingOwner;
    private long lastOpeningHint;
    private IntPtr lastHintWindow;

    // A single early estimate for the first layout only. The real rectangle
    // is still sampled on the normal clock, even if this succeeds.
    private void HintBeforeLayout(IntPtr hwnd, uint owner, long when)
    {
        if ((lastHintWindow == hwnd && when - lastOpeningHint < 320) ||
            ShellReader.OpeningWorkArea(hwnd) is not { } region) return;
        lastHintWindow = hwnd;
        lastOpeningHint = when;
        var levels = BackdropCapture.OpeningBands(region);
        lock (openingGate)
        {
            if (disposedStream || (owner != openingOwner && owner != host.VerifiedPanelPid) ||
                hwnd != ShellReader.GetForegroundWindow() || ShellReader.OwnerProcessId(hwnd) != owner) return;
            RemoveProp(Handle, PropertyPrefix + "HintOwner");
            if (levels != 0 && SetProp(Handle, PropertyPrefix + "HintBands", unchecked((IntPtr)levels)))
                SetProp(Handle, PropertyPrefix + "HintOwner", (IntPtr)((when << 32) | (uint)hwnd));
        }
    }
    private readonly object openingGate = new();
    // Timer thread. Require the validated ShellExperienceHost and foreground
    // HWND before reading pixels. Never use this hint to authorize a rim.
    internal bool OnForeground(IntPtr hwnd)
    {
        uint owner = openingOwner != 0 ? openingOwner : host.VerifiedPanelPid;
        if (owner == 0 || ShellReader.OwnerProcessId(hwnd) != owner) return true;
        try
        {
            var when = Environment.TickCount64;
            var panel = ShellReader.ReadSystemPanel(hwnd, owner);
            if (hwnd != ShellReader.GetForegroundWindow() || disposedStream) return true;
            if (panel is null)
            {
                try { HintBeforeLayout(hwnd, owner, when); }
                catch (Exception e) when (e is ExternalException or System.ComponentModel.Win32Exception or ArgumentException)
                {
                    Trace.TraceWarning($"DesktopGlass opening hint unavailable: {e.Message}");
                }
                return false;
            }
            // A new XAML island can become connectable only now. Its first
            // connection should run concurrently with, not after, the copy.
            var cold = openingOwner == 0;
            if (cold) lock (openingGate)
            {
                if (disposedStream) return true;
                PostWake(Handle, PanelActivated, hwnd, 0);
            }
            var levels = BackdropCapture.OpeningBands(panel.Bounds);
            lock (openingGate)
            {
                if (disposedStream || (owner != openingOwner && owner != host.VerifiedPanelPid) ||
                    hwnd != ShellReader.GetForegroundWindow() || ShellReader.OwnerProcessId(hwnd) != owner) return true;
                RemoveProp(Handle, PropertyPrefix + "HintOwner");
                RemoveProp(Handle, PropertyPrefix + "OpeningOwner");
                if (levels != 0 && SetProp(Handle, PropertyPrefix + "OpeningBands", unchecked((IntPtr)levels)))
                    SetProp(Handle, PropertyPrefix + "OpeningOwner", (IntPtr)((when << 32) | (uint)hwnd));
                if (!cold) PostWake(Handle, PanelActivated, hwnd, 0);
            }
        }
        catch (Exception e) when (e is ExternalException or System.ComponentModel.Win32Exception or ArgumentException)
        {
            Trace.TraceWarning($"DesktopGlass opening sample unavailable: {e.Message}");
        }
        return true;
    }

    private void StopWatching()
    {
        lock (openingGate) openingOwner = 0;
        if (foregroundHook != 0) UnhookWinEvent(foregroundHook);
        foregroundHook = 0;
    }

    protected override void WndProc(ref Message m)
    {
        if (m.Msg == ConnectionComplete)
        {
            if (!disposed && connecting is { IsCompleted: true }) Update();
            return;
        }
        if (m.Msg == PanelActivated)
        {
            if (!disposed && connected is null && flyouts && m.WParam == ShellReader.GetForegroundWindow() &&
                host.VerifiedPanelPid != 0 && ShellReader.OwnerProcessId(m.WParam) == host.VerifiedPanelPid)
            {
                nextConnectionScan = 0;
                Update();
                return;
            }
            if (disposed || connected is null || (!flyouts && foregroundHook == 0) || m.LParam != foregroundHook ||
                m.WParam != ShellReader.GetForegroundWindow() ||
                ShellReader.OwnerProcessId(m.WParam) != (uint)connected.Id) return;
            panelWork.RequestDiscovery();
            // Start the normal glass sample without waiting on UI Automation.
            // It still has to match the sampling generation when delivered.
            if (flyouts && ShellReader.ReadVisibleSystemPanel((uint)connected.Id) is { } panel &&
                panel.Handle == m.WParam)
            {
                RemoveProp(Handle, PropertyPrefix + "OpeningFrame");
                panelWork.Observe(null);
                panelWork.Observe(panel);
            }
            Update();
            return;
        }
        if (m.Msg == DiscoveryComplete || m.Msg == SampleComplete)
        {
            if (!disposed && (m.Msg == DiscoveryComplete ?
                m.WParam == generation && readingPanel is { IsCompleted: true } :
                readingBackdrop is { IsCompleted: true })) Update();
            return;
        }
        base.WndProc(ref m);
    }

    private void ConfirmOpening(IntPtr target, long now)
    {
        if (target != observedHandle)
        {
            observedHandle = target;
            confirmingUntil = target == 0 ? 0 : now + 900;
        }
        if (gpuRim == RimOwner.Group || now >= confirmingUntil) confirmingUntil = 0;
        int cadence = confirmingUntil == 0 ? 125 : 16;
        if (timer.Interval != cadence) timer.Interval = cadence;
    }

    private void Update()
    {
        if (connecting is { IsCompleted: true } finished)
        {
            if (finished.IsCompletedSuccessfully) connected = finished.Result;
            else if (finished.Exception is { } error)
            {
                Trace.TraceWarning($"DesktopGlass {area} connection: {error.GetBaseException().Message}");
                nextConnectionScan = Environment.TickCount64 + 1000;
            }
            connecting = null;
            if (connected is not null) { WatchActivation(); PublishMode(); }
        }
        if (connected is { HasExited: true })
        {
            panelRim?.Probe.HostLost();secondPanelRim?.Probe.HostLost();
            glassFrames.Close();
            panelRim?.Dispose();
            secondPanelRim?.Dispose();
            gpuRim = RimOwner.Native;
            StopWatching();
            connected.Dispose();
            connected = null;
            panelBounds = null;
            if (readingBackdrop is { } previous) _ = PanelObservation.DisposeDiscarded(previous);
            if (readingPanel is { } discovery) _ = ObserveFault(discovery);
            generation++;
            readingPanel = null;
            if (panelRim is not null) ConfirmOpening(0, Environment.TickCount64);
            readingBackdrop = null;
            panelWork.Reset();
        }
        if (connected is null && connecting is null && Environment.TickCount64 >= nextConnectionScan)
        {
            nextConnectionScan = Environment.TickCount64 + 125;
            connecting = Task.Run(host.ConnectVisiblePanel);
            if (flyouts || search)
            {
                var receiver = Handle;
                _ = connecting.ContinueWith(t =>
                {
                    if (!disposedStream && t.IsCompletedSuccessfully && t.Result is not null)
                        PostWake(receiver, ConnectionComplete, 0, 0);
                }, CancellationToken.None, TaskContinuationOptions.ExecuteSynchronously, TaskScheduler.Default);
            }
        }
        var now = Environment.TickCount64;
        var rate = PublishRate();
        smallTrial?.Tick(now, (uint)(connected?.Id ?? 0), SubsurfaceStyle, rate);
        if (connected is null)
        {
            SuspendPanelPresentation(now);
            return;
        }
        if (readingPanel is { IsCompleted: true } observed)
        {
            readingPanel = null;
            if (observed.IsCompletedSuccessfully)
            {
                var (panel, exposed, plates) = observed.Result;
                ApplyDiscovery(panel, exposed, plates, now);
                if (panelRim is not null) ConfirmOpening(panelBounds.HasValue && exposed ? panel!.Handle : 0, now);
            }
            else if (observed.Exception is { } error)
            {
                SuspendPanelPresentation(now);
                Trace.TraceWarning($"DesktopGlass {area} panel discovery: {error.GetBaseException().Message}");
            }
        }
        if (readingBackdrop is { IsCompleted: true } sampled)
        {
            readingBackdrop = null;
            if (sampled.IsCompletedSuccessfully)
            {
                using var result = sampled.Result;
                if (panelWork.Accept(backdropKey))
                {
                    var failed = PanelSamplePurpose.None;
                    if (result.Glass is null) {
                        failed |= PanelSamplePurpose.Backdrop;
                        if((backdropKey.Purpose & PanelSamplePurpose.Backdrop)!=0)
                            FrameDiagnostics.BodyFailure(backdropKey.Window.Handle,"内部背景采集未返回图像");
                    }
                    if (result.Luminance is null && backdropInkGeneration == inkGeneration) failed |= PanelSamplePurpose.Ink;
                    panelWork.SampleFailed(backdropKey, now, failed);
                    ApplyBackdrop(result, now);
                }
            }
            else if (sampled.Exception is { } error)
            {
                panelWork.SampleFailed(backdropKey, now, backdropKey.Purpose);
                FrameDiagnostics.BodyFailure(backdropKey.Window.Handle,"背景采集异常 "+error.GetBaseException().GetType().Name);
                Trace.TraceWarning($"DesktopGlass {area} panel backdrop: {error.GetBaseException().Message}");
            }
        }
        // Recheck the two independent observations and the prepared/ready
        // handshake promptly. Leave the backdrop and ink deadlines untouched.
        if (confirmingUntil != 0 && now >= confirmingUntil) ConfirmOpening(observedHandle, now);
        if (readingPanel is null && (panelWork.CanDiscover(now) || panelWork.CanConfirm(now, confirmingUntil)))
        {
            panelWork.DiscoveryStarted(now);
            var connectedPid = (uint)connected.Id;
            var findPlates = flyouts && panelRate?.Invoke() != 0;
            readingPanel = Task.Run(() =>
            {
                var panel = host.ReadPanel(connectedPid);
                var exposed = panel is not null && (flyouts || ShellReader.PanelExposed(panel));
                return (panel, exposed, findPlates ? ShellReader.ReadFlyoutPlates(panel, connectedPid) : null);
            });
            if (panelRim is not null)
            {
                var receiver = Handle;
                var id = ++generation;
                _ = readingPanel.ContinueWith(t =>
                {
                    if (!disposedStream && (t.IsCompletedSuccessfully && t.Result.Panel is not null ||
                        Volatile.Read(ref confirmingUntil) != 0))
                        PostWake(receiver, DiscoveryComplete, id, 0);
                }, CancellationToken.None, TaskContinuationOptions.ExecuteSynchronously, TaskScheduler.Default);
            }
        }
        // Native inner/inset material still consumes backdrop frames even while
        // the GPU owns the edge. Do not mistake edge readiness for full ownership.
        var required = taskbar ? PanelSamplePurpose.None : PanelSamplePurpose.Backdrop;
        if (!flyouts && appearance.TextTone == TextTone.Auto) required |= PanelSamplePurpose.Ink;
        if (readingBackdrop is null && panelWork.SampleDue(now, required) is { } key)
        {
            TryStream(key.Window, rate);
            backdropKey = key;
            backdropInkGeneration = inkGeneration;
            panelWork.SampleStarted(now, key.Purpose);
            var wantInk = (key.Purpose & PanelSamplePurpose.Ink) != 0;
            var wantBackdrop = (key.Purpose & PanelSamplePurpose.Backdrop) != 0;
            sampleStarted = Environment.TickCount64;
            readingBackdrop = Task.Run(() => PanelObservation.Read(key.Window, true,
                wantInk ? BackdropCapture.Sample : null, wantBackdrop ? BackdropCapture.CaptureGlass : null));
            if (flyouts)
            {
                var receiver = Handle;
                _ = readingBackdrop.ContinueWith(_ =>
                {
                    if (!disposedStream) PostWake(receiver, SampleComplete, 0, 0);
                }, CancellationToken.None, TaskContinuationOptions.ExecuteSynchronously, TaskScheduler.Default);
            }
        }
    }

    private void SuspendPanelPresentation(long now)
    {
        if (panelRim is null) return;
        panelGate.Update(default, now, 0, false);
        mediaGate.Update(default, now, 0, false);
        panelRim.Probe.Observe(null,"",0,0,false,"宿主断开");
        secondPanelRim?.Probe.Observe(null,"",0,0,false,"宿主断开");
        panelRim.Tick(null, 0, now, static () => { });
        secondPanelRim?.Tick(null, 0, now, static () => { });
        SetGpuRim(false);
    }

    private void ApplyDiscovery(ShellWindow? panel, bool exposed, ShellWindow[]? plates, long now)
    {
        var bounds = panel is not null && ShellReader.OwnerProcessId(panel.Handle) == (uint)connected!.Id
            ? (Rectangle?)panel.Bounds : null;
        panelWork.Observe(exposed && bounds.HasValue ? panel : null);
        if (bounds != panelBounds)
        {
            automaticTone.Observe(null, now);
            SetGpuRim(false);
            panelBounds = bounds;
            priorPlates = default;
            PublishMode();
        }
        if (panelRim is not null)
        {
            var rate = FrameCadence.Normalize(panelRate!());

            var topology = PanelTopology.Resolve(area, bounds.HasValue && exposed ? panel : null, plates);
            Rectangle a = default, b = default;
            bool Published(ShellWindow? item) => !flyouts || item is null ||
                item.Bounds == a || item.Bounds == b;
            if (flyouts)
            {
                var enclosure = bounds.GetValueOrDefault();
                if (topology.First is { } plate)
                {
                    // UIA rounds the far edges outwards. Prefer the independent
                    // XAML slot only when both the handle and the origin agree.
                    a = PickerRimGeometry.Decode(GetProp(plate.Handle, "DesktopGlass.MainRim.0.Bounds").ToInt64());
                    b = PickerRimGeometry.Decode(GetProp(plate.Handle, "DesktopGlass.MainRim.1.Bounds").ToInt64());
                    topology = topology.WithLayout(a, b, enclosure);
                }
                priorPlates = topology = topology.Stabilize(priorPlates, enclosure);
            }
            bool Supports(ShellWindow item) => PanelPreviewPolicy.Supports(area, item, appearance, Screen.FromRectangle(item.Bounds).Bounds) &&
                ShellReader.PanelExposed(item);
            void Monitor(SplitTaskbarPreview? split,ShellWindow? w,bool selected,bool acquired){
                if(split==null)return;
                var cause=plates?.Length>2?"超过宿主双表面容量，拒绝重叠接管":w==null?"未发现":acquired?"Ready":selected?"等待就绪":
                    bounds==null?"宿主身份不匹配":!exposed?"被遮挡":topology.First==null?
                    $"分区无效 数量={plates?.Length}，检查宿主范围/重复/间距":
                    !PanelPreviewPolicy.Supports(area,w,appearance,Screen.FromRectangle(w.Bounds).Bounds)?
                    (!PanelPreviewPolicy.HasExterior(w.Bounds,Screen.FromRectangle(w.Bounds).Bounds)?"面板越界或无安全外部采样区域":
                    "宿主身份、窗口或比例无效"):
                    !Supports(w)?"中心未命中，未找到可信子菜单及可见父面板":"等待相邻两次几何一致或同组就绪";
                split.Probe.Observe(w,area.ToString(),rate,appearance.Blur,acquired,cause);
            }
            var seenFirst=topology.First??plates?.FirstOrDefault()??panel;
            var seenSecond=topology.Second??plates?.Skip(1).FirstOrDefault();
            if (flyouts && topology.TryControlCenter(out var control, out var card, out var margin))
            {
                var keep = panelGate.Update(new(control, null), now, rate, rate != 0 && Supports(control!), Published(control));
                var pair = mediaGate.Update(topology, now, rate, keep && card is not null && Supports(card), Published(card));
                var profile = PanelRenderProfile.From(appearance);
                Monitor(panelRim,control,keep,keep && gpuRim!=RimOwner.Native && panelRim.ReadyFor(control,rate,null));
                Monitor(secondPanelRim,card,pair,pair && gpuRim==RimOwner.Group && secondPanelRim!.ReadyFor(card,rate,control!.Bounds));
                panelRim.Tick(keep ? control : null, rate, now, static () => { }, profile with { TopMargin = margin });
                secondPanelRim!.Tick(pair ? card : null, rate, now, static () => { }, profile, control!.Bounds);
                var ready = keep && panelRim.ReadyFor(control, rate, null);
                var paired = pair && secondPanelRim.ReadyFor(card, rate, control.Bounds);
                SetGpuRim(ready, !paired);
                return;
            }
            mediaGate.Update(default, now, 0, false);
            var use = panelGate.Update(topology, now, rate, rate != 0 && topology.CanUse(Supports), Published(topology.First) && Published(topology.Second));
            var first = use ? topology.First : null;
            var second = use ? topology.Second : null;
            var optics = PanelRenderProfile.From(appearance);
            bool groupReady=use && gpuRim==RimOwner.Group && panelRim.ReadyFor(first,rate,second?.Bounds) &&
                (second==null || secondPanelRim?.ReadyFor(second,rate,first?.Bounds)==true);
            Monitor(panelRim,seenFirst,use,groupReady);
            Monitor(secondPanelRim,seenSecond,use,groupReady);
            panelRim.Tick(first, rate, now, static () => { }, optics, second?.Bounds);
            secondPanelRim?.Tick(second, rate, now, static () => { }, optics, first?.Bounds);
            SetGpuRim(use && panelRim.ReadyFor(first, rate, second?.Bounds) &&
                (second is null || secondPanelRim?.ReadyFor(second, rate, first?.Bounds) == true));
        }
    }

    private void ApplyBackdrop(PanelObservation observation, long now)
    {
        if ((backdropKey.Purpose & PanelSamplePurpose.Ink) != 0 &&
            backdropInkGeneration == inkGeneration && !flyouts && appearance.TextTone == TextTone.Auto)
        {
            var tone = automaticTone.Observe(observation.Luminance, now);
            if (tone != publishedTone && Set("BackdropTone", (int)tone)) publishedTone = tone;
        }
        if (!taskbar && observation.Glass is { } frame)
        {
            var status = glassFrames.Publish(frame.Bytes);
            if (status <= 0) FrameDiagnostics.BodyFailure(backdropKey.Window.Handle, "背景帧发布失败");
            if (status != 0) Set("GlassTransport", status);
            // A capture can precede the plate's first layout pass. Tag the
            // exact committed sequence, not the time we polled the task.
            if (flyouts && status > 0 && backdropKey.Window.Handle == ShellReader.GetForegroundWindow())
                SetProp(Handle, PropertyPrefix + "OpeningFrame",
                    (IntPtr)((sampleStarted << 32) | (uint)glassFrames.Sequence));
        }
    }

    private static Task ObserveFault(Task pending) =>
        pending.ContinueWith(static task => { _ = task.Exception; }, TaskScheduler.Default);

    private void SetGpuRim(bool active, bool controlOnly = false)
    {
        // Transfer both optical terms with a single property. A zero lens is still a valid GPU profile.
        var owner = !active ? RimOwner.Native : controlOnly ? RimOwner.ControlCenterOnly : RimOwner.Group;
        if (gpuRim != owner){
            if(Set("GpuRim", (int)owner))gpuRim=owner;
            else panelRim?.Probe.Event("宿主接管属性发布失败");
        }
    }

    private void PublishMode()
    {
        PublishRate();
        // Geometry gates optical sampling, not the settings for the native material body.
        var mode = taskbar && panelBounds is null ? 0 : 1;
        Set("TextTone", (int)appearance.TextTone);
        if (!taskbar) Set("GpuRim", (int)gpuRim);
        if (!search) PublishPopupAppearance("Panel", appearance);
        if (popupAppearance is { } popup) PublishPopupAppearance("Popup", popup);
        if (flyouts)
        {
            Set("Mode", mode);
            return;
        }
        if (insetAppearance is { } inset)
        {
            Set("InsetBodyOpacity", inset.BodyOpacity + 1);
            Set("InsetTransparency", inset.Transparency + 1);
            Set("InsetRefraction", inset.Refraction + 1);
            Set("InsetBlur", inset.Blur + 1);
            Set("InsetTint", inset.Tint ?? 0);
        }
        Set("Width", 0);
        // Only ReadVisibleSearch can produce a live search rectangle. The
        // Start host can share SearchHost foreground ownership even when
        // the search page is absent, so the foreground PID alone is unsafe.
        if (search) Set("SearchOwner", panelBounds.HasValue ? connected?.Id ?? 0 : 0);
        if (UsesGlass || panelBounds.HasValue)
        {
            Set("Blur", appearance.Blur + 1);
            Set("Tint", appearance.Tint ?? 0);
        }
        Set("PrimeFrostBody", UsesGlass && appearance.Blur > 0 ? 1 : 0);
        if (panelBounds is { } bounds)
        {
            // Width zero marks an incomplete geometry update to the XAML reader.
            Set("X", bounds.X);
            Set("Y", bounds.Y);
            Set("Height", bounds.Height);
            Set("Transparency", appearance.Transparency + 1);
            Set("Refraction", appearance.Refraction + 1);
            Set("Width", bounds.Width);
            if (UsesGlass) mode = 5;
        }
        if (!Set("Mode", mode))
            Trace.TraceWarning("Start menu material setting could not be applied.");
    }

    private void PublishPopupAppearance(string prefix, Appearance value)
    {
        Set(prefix + "Transparency", value.Transparency + 1);
        Set(prefix + "Refraction", value.Refraction + 1);
        Set(prefix + "Blur", value.Blur + 1);
        Set(prefix + "Tint", value.Tint ?? 0);
        Set(prefix + "BodyOpacity", value.BodyOpacity + 1);
        Set(prefix + "Material", (int)value.Material + 1);
        Set(prefix + "TextTone", (int)value.TextTone);
    }

    private bool Set(string property, int value) => SetProp(Handle, PropertyPrefix + property, new(value));

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern IntPtr GetProp(IntPtr window, string name);

    public void Dispose()
    {
        if (disposed) return;
        disposed = true;
        disposedStream = true;
        StopWatching();
        timer.Dispose();
        smallTrial?.Dispose();
        panelRim?.Dispose();
        secondPanelRim?.Dispose();
        glassFrames.Close();
        if (Handle != IntPtr.Zero)
        {
            RemoveProp(Handle, PropertyPrefix + "Mode");
            DestroyHandle();
        }
        connected?.Dispose();
        if (readingBackdrop is { } reading) _ = PanelObservation.DisposeDiscarded(reading);
        if (readingPanel is { } discovery) _ = ObserveFault(discovery);
        if (connecting is { } pending)
            _ = pending.ContinueWith(task =>
            {
                if (task.IsCompletedSuccessfully) task.Result?.Dispose();
                else if (task.Exception is { } error)
                    Trace.TraceWarning($"DesktopGlass discarded connection: {error.GetBaseException().Message}");
            }, TaskScheduler.Default);
    }

    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern bool SetProp(IntPtr window, string key, IntPtr value);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern IntPtr RemoveProp(IntPtr window, string key);
}
