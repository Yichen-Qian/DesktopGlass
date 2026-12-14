namespace DesktopGlass;

// UI-thread policy shared by the taskbar and panel renderer controllers. Windows
// events and Process handles remain in the controller; this type owns no resources.
internal sealed class SplitRimHandoff
{
    private enum Phase { Idle, Preparing, OwnsRim, StoppingBeforeHandoff, StoppingAfterHandoff }

    private const int ReadyTimeoutMs = 4500;
    private const int StopTimeoutMs = 700;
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

    public long RetryAfterExit(long now) => now + (IsStopping ? PlannedRetryMs : UnexpectedExitRetryMs);

    public void Reset()
    {
        phase = Phase.Idle;
        deadline = 0;
    }
}
