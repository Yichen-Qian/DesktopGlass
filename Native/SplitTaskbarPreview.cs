using System.Diagnostics;
using System.Globalization;

namespace DesktopGlass;

// The preview child owns only the two rim windows. The original layer is still the fallback.
internal enum SplitTargetKind { Taskbar, Panel }

internal sealed class SplitTaskbarPreview(SplitTargetKind kind) : IDisposable
{
    internal readonly FrameDiagnostics Probe = new();
    private Process? process;
    private EventWaitHandle? stop, go, prepared, ready;
    private readonly record struct Target(ShellWindow Window, int Rate, Rectangle? Exclusion);

    private const int StartRetryMs = 5000;
    private const int ExitWaitMs = 850;
    private readonly SplitRimHandoff handoff = new();
    private SharedDesktop? desktop;
    private PanelRenderChannel? appearanceChannel;
    private Target? current;
    private long retryAfter;

    public bool Ready => !handoff.IsStopping && process is { HasExited: false } && ready!.WaitOne(0);
    public bool Busy => process is not null;

    public bool ReadyFor(ShellWindow? target, int rate, Rectangle? exclusion) =>
        target is not null && current == new Target(target, rate, exclusion) && Ready;


    public static bool Supported(ShellWindow shell, Appearance appearance) =>
        shell.Surface == Surface.Taskbar && shell.Bounds.Width>0 && shell.Bounds.Height>0 && shell.Handle!=IntPtr.Zero &&
        shell.Scale>0 && float.IsFinite(shell.Scale) &&
        PanelRenderProfile.HasOptics(appearance);

    public bool Tick(ShellWindow? next, int rate, long now, Action yieldLegacy, PanelRenderProfile? panelAppearance = null, Rectangle? exclusion = null)
    {
        if (process is not null && process.HasExited)
        {
            Probe.Exit(process.ExitCode,handoff.IsStopping);
            Note($"exit,{process.ExitCode}");
            retryAfter = handoff.RetryAfterExit(now, process.ExitCode, Probe.WorkerReason);
            Clear();
        }
        if (process is null)
        {
            if (next is not null && panelAppearance is { } style && rate != 0 && now >= retryAfter)
                Start(next, rate, now, style, exclusion);
            return false;
        }
        if (handoff.IsStopping)
        {
            if (handoff.Expired(now)) {Probe.Event("停止超时"); KillChild();}
            return handoff.OwnsRim;
        }
        if (next is null || current != new Target(next, rate, exclusion))
        {
            RequestStop(now);
            return handoff.OwnsRim;
        }
        if (panelAppearance is { } appearance) appearanceChannel!.Publish(appearance);
        if (handoff.CanYieldLegacy && prepared!.WaitOne(0))
        {
            yieldLegacy();
            handoff.BeginHandoff(now);
            go!.Set();
            Probe.Event("prepared 已发送 go，等待 ready");Note("handoff");
        }
        if (ready!.WaitOne(0))
        {
            handoff.ObserveReady();
        }
        else if (handoff.Expired(now))
        {
            Probe.Event("handoff_timeout 4500ms");Note("handoff_timeout");
            RequestStop(now);
        }
        return handoff.OwnsRim;
    }

    private void Start(ShellWindow target, int rate, long now, PanelRenderProfile appearance, Rectangle? exclusion)
    {
        var dir = Path.Combine(AppContext.BaseDirectory, "TaskbarSplit");
        var path = Path.Combine(dir, "DesktopGlass.SplitRim.exe");
        if (!File.Exists(path)) { Probe.Event("缺少折射子进程文件");retryAfter = now + StartRetryMs; return; }
        var token = Guid.NewGuid().ToString("N");
        EventWaitHandle Create(string name) =>
            new(false, EventResetMode.ManualReset, "Local\\DesktopGlass.Split." + token + "." + name);
        try
        {
            stop = Create("Stop"); go = Create("Go"); prepared = Create("Prepared"); ready = Create("Ready");
            var si = new ProcessStartInfo(path) { UseShellExecute = false, CreateNoWindow = true, WorkingDirectory = dir,
                RedirectStandardOutput = true };
            desktop = SharedDesktop.Acquire(target.Bounds);
            appearanceChannel = new(token, appearance, desktop.Token);
            var owner = kind == SplitTargetKind.Panel ? ShellReader.OwnerProcessId(target.Handle) : 0;
            foreach (var arg in LaunchArguments(kind, Environment.ProcessId, token, target, rate, owner, exclusion))
                si.ArgumentList.Add(arg);
            var p = Process.Start(si) ?? throw new InvalidOperationException("Split taskbar could not start.");
            process = p;
            current = new Target(target, rate, exclusion);
            handoff.Begin(now);
            var childId=p.Id;
            Probe.Attach(childId);
            p.OutputDataReceived += (_, e) => { if (e.Data is { } line) { Probe.Output(childId,line);if(!line.StartsWith("dg_"))Note(line); } };
            p.BeginOutputReadLine();
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or
            System.ComponentModel.Win32Exception or InvalidOperationException)
        {
            Probe.Event("启动失败 "+e.GetType().Name);Note($"start_failed,{e.GetType().Name}");
            KillChild();
            Clear();
            retryAfter = now + StartRetryMs;
        }
    }

    // UI discovery can map calendar flyouts to Surface.Taskbar. The worker
    // command is selected by ownership role, not that UI classification.
    internal static IReadOnlyList<string> LaunchArguments(SplitTargetKind kind, int parent, string token,
        ShellWindow target, int rate, uint owner, Rectangle? exclusion)
    {
        var args = new List<string>
        {
            parent.ToString(CultureInfo.InvariantCulture), token,
            unchecked((ulong)target.Handle.ToInt64()).ToString(CultureInfo.InvariantCulture),
            rate.ToString(CultureInfo.InvariantCulture)
        };
        if (kind == SplitTargetKind.Taskbar) return args;
        void Bounds(Rectangle b)
        {
            foreach (var v in new[] { b.Left, b.Top, b.Right, b.Bottom })
                args.Add(v.ToString(CultureInfo.InvariantCulture));
        }
        Bounds(target.Bounds);
        args.Add(owner.ToString(CultureInfo.InvariantCulture));
        if (exclusion is { } peer) Bounds(peer);
        if (Enum.TryParse<RimTrialRole>(target.PlateId, out var role) && Enum.GetName(role) == target.PlateId)
            args.Add("--sub=" + ((int)role).ToString(CultureInfo.InvariantCulture));
        return args;
    }

    private void RequestStop(long now)
    {
        stop?.Set();
        handoff.BeginStop(now);
    }
    private void KillChild()
    {
        try { if (process is { HasExited: false } child) child.Kill(); }
        catch (Exception e) when (e is InvalidOperationException or System.ComponentModel.Win32Exception) { }
    }
    private void Clear()
    {
        process?.Dispose(); process = null;
        stop?.Dispose(); go?.Dispose(); prepared?.Dispose(); ready?.Dispose();
        stop = go = prepared = ready = null;
        appearanceChannel?.Dispose(); appearanceChannel = null;
        desktop?.Dispose(); desktop = null;
        current = null;
        handoff.Reset();
    }
    public void Dispose()
    {
        Probe.End();
        stop?.Set();
        if (process is { } child)
        {
            try { if (!child.WaitForExit(ExitWaitMs)) KillChild(); }
            catch (InvalidOperationException) { }
        }
        Clear();
    }

    private static readonly object TraceGate = new();
    private static void Note(string line)
    {
        var path = Environment.GetEnvironmentVariable("DESKTOPGLASS_SPLIT_TRACE");
        if (string.IsNullOrEmpty(path)) return;
        try { lock (TraceGate) File.AppendAllText(path, $"{DateTime.Now:O} {line}{Environment.NewLine}"); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
    }
}
