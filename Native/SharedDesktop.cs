using System.Diagnostics;
using System.Runtime.InteropServices;

namespace DesktopGlass;

// A lease belongs to a worker, not the UI surface that requested it.
// The last release signals cancellation. No GPU calls on the shell/UI thread.
internal sealed class SharedDesktop : IDisposable
{
    [DllImport("user32.dll")]
    private static extern nint MonitorFromRect(in PhysicalBounds bounds, uint flags);
    [StructLayout(LayoutKind.Sequential)]
    private readonly struct PhysicalBounds(Rectangle rect)
    {
        internal readonly int Left=rect.Left, Top=rect.Top, Right=rect.Right, Bottom=rect.Bottom;
    }
    [DllImport("DesktopGlass.GpuTaskbar.dll", ExactSpelling = true, CharSet = CharSet.Unicode)]
    [DefaultDllImportSearchPaths(DllImportSearchPath.ApplicationDirectory)]
    private static extern int PublishDesktop(nint monitor, string token, SafeHandle stop);
    private static readonly Dictionary<nint, SharedDesktop> live = new();
    private readonly nint monitor;
    private readonly EventWaitHandle stop = new(false, EventResetMode.ManualReset);
    internal string Token { get; } = Guid.NewGuid().ToString("N");
    private int users;
    private bool ended;

    private SharedDesktop(nint monitor) => this.monitor = monitor;

    internal static SharedDesktop Acquire(Rectangle bounds)
    {
        var output = MonitorFromRect(new PhysicalBounds(bounds), 0);
        if (output == 0) throw new InvalidOperationException("No display for rim");
        lock (live)
        {
            if (!live.TryGetValue(output, out var session))
            {
                live[output] = session = new(output);
                new Thread(session.Run) { IsBackground = true, Name = "DesktopGlass output" }.Start();
            }
            ++session.users;
            return session;
        }
    }

    private void Run()
    {
        try
        {
            int hr = PublishDesktop(monitor, Token, stop.SafeWaitHandle);
            if (hr < 0) Trace.TraceError($"DesktopGlass output={monitor} capture failed 0x{hr:X8}");
        }
        catch (Exception ex) { Trace.TraceError($"DesktopGlass capture: {ex.Message}"); }
        finally
        {
            lock (live)
            {
                ended = true;
                if (live.GetValueOrDefault(monitor) == this) live.Remove(monitor);
                stop.Dispose();
            }
        }
    }

    public void Dispose()
    {
        lock (live)
        {
            if (--users != 0 || ended) return;
            live.Remove(monitor);
            stop.Set();
        }
    }
}
