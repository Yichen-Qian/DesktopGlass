using System.ComponentModel;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;
using Microsoft.Win32.SafeHandles;

namespace DesktopGlass;

internal enum ShellArea { Start, Search, Taskbar, Flyouts }

internal sealed class StartMaterialSession : NativeWindow, IDisposable
{
    private const string PropertyPrefix = "DesktopGlass.StartMaterial.";
    private readonly ShellArea area;
    private readonly string packageFamily, hostDirectory, hostName;
    private bool search => area == ShellArea.Search;
    private bool taskbar => area == ShellArea.Taskbar;
    private bool flyouts => area == ShellArea.Flyouts;
    private readonly System.Windows.Forms.Timer timer = new() { Interval = 240 };
    private Appearance appearance;
    private Appearance? insetAppearance;
    private Appearance? popupAppearance;
    private Task<Process?>? connecting;
    private Task<(ShellWindow? Panel, float? Luminance, byte[]? Glass)>? readingPanel;
    private Process? connected;
    private Rectangle? panelBounds;
    private uint attemptedPid;
    private long nextConnectionAttempt;
    private readonly SurfaceToneTracker automaticTone = new();
    private TextTone publishedTone;
    private SafeFileHandle? glassMapping;
    private IntPtr glassView;
    private string? glassMappingPath;
    private int glassSequence;
    private bool disposed;
    private bool UsesGlass => !taskbar && !flyouts;
    public bool NativeTaskbarReady => taskbar && !disposed && Handle != IntPtr.Zero &&
        GetProp(Handle, PropertyPrefix + "TaskbarReady") != IntPtr.Zero;

    public StartMaterialSession(Appearance appearance, ShellArea area = ShellArea.Start, Appearance? inset = null,
        Appearance? popup = null)
    {
        this.area = area;
        (packageFamily, hostDirectory, hostName, var relay) = area switch
        {
            ShellArea.Taskbar => ("", "", "explorer", "TaskbarMaterial"),
            ShellArea.Search => ("MicrosoftWindows.Client.CBS_cw5n1h2txyewy", "MicrosoftWindows.Client.CBS_cw5n1h2txyewy",
                "SearchHost", "SearchMaterial"),
            ShellArea.Flyouts => ("Microsoft.Windows.ShellExperienceHost_cw5n1h2txyewy", "ShellExperienceHost_cw5n1h2txyewy",
                "ShellExperienceHost", "FlyoutMaterial"),
            _ => ("Microsoft.Windows.StartMenuExperienceHost_cw5n1h2txyewy", "Microsoft.Windows.StartMenuExperienceHost_cw5n1h2txyewy",
                "StartMenuExperienceHost", "StartMaterial")
        };
        this.appearance = appearance;
        insetAppearance = inset;
        popupAppearance = popup;
        SetAppearance(appearance);
        if (!NativeMaterial.IsAvailable) return;
        var caption = "DesktopGlass." + relay + ".Control" + NativeMaterial.Suffix;
        CreateHandle(new CreateParams { Caption = caption,
            Style = unchecked((int)0x80000000), ExStyle = 0x08000080 });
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
            connecting = null;
            if (connected is not null) PublishMode();
        }
        if (connected is { HasExited: true })
        {
            CloseGlassMapping();
            connected.Dispose();
            connected = null;
            panelBounds = null;
        }
        if (connected is null && connecting is null) connecting = Task.Run(ConnectVisiblePanel);
        if (connected is null) return;
        if (readingPanel is { IsCompleted: true } observed)
        {
            var (panel, luminance, frame) = observed.IsCompletedSuccessfully ? observed.Result : default;
            var bounds = panel is not null && ShellReader.OwnerProcessId(panel.Handle) == (uint)connected.Id
                ? (Rectangle?)panel.Bounds : null;
            if (bounds != panelBounds)
            {
                automaticTone.Observe(null, Environment.TickCount64);
                panelBounds = bounds;
                PublishMode();
            }
            if (!flyouts && appearance.TextTone == TextTone.Auto)
            {
                var tone = automaticTone.Observe(bounds.HasValue ? luminance : null, Environment.TickCount64);
                if (tone != publishedTone && Set("BackdropTone", (int)tone)) publishedTone = tone;
            }
            if (!taskbar && bounds.HasValue && frame is not null)
                PublishGlass(frame);
            readingPanel = null;
        }
        if (readingPanel is null)
        {
            var automatic = appearance.TextTone == TextTone.Auto;
            readingPanel = Task.Run<(ShellWindow? Panel, float? Luminance, byte[]? Glass)>(() =>
            {
                var panel = ReadPanel();
                if (panel is null || !flyouts && !ShellReader.OwnsPoint(panel,
                    new(panel.Bounds.Left + panel.Bounds.Width / 2, panel.Bounds.Top + panel.Bounds.Height / 2)))
                    return (panel, null, null);
                return (panel, automatic && !flyouts ? BackdropCapture.Sample(panel.Bounds) : null,
                    taskbar ? null : BackdropCapture.CaptureGlass(panel));
            });
        }
    }

    private void PublishGlass(byte[] frame)
    {
        if (glassView == IntPtr.Zero)
        {
            if (glassMappingPath is null)
            {
                if (NativeMaterial.DeriveAppContainerSidFromAppContainerName(packageFamily, out var package) < 0) return;
                try
                {
                    var path = new StringBuilder(512);
                    if (!GetAppContainerNamedObjectPath(IntPtr.Zero, package, (uint)path.Capacity, path, out _))
                    {
                        Set("GlassTransport", -100 - Marshal.GetLastWin32Error());
                        return;
                    }
                    glassMappingPath = path + @"\DesktopGlass.EdgePixels" + NativeMaterial.Suffix;
                }
                finally { NativeMaterial.FreeSid(package); }
            }
            var mapping = OpenFileMapping(2, false, glassMappingPath);
            if (mapping.IsInvalid)
            {
                Set("GlassTransport", -1000 - Marshal.GetLastWin32Error());
                mapping.Dispose();
                return;
            }
            var view = MapViewOfFile(mapping, 2, 0, 0, UIntPtr.Zero);
            if (view == IntPtr.Zero) { mapping.Dispose(); return; }
            glassMapping = mapping;
            glassView = view;
        }
        Marshal.WriteInt32(glassView, unchecked(++glassSequence));
        Thread.MemoryBarrier();
        Marshal.WriteInt32(glassView, 4, frame.Length);
        Marshal.Copy(frame, 0, glassView + 8, frame.Length);
        Thread.MemoryBarrier();
        Marshal.WriteInt32(glassView, unchecked(++glassSequence));
        Set("GlassTransport", frame.Length);
    }

    private void CloseGlassMapping()
    {
        if (glassView != IntPtr.Zero) UnmapViewOfFile(glassView);
        glassView = IntPtr.Zero;
        glassMapping?.Dispose();
        glassMapping = null;
    }

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool GetAppContainerNamedObjectPath(IntPtr token, IntPtr sid, uint length,
        StringBuilder path, out uint actualLength);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern SafeFileHandle OpenFileMapping(uint access, bool inherit, string name);
    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern IntPtr MapViewOfFile(SafeFileHandle file, uint access, uint offsetHigh, uint offsetLow, UIntPtr size);
    [DllImport("kernel32.dll")]
    private static extern bool UnmapViewOfFile(IntPtr address);

    private void PublishMode()
    {
        var useAcrylic = appearance.Material is Material.Frost or Material.Contrast;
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

    private ShellWindow? ReadPanel() => area switch
    {
        ShellArea.Taskbar => ShellReader.ReadVisiblePrimaryTaskbar(),
        ShellArea.Flyouts => ShellReader.ReadVisibleSystemPanel(),
        ShellArea.Search => ShellReader.ReadVisibleSearch(),
        _ => ShellReader.ReadVisibleStart()
    };

    private async Task<Process?> ConnectVisiblePanel()
    {
        var panel = ReadPanel();
        if (panel is null) return null;
        var pid = ShellReader.OwnerProcessId(panel.Handle);
        var now = Environment.TickCount64;
        if (pid == 0 || (pid == attemptedPid && now < nextConnectionAttempt)) return null;
        attemptedPid = pid;
        nextConnectionAttempt = now + 5000;
        Process? start = null;
        try
        {
            start = Process.GetProcessById((int)pid);
            var windows = Environment.GetFolderPath(Environment.SpecialFolder.Windows);
            var expected = taskbar ? Path.Combine(windows, "explorer.exe") :
                Path.Combine(windows, "SystemApps", hostDirectory, hostName + ".exe");
            using var current = Process.GetCurrentProcess();
            if (start.SessionId != current.SessionId || !SamePath(start.MainModule?.FileName, expected))
                return null;

            if (NativeMaterial.Provision(packageFamily) is not { } path) return null;
            var loaded = FindComponent(start, path);
            if (!loaded)
            {
                var library = NativeLibrary.Load(path);
                try
                {
                    var connect = Marshal.GetDelegateForFunctionPointer<ConnectMaterial>(
                        NativeLibrary.GetExport(library, "ConnectStartMaterial"));
                    Marshal.ThrowExceptionForHR(connect(pid));
                }
                finally { NativeLibrary.Free(library); }
                for (var attempt = 0; attempt < 8 && !start.HasExited; attempt++)
                {
                    await Task.Delay(225).ConfigureAwait(false);
                    if (FindComponent(start, path))
                    {
                        loaded = true;
                        break;
                    }
                }
            }
            if (!loaded) return null;
            var connection = start;
            start = null;
            return connection;
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or Win32Exception
            or InvalidOperationException or COMException or ArgumentException or DllNotFoundException
            or EntryPointNotFoundException or BadImageFormatException)
        {
            Trace.TraceWarning($"Start menu material: {error.Message}");
            return null;
        }
        finally { start?.Dispose(); }
    }

    private bool FindComponent(Process start, string path)
    {
        start.Refresh();
        foreach (ProcessModule module in start.Modules)
        {
            using (module)
            {
                if (module.ModuleName.StartsWith("windows-11-start-menu-styler_", StringComparison.OrdinalIgnoreCase))
                    throw new InvalidOperationException("An existing Start Menu Styler session owns the menu.");
                if (taskbar && (module.ModuleName.StartsWith("windows-11-taskbar-styler_", StringComparison.OrdinalIgnoreCase) ||
                    string.Equals(module.ModuleName, "ExplorerTAP.dll", StringComparison.OrdinalIgnoreCase)))
                    throw new InvalidOperationException("An existing taskbar styler owns the taskbar.");
                if (!string.Equals(module.ModuleName, NativeMaterial.ComponentName, StringComparison.OrdinalIgnoreCase)) continue;
                if (!SamePath(module.FileName, path) || !NativeMaterial.HasExpectedImage(module.FileName))
                    throw new InvalidOperationException("An incompatible DesktopGlass Start component is already loaded.");
                return true;
            }
        }
        return false;
    }

    private static bool SamePath(string? first, string second) =>
        string.Equals(first, second, StringComparison.OrdinalIgnoreCase);

    public void Dispose()
    {
        if (disposed) return;
        disposed = true;
        timer.Dispose();
        CloseGlassMapping();
        if (Handle != IntPtr.Zero)
        {
            RemoveProp(Handle, PropertyPrefix + "Mode");
            DestroyHandle();
        }
        connected?.Dispose();
        if (connecting is { } pending)
            _ = pending.ContinueWith(task => task.Result?.Dispose(), CancellationToken.None,
                TaskContinuationOptions.OnlyOnRanToCompletion, TaskScheduler.Default);
    }

    [UnmanagedFunctionPointer(CallingConvention.Winapi)]
    private delegate int ConnectMaterial(uint processId);

    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern bool SetProp(IntPtr window, string key, IntPtr value);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern IntPtr RemoveProp(IntPtr window, string key);
}
