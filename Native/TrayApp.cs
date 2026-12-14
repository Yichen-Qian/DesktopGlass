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
    private readonly SettingsForm settings;
    private readonly ShellEffects effects;
    private readonly StartMaterialSession startMaterial, searchMaterial, taskbarMaterial, flyoutMaterial;
    private readonly System.Windows.Forms.Timer saveTimer = new() { Interval = 350 };
    private readonly System.Windows.Forms.Timer quitTimer = new() { Interval = 120 };
    private Preferences preferences;
    private bool dirty;
    private bool sessionStopped;

    public TrayApp(string path, EventWaitHandle quit, string originalSettings)
    {
        this.path = path;
        preferences = PreferencesStore.Load(File.Exists(path) ? path : originalSettings);
        settings = new(() => preferences, UpdateSettings, ReadStartup, UpdateStartup, SaveConfiguration, UpdatePreviewRate);
        taskbarMaterial = new(preferences.Taskbar, ShellArea.Taskbar, inset: preferences.Tray, popup: preferences.Tray);
        flyoutMaterial = new(preferences.Start, ShellArea.Flyouts, popup: preferences.Tray, panelRate: () => preferences.PanelPreviewRate);
        effects = new(() => preferences, () => taskbarMaterial.NativeTaskbarReady);
        startMaterial = new(preferences.Start, inset: preferences.Folder, popup: preferences.Tray, panelRate: () => preferences.PanelPreviewRate);
        searchMaterial = new(preferences.Start, ShellArea.Search, panelRate: () => preferences.PanelPreviewRate);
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
        effects.InvalidateMaterial(surface);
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

    private void UpdatePreviewRate(Surface surface, int rate)
    {
        rate = SplitTaskbarPreview.ValidateRate(rate);
        if (surface == Surface.Start)
        {
            if (preferences.PanelPreviewRate == rate) return;
            preferences = preferences with { PanelPreviewRate = rate };
        }
        else if (surface == Surface.Taskbar)
        {
            if (preferences.TaskbarPreviewRate == rate) return;
            preferences = preferences with { TaskbarPreviewRate = rate };
            effects.InvalidateMaterial(surface);
        }
        else return;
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
        try { PreferencesStore.Save(path, preferences); dirty = false; }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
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
        settings.Dispose();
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
