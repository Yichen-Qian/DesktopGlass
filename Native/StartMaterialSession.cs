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
    private readonly Func<int>? panelRate;
    private readonly SplitTaskbarPreview? panelRim, secondPanelRim;
    private ShellWindow? currentPeer;
    private readonly PanelPreviewPolicy.VisibilityGate panelGate = new();
    private bool gpuLens;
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
        glassFrames = new(packageFamily);
        this.appearance = appearance;
        insetAppearance = inset;
        popupAppearance = popup;
        SetAppearance(appearance);
        if (!NativeMaterial.IsAvailable) return;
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

    public void SetPopupAppearance(Appearance update)
    {
        popupAppearance = update;
        if (connected is not null) PublishMode();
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
            if (connected is not null) PublishMode();
        }
        if (connected is { HasExited: true })
        {
            glassFrames.Close();
            panelRim?.Dispose();
            secondPanelRim?.Dispose();
            gpuLens = false;
            connected.Dispose();
            connected = null;
            panelBounds = null;
            if (readingBackdrop is { } previous) _ = PanelObservation.DisposeDiscarded(previous);
            if (readingPanel is { } discovery) _ = ObserveFault(discovery);
            readingPanel = null;
            readingBackdrop = null;
            panelWork.Reset();
        }
        if (connected is null && connecting is null && Environment.TickCount64 >= nextConnectionScan)
        {
            nextConnectionScan = Environment.TickCount64 + 125;
            connecting = Task.Run(host.ConnectVisiblePanel);
        }
        if (connected is null) return;
        if ((panelRim is { Busy: true } || secondPanelRim is { Busy: true }) && panelRate!() == 0)
        {
            panelRim?.Tick(null, 0, Environment.TickCount64, static () => { });
            secondPanelRim?.Tick(null, 0, Environment.TickCount64, static () => { });
            SetGpuLens(false);
        }
        var now = Environment.TickCount64;
        if (readingPanel is { IsCompleted: true } observed)
        {
            readingPanel = null;
            if (observed.IsCompletedSuccessfully)
            {
                var (panel, exposed, plates) = observed.Result;
                ApplyDiscovery(panel, exposed, plates, now);
            }
            else if (observed.Exception is { } error)
                Trace.TraceWarning($"DesktopGlass {area} panel discovery: {error.GetBaseException().Message}");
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
                    if (result.Glass is null) failed |= PanelSamplePurpose.Backdrop;
                    if (result.Luminance is null && backdropInkGeneration == inkGeneration) failed |= PanelSamplePurpose.Ink;
                    panelWork.SampleFailed(backdropKey, now, failed);
                    ApplyBackdrop(result, now);
                }
            }
            else if (sampled.Exception is { } error)
            {
                panelWork.SampleFailed(backdropKey, now, backdropKey.Purpose);
                Trace.TraceWarning($"DesktopGlass {area} panel backdrop: {error.GetBaseException().Message}");
            }
        }
        if (readingPanel is null && panelWork.CanDiscover(now))
        {
            panelWork.DiscoveryStarted(now);
            var connectedPid = (uint)connected.Id;
            var findPlates = flyouts && panelRate?.Invoke() != 0;
            readingPanel = Task.Run(() =>
            {
                var panel = host.ReadPanel(connectedPid);
                var exposed = panel is not null && (flyouts || ShellReader.OwnsPoint(panel,
                    new(panel.Bounds.Left + panel.Bounds.Width / 2, panel.Bounds.Top + panel.Bounds.Height / 2)));
                return (panel, exposed, findPlates ? ShellReader.ReadFlyoutPlates(panel, connectedPid) : null);
            });
        }
        // Native inner/inset material still consumes backdrop frames even while
        // the GPU owns the edge. Do not mistake edge readiness for full ownership.
        var required = taskbar ? PanelSamplePurpose.None : PanelSamplePurpose.Backdrop;
        if (!flyouts && appearance.TextTone == TextTone.Auto) required |= PanelSamplePurpose.Ink;
        if (readingBackdrop is null && panelWork.SampleDue(now, required) is { } key)
        {
            backdropKey = key;
            backdropInkGeneration = inkGeneration;
            panelWork.SampleStarted(now, key.Purpose);
            var wantInk = (key.Purpose & PanelSamplePurpose.Ink) != 0;
            var wantBackdrop = (key.Purpose & PanelSamplePurpose.Backdrop) != 0;
            readingBackdrop = Task.Run(() => PanelObservation.Read(key.Window, true,
                wantInk ? BackdropCapture.Sample : null, wantBackdrop ? BackdropCapture.CaptureGlass : null));
        }
    }

    private void ApplyDiscovery(ShellWindow? panel, bool exposed, ShellWindow[]? plates, long now)
    {
        var bounds = panel is not null && ShellReader.OwnerProcessId(panel.Handle) == (uint)connected!.Id
            ? (Rectangle?)panel.Bounds : null;
        panelWork.Observe(exposed && bounds.HasValue ? panel : null);
        if (bounds != panelBounds)
        {
            automaticTone.Observe(null, now);
            SetGpuLens(false);
            panelBounds = bounds;
            PublishMode();
        }
        if (panelRim is not null)
        {
            var rate = SplitTaskbarPreview.ValidateRate(panelRate!());
            var display = Screen.PrimaryScreen?.Bounds ?? Rectangle.Empty;
            var primary = flyouts ? plates is { Length: 1 or 2 } ? plates[0] : null : panel;
            var peer = flyouts && plates is { Length: 2 } ? plates[1] : null;
            bool Supports(ShellWindow item) => PanelPreviewPolicy.Supports(area, item, appearance, display) &&
                ShellReader.OwnsPoint(item, new(item.Bounds.Left + item.Bounds.Width / 2,
                    item.Bounds.Top + item.Bounds.Height / 2));
            if (peer != currentPeer)
            {
                panelGate.Update(null, now, 0, false);
                currentPeer = peer;
            }
            var eligible = rate != 0 && bounds.HasValue && primary is not null && Supports(primary) &&
                (peer is null || Supports(peer) && PanelPreviewPolicy.PairAllowed(primary.Bounds, peer.Bounds));
            var use = panelGate.Update(primary, now, rate, eligible);
            var optics = PanelRenderProfile.From(appearance);
            panelRim.Tick(use ? primary : null, rate, now, static () => { }, optics, peer?.Bounds);
            secondPanelRim?.Tick(use ? peer : null, rate, now, static () => { }, optics, primary?.Bounds);
            SetGpuLens(use && panelRim.Ready && (peer is null || secondPanelRim is { Ready: true }));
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
            if (status != 0) Set("GlassTransport", status);
        }
    }

    private static Task ObserveFault(Task pending) =>
        pending.ContinueWith(static task => { _ = task.Exception; }, TaskScheduler.Default);

    private void SetGpuLens(bool active)
    {
        if (active == gpuLens) return;
        if (Set(flyouts ? "PanelRefraction" : "Refraction", active ? 1 : appearance.Refraction + 1))
        {
            gpuLens = active;
            if (!taskbar) Set("SeparateBlurEdge", active ? 1 : 0);
        }
    }

    private void PublishMode()
    {
        // Until Search has content bounds, prime the native outer plate with
        // the same clear brush used for Start instead of an acrylic fallback.
        var useAcrylic = !search && (appearance.Material is Material.Frost or Material.Contrast);
        var mode = taskbar && panelBounds is null ? 0 : useAcrylic ? 2 : 1;
        Set("TextTone", (int)appearance.TextTone);
        if (!taskbar) Set("SeparateBlurEdge", gpuLens ? 1 : 0);
        if (!search) PublishPopupAppearance("Panel", flyouts && gpuLens ? appearance with { Refraction = 0 } : appearance);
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
        // Search can style a loaded document before the first bounds observation.
        if (search || panelBounds.HasValue)
        {
            Set("Blur", appearance.Blur + 1);
            Set("Tint", appearance.Tint ?? 0);
        }
        if (panelBounds is { } bounds)
        {
            // Width zero marks an incomplete geometry update to the XAML reader.
            Set("X", bounds.X);
            Set("Y", bounds.Y);
            Set("Height", bounds.Height);
            Set("Transparency", appearance.Transparency + 1);
            Set("Refraction", gpuLens ? 1 : appearance.Refraction + 1);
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
        timer.Dispose();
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
