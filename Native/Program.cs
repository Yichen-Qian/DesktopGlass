using System.Text.Json;
using System.Runtime.InteropServices;
using Microsoft.Win32;

namespace DesktopGlass;

internal static class Program
{
    private const string QuitEventName = @"Local\DesktopGlass.Quit";

    [STAThread]
    private static void Main(string[] args)
    {
        if (args.Length != 0 && args[0] == "--watch-widget")
        {
            WidgetWatchdog.Run(args);
            return;
        }
        Application.SetHighDpiMode(HighDpiMode.PerMonitorV2);
        Application.EnableVisualStyles();
        Application.SetCompatibleTextRenderingDefault(false);
        if (args.Length == 1 && args[0] == "--quit")
        {
            if (EventWaitHandle.TryOpenExisting(QuitEventName, out var running))
            {
                using (running) running.Set();
            }
            return;
        }
        if (args.Length == 2 && args[0] == "--probe")
        {
            var windows = ShellReader.VisibleWindows();
            if (Task.Run(() => ShellReader.ReadVisibleStart()).GetAwaiter().GetResult() is { } start)
                windows.Add(start);
            if (Task.Run(ShellReader.ReadVisibleSearch).GetAwaiter().GetResult() is { } search)
                windows.Add(search);
            var data = Task.Run(() => windows.Select(window => new
            {
                Surface = window.Surface.ToString(),
                window.Host,
                window.Bounds,
                Opacity = NativeTranslucency.ReadOpacity(window.Handle),
                Controls = ShellReader.ReadControls(window)
            }).ToArray()).GetAwaiter().GetResult();
            File.WriteAllText(args[1], JsonSerializer.Serialize(data, new JsonSerializerOptions { WriteIndented = true }));
            return;
        }
        if (args.Length == 2 && args[0] == "--check")
        {
            Check(args[1]);
            return;
        }
        if (args.Length == 2 && args[0] is "--start-proof" or "--search-proof")
        {
            Environment.ExitCode = CheckStart(args[1], args[0] == "--search-proof");
            return;
        }
        if (args.Length == 2 && args[0] == "--start-optics-proof")
        {
            Environment.ExitCode = CheckStartOptics(args[1]);
            return;
        }

        if (args.Length == 2 && args[0] == "--exercise")
        {
            Exercise(args[1]);
            return;
        }
        using var guard = new Mutex(true, @"Local\DesktopGlass.Tray", out var firstInstance);
        if (!firstInstance) return;
        using var quit = new EventWaitHandle(false, EventResetMode.AutoReset, QuitEventName);
        var path = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
            "DesktopGlass", "settings.json");
        using var tray = new TrayApp(path, quit);
        Application.Run(tray);
    }

    private static void Exercise(string path)
    {
        var observations = new Dictionary<string, object>(StringComparer.OrdinalIgnoreCase);
        var limit = Environment.TickCount64 + 75000;
        File.WriteAllText(path, "[]");
        while (Environment.TickCount64 < limit && observations.Count == 0)
        {
            foreach (var window in ShellReader.VisibleWindows())
            {
                if (observations.ContainsKey(window.Host)) continue;
                var controls = Task.Run(() => ShellReader.ReadControls(window)).GetAwaiter().GetResult();
                var point = new Point(window.Bounds.Left + window.Bounds.Width / 2,
                    window.Bounds.Top + window.Bounds.Height / 2);
                if (!ShellReader.OwnsPoint(window, point)) continue;
                using var before = Capture(window.Bounds);
                using var layer = new GlassLayer();
                layer.Paint(window, controls, Preferences.Default.For(window.Surface), Point.Empty, true);
                DwmFlush();
                using var after = Capture(window.Bounds);
                if (!ShellReader.OwnsPoint(window, point)) continue;
                var (changedRim, changedOutside) = layer.MeasureScreenChanges(before, after);
                observations[window.Host] = new
                {
                    Surface = window.Surface.ToString(), window.Host, window.Bounds.Width, window.Bounds.Height,
                    Controls = controls.Length, LayerAboveShell = layer.IsAbove(window.Handle),
                    ChangedRimSamples = changedRim, ChangedOutsideRimSamples = changedOutside,
                    ShellStillReceivesHit = ShellReader.OwnsPoint(window, point)
                };
                File.WriteAllText(path, JsonSerializer.Serialize(observations.Values));
            }
            Application.DoEvents();
            Thread.Sleep(110);
        }

    }

    private static int CheckStart(string directory, bool search)
    {
        Directory.CreateDirectory(directory);
        var limit = Environment.TickCount64 + 130000;
        while (Environment.TickCount64 < limit)
        {
            var panel = Task.Run(() => search ? ShellReader.ReadVisibleSearch() : ShellReader.ReadVisibleStart(requirePinned: true))
                .GetAwaiter().GetResult();
            if (panel is not null && ShellReader.IsVisibleAndUncloaked(panel.Handle))
            {
                var hit = new Point(panel.Bounds.X + panel.Bounds.Width / 4, panel.Bounds.Y + panel.Bounds.Height / 2);
                if (ShellReader.OwnsPoint(panel, hit))
                {
                    var opacity = NativeTranslucency.ReadOpacity(panel.Handle);
                    using var live = Capture(panel.Bounds);
                    live.Save(Path.Combine(directory, "menu.png"));
                    var controls = Task.Run(() => ShellReader.ReadControls(panel)).GetAwaiter().GetResult();
                    SaveResult(new { panel.Host, panel.Bounds, WindowOpacity = opacity, ReceivesHit = true, Controls = controls });
                    return opacity is null or 255 ? 0 : 2;
                }
            }
            Thread.Sleep(100);
        }
        SaveResult(new { Error = search ? "No verified Search view in the observation window." :
            "No verified Start menu pinned page in the observation window." });
        return 1;

        void SaveResult(object value) => File.WriteAllText(Path.Combine(directory, "result.json"),
            JsonSerializer.Serialize(value, new JsonSerializerOptions { WriteIndented = true }));
    }

    private static Bitmap Capture(Rectangle bounds)
    {
        var image = new Bitmap(bounds.Width, bounds.Height);
        try
        {
            using var graphics = Graphics.FromImage(image);
            var screen = GetDC(IntPtr.Zero);
            if (screen == IntPtr.Zero)
                throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
            try
            {
                var target = graphics.GetHdc();
                try
                {
                    if (!BitBlt(target, 0, 0, bounds.Width, bounds.Height, screen, bounds.X, bounds.Y, 0x40CC0020))
                        throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
                }
                finally { graphics.ReleaseHdc(target); }
            }
            finally { ReleaseDC(IntPtr.Zero, screen); }
            return image;
        }
        catch
        {
            image.Dispose();
            throw;
        }
    }

    private static int CheckStartOptics(string directory)
    {
        Directory.CreateDirectory(directory);
        var panel = Task.Run(() => ShellReader.ReadVisibleStart(requirePinned: true)).GetAwaiter().GetResult();
        if (panel is null) return 1;
        var controls = Task.Run(() => ShellReader.ReadControls(panel)).GetAwaiter().GetResult();
        var point = new Point(panel.Bounds.Left + panel.Bounds.Width / 4, panel.Bounds.Top + panel.Bounds.Height / 2);
        if (!ShellReader.OwnsPoint(panel, point)) return 2;

        using var layer = new GlassLayer();
        var material = Appearance.Preset(Surface.Start, Material.Clear);
        var results = new List<object>();
        var visible = true;
        using var baseline = Capture(panel.Bounds);
        baseline.Save(Path.Combine(directory, "baseline.png"));
        var pointerOne = new Point(panel.Bounds.Left + panel.Bounds.Width / 5, panel.Bounds.Top + 3);
        var pointerTwo = new Point(panel.Bounds.Left + panel.Bounds.Width * 4 / 5, panel.Bounds.Top + 3);
        Draw("refraction", GlassFinish.Refraction, Point.Empty);
        Draw("highlight", GlassFinish.Highlight, Point.Empty);
        Draw("pointer-left", GlassFinish.Pointer, pointerOne);
        Draw("pointer-right", GlassFinish.Pointer, pointerTwo);
        File.WriteAllText(Path.Combine(directory, "result.json"), JsonSerializer.Serialize(new
        {
            panel.Bounds, StartStillReceivesHit = ShellReader.OwnsPoint(panel, point),
            WindowOpacity = NativeTranslucency.ReadOpacity(panel.Handle), VisibleAtEveryStage = visible, Stages = results
        }, new JsonSerializerOptions { WriteIndented = true }));
        return ShellReader.OwnsPoint(panel, point) && visible ? 0 : 3;

        void Draw(string name, GlassFinish finish, Point cursor)
        {
            layer.Paint(panel, controls, material, cursor, false, finish);
            layer.RaiseAbove(panel.Handle);
            DwmFlush();
            using var captured = Capture(panel.Bounds);
            captured.Save(Path.Combine(directory, name + ".png"));
            var changes = layer.MeasureScreenChanges(baseline, captured);
            var rendered = layer.CountRenderedSamples();
            visible &= rendered > 20 && changes.ChangedRim > 12;
            results.Add(new { Name = name, Rendered = rendered, AboveNativeWindow = layer.IsAbove(panel.Handle),
                changes.ChangedRim, changes.ChangedOutside });
        }
    }

    [DllImport("dwmapi.dll")]
    private static extern int DwmFlush();
    [DllImport("user32.dll", SetLastError = true)]
    private static extern IntPtr GetDC(IntPtr handle);
    [DllImport("user32.dll")]
    private static extern int ReleaseDC(IntPtr handle, IntPtr dc);
    [DllImport("gdi32.dll", SetLastError = true)]
    private static extern bool BitBlt(IntPtr target, int x, int y, int width, int height,
        IntPtr source, int sourceX, int sourceY, uint operation);

    private static void Check(string directory)
    {
        Directory.CreateDirectory(directory);
        CheckStartTone();
        CheckSharedRim();
        var configuration = Preferences.Default;
        var runAtLogin = false;
        using var form = new SettingsForm(() => configuration, (surface, appearance) =>
            configuration = configuration.With(surface, appearance), () => runAtLogin, value => runAtLogin = value,
            (surface, slot, appearance) => configuration = configuration.SaveConfiguration(surface, slot, appearance));
        form.Show();
        Application.DoEvents();
        form.Refresh();
        using (var image = new Bitmap(form.Width, form.Height))
        {
            form.DrawToBitmap(image, new(Point.Empty, form.Size));
            image.Save(Path.Combine(directory, "settings.png"));
        }
        void Select(string name) => Controls(form).OfType<Button>().Single(button => button.Text == name).PerformClick();
        void SavePreview(string name)
        {
            using var image = new Bitmap(form.Width, form.Height);
            form.DrawToBitmap(image, new(Point.Empty, form.Size));
            image.Save(Path.Combine(directory, name));
        }
        Select("开始菜单");
        var shared = Controls(form).OfType<Label>().Single(label => label.AccessibleName == "共用设置的系统面板");
        if (new[] { "小组件", "快速设置", "媒体控件", "通知", "日历", "搜索" }.Any(panel => !shared.Text.Contains(panel)))
            throw new InvalidOperationException("The Start settings page must list every shared panel.");
        var glass = Controls(form).OfType<Button>().Single(button => button.Text == "玻璃");
        var darkText = Controls(form).OfType<Button>().Single(button => button.AccessibleName == "字体颜色深色");
        form.PerformLayout();
        if (!glass.Visible || glass.Right > glass.Parent!.ClientSize.Width)
            throw new InvalidOperationException("Glass preset is outside the Start settings layout.");
        if (!darkText.Visible || !form.ClientRectangle.Contains(form.RectangleToClient(darkText.RectangleToScreen(darkText.ClientRectangle))))
            throw new InvalidOperationException("Start text color is outside the settings layout.");
        darkText.PerformClick();
        glass.PerformClick();
        if (configuration.Start.Material != Material.Glass || configuration.Start.TextTone != TextTone.Dark ||
            configuration.Taskbar.TextTone != TextTone.Auto)
            throw new InvalidOperationException("Start text tone must be independent of the material and taskbar.");
        Measure("边缘折射").Value = 41;
        if (configuration.Start.Refraction != 41 || configuration.Taskbar.Refraction != 80 ||
            configuration.Start.Material != Material.Glass)
            throw new InvalidOperationException("Per-surface setting did not update independently.");
        SavePreview("start-settings.png");
        SettingsForm.ValueField Measure(string name) => Controls(form).OfType<SettingsForm.ValueField>()
            .Single(number => number.AccessibleName == name + "数值");
        foreach (var (tab, imageName, opacity, strength) in new[]
        {
            ("开始菜单展开文件夹", "folder-settings.png", 61, 32),
            ("隐藏托盘", "tray-settings.png", 34, 63)
        })
        {
            Select(tab);
            form.PerformLayout();
            if (Measure("底色不透明度").Value != 0 ||
                Measure("边缘透明度").Value != (tab == "开始菜单展开文件夹" ? 65 : 64) ||
                Measure("边缘折射").Value != (tab == "开始菜单展开文件夹" ? 78 : 74) ||
                Measure("模糊").Value != (tab == "开始菜单展开文件夹" ? 3 : 1))
                throw new InvalidOperationException(tab + " glass preset differs from the agreed default.");
            Controls(form).OfType<Button>().Single(button => button.Text == "清透").PerformClick();
            if (Measure("底色不透明度").Value != 0)
                throw new InvalidOperationException(tab + " clear preset must use zero tint.");
            glass.PerformClick();
            foreach (var control in new Control[] { Measure("底色不透明度"), Measure("边缘透明度"), Measure("边缘折射"), Measure("模糊"), glass })
                if (!control.Visible || !form.ClientRectangle.Contains(form.RectangleToClient(control.RectangleToScreen(control.ClientRectangle))))
                    throw new InvalidOperationException(tab + " appearance settings are outside the layout.");
            Measure("底色不透明度").Value = opacity;
            Measure("边缘折射").Value = strength;
            SavePreview(imageName);
        }
        if (configuration.Start is not { Material: Material.Glass, Refraction: 41 } ||
            configuration.Folder is not { BodyOpacity: 61, Refraction: 32 } ||
            configuration.Tray is not { BodyOpacity: 34, Refraction: 63 } || configuration.Taskbar != Preferences.Default.Taskbar)
            throw new InvalidOperationException("The four appearance settings must be independent.");
        var savePath = Path.Combine(directory, "test-settings.json");
        configuration.Save(savePath);
        if (Preferences.Load(savePath) != configuration) throw new InvalidOperationException("Preferences round-trip failed.");
        var legacyJson = System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(savePath));
        legacyJson!["Start"]!.AsObject().Remove("TextTone");
        legacyJson.AsObject().Remove("Folder");
        legacyJson.AsObject().Remove("Tray");
        legacyJson["Start"]!["FolderOpacity"] = 61;
        legacyJson["Start"]!["FolderRefraction"] = 32;
        legacyJson["Start"]!["FolderTint"] = unchecked((int)0xFF263348);
        File.WriteAllText(savePath, legacyJson.ToJsonString());
        var migrated = Preferences.Load(savePath);
        if (migrated.Start.TextTone != TextTone.Auto || migrated.Tray != Preferences.Default.Tray ||
            migrated.Folder is not { BodyOpacity: 61, Refraction: 32, Tint: unchecked((int)0xFF263348) })
            throw new InvalidOperationException("Older preferences must migrate the folder settings and default the new tray.");
        var reset = Controls(form).OfType<Button>().Single(button => button.Text == "恢复默认");
        if (reset.Bottom > reset.Parent!.ClientSize.Height)
            throw new InvalidOperationException("Reset is outside the Start settings layout.");
        foreach (var tab in new[] { "隐藏托盘", "开始菜单展开文件夹", "开始菜单" })
        {
            Select(tab);
            reset.PerformClick();
        }
        if (configuration != Preferences.Default) throw new InvalidOperationException("Reset failed.");
        Select("任务栏");
        var startup = Controls(form).OfType<CheckBox>().Single(control => control.Text == "开机启动");
        startup.Checked = true;
        if (!runAtLogin) throw new InvalidOperationException("The startup setting did not enable.");
        startup.Checked = false;
        if (runAtLogin) throw new InvalidOperationException("The startup setting did not disable.");
        if (darkText.Visible || Measure("底色不透明度").Visible)
            throw new InvalidOperationException("Start controls leaked into taskbar settings.");
        Select("隐藏托盘");
        if (!shared.Text.Contains("电源菜单") || !shared.Text.Contains("任务栏应用及空白处右键菜单"))
            throw new InvalidOperationException("The tray settings page must list all three shared menus.");
        var slots = Controls(form).OfType<ComboBox>().Single(control => control.AccessibleName == "已保存的配置");
        var apply = Controls(form).OfType<Button>().Single(button => button.Text == "应用配置");
        for (var slot = 0; slot < Preferences.ConfigurationLimit; slot++)
        {
            Measure("模糊").Value = slot + 5;
            Controls(form).OfType<Button>().Single(button => button.Text == "保存配置").PerformClick();
            if (configuration.Saved(Surface.Tray, slot)?.Blur != slot + 5 || slots.SelectedIndex != slot)
                throw new InvalidOperationException("The saved configuration did not get the next number.");
        }
        slots.SelectedIndex = 1;
        apply.PerformClick();
        if (configuration.Tray.Blur != 6 || configuration.Saved(Surface.Folder, 0) is not null)
            throw new InvalidOperationException("A stored configuration did not apply independently.");
        Measure("模糊").Value = 17;
        Controls(form).OfType<Button>().Single(button => button.Text == "覆盖配置 2").PerformClick();
        configuration.Save(savePath);
        var saved = Preferences.Load(savePath);
        if (saved.Saved(Surface.Tray, 1)?.Blur != 17 || saved.Saved(Surface.Tray, 2)?.Blur != 7 ||
            saved.Configurations?[Surface.Tray].Length != Preferences.ConfigurationLimit)
            throw new InvalidOperationException("Saved configuration capacity or persistence is incorrect.");
        SavePreview("saved-configurations.png");
        form.Close();
        if (form.IsDisposed || form.Visible) throw new InvalidOperationException("Settings must close to the tray.");
        File.WriteAllText(Path.Combine(directory, "checks.txt"), "settings, glass defaults, five configuration slots, startup switch, persistence, reset, close to tray, fast tone switching, shared optics: OK");

        static IEnumerable<Control> Controls(Control root) =>
            root.Controls.Cast<Control>().SelectMany(child => Controls(child).Prepend(child));
    }

    private static void CheckSharedRim()
    {
        var panel = new Rectangle(24, 24, 130, 92);
        var capture = Rectangle.Inflate(panel, 24, 24);
        using var backdrop = new Bitmap(capture.Width, capture.Height, System.Drawing.Imaging.PixelFormat.Format32bppRgb);
        using (var paint = Graphics.FromImage(backdrop)) paint.Clear(Color.FromArgb(82, 132, 182));
        using var rim = new Bitmap(panel.Width, panel.Height, System.Drawing.Imaging.PixelFormat.Format32bppPArgb);
        var appearance = Preferences.Default.Tray;
        var edge = new Point(panel.Left + 44, panel.Top);
        if (!NativeGlassRenderer.Render(rim, backdrop, panel, capture, 1, GlassPainter.PanelRadius, edge, GlassFinish.Pointer, appearance) ||
            rim.GetPixel(44, 1).A < 36 || rim.GetPixel(0, 0).A != 0 || rim.GetPixel(65, 46).A != 0)
            throw new InvalidOperationException("The shared optical renderer must draw a clipped rim with a clear center.");
    }

    private static void CheckStartTone()
    {
        var tracker = new StartToneTracker();
        Expect(.40f, 0, TextTone.Dark);
        Expect(.02f, 250, TextTone.Dark);
        Expect(.42f, 500, TextTone.Dark);
        Expect(.02f, 750, TextTone.Dark);
        Expect(.20f, 1000, TextTone.Dark);
        Expect(.02f, 1250, TextTone.Dark);
        Expect(.02f, 1370, TextTone.Light);
        Expect(.21f, 2500, TextTone.Light);
        Expect(.45f, 2750, TextTone.Light);
        Expect(null, 3000, TextTone.Light);
        Expect(.45f, 3250, TextTone.Light);
        Expect(.45f, 3370, TextTone.Dark);

        void Expect(float? value, long sampleAt, TextTone expected)
        {
            if (tracker.Observe(value, sampleAt) != expected)
                throw new InvalidOperationException($"Unexpected Start text tone at {sampleAt} ms.");
        }
    }
}

internal sealed class TrayApp : ApplicationContext
{
    private const string RunKey = @"Software\Microsoft\Windows\CurrentVersion\Run";
    private const string RunValue = "DesktopGlass";
    private readonly string path;
    private readonly NotifyIcon icon;
    private readonly Icon? trayIcon;
    private readonly ContextMenuStrip menu = new();
    private readonly SettingsForm settings;
    private readonly ShellEffects effects;
    private readonly StartMaterialSession startMaterial, searchMaterial, taskbarMaterial, flyoutMaterial;
    private readonly System.Windows.Forms.Timer saveTimer = new() { Interval = 350 };
    private readonly System.Windows.Forms.Timer quitTimer = new() { Interval = 120 };
    private Preferences preferences;
    private bool dirty;

    public TrayApp(string path, EventWaitHandle quit)
    {
        this.path = path;
        preferences = Preferences.Load(path);
        settings = new(() => preferences, UpdateSettings, ReadStartup, UpdateStartup, SaveConfiguration);
        taskbarMaterial = new(preferences.Taskbar, taskbar: true, inset: preferences.Tray, popup: preferences.Tray);
        flyoutMaterial = new(preferences.Start, flyouts: true, popup: preferences.Tray);
        effects = new(() => preferences, () => taskbarMaterial.NativeTaskbarReady);
        startMaterial = new(preferences.Start, inset: preferences.Folder, popup: preferences.Tray);
        searchMaterial = new(preferences.Start, search: true);
        menu.Items.Add("设置", null, (_, _) =>
        {
            settings.RefreshValues();
            settings.Show();
            settings.Activate();
        });
        menu.Items.Add("退出", null, (_, _) => ExitThread());
        trayIcon = Icon.ExtractAssociatedIcon(Environment.ProcessPath!);
        icon = new NotifyIcon { Text = "桌面外观", Icon = trayIcon ?? SystemIcons.Application,
            ContextMenuStrip = menu, Visible = true };
        icon.MouseDoubleClick += (_, args) =>
        {
            if (args.Button == MouseButtons.Left)
            {
                settings.RefreshValues();
                settings.Show();
                settings.Activate();
            }
        };
        saveTimer.Tick += (_, _) => Save();
        quitTimer.Tick += (_, _) =>
        {
            if (quit.WaitOne(0)) ExitThread();
        };
        quitTimer.Start();
    }

    private static string StartupCommand => $"\"{Environment.ProcessPath}\"";

    private static bool ReadStartup()
    {
        using var key = Registry.CurrentUser.OpenSubKey(RunKey);
        return string.Equals(key?.GetValue(RunValue) as string, StartupCommand, StringComparison.OrdinalIgnoreCase);
    }

    private void UpdateStartup(bool enabled)
    {
        try
        {
            using var key = Registry.CurrentUser.CreateSubKey(RunKey);
            if (enabled) key.SetValue(RunValue, StartupCommand, RegistryValueKind.String);
            else key.DeleteValue(RunValue, throwOnMissingValue: false);
        }
        catch (Exception error) when (error is UnauthorizedAccessException or IOException or System.Security.SecurityException)
        {
            settings.RefreshValues();
            MessageBox.Show(settings, "无法保存开机启动设置。", "桌面外观", MessageBoxButtons.OK, MessageBoxIcon.Warning);
        }
    }

    private void UpdateSettings(Surface surface, Appearance update)
    {
        preferences = preferences.With(surface, update);
        effects.InvalidateMaterial();
        if (surface == Surface.Start)
        {
            startMaterial.SetAppearance(update);
            searchMaterial.SetAppearance(update);
            flyoutMaterial.SetAppearance(update);
        }
        else if (surface == Surface.Folder) startMaterial.SetInsetAppearance(update);
        else if (surface == Surface.Tray)
        {
            taskbarMaterial.SetInsetAppearance(update);
            taskbarMaterial.SetPopupAppearance(update);
            startMaterial.SetPopupAppearance(update);
            flyoutMaterial.SetPopupAppearance(update);
        }
        else taskbarMaterial.SetAppearance(update);
        dirty = true;
        saveTimer.Stop();
        saveTimer.Start();
    }

    private void SaveConfiguration(Surface surface, int slot, Appearance appearance)
    {
        preferences = preferences.SaveConfiguration(surface, slot, appearance);
        dirty = true;
        Save();
    }

    private void Save()
    {
        saveTimer.Stop();
        if (!dirty) return;
        try { preferences.Save(path); dirty = false; }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            icon.ShowBalloonTip(4000, "桌面外观", "无法保存外观设置。", ToolTipIcon.Warning);
        }
    }

    protected override void ExitThreadCore()
    {
        quitTimer.Stop();
        Save();
        icon.Visible = false;
        effects.Dispose();
        startMaterial.Dispose();
        searchMaterial.Dispose();
        taskbarMaterial.Dispose();
        flyoutMaterial.Dispose();
        settings.Dispose();
        base.ExitThreadCore();
    }

    protected override void Dispose(bool disposing)
    {
        if (disposing)
        {
            icon.Dispose();
            trayIcon?.Dispose();
            menu.Dispose();
            saveTimer.Dispose();
            quitTimer.Dispose();
            effects.Dispose();
            startMaterial.Dispose();
            searchMaterial.Dispose();
            taskbarMaterial.Dispose();
            flyoutMaterial.Dispose();
        }
        base.Dispose(disposing);
    }
}

internal sealed class ShellEffects : IDisposable
{
    private sealed class Entry
    {
        public required ShellWindow Window { get; set; }
        public required GlassLayer Layer { get; init; }
        public ShellControl[] Controls { get; set; } = [];
        public bool Dirty { get; set; } = true;
    }

    private readonly Func<Preferences> settings;
    private readonly Func<bool> nativeTaskbar;
    private readonly System.Windows.Forms.Timer frames = new() { Interval = 32 };
    private readonly Dictionary<IntPtr, Entry> active = [];
    // Keep the body in place while an automatically hidden taskbar is off-screen.
    private readonly Dictionary<IntPtr, NativeTranslucency> bodies = [];
    private Task<(ShellWindow Window, ShellControl[] Controls)[]>? query;
    private readonly WidgetEffect widgets = new();
    private long nextWindowScan, nextControlScan, nextMaterialRefresh, nextTaskbarBodyScan;
    private bool disposed;

    public ShellEffects(Func<Preferences> settings, Func<bool> nativeTaskbar)
    {
        this.settings = settings;
        this.nativeTaskbar = nativeTaskbar;
        frames.Tick += (_, _) => Draw();
        frames.Start();
    }

    public void InvalidateMaterial()
    {
        foreach (var entry in active.Values) entry.Dirty = true;
        nextTaskbarBodyScan = 0;
    }

    private void Draw()
    {
        var now = Environment.TickCount64;
        var scanWindows = now >= nextWindowScan;
        if (scanWindows)
        {
            nextWindowScan = now + 105;
            var visible = ShellReader.VisibleWindows();
            foreach (var old in active.Keys.Where(handle => !visible.Exists(window => window.Handle == handle)).ToArray())
                Remove(old);
            foreach (var window in visible)
            {
                if (active.TryGetValue(window.Handle, out var entry))
                {
                    if (entry.Window == window) continue;
                    entry.Window = window;
                    entry.Controls = [];
                    entry.Dirty = true;
                    nextControlScan = 0;
                }
                else
                {
                    try { active.Add(window.Handle, new() { Window = window, Layer = new() }); }
                    catch (System.ComponentModel.Win32Exception) { continue; }
                    nextControlScan = 0;
                }
            }
        }
        if (query is { IsCompleted: true })
        {
            if (query.IsCompletedSuccessfully)
            {
                foreach (var (window, controls) in query.Result)
                {
                    if (!active.TryGetValue(window.Handle, out var entry) || entry.Window != window ||
                        entry.Controls.SequenceEqual(controls)) continue;
                    entry.Controls = controls;
                    entry.Dirty = true;
                }
            }
            query = null;
        }
        if (query is null && active.Count > 0 && now >= nextControlScan)
        {
            var windows = active.Values.Select(entry => entry.Window).ToArray();
            nextControlScan = now + 720;
            query = Task.Run(() => windows.Select(window => (window, ShellReader.ReadControls(window))).ToArray());
        }
        if (now >= nextMaterialRefresh)
        {
            nextMaterialRefresh = now + 1100;
            InvalidateMaterial();
        }

        var mouse = Cursor.Position;
        var preferences = settings();
        widgets.Draw(now, preferences.Start, mouse);
        if (now >= nextTaskbarBodyScan)
        {
            nextTaskbarBodyScan = now + 1000;
            ApplyTaskbarBodies(preferences.Taskbar);
        }
        foreach (var entry in active.Values.ToArray())
        {
            try
            {
                var appearance = preferences.For(entry.Window.Surface);
                entry.Layer.Paint(entry.Window, entry.Controls, appearance, mouse, entry.Dirty);
                if (scanWindows) entry.Layer.RaiseAbove(entry.Window.Handle);
                entry.Dirty = false;
            }
            catch (Exception error) when (error is System.ComponentModel.Win32Exception or
                System.Runtime.InteropServices.ExternalException)
            {
                Remove(entry.Window.Handle);
                nextWindowScan = now + 1000;
            }
        }
    }

    private void ApplyTaskbarBodies(Appearance appearance)
    {
        if (nativeTaskbar())
        {
            foreach (var old in bodies.Values) old.Dispose();
            bodies.Clear();
            return;
        }
        var opacity = appearance.Material switch
        {
            Material.Contrast => (byte)228,
            Material.Frost => (byte)195,
            _ => (byte)180
        };
        var taskbars = ShellReader.TaskbarHandles().ToHashSet();
        foreach (var stale in bodies.Keys.Where(handle => !taskbars.Contains(handle)).ToArray())
        {
            bodies[stale].Dispose();
            bodies.Remove(stale);
        }
        foreach (var handle in taskbars)
        {
            if (!bodies.TryGetValue(handle, out var body)) body = NativeTranslucency.TryCreate(handle);
            if (body is null) continue;
            if (body.Apply(opacity))
            {
                bodies[handle] = body;
            }
            else
            {
                body.Dispose();
                bodies.Remove(handle);
            }
        }
    }

    private void Remove(IntPtr handle)
    {
        if (active.Remove(handle, out var entry)) entry.Layer.Dispose();
    }

    public void Dispose()
    {
        if (disposed) return;
        disposed = true;
        frames.Dispose();
        widgets.Dispose();
        foreach (var entry in active.Values) entry.Layer.Dispose();
        active.Clear();
        foreach (var body in bodies.Values) body.Dispose();
        bodies.Clear();
    }
}
