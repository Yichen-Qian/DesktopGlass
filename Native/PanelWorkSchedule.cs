namespace DesktopGlass;

[Flags]
internal enum PanelSamplePurpose { None = 0, Backdrop = 1, Ink = 2 }

// Discovery, native backdrop, and ink each have a separate deadline.
internal sealed class PanelWorkSchedule
{
    internal readonly record struct SampleKey(ShellWindow Window, long Generation, PanelSamplePurpose Purpose);
    private ShellWindow? target;
    private long generation, nextDiscovery, nextBackdrop, nextInk;
    public bool CanDiscover(long now) => now >= nextDiscovery;
    public void DiscoveryStarted(long now) => nextDiscovery = now + 125;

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
        nextDiscovery = nextBackdrop = nextInk = 0;
    }
}
