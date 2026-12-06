namespace DesktopGlass;

internal sealed class TaskbarBodyEffects(Func<bool> nativeTaskbar) : IDisposable
{
    private readonly Dictionary<IntPtr, NativeTranslucency> bodies = [];

    public void Apply(Appearance appearance, IntPtr deferFallbackFor)
    {
        if (nativeTaskbar())
        {
            Dispose();
            return;
        }
        var opacity = appearance.Material switch
        {
            Material.Contrast => (byte)228,
            Material.Frost => (byte)195,
            _ => (byte)180
        };
        var taskbars = ShellReader.TaskbarHandles().Where(handle => handle != deferFallbackFor).ToHashSet();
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

    public void Dispose()
    {
        foreach (var body in bodies.Values) body.Dispose();
        bodies.Clear();
    }
}
