namespace DesktopGlass;

[Flags]
internal enum PanelSamplePurpose { None = 0, Backdrop = 1, Ink = 2 }

// Foreground arrives before a cold CoreWindow has its real client size.
// Retry the same activation on the existing clock only while layout is pending.
// A change of HWND, including loss of foreground, cancels the old request.
internal sealed class OpeningWindow
{
    private IntPtr observed;
    private long expires;
    public void Observe(IntPtr current, long now, Func<IntPtr, bool> tryComplete)
    {
        if (current != observed)
        {
            observed = current;
            expires = current == 0 ? 0 : now + 320;
        }
        if (now < expires && tryComplete(current)) expires = 0;
    }
}

// Discovery, native backdrop, and ink each have a separate deadline.
internal sealed class PanelWorkSchedule
{
    internal readonly record struct SampleKey(ShellWindow Window, long Generation, PanelSamplePurpose Purpose);
    private ShellWindow? target;
    private long generation, nextDiscovery, nextConfirmation, nextBackdrop, nextInk;
    public bool CanDiscover(long now) => now >= nextDiscovery;
    public bool CanConfirm(long now, long until) => now < until && now >= nextConfirmation;
    public void DiscoveryStarted(long now)
    {
        nextDiscovery = now + 125;
        nextConfirmation = now + 16;
    }
    public void RequestDiscovery() => nextDiscovery = 0;

    public void Observe(ShellWindow? window)
    {
        if (target == window) return;
        target = window;
        ++generation;
        nextBackdrop = nextInk = 0;
    }

    public SampleKey? SampleDue(long now, PanelSamplePurpose requested = PanelSamplePurpose.Backdrop)
    {
        var due = PanelSamplePurpose.None;
        if (now >= nextBackdrop) due |= requested & PanelSamplePurpose.Backdrop;
        if (now >= nextInk) due |= requested & PanelSamplePurpose.Ink;
        return target is not null && due != PanelSamplePurpose.None ? new(target, generation, due) : null;
    }

    public void SampleStarted(long now, PanelSamplePurpose purpose = PanelSamplePurpose.Backdrop) =>
        SetDeadline(purpose, now + 125);
    public bool Accept(SampleKey sample) => generation == sample.Generation && target == sample.Window;
    public void SampleFailed(SampleKey sample, long now, PanelSamplePurpose failed = PanelSamplePurpose.Backdrop)
    {
        if (Accept(sample)) SetDeadline(failed & sample.Purpose, now + 375);
    }

    private void SetDeadline(PanelSamplePurpose purpose, long value)
    {
        if ((purpose & PanelSamplePurpose.Backdrop) != 0) nextBackdrop = value;
        if ((purpose & PanelSamplePurpose.Ink) != 0) nextInk = value;
    }

    public void Reset()
    {
        target = null;
        ++generation;
        nextDiscovery = nextConfirmation = nextBackdrop = nextInk = 0;
    }
}
