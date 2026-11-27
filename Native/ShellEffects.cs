namespace DesktopGlass;

internal sealed class ShellEffects : IDisposable
{
    private sealed class Entry
    {
        public required ShellWindow Window { get; set; }
        public required GlassLayer Layer { get; init; }
        public ShellControl[] Controls { get; set; } = [];
        public bool Dirty { get; set; } = true;
    }

    private readonly Func<Preferences> settings;
    private readonly Func<bool> nativeTaskbar;
    private readonly System.Windows.Forms.Timer frames = new() { Interval = 32 };
    private readonly Dictionary<IntPtr, Entry> active = [];
    // Keep the body in place while an automatically hidden taskbar is off-screen.
    private readonly Dictionary<IntPtr, NativeTranslucency> bodies = [];
    private Task<(ShellWindow Window, ShellControl[] Controls)[]>? query;
    private readonly WidgetEffect widgets = new();
    private long nextWindowScan, nextControlScan, nextMaterialRefresh, nextTaskbarBodyScan;
    private bool disposed;

    public ShellEffects(Func<Preferences> settings, Func<bool> nativeTaskbar)
    {
        this.settings = settings;
        this.nativeTaskbar = nativeTaskbar;
        frames.Tick += (_, _) => Draw();
        frames.Start();
    }

    public void InvalidateMaterial()
    {
        foreach (var entry in active.Values) entry.Dirty = true;
        nextTaskbarBodyScan = 0;
    }

    private void Draw()
    {
        var now = Environment.TickCount64;
        var scanWindows = now >= nextWindowScan;
        if (scanWindows)
        {
            nextWindowScan = now + 105;
            var visible = ShellReader.VisibleWindows();
            foreach (var old in active.Keys.Where(handle => !visible.Exists(window => window.Handle == handle)).ToArray())
                Remove(old);
            foreach (var window in visible)
            {
                if (active.TryGetValue(window.Handle, out var entry))
                {
                    if (entry.Window == window) continue;
                    entry.Window = window;
                    entry.Controls = [];
                    entry.Dirty = true;
                    nextControlScan = 0;
                }
                else
                {
                    try { active.Add(window.Handle, new() { Window = window, Layer = new() }); }
                    catch (System.ComponentModel.Win32Exception) { continue; }
                    nextControlScan = 0;
                }
            }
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
            query = null;
        }
        if (query is null && active.Count > 0 && now >= nextControlScan)
        {
            var windows = active.Values.Select(entry => entry.Window).ToArray();
            nextControlScan = now + 720;
            query = Task.Run(() => windows.Select(window => (window, ShellReader.ReadControls(window))).ToArray());
        }
        if (now >= nextMaterialRefresh)
        {
            nextMaterialRefresh = now + 1100;
            InvalidateMaterial();
        }

        var mouse = Cursor.Position;
        var preferences = settings();
        widgets.Draw(now, preferences.Start, mouse);
        if (now >= nextTaskbarBodyScan)
        {
            nextTaskbarBodyScan = now + 1000;
            ApplyTaskbarBodies(preferences.Taskbar);
        }
        foreach (var entry in active.Values.ToArray())
        {
            try
            {
                var appearance = preferences.For(entry.Window.Surface);
                entry.Layer.Paint(entry.Window, entry.Controls, appearance, mouse, entry.Dirty);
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
    }

    private void ApplyTaskbarBodies(Appearance appearance)
    {
        if (nativeTaskbar())
        {
            foreach (var old in bodies.Values) old.Dispose();
            bodies.Clear();
            return;
        }
        var opacity = appearance.Material switch
        {
            Material.Contrast => (byte)228,
            Material.Frost => (byte)195,
            _ => (byte)180
        };
        var taskbars = ShellReader.TaskbarHandles().ToHashSet();
        foreach (var stale in bodies.Keys.Where(handle => !taskbars.Contains(handle)).ToArray())
        {
            bodies[stale].Dispose();
            bodies.Remove(stale);
        }
        foreach (var handle in taskbars)
        {
            if (!bodies.TryGetValue(handle, out var body)) body = NativeTranslucency.TryCreate(handle);
            if (body is null) continue;
            if (body.Apply(opacity))
            {
                bodies[handle] = body;
            }
            else
            {
                body.Dispose();
                bodies.Remove(handle);
            }
        }
    }

    private void Remove(IntPtr handle)
    {
        if (active.Remove(handle, out var entry)) entry.Layer.Dispose();
    }

    public void Dispose()
    {
        if (disposed) return;
        disposed = true;
        frames.Dispose();
        widgets.Dispose();
        foreach (var entry in active.Values) entry.Layer.Dispose();
        active.Clear();
        foreach (var body in bodies.Values) body.Dispose();
        bodies.Clear();
    }
}
