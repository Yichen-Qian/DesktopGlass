namespace DesktopGlass;

// UI-thread policy shared by the taskbar and panel renderer controllers. Windows
// events and Process handles remain in the controller; this type owns no resources.
internal sealed class SplitRimHandoff
{
    private enum Phase { Idle, Preparing, OwnsRim, StoppingBeforeHandoff, StoppingAfterHandoff }

    private const int ReadyTimeoutMs = 4500;
    private const int StopTimeoutMs = 700;
    internal const int GenerationEnded = 8;
    private const int PlannedRetryMs = 350;
    private const int UnexpectedExitRetryMs = 2500;
    private Phase phase;
    private long deadline;

    public bool CanYieldLegacy => phase == Phase.Preparing;
    public bool OwnsRim => phase is Phase.OwnsRim or Phase.StoppingAfterHandoff;
    public bool IsStopping => phase is Phase.StoppingBeforeHandoff or Phase.StoppingAfterHandoff;
    public bool Expired(long now) => now >= deadline;

    public void Begin(long now)
    {
        phase = Phase.Preparing;
        deadline = now + ReadyTimeoutMs;
    }

    public void BeginHandoff(long now)
    {
        phase = Phase.OwnsRim;
        deadline = now + ReadyTimeoutMs;
    }

    public void ObserveReady() => deadline = long.MaxValue;

    public void BeginStop(long now)
    {
        // Keep the fallback hidden until the departing worker is actually gone.
        phase = OwnsRim ? Phase.StoppingAfterHandoff : Phase.StoppingBeforeHandoff;
        deadline = now + StopTimeoutMs;
    }

    // An expired geometry is not a renderer failure. Start is still gated by the
    // controller's live target, geometry stability, ownership and a departed child.
    public long RetryAfterExit(long now, int exitCode = 0, string reason = "")
    {
        // Hidden windows and stale layout claims end a generation. Stdout is asynchronous and
        // may arrive after HasExited, so do not depend on that message here.
        if (exitCode == GenerationEnded) return now;
        if (exitCode == 0 && reason is "dg_reason,claim_missing" or "dg_reason,claim_changed" or "dg_reason,window_rect_changed")
            return now;
        return now + (IsStopping ? PlannedRetryMs : UnexpectedExitRetryMs);
    }

    public void Reset()
    {
        phase = Phase.Idle;
        deadline = 0;
    }
}
