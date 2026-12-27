using Microsoft.Win32;

namespace DesktopGlass;

internal sealed class TrayApp : ApplicationContext
{
    private const string RunKey = @"Software\Microsoft\Windows\CurrentVersion\Run";
    private const string RunValue = "DesktopGlass";
    private readonly string path;
    private readonly NotifyIcon icon;
    private readonly Icon? trayIcon;
    private readonly ContextMenuStrip menu = new();
    private SettingsForm? settings;
    private readonly ShellEffects effects;
    private readonly StartMaterialSession startMaterial, searchMaterial, taskbarMaterial, flyoutMaterial;
    private readonly System.Windows.Forms.Timer saveTimer = new() { Interval = 350 };
    private readonly System.Windows.Forms.Timer quitTimer = new() { Interval = 120 };
    private Preferences preferences;
    private bool dirty;
    private bool sessionStopped;

    public TrayApp(string path, EventWaitHandle quit)
    {
        this.path = path;
        preferences = PreferencesStore.Load(path);
        System.Diagnostics.Trace.TraceInformation($"DesktopGlass loaded rate={preferences.GlobalFrameRate}");
        int ReadRate() => preferences.GlobalFrameRate;
        taskbarMaterial = new(preferences.Taskbar, ShellArea.Taskbar, inset: preferences.Tray, popup: preferences.For(Surface.Menu), panelRate: ReadRate);
        flyoutMaterial = new(preferences.For(Surface.Panels), ShellArea.Flyouts, popup: preferences.For(Surface.Menu), panelRate: ReadRate);
        effects = new(() => preferences, () => taskbarMaterial.NativeTaskbarReady, flyoutMaterial.OnForeground);
        startMaterial = new(preferences.Start, inset: preferences.Folder, popup: preferences.For(Surface.Menu), panelRate: ReadRate);
        searchMaterial = new(preferences.For(Surface.Search), ShellArea.Search, popup: preferences.For(Surface.SearchMenu), panelRate: ReadRate);
        foreach (var group in new[] { Surface.Ime, Surface.Picker, Surface.Jump })
            ApplyGroup(group, preferences.For(group));
        menu.Items.Add("设置", null, (_, _) => ShowSettings());
        menu.Items.Add("退出", null, (_, _) => ExitThread());
        trayIcon = Icon.ExtractAssociatedIcon(Environment.ProcessPath!);
        icon = new NotifyIcon { Text = "桌面外观", Icon = trayIcon ?? SystemIcons.Application,
            ContextMenuStrip = menu, Visible = true };
        icon.MouseDoubleClick += (_, args) =>
        {
            if (args.Button == MouseButtons.Left) ShowSettings();
        };
        saveTimer.Tick += (_, _) => Save();
        quitTimer.Tick += (_, _) =>
        {
            if (quit.WaitOne(0)) ExitThread();
        };
        quitTimer.Start();
    }

    private void ShowSettings()
    {
        if (sessionStopped) return;
        if (settings is null || settings.IsDisposed)
            settings = new(() => preferences, UpdateSettings, ReadStartup, UpdateStartup, SaveConfiguration, UpdateGlobalRate);
        else
            settings.RefreshValues();
        settings.Show();
        settings.Activate();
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
            settings?.RefreshValues();
            MessageBox.Show(settings, "无法保存开机启动设置。", "桌面外观", MessageBoxButtons.OK, MessageBoxIcon.Warning);
        }
    }

    private void UpdateSettings(Surface surface, Appearance update)
    {
        preferences = preferences.With(surface, update);
        effects.InvalidateMaterial(surface);
        ApplyGroup(surface, update);
        dirty = true;
        saveTimer.Stop();
        saveTimer.Start();
    }

    private void ApplyGroup(Surface surface, Appearance update)
    {
        switch (surface)
        {
            case Surface.Taskbar: taskbarMaterial.SetAppearance(update); break;
            case Surface.Start: startMaterial.SetAppearance(update); break;
            case Surface.Folder: startMaterial.SetInsetAppearance(update); break;
            case Surface.Tray: taskbarMaterial.SetInsetAppearance(update); break;
            case Surface.Panels: flyoutMaterial.SetAppearance(update); break;
            case Surface.Search: searchMaterial.SetAppearance(update); break;
            case Surface.SearchMenu: searchMaterial.SetPopupAppearance(update); break;
            case Surface.Menu:
                taskbarMaterial.SetPopupAppearance(update);
                startMaterial.SetPopupAppearance(update);
                flyoutMaterial.SetPopupAppearance(update);
                break;
            case Surface.Jump: flyoutMaterial.SetMenuGroup(surface, update); break;
            case Surface.Ime:
            case Surface.Picker: taskbarMaterial.SetMenuGroup(surface, update); break;
            default: throw new ArgumentOutOfRangeException(nameof(surface));
        }
    }

    private void UpdateGlobalRate(int rate)
    {
        rate = FrameCadence.Normalize(rate);
        if (preferences.GlobalFrameRate == rate) return;
        preferences = preferences with { GlobalFrameRate = rate };
        effects.InvalidateMaterial(Surface.Taskbar);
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
        try
        {
            PreferencesStore.Save(path, preferences);
            dirty = false;
            System.Diagnostics.Trace.TraceInformation($"DesktopGlass saved rate={preferences.GlobalFrameRate}");
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            System.Diagnostics.Trace.TraceWarning($"DesktopGlass save failed {error.Message}");
            icon.ShowBalloonTip(4000, "桌面外观", "无法保存外观设置。", ToolTipIcon.Warning);
        }
    }

    protected override void ExitThreadCore()
    {
        StopSession();
        base.ExitThreadCore();
    }

    private void StopSession()
    {
        if (sessionStopped) return;
        sessionStopped = true;
        quitTimer.Stop();
        Save();
        icon.Visible = false;
        effects.Dispose();
        startMaterial.Dispose();
        searchMaterial.Dispose();
        taskbarMaterial.Dispose();
        flyoutMaterial.Dispose();
        settings?.Dispose();
    }

    protected override void Dispose(bool disposing)
    {
        if (disposing)
        {
            StopSession();
            icon.Dispose();
            trayIcon?.Dispose();
            menu.Dispose();
            saveTimer.Dispose();
            quitTimer.Dispose();
        }
        base.Dispose(disposing);
    }
}
