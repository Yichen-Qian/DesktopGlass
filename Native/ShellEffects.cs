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
        public Task<GlassPainter.RimFrame?>? PendingRims { get; set; }
        public long NextRimCapture { get; set; }
    }

    private readonly Func<Preferences> settings;
    private readonly System.Threading.Timer frames;
    private readonly SynchronizationContext ui;
    private int frameQueued;
    private readonly IdleTaskbarFrame idleFrame = new();
    private readonly Dictionary<IntPtr, Entry> active = [];
    private readonly TaskbarBodyEffects taskbarBodies;
    private Task<(ShellWindow Window, ShellControl[] Controls)[]>? query;
    private ShellWindow? autohideTaskbar;
    private long nextWindowScan, nextControlScan, nextTaskbarBodyScan;
    private volatile bool disposed;

    public ShellEffects(Func<Preferences> settings, Func<bool> nativeTaskbar)
    {
        this.settings = settings;
        taskbarBodies = new(nativeTaskbar);
        ui = new WindowsFormsSynchronizationContext();
        frames = new System.Threading.Timer(_ => QueueFrame(), null, 0, 15);
    }

    private void QueueFrame()
    {
        if (disposed || Volatile.Read(ref frameQueued) != 0 ||
            idleFrame.CanSkip(Environment.TickCount64, static () => Cursor.Position) ||
            Interlocked.Exchange(ref frameQueued, 1) != 0) return;
        try { ui.Post(DrawFrame, null); }
        catch (InvalidOperationException) when (disposed) { }
        catch (System.ComponentModel.InvalidAsynchronousStateException) when (disposed) { }
    }

    public void InvalidateMaterial()
    {
        idleFrame.Clear();
        foreach (var entry in active.Values)
        {
            entry.Dirty = true;
            entry.NextRimCapture = 0;
        }
        nextTaskbarBodyScan = 0;
    }

    private void DrawFrame(object? state)
    {
        try { if (!disposed) Draw(); }
        finally { Volatile.Write(ref frameQueued, 0); }
    }

    private void Draw()
    {
        var now = Environment.TickCount64;
        var scanWindows = now >= nextWindowScan;
        if (scanWindows)
        {
            nextWindowScan = now + 105;
            var visible = ShellReader.VisibleWindows();
            autohideTaskbar = ShellReader.ReadAutohideTaskbar();
            if (autohideTaskbar is { } retained)
            {
                // Use the shown bounds even while Explorer moves the taskbar out of view.
                visible.RemoveAll(window => window.Handle == retained.Handle);
                visible.Add(retained);
            }
            foreach (var old in active.Keys.Where(handle => !visible.Exists(window => window.Handle == handle)).ToArray())
                Remove(old);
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
        var mouse = Cursor.Position;
        var preferences = settings();
        // Widgets retain the native Windows presentation; do not capture or overlay their window.
        if (now >= nextTaskbarBodyScan)
        {
            nextTaskbarBodyScan = now + 1000;
            taskbarBodies.Apply(preferences.Taskbar, deferFallbackFor);
        }
        foreach (var entry in active.Values.ToArray())
        {
            try
            {
                var appearance = preferences.For(entry.Window.Surface);
                var taskbar = entry.Window.Surface == Surface.Taskbar;
                var retained = taskbar && entry.Window == autohideTaskbar;
                if (taskbar) UpdateTaskbarRims(entry, appearance, mouse, now, refresh: !retained || entry.Exposed);
                if (retained && !entry.Exposed) continue;
                if (!entry.Exposed)
                {
                    entry.Exposed = true;
                    entry.Dirty = true;
                    nextControlScan = 0;
                }
                entry.Layer.Paint(entry.Window, entry.Controls, appearance, mouse, entry.Dirty, cachedTaskbar: taskbar);
                if (scanWindows) entry.Layer.RaiseAbove(entry.Window.Handle);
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
        if (autohideTaskbar is null && query is null && active.Count == 1 &&
            active.Values.First() is { Window.Surface: Surface.Taskbar, Exposed: true, Dirty: false,
                PendingRims: null, Layer.HasTaskbarRims: true } idleEntry)
            idleFrame.Publish(mouse, nextWindowScan, nextControlScan, nextTaskbarBodyScan, idleEntry.NextRimCapture);
        else idleFrame.Clear();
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
            if (ready.IsCompletedSuccessfully && ready.Result is { } result)
            {
                entry.Layer.ReplaceTaskbarRims(result);
                entry.Dirty = true;
            }
            else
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
        entry.PendingRims = Task.Run(() => GlassPainter.CaptureRims(window, appearance));
    }

    private static void DiscardPendingRims(Entry entry)
    {
        if (entry.PendingRims is not { } discarded) return;
        entry.PendingRims = null;
        _ = discarded.ContinueWith(task =>
        {
            if (task.IsCompletedSuccessfully) task.Result?.Dispose();
            else if (task.Exception is { } error)
                Trace.TraceWarning($"DesktopGlass discarded taskbar rim: {error.GetBaseException().Message}");
        }, CancellationToken.None, TaskContinuationOptions.ExecuteSynchronously, TaskScheduler.Default);
    }

    private void Remove(IntPtr handle)
    {
        if (!active.Remove(handle, out var entry)) return;
        DiscardPendingRims(entry);
        entry.Layer.Dispose();
    }

    public void Dispose()
    {
        if (disposed) return;
        disposed = true;
        frames.Dispose();
        if (query is { } pending)
            _ = pending.ContinueWith(failed =>
                Trace.TraceWarning($"DesktopGlass discarded shell control scan: {failed.Exception!.GetBaseException().Message}"),
                CancellationToken.None, TaskContinuationOptions.OnlyOnFaulted, TaskScheduler.Default);
        foreach (var handle in active.Keys.ToArray()) Remove(handle);
        taskbarBodies.Dispose();
    }
}
