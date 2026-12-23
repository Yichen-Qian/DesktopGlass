using System.ComponentModel;
using System.Diagnostics;
using System.Runtime.InteropServices;

namespace DesktopGlass;

internal sealed class ShellHostConnection(ShellArea area, string packageFamily, string hostDirectory, string hostName)
{
    private const string VersionedComponentPrefix = "DesktopGlass.StartMaterial.v";
    private bool taskbar => area == ShellArea.Taskbar;
    private uint attemptedPid;
    private volatile uint verifiedPanelPid;
    // Shell can have a valid process before its first XAML island exists.
    // This is only an activation hint, never permission to attach a DLL.
    public uint VerifiedPanelPid => verifiedPanelPid;
    internal static bool VisibleOpening(ShellArea area, uint pid) =>
        pid != 0 && area is ShellArea.Start or ShellArea.Search or ShellArea.Flyouts;
    private bool attemptedVisibleOpeningHost;
    private long nextConnectionAttempt;

    public ShellWindow? ReadPanel(uint connectedPid = 0) => area switch
    {
        ShellArea.Taskbar => ShellReader.ReadPrimaryTaskbarMaterial(),
        ShellArea.Flyouts => ShellReader.ReadVisibleSystemPanel(connectedPid),
        ShellArea.Search => ShellReader.ReadVisibleSearch(),
        _ => ShellReader.ReadVisibleStart()
    };

    private string? lastStatus;
    private void Report(string status)
    {
        if (lastStatus == status) return;
        lastStatus = status;
        FrameDiagnostics.Connection(area, attemptedPid, status);
    }

    public async Task<Process?> ConnectVisiblePanel()
    {
        var panel = ReadPanel();
        var visiblePid = panel is not null ? ShellReader.OwnerProcessId(panel.Handle) : 0;
        var pid = ResolveHostPid(area, visiblePid, FindRunningPanelHost);
        var now = Environment.TickCount64;
        var visibleOpeningHost = VisibleOpening(area, visiblePid);
        if (!ShouldAttempt(pid, attemptedPid, now, nextConnectionAttempt, visibleOpeningHost, attemptedVisibleOpeningHost))
            return null;
        attemptedVisibleOpeningHost = visibleOpeningHost;
        verifiedPanelPid = 0;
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

            if (area == ShellArea.Flyouts) verifiedPanelPid = pid;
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
            Report(error.Message);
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
                if (foundCurrent) throw new InvalidOperationException("Multiple material components in host.");
                Report(SamePath(module.FileName, path) ? "当前组件" : "已驻留同版本同摘要组件");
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
        string.Equals(moduleName, expectedName, StringComparison.OrdinalIgnoreCase) &&
        (SamePath(modulePath, expectedPath) || SameContentAddress(modulePath, expectedPath, expectedName));

    // Only classify an already resident component. FindComponent additionally hashes
    // its file against the embedded image. New connections always use Provision().
    private static bool SameContentAddress(string? loaded, string expected, string name)
    {
        if (loaded is null || !Path.IsPathFullyQualified(loaded) || !Path.IsPathFullyQualified(expected)) return false;
        var a = new FileInfo(loaded);
        var b = new FileInfo(expected);
        return SamePath(a.Name, name) && SamePath(b.Name, name) &&
            b.Directory is { Name.Length: 64 } digest && digest.Name.All(Uri.IsHexDigit) &&
            SamePath(b.Directory.Parent?.Name, "Material") && SamePath(a.Directory?.Name, digest.Name) &&
            SamePath(a.Directory?.Parent?.Name, "Material") &&
            !new Uri(a.FullName).IsUnc;
    }

    private static bool SamePath(string? first, string second) =>
        string.Equals(first, second, StringComparison.OrdinalIgnoreCase);

    [UnmanagedFunctionPointer(CallingConvention.Winapi)]
    private delegate int ConnectMaterial(uint processId);
}
