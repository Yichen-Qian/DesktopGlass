using System.ComponentModel;
using System.Diagnostics;
using System.Runtime.InteropServices;

namespace DesktopGlass;

internal sealed class ShellHostConnection(ShellArea area, string packageFamily, string hostDirectory, string hostName)
{
    private const string VersionedComponentPrefix = "DesktopGlass.StartMaterial.v";
    private bool taskbar => area == ShellArea.Taskbar;
    private uint attemptedPid;
    private bool attemptedVisibleOpeningHost;
    private long nextConnectionAttempt;

    public ShellWindow? ReadPanel(uint connectedPid = 0) => area switch
    {
        ShellArea.Taskbar => ShellReader.ReadPrimaryTaskbarMaterial(),
        ShellArea.Flyouts => ShellReader.ReadVisibleSystemPanel(connectedPid),
        ShellArea.Search => ShellReader.ReadVisibleSearch(),
        _ => ShellReader.ReadVisibleStart()
    };

    public async Task<Process?> ConnectVisiblePanel()
    {
        var panel = ReadPanel();
        var visiblePid = panel is not null ? ShellReader.OwnerProcessId(panel.Handle) : 0;
        var pid = ResolveHostPid(area, visiblePid, FindRunningPanelHost);
        var now = Environment.TickCount64;
        var visibleOpeningHost = (area is ShellArea.Start or ShellArea.Search) && visiblePid != 0;
        if (!ShouldAttempt(pid, attemptedPid, now, nextConnectionAttempt, visibleOpeningHost, attemptedVisibleOpeningHost))
            return null;
        attemptedVisibleOpeningHost = visibleOpeningHost;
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

    internal static uint ResolveHostPid(ShellArea area, uint visiblePid, Func<uint> findRunningHost) =>
        visiblePid != 0 ? visiblePid : area is ShellArea.Start or ShellArea.Search or ShellArea.Flyouts ? findRunningHost() : 0;

    internal static bool ShouldAttempt(uint pid, uint previousPid, long now, long retryAt,
        bool visibleOpeningHost, bool previousVisibleOpeningHost) =>
        pid != 0 && (pid != previousPid || now >= retryAt || (visibleOpeningHost && !previousVisibleOpeningHost));

    private uint FindRunningPanelHost()
    {
        using var current = Process.GetCurrentProcess();
        var expected = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Windows), "SystemApps",
            hostDirectory, hostName + ".exe");
        uint pid = 0;
        foreach (var candidate in Process.GetProcessesByName(hostName))
        {
            using (candidate)
            {
                if (pid != 0) continue;
                try
                {
                    if (candidate.SessionId == current.SessionId && SamePath(candidate.MainModule?.FileName, expected))
                        pid = (uint)candidate.Id;
                }
                catch (Exception error) when (error is Win32Exception or InvalidOperationException) { }
            }
        }
        return pid;
    }

    private bool FindComponent(Process start, string path)
    {
        start.Refresh();
        var foundCurrent = false;
        foreach (ProcessModule module in start.Modules)
        {
            using (module)
            {
                if (module.ModuleName.StartsWith("windows-11-start-menu-styler_", StringComparison.OrdinalIgnoreCase))
                    throw new InvalidOperationException("An existing Start Menu Styler session owns the menu.");
                if (taskbar && (module.ModuleName.StartsWith("windows-11-taskbar-styler_", StringComparison.OrdinalIgnoreCase) ||
                    string.Equals(module.ModuleName, "ExplorerTAP.dll", StringComparison.OrdinalIgnoreCase)))
                    throw new InvalidOperationException("An existing taskbar styler owns the taskbar.");
                if (!IsVersionedComponentName(module.ModuleName)) continue;
                if (!IsExpectedComponent(module.ModuleName, module.FileName, NativeMaterial.ComponentName, path) ||
                    !NativeMaterial.HasExpectedImage(module.FileName))
                    throw new InvalidOperationException("An incompatible DesktopGlass Start component version is already loaded.");
                foundCurrent = true;
            }
        }
        return foundCurrent;
    }

    internal static bool IsVersionedComponentName(string? moduleName) =>
        moduleName is not null && moduleName.StartsWith(VersionedComponentPrefix, StringComparison.OrdinalIgnoreCase) &&
        moduleName.EndsWith(".dll", StringComparison.OrdinalIgnoreCase);

    internal static bool IsExpectedComponent(string? moduleName, string? modulePath, string expectedName, string expectedPath) =>
        IsVersionedComponentName(moduleName) &&
        string.Equals(moduleName, expectedName, StringComparison.OrdinalIgnoreCase) && SamePath(modulePath, expectedPath);

    private static bool SamePath(string? first, string second) =>
        string.Equals(first, second, StringComparison.OrdinalIgnoreCase);

    [UnmanagedFunctionPointer(CallingConvention.Winapi)]
    private delegate int ConnectMaterial(uint processId);
}
