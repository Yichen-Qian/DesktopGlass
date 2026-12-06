using System.ComponentModel;
using System.Diagnostics;
using System.Runtime.InteropServices;

namespace DesktopGlass;

internal readonly record struct PanelObservation(ShellWindow? Panel, float? Luminance, BackdropFrame? Glass, bool CaptureFailed)
    : IDisposable
{
    public static PanelObservation Read(ShellWindow? panel, bool exposed, Func<Rectangle, float?>? tone,
        Func<ShellWindow, BackdropFrame?>? glass)
    {
        if (panel is null || !exposed) return new(panel, null, null, false);

        var luminance = tone is null ? null : ReadOptional(() => tone(panel.Bounds), "panel luminance");
        var frame = glass is null ? null : ReadOptional(() => glass(panel), "panel backdrop");
        return new(panel, luminance, frame, tone is not null && luminance is null || glass is not null && frame is null);
    }

    public void Dispose() => Glass?.Dispose();

    // Detached results may complete after the host has already exited.
    internal static Task DisposeDiscarded(Task<PanelObservation> pending) =>
        pending.ContinueWith(static task =>
        {
            if (task.IsCompletedSuccessfully) task.Result.Dispose();
            else if (task.Exception is { } error)
                Trace.TraceWarning($"DesktopGlass discarded panel discovery: {error.GetBaseException().Message}");
        }, CancellationToken.None, TaskContinuationOptions.ExecuteSynchronously, TaskScheduler.Default);

    internal static T ReadOptional<T>(Func<T> read, string operation)
    {
        try { return read(); }
        catch (Exception error) when (error is Win32Exception or ExternalException)
        {
            Trace.TraceWarning($"DesktopGlass {operation}: {error.Message}");
            return default!;
        }
    }
}
