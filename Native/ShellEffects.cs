using System.Diagnostics;

namespace DesktopGlass;

internal sealed class ShellEffects : IDisposable
{
    private sealed class Entry
    {
        public required ShellWindow Window { get; set; }
        public required GlassLayer Layer { get; init; }
        public ShellControl[] Controls { get; set; } = [];
        public bool Dirty { get; set; } = true;
        public bool Exposed { get; set; } = true;
        public long ShownAt { get; set; }
        public Appearance? RimAppearance { get; set; }
        public Task<GlassPainter.RimUpdate>? PendingRims { get; set; }
        public long NextRimCapture { get; set; }
        public RimBuffers? Buffers { get; set; }
    }

    private readonly Func<Preferences> settings;
    private readonly System.Threading.Timer frames;
    private readonly SynchronizationContext ui;
    private int frameQueued;
    private readonly IdleTaskbarFrame idleFrame = new();
    private readonly Dictionary<IntPtr, Entry> active = [];
    private readonly TaskbarBodyEffects taskbarBodies;
    // Each Explorer bar owns its own handoff and interaction layer. Only
    // desktop capture is shared, and only by clients on the same output.
    private sealed class BarSession : IDisposable
    {
        public readonly SplitTaskbarPreview Preview = new(SplitTargetKind.Taskbar);
        public GlassLayer? Interaction;
        public bool Owns;
        public BarSession()
        {
            try { Interaction = new(interactionOnly: true); }
            catch (System.ComponentModel.Win32Exception error)
            {
                Trace.TraceWarning($"DesktopGlass capture-isolated glint layer unavailable: {error.Message}");
            }
        }
        public void Dispose()
        {
            Preview.Dispose();
            Interaction?.Dispose();
        }
    }
    private readonly Dictionary<IntPtr, BarSession> bars = [];
    private Task<(ShellWindow Window, ShellControl[] Controls)[]>? query;
    private ShellWindow? autohideTaskbar;
    private List<Rectangle> overflowBounds = [];
    private long nextWindowScan, nextControlScan, nextTaskbarBodyScan;
    private volatile bool disposed;

    private readonly Func<IntPtr, bool> onForeground;
    private readonly OpeningWindow openingWindow = new();
    private int checkingForeground;
    public ShellEffects(Func<Preferences> settings, Func<bool> nativeTaskbar, Func<IntPtr, bool> onForeground)
    {
        this.settings = settings;
        this.onForeground = onForeground;
        taskbarBodies = new(nativeTaskbar);
        ui = new WindowsFormsSynchronizationContext();
        frames = new System.Threading.Timer(_ => QueueFrame(), null, 0, 15);
    }

    private void QueueFrame()
    {
        if (disposed) return;
        // Reuse the existing clock. Only the transition wakes panel work, even
        // when the taskbar itself is idle and the mouse hasn't moved.
        if (Interlocked.Exchange(ref checkingForeground, 1) == 0)
        {
            try { openingWindow.Observe(ShellReader.GetForegroundWindow(), Environment.TickCount64, onForeground); }
            finally { Volatile.Write(ref checkingForeground, 0); }
        }
        if (disposed || Volatile.Read(ref frameQueued) != 0 ||
            idleFrame.CanSkip(Environment.TickCount64, static () => Cursor.Position) ||
            Interlocked.Exchange(ref frameQueued, 1) != 0) return;
        try { ui.Post(DrawFrame, null); }
        catch (InvalidOperationException) when (disposed) { }
        catch (System.ComponentModel.InvalidAsynchronousStateException) when (disposed) { }
    }

    public void InvalidateMaterial(Surface surface)
    {
        // This compositor owns only taskbar and tray overlays.
        if (surface is not (Surface.Taskbar or Surface.Tray)) return;
        idleFrame.Clear();
        foreach (var entry in active.Values)
        {
            if (entry.Window.Surface != surface) continue;
            entry.Dirty = true;
            if (surface == Surface.Taskbar) entry.NextRimCapture = 0;
        }
        if (surface == Surface.Taskbar) nextTaskbarBodyScan = 0;
    }

    private void DrawFrame(object? state)
    {
        try { if (!disposed) Draw(); }
        finally { Volatile.Write(ref frameQueued, 0); }
    }

    [System.Runtime.InteropServices.DllImport("dwmapi.dll")]
    private static extern int DwmFlush();
    private int tracking;
    private Point lastObserved, delivered;
    private long due;
    private int priorRate;

    // One compositor wait per display opportunity, only during a pointer burst.
    // No shell scans, backdrop reads or timer-resolution changes on this path.
    private void Track(Point point, int rate)
    {
        if (rate == 0 || point == lastObserved) return;
        lastObserved = point;
        if (!active.Values.Any(e => e.Exposed && e.Window.Bounds.Contains(point)) ||
            Interlocked.CompareExchange(ref tracking, 1, 0) != 0) return;
        _ = Task.Run(() =>
        {
            try
            {
                var last = point;
                var moved = Environment.TickCount64;
                while (!disposed && Environment.TickCount64 - moved < 90)
                {
                    var start = Stopwatch.GetTimestamp();
                    if (DwmFlush() != 0 || disposed || Stopwatch.GetElapsedTime(start).TotalMilliseconds < .3) break;
                    var current = Cursor.Position;
                    if (current == last) continue;
                    moved = Environment.TickCount64;
                    last = current;
                    ui.Send(_ => DrawPointer(), null);
                }
            }
            catch (Exception ex) when (ex is InvalidOperationException or System.ComponentModel.InvalidAsynchronousStateException)
            { Trace.TraceWarning(ex.Message); }
            finally { Volatile.Write(ref tracking, 0); }
        });
    }

    private Point SamplePointer(Point current, int rate)
    {
        var now = Stopwatch.GetTimestamp();
        if (rate > 0 && rate == priorRate && now < due) return delivered;
        if (current != delivered || rate != priorRate)
        {
            var period = rate > 0 ? Stopwatch.Frequency / rate : 0;
            due = rate != priorRate || now - due >= period ? now + period : due + period;
            priorRate = rate;
            delivered = current;
        }
        return delivered;
    }

    private void DrawPointer()
    {
        if (disposed) return;
        var p = settings();
        if (p.GlobalFrameRate == 0) return;
        var previous = delivered;
        var mouse = SamplePointer(Cursor.Position, FrameCadence.Glint(p.GlobalFrameRate));
        if (previous == mouse) return;
        foreach (var e in active.Values)
        {
            if (e.Dirty || !e.Exposed) continue;
            try
            {
                if (e.Window.Surface == Surface.Taskbar && bars.TryGetValue(e.Window.Handle, out var bar) && bar.Owns && bar.Preview.Ready)
                    bar.Interaction?.PaintInteraction(e.Window, e.Controls, p.Taskbar, mouse, false);
                else if (e.Window.Surface == Surface.Tray)
                    e.Layer.Paint(e.Window, e.Controls, p.Tray, mouse, false, cachedTaskbar: false);
            }
            catch (Exception ex) when (ex is System.ComponentModel.Win32Exception or System.Runtime.InteropServices.ExternalException)
            { e.Dirty = true; }
        }
    }

    private void Draw()
    {
        var now = Environment.TickCount64;
        var scanWindows = now >= nextWindowScan;
        if (scanWindows)
        {
            nextWindowScan = now + 105;
            var visible = ShellReader.ScanWindows(out autohideTaskbar, out overflowBounds);
            SyncWindows(visible);
        }
        var deferFallbackFor = UpdateAutohide(now);
        UpdateControlScan(now);

        var mouse = Cursor.Position;
        var preferences = settings();
        // Widgets retain the native Windows presentation; do not capture or overlay their window.
        if (now >= nextTaskbarBodyScan)
        {
            nextTaskbarBodyScan = now + 1000;
            taskbarBodies.Apply(deferFallbackFor);
        }
        var glintRate = FrameCadence.Glint(preferences.GlobalFrameRate);
        Track(mouse, glintRate);
        var pointer = SamplePointer(mouse, glintRate);
        UpdateTaskbarSplit(preferences, pointer, now);


        foreach (var entry in active.Values.ToArray())
        {
            try
            {
                var appearance = preferences.For(entry.Window.Surface);
                var taskbar = entry.Window.Surface == Surface.Taskbar;
                var retained = taskbar && entry.Window == autohideTaskbar;
                if (taskbar && bars.TryGetValue(entry.Window.Handle, out var bar) && bar.Owns) continue;
                if (taskbar) UpdateTaskbarRims(entry, appearance, mouse, now, refresh: !retained || entry.Exposed);
                if (retained && !entry.Exposed) continue;
                if (!entry.Exposed)
                {
                    entry.Exposed = true;
                    entry.Dirty = true;
                    nextControlScan = 0;
                }
                var hasContent = entry.Layer.Paint(entry.Window, entry.Controls, appearance, taskbar ? mouse : pointer, entry.Dirty, cachedTaskbar: taskbar);
                if (scanWindows && hasContent) entry.Layer.RaiseAbove(entry.Window.Handle);
                entry.Dirty = false;
            }
            catch (Exception error) when (error is System.ComponentModel.Win32Exception or
                System.Runtime.InteropServices.ExternalException)
            {
                Remove(entry.Window.Handle);
                nextWindowScan = now + 1000;
            }
        }

        // A tray overlay, auto-hide transition, or in-flight task keeps the original polling behavior.
        if (!bars.Values.Any(b => b.Preview.Busy) && autohideTaskbar is null && query is null && active.Count == 1 &&
            active.Values.First() is { Window.Surface: Surface.Taskbar, Exposed: true, Dirty: false,
                PendingRims: null, Layer.HasTaskbarRims: true } idleEntry)
            idleFrame.Publish(mouse, nextWindowScan, nextControlScan, nextTaskbarBodyScan, idleEntry.NextRimCapture);
        else idleFrame.Clear();
    }

    private IntPtr UpdateAutohide(long now)
    {
        var deferFallbackFor = IntPtr.Zero;
        if (autohideTaskbar is { } autohide && active.TryGetValue(autohide.Handle, out var autohideEntry))
        {
            var exposed = ShellReader.IsAutohideTaskbarExposed(autohide);
            if (autohideEntry.Exposed != exposed)
            {
                autohideEntry.Exposed = exposed;
                if (exposed)
                {
                    autohideEntry.ShownAt = now;
                    autohideEntry.Dirty = true;
                    autohideEntry.NextRimCapture = 0;
                    nextControlScan = 0;
                }
                else autohideEntry.Layer.Hide();
            }
            // A hidden XAML host temporarily clears its readiness flag even with material configured.
            if (!exposed || now - autohideEntry.ShownAt < 150) deferFallbackFor = autohide.Handle;
        }
        return deferFallbackFor;
    }

    private void UpdateControlScan(long now)
    {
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
            else if (query.Exception is { } error)
                Trace.TraceWarning($"DesktopGlass shell controls: {error.GetBaseException().Message}");
            query = null;
        }
        if (query is null && active.Count > 0 && now >= nextControlScan)
        {
            var windows = active.Values.Where(entry => entry.Exposed).Select(entry => entry.Window).ToArray();
            nextControlScan = now + 720;
            if (windows.Length > 0)
                query = Task.Run(() => windows.Select(window => (window, ShellReader.ReadControls(window))).ToArray());
        }
    }

    private void UpdateTaskbarSplit(Preferences preferences, Point mouse, long now)
    {
        foreach (var (handle, entry) in active)
            if (entry.Window.Surface == Surface.Taskbar && !bars.ContainsKey(handle))
                bars.Add(handle, new BarSession());

        foreach (var (handle, bar) in bars)
        {
            var entry = active.GetValueOrDefault(handle);
            if (entry?.Window.Surface != Surface.Taskbar) entry = null;
            UpdateBar(bar, entry, preferences, mouse, now);
            if (entry is null && !bar.Preview.Busy)
            {
                bars.Remove(handle);
                bar.Dispose();
            }
        }
    }

    private void UpdateBar(BarSession bar, Entry? previewEntry, Preferences preferences, Point mouse, long now)
    {
        var splitPreview = bar.Preview;
        var controlGlintLayer = bar.Interaction;
        var observedBar=previewEntry?.Window;
        var selectedRate = preferences.GlobalFrameRate;
        if (selectedRate == 0 || previewEntry is not { Exposed: true } p ||
            !SplitTaskbarPreview.Supported(p.Window, preferences.Taskbar) ||
            !TaskbarCapturePolicy.CanShare(p.Window.Bounds, overflowBounds) ||
            (controlGlintLayer is null && p.Window.Bounds.Contains(mouse)))
            previewEntry = null;
        var release = previewEntry;
        bool barLive=splitPreview.ReadyFor(release?.Window,selectedRate,null);
        splitPreview.Probe.Observe(observedBar,"Taskbar",selectedRate,preferences.Taskbar.Blur,barLive,
            barLive?"Ready":release!=null?"等待就绪":observedBar==null?"未发现任务栏":
            !SplitTaskbarPreview.Supported(observedBar,preferences.Taskbar)?"任务栏窗口或材质无效":
            !TaskbarCapturePolicy.CanShare(observedBar.Bounds,overflowBounds)?"托盘采集冲突":"任务栏未露出或交互层未就绪");
        var splitOwnsTaskbar = splitPreview.Tick(release?.Window, selectedRate, now, () =>
        {
            if (release is null) return;
            DiscardPendingRims(release);
            release.Layer.Hide();
            release.Dirty = true;
            release.NextRimCapture = 0;
        }, PanelRenderProfile.From(preferences.Taskbar));
        if (splitOwnsTaskbar && splitPreview.Ready && release is not null && controlGlintLayer is not null)
        {
            try
            {
                controlGlintLayer.PaintInteraction(release.Window, release.Controls, preferences.Taskbar, mouse, release.Dirty);
                release.Dirty = false;
            }
            catch (Exception error) when (error is System.ComponentModel.Win32Exception or
                System.Runtime.InteropServices.ExternalException)
            {
                Trace.TraceWarning($"DesktopGlass taskbar glint presentation failed: {error.Message}");
                controlGlintLayer.Dispose();
                bar.Interaction = null;
            }
        }
        else controlGlintLayer?.ClearInteraction();
        bar.Owns = splitOwnsTaskbar;
    }

    private void SyncWindows(List<ShellWindow> visible)
    {
        // Dictionary.Remove does not invalidate a .NET 8 enumerator. Add only after this pass.
        foreach (var handle in active.Keys)
        {
            var found = false;
            foreach (var window in visible)
                if (window.Handle == handle) { found = true; break; }
            if (!found) Remove(handle);
        }
        foreach (var window in visible)
        {
            if (active.TryGetValue(window.Handle, out var entry))
            {
                if (entry.Window == window) continue;
                DiscardPendingRims(entry);
                entry.Layer.ReplaceTaskbarRims(null);
                entry.NextRimCapture = 0;
                entry.Window = window;
                entry.Controls = [];
                entry.Dirty = true;
                nextControlScan = 0;
            }
            else
            {
                try { active.Add(window.Handle, new() { Window = window, Layer = new(), Exposed = window != autohideTaskbar }); }
                catch (System.ComponentModel.Win32Exception) { continue; }
                nextControlScan = 0;
            }
        }
    }

    private static void UpdateTaskbarRims(Entry entry, Appearance appearance, Point cursor, long now, bool refresh)
    {
        if (entry.RimAppearance != appearance)
        {
            DiscardPendingRims(entry);
            entry.RimAppearance = appearance;
            entry.NextRimCapture = 0;
            if (!refresh) entry.Layer.ReplaceTaskbarRims(null);
        }
        if (entry.PendingRims is { IsCompleted: true } ready)
        {
            if (ready.IsCompletedSuccessfully && ready.Result.Frame is { } result)
            {
                entry.Layer.ReplaceTaskbarRims(result);
                entry.Dirty = true;
            }
            else if (!ready.IsCompletedSuccessfully || !ready.Result.Unchanged)
            {
                if (ready.Exception is { } error)
                    Trace.TraceWarning($"DesktopGlass taskbar rim: {error.GetBaseException().Message}");
                entry.NextRimCapture = now + 375;
            }
            entry.PendingRims = null;
        }
        if (entry.PendingRims is not null || now < entry.NextRimCapture || !refresh && entry.Layer.HasTaskbarRims) return;

        var window = entry.Window;
        var reach = (int)Math.Ceiling(70 * window.Scale);
        entry.NextRimCapture = now + (Rectangle.Inflate(window.Bounds, reach, reach).Contains(cursor) ? 125 : 380);
        var previous = entry.Layer.TaskbarRims;
        var buffers = entry.Buffers ??= new RimBuffers();
        entry.PendingRims = Task.Run(() => GlassPainter.CaptureRims(window, appearance, previous, buffers));
    }

    private static void DiscardPendingRims(Entry entry)
    {
        if (entry.PendingRims is not { } discarded) return;
        entry.PendingRims = null;
        _ = discarded.ContinueWith(task =>
        {
            if (task.IsCompletedSuccessfully) task.Result.Frame?.Dispose();
            else if (task.Exception is { } error)
                Trace.TraceWarning($"DesktopGlass discarded taskbar rim: {error.GetBaseException().Message}");
        }, CancellationToken.None, TaskContinuationOptions.ExecuteSynchronously, TaskScheduler.Default);
    }

    private void Remove(IntPtr handle)
    {
        if (!active.Remove(handle, out var entry)) return;
        entry.Buffers?.Dispose();
        DiscardPendingRims(entry);
        entry.Layer.Dispose();
    }

    public void Dispose()
    {
        if (disposed) return;
        disposed = true;
        frames.Dispose();
        foreach (var bar in bars.Values) bar.Dispose();
        bars.Clear();
        if (query is { } pending)
            _ = pending.ContinueWith(failed =>
                Trace.TraceWarning($"DesktopGlass discarded shell control scan: {failed.Exception!.GetBaseException().Message}"),
                CancellationToken.None, TaskContinuationOptions.OnlyOnFaulted, TaskScheduler.Default);
        foreach (var handle in active.Keys.ToArray()) Remove(handle);
        taskbarBodies.Dispose();
    }
}
