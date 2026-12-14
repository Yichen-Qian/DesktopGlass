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
        if (args.Length != 0) return;
        using var guard = new Mutex(true, @"Local\DesktopGlass.Tray", out var firstInstance);
        if (!firstInstance) return;
        using var quit = new EventWaitHandle(false, EventResetMode.AutoReset, QuitEventName);
        var home = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "DesktopGlass");
        var original = Path.Combine(home, "settings.json");
        var requestedPath = Environment.GetEnvironmentVariable("DESKTOPGLASS_SPLIT_TEST_SETTINGS");
        var path = !string.IsNullOrWhiteSpace(requestedPath) && Path.IsPathFullyQualified(requestedPath)
            ? requestedPath : original;
        using var tray = new TrayApp(path, quit, original);
        Application.Run(tray);
    }
}
