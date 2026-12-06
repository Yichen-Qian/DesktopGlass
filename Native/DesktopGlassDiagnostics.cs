using System.Runtime.InteropServices;
using System.Text.Json;

namespace DesktopGlass;

internal static class DesktopGlassDiagnostics
{
    public static bool TryRun(string[] args)
    {
        if (args.Length != 2) return false;
        switch (args[0])
        {
            case "--probe": Probe(args[1]); break;
            case "--check": Check(args[1]); break;
            case "--start-proof":
            case "--search-proof":
                Environment.ExitCode = CheckStart(args[1], args[0] == "--search-proof");
                break;
            case "--start-optics-proof": Environment.ExitCode = CheckStartOptics(args[1]); break;
            case "--exercise": Exercise(args[1]); break;
            default: return false;
        }
        return true;
    }

    private static void Probe(string path)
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
        File.WriteAllText(path, JsonSerializer.Serialize(data, new JsonSerializerOptions { WriteIndented = true }));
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
        CheckLayeredWindow();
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
        if (shared.Text.Contains("小组件") ||
            new[] { "快速设置", "媒体控件", "通知", "日历", "搜索" }.Any(panel => !shared.Text.Contains(panel)))
            throw new InvalidOperationException("The Start settings page must list the styled shared panels.");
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
        PreferencesStore.Save(savePath, configuration);
        if (PreferencesStore.Load(savePath) != configuration) throw new InvalidOperationException("Preferences round-trip failed.");
        var legacyJson = System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(savePath));
        legacyJson!["Start"]!.AsObject().Remove("TextTone");
        legacyJson.AsObject().Remove("Folder");
        legacyJson.AsObject().Remove("Tray");
        legacyJson["Start"]!["FolderOpacity"] = 61;
        legacyJson["Start"]!["FolderRefraction"] = 32;
        legacyJson["Start"]!["FolderTint"] = unchecked((int)0xFF263348);
        File.WriteAllText(savePath, legacyJson.ToJsonString());
        var migrated = PreferencesStore.Load(savePath);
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
        if (shared.Text.Contains("键盘布局") ||
            new[] { "电源菜单", "任务栏右键菜单", "Win+X" }.Any(panel => !shared.Text.Contains(panel)))
            throw new InvalidOperationException("The tray settings page must list the styled shared system menus.");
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
        PreferencesStore.Save(savePath, configuration);
        var saved = PreferencesStore.Load(savePath);
        if (saved.Saved(Surface.Tray, 1)?.Blur != 17 || saved.Saved(Surface.Tray, 2)?.Blur != 7 ||
            saved.Configurations?[Surface.Tray].Length != Preferences.ConfigurationLimit)
            throw new InvalidOperationException("Saved configuration capacity or persistence is incorrect.");
        SavePreview("saved-configurations.png");
        form.Close();
        if (form.IsDisposed || form.Visible) throw new InvalidOperationException("Settings must close to the tray.");
        File.WriteAllText(Path.Combine(directory, "checks.txt"), "settings, glass defaults, five configuration slots, startup switch, persistence, reset, close to tray, fast tone switching, shared optics, local rim updates and layered-window fallback: OK");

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

        var window = new ShellWindow(IntPtr.Zero, Surface.Taskbar, panel, 1, "renderer test");
        if (GlassPainter.BuildRimFrame(window, appearance, new Bitmap(backdrop), new Rectangle(0, 0, 16, 16)) is { } rejected)
        {
            rejected.Dispose();
            throw new InvalidOperationException("Native rejection created a publishable rim frame.");
        }

        using var partial = new Bitmap(panel.Width, panel.Height, System.Drawing.Imaging.PixelFormat.Format32bppPArgb);
        var untouched = Color.FromArgb(255, 13, 25, 37);
        using (var paint = Graphics.FromImage(partial)) paint.Clear(untouched);
        var update = new Rectangle(4, 0, 73, panel.Height);
        if (!NativeGlassRenderer.Render(partial, backdrop, panel, capture, 1, GlassPainter.PanelRadius, edge,
            GlassFinish.Pointer, appearance, update))
            throw new InvalidOperationException("The local rim update did not render.");
        for (var y = 0; y < panel.Height; ++y)
        for (var x = 0; x < panel.Width; ++x)
        {
            var expected = update.Contains(x, y) ? rim.GetPixel(x, y) : untouched;
            if (partial.GetPixel(x, y).ToArgb() != expected.ToArgb())
                throw new InvalidOperationException("A partial rim must match the full render and leave its surroundings intact.");
        }
    }

    private static void CheckLayeredWindow()
    {
        using var owner = new Form { ShowInTaskbar = false };
        using var layer = new GlassLayer();
        layer.CheckPresentation(owner.Handle, new Rectangle(64, 64, 48, 32));
    }

    private static void CheckStartTone()
    {
        var tracker = new SurfaceToneTracker();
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
