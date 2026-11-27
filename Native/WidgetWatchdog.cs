using System.Diagnostics;
using System.Globalization;

namespace DesktopGlass;

internal sealed class WidgetWatchdog : IDisposable
{
    private readonly EventWaitHandle pulse, ready, stop;
    private readonly Process process;

    private WidgetWatchdog(Process process, EventWaitHandle pulse, EventWaitHandle ready, EventWaitHandle stop)
    {
        this.process = process;
        this.pulse = pulse;
        this.ready = ready;
        this.stop = stop;
    }

    public static WidgetWatchdog? Start(ShellWindow window)
    {
        var nonce = Guid.NewGuid().ToString("N");
        var pulse = new EventWaitHandle(false, EventResetMode.AutoReset, Prefix(nonce) + ".Pulse");
        var ready = new EventWaitHandle(false, EventResetMode.ManualReset, Prefix(nonce) + ".Ready");
        var stop = new EventWaitHandle(false, EventResetMode.ManualReset, Prefix(nonce) + ".Stop");
        try
        {
            var start = new ProcessStartInfo(Environment.ProcessPath!) { UseShellExecute = false, CreateNoWindow = true };
            foreach (var value in new[] { "--watch-widget", Environment.ProcessId.ToString(CultureInfo.InvariantCulture),
                window.Handle.ToInt64().ToString(CultureInfo.InvariantCulture), nonce }) start.ArgumentList.Add(value);
            if (Process.Start(start) is { } process) return new(process, pulse, ready, stop);
        }
        catch (Exception error) when (error is InvalidOperationException or System.ComponentModel.Win32Exception) { }
        ready.Dispose();
        pulse.Dispose();
        stop.Dispose();
        return null;
    }

    public bool IsReady => !process.HasExited && ready.WaitOne(0);
    public void KeepAlive() => pulse.Set();

    public static void Run(string[] args)
    {
        if (args.Length != 4 || !int.TryParse(args[1], out var parentId) || !long.TryParse(args[2], out var windowHandle) ||
            !Guid.TryParseExact(args[3], "N", out _)) return;
        var window = new IntPtr(windowHandle);
        if (ShellReader.ReadVisibleWidgetHost() is not { } widget || widget.Handle != window) return;
        var owner = ShellReader.OwnerProcessId(window);
        try
        {
            using var parent = Process.GetProcessById(parentId);
            if (!string.Equals(parent.MainModule?.FileName, Environment.ProcessPath, StringComparison.OrdinalIgnoreCase)) return;
            using var pulse = EventWaitHandle.OpenExisting(Prefix(args[3]) + ".Pulse");
            using var ready = EventWaitHandle.OpenExisting(Prefix(args[3]) + ".Ready");
            using var stop = EventWaitHandle.OpenExisting(Prefix(args[3]) + ".Stop");
            WaitHandle[] events = [stop, pulse];
            ready.Set();
            while (!parent.HasExited)
            {
                var signaled = WaitHandle.WaitAny(events, 2200);
                if (signaled == 0) return;
                if (signaled != 1) break;
            }
            if (stop.WaitOne(0)) return;
            NativeTranslucency.RestoreWidgetWindow(window, owner);
        }
        catch (Exception error) when (error is ArgumentException or InvalidOperationException or WaitHandleCannotBeOpenedException or
            System.ComponentModel.Win32Exception) { }
    }

    private static string Prefix(string nonce) => @"Local\DesktopGlass.Widget." + nonce;

    public void Dispose()
    {
        stop.Set();
        stop.Dispose();
        ready.Dispose();
        pulse.Dispose();
        process.Dispose();
    }
}
