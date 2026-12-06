using System.Diagnostics;

namespace DesktopGlass;

internal sealed class WidgetEffect : IDisposable
{
    private SurfaceToneTracker tone = new();
    private ShellWindow? host;
    private Task<(int Opening, WidgetBoard.Frame? Frame, float? Luminance)>? capture;
    private IntPtr lastForeground;
    private int opening;
    private WidgetBoard.Frame? content;
    private GlassLayer? layer;
    private NativeTranslucency? hidden;
    private WidgetWatchdog? watchdog;
    private Appearance? applied;
    private long nextScan, nextCapture, nextPaint, nextWatchScan, lastPulse, watchStarted, openedAt;
    private TextTone sampledTone;
    private bool watchdogFailed;
    private int captureMisses;
    private int captureOpening;

    public void Draw(long now, Appearance appearance, Point mouse)
    {
        var foreground = ShellReader.GetForegroundWindow();
        if (foreground != lastForeground || now >= nextScan)
        {
            lastForeground = foreground;
            nextScan = now + 100;
            var visible = ShellReader.ReadVisibleWidgetHost();
            if (visible != host)
            {
                Reset();
                host = visible;
                nextCapture = now;
                openedAt = now;
                opening++;
                if (visible is not null) nextWatchScan = now;
            }
        }
        if (capture is { IsCompleted: true } completed)
        {
            if (completed.IsCompletedSuccessfully)
            {
                var (observedOpening, frame, luminance) = completed.Result;
                if (IsCurrentOpening(observedOpening, opening, host is not null))
                {
                    sampledTone = tone.Observe(luminance, now);
                    if (frame is null) CaptureMissed(now);
                    else
                    {
                        captureMisses = 0;
                        content?.Dispose();
                        content = frame;
                    }
                }
                else frame?.Dispose();
            }
            else if (completed.Exception is { } error)
            {
                Trace.TraceWarning($"DesktopGlass widget capture: {error.GetBaseException().Message}");
                if (IsCurrentOpening(captureOpening, opening, host is not null)) CaptureMissed(now);
            }
            capture = null;
        }
        PrepareWatchdog(now);
        if (host is not { } windowHost) return;
        if (capture is null && now >= nextCapture)
        {
            var plate = content?.Plate.Bounds;
            var currentOpening = opening;
            captureOpening = currentOpening;
            var readTone = appearance.TextTone == TextTone.Auto && hidden is not null;
            var selectedTone = appearance.TextTone == TextTone.Auto ? sampledTone : appearance.TextTone;
            nextCapture = now + (now - openedAt < 320 ? 16 : plate?.Contains(mouse) == true ? 110 : 215);
            capture = Task.Run(() =>
            {
                var luminance = readTone && plate is { } box ? PanelObservation.ReadOptional(
                    () => BackdropCapture.Sample(new Rectangle(box.X + box.Width / 4,
                        box.Y + box.Height / 2, box.Width / 2, Math.Min(box.Height / 3, 540))), "widget luminance") : null;
                return (currentOpening, WidgetBoard.Capture(windowHost, selectedTone == TextTone.Light), luminance);
            });
        }
        if (content is not { } visual) return;
        try
        {
            if (hidden is null && !watchdogFailed)
            {
                if (watchdog?.IsReady == true)
                {
                    hidden = NativeTranslucency.TryCreate(windowHost.Handle);
                    if (hidden?.Apply(1) != true)
                    {
                        watchdogFailed = true;
                        StopPresentation();
                    }
                    nextPaint = 0;
                }
            }
            if (hidden is null && !watchdogFailed) return;
            layer ??= new();
            var redraw = appearance != applied || now >= nextPaint;
            layer.Paint(visual.Plate, [], appearance, mouse, redraw,
                widgetContent: hidden is not null ? visual.Content : null);
            if (redraw) nextPaint = now + (hidden is not null && appearance.Blur > 0 ? 140 : 590);
            applied = appearance;
        }
        catch (System.Runtime.InteropServices.ExternalException)
        {
            watchdogFailed = true;
            StopPresentation();
        }
    }

    internal static bool IsCurrentOpening(int observedOpening, int currentOpening, bool hasHost) =>
        hasHost && observedOpening == currentOpening;

    private void PrepareWatchdog(long now)
    {
        if (watchdog is not null && (now - lastPulse >= 450 || host is not null && !watchdog.Watches(host.Handle)))
        {
            var current = watchdog.IsCurrent && (host is null || watchdog.Watches(host.Handle));
            var ready = current && watchdog.IsReady;
            var failed = !current || !ready && now - watchStarted > 1500;
            if (failed || hidden is not null && (!ready || NativeTranslucency.ReadOpacity(host!.Handle) != 1))
            {
                if (hidden is not null)
                {
                    watchdogFailed = true;
                    StopPresentation();
                }
                watchdog.Dispose();
                watchdog = null;
            }
            else
            {
                watchdog.KeepAlive();
                lastPulse = now;
            }
        }

        if (watchdog is not null || watchdogFailed || now < nextWatchScan) return;
        nextWatchScan = now + 1000;
        // Preparing the recovery process for the existing, hidden board avoids starting it on the first paint.
        if ((host ?? ShellReader.ReadWidgetHost()) is not { } target) return;
        watchdog = WidgetWatchdog.Start(target);
        watchStarted = lastPulse = now;
        watchdog?.KeepAlive();
        if (host is not null && watchdog is null) watchdogFailed = true;
    }

    private void CaptureMissed(long now)
    {
        captureMisses++;
        nextCapture = now + (now - openedAt < 320 ? 16 : content is null && captureMisses <= 4 ? 55 : 375);
        if (captureMisses < 3 || content is null) return;
        StopPresentation();
        content.Dispose();
        content = null;
    }

    private void StopPresentation()
    {
        hidden?.Dispose();
        hidden = null;
        layer?.Dispose();
        layer = null;
        applied = null;
    }

    private void Reset()
    {
        StopPresentation();
        content?.Dispose();
        content = null;
        sampledTone = TextTone.Auto;
        tone = new();
        watchdogFailed = false;
        captureMisses = 0;
    }

    public void Dispose()
    {
        Reset();
        watchdog?.Dispose();
        watchdog = null;
        if (capture is { } pending)
            _ = pending.ContinueWith(completed =>
            {
                if (completed.IsCompletedSuccessfully) completed.Result.Frame?.Dispose();
                else if (completed.Exception is { } error)
                    Trace.TraceWarning($"DesktopGlass discarded widget capture: {error.GetBaseException().Message}");
            }, TaskScheduler.Default);
    }
}
