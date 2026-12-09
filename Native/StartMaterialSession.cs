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
    private Task<PanelObservation>? readingPanel;
    private long nextPanelRead;
    private Process? connected;
    private Rectangle? panelBounds;
    private long nextConnectionScan;
    private readonly SurfaceToneTracker automaticTone = new();
    private TextTone publishedTone;
    private readonly GlassFramePublisher glassFrames;
    private bool disposed;
    private bool UsesGlass => !taskbar && !flyouts;
    public bool NativeTaskbarReady => taskbar && !disposed && Handle != IntPtr.Zero &&
        GetProp(Handle, PropertyPrefix + "TaskbarReady") != IntPtr.Zero;

    public StartMaterialSession(Appearance appearance, ShellArea area = ShellArea.Start, Appearance? inset = null,
        Appearance? popup = null)
    {
        this.area = area;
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
        if (update.TextTone != appearance.TextTone) automaticTone.Observe(null, Environment.TickCount64);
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
            connected.Dispose();
            connected = null;
            panelBounds = null;
            if (readingPanel is { } previous) _ = PanelObservation.DisposeDiscarded(previous);
            readingPanel = null;
            nextPanelRead = 0;
        }
        if (connected is null && connecting is null && Environment.TickCount64 >= nextConnectionScan)
        {
            nextConnectionScan = Environment.TickCount64 + 125;
            connecting = Task.Run(host.ConnectVisiblePanel);
        }
        if (connected is null) return;
        if (readingPanel is { IsCompleted: true } observed)
        {
            readingPanel = null;
            if (observed.IsCompletedSuccessfully)
            {
                using var result = observed.Result;
                ApplyObservation(result);
            }
            else
            {
                if (observed.Exception is { } error)
                    Trace.TraceWarning($"DesktopGlass {area} panel discovery: {error.GetBaseException().Message}");
                nextPanelRead = Environment.TickCount64 + 375;
            }
        }
        if (readingPanel is null && Environment.TickCount64 >= nextPanelRead)
        {
            var automatic = appearance.TextTone == TextTone.Auto;
            var connectedPid = (uint)connected.Id;
            readingPanel = Task.Run(() =>
            {
                var panel = host.ReadPanel(connectedPid);
                var exposed = panel is not null && (flyouts || ShellReader.OwnsPoint(panel,
                    new(panel.Bounds.Left + panel.Bounds.Width / 2, panel.Bounds.Top + panel.Bounds.Height / 2)));
                return PanelObservation.Read(panel, exposed,
                    automatic && !flyouts ? BackdropCapture.Sample : null,
                    taskbar ? null : BackdropCapture.CaptureGlass);
            });
        }
    }

    private void ApplyObservation(PanelObservation observation)
    {
        var (panel, luminance, frame, captureFailed) = observation;
        var now = Environment.TickCount64;
        if (captureFailed) nextPanelRead = now + 375;
        var bounds = panel is not null && ShellReader.OwnerProcessId(panel.Handle) == (uint)connected!.Id
            ? (Rectangle?)panel.Bounds : null;
        if (bounds != panelBounds)
        {
            automaticTone.Observe(null, now);
            panelBounds = bounds;
            PublishMode();
        }
        if (!flyouts && appearance.TextTone == TextTone.Auto)
        {
            var tone = automaticTone.Observe(bounds.HasValue ? luminance : null, now);
            if (tone != publishedTone && Set("BackdropTone", (int)tone)) publishedTone = tone;
        }
        if (!taskbar && bounds.HasValue && frame is not null)
        {
            var status = glassFrames.Publish(frame.Bytes);
            if (status != 0) Set("GlassTransport", status);
        }
    }

    private void PublishMode()
    {
        // Until Search has content bounds, prime the native outer plate with
        // the same clear brush used for Start instead of an acrylic fallback.
        var useAcrylic = !search && (appearance.Material is Material.Frost or Material.Contrast);
        var mode = taskbar && panelBounds is null ? 0 : useAcrylic ? 2 : 1;
        Set("TextTone", (int)appearance.TextTone);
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
        if (panelBounds is { } bounds)
        {
            // Width zero marks an incomplete geometry update to the XAML reader.
            Set("X", bounds.X);
            Set("Y", bounds.Y);
            Set("Height", bounds.Height);
            Set("Transparency", appearance.Transparency + 1);
            Set("Refraction", appearance.Refraction + 1);
            Set("Blur", appearance.Blur + 1);
            Set("Tint", appearance.Tint ?? 0);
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
        glassFrames.Close();
        if (Handle != IntPtr.Zero)
        {
            RemoveProp(Handle, PropertyPrefix + "Mode");
            DestroyHandle();
        }
        connected?.Dispose();
        if (readingPanel is { } reading) _ = PanelObservation.DisposeDiscarded(reading);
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
