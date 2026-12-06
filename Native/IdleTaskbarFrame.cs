namespace DesktopGlass;

// Snapshot published by the UI thread. The 15 ms worker still checks pointer movement,
// but need not dispatch a UI frame when the known taskbar has no work before its deadline.
internal sealed class IdleTaskbarFrame
{
    private sealed record Snapshot(Point Pointer, long Deadline);
    private Snapshot? snapshot;

    public void Publish(Point pointer, long window, long controls, long taskbarBody, long rim)
    {
        var deadline = Math.Min(Math.Min(window, controls), Math.Min(taskbarBody, rim));
        if (Volatile.Read(ref snapshot) is not { } active || active.Pointer != pointer || active.Deadline != deadline)
            Volatile.Write(ref snapshot, new(pointer, deadline));
    }

    public bool CanSkip(long now, Func<Point> mouse) =>
        Volatile.Read(ref snapshot) is { } active && now < active.Deadline && mouse() == active.Pointer;

    public void Clear() => Volatile.Write(ref snapshot, null);
}
