namespace DesktopGlass;

internal sealed class WidgetEffect : IDisposable
{
    private SurfaceToneTracker tone = new();
    private ShellWindow? host;
    private Task<(ShellWindow Host, WidgetBoard.Frame? Frame, float? Luminance)>? capture;
    private WidgetBoard.Frame? content;
    private GlassLayer? layer;
    private NativeTranslucency? hidden;
    private WidgetWatchdog? watchdog;
    private Appearance? applied;
    private long nextScan, nextCapture, nextPaint, lastPulse, watchStarted;
    private TextTone sampledTone;
    private bool watchdogFailed;

    public void Draw(long now, Appearance appearance, Point mouse)
    {
        if (now >= nextScan)
        {
            nextScan = now + 100;
            var visible = ShellReader.ReadVisibleWidgetHost();
            if (visible != host)
            {
                Reset();
                host = visible;
                nextCapture = now + 290;
            }
        }
        if (capture is { IsCompleted: true } completed)
        {
            if (completed.IsCompletedSuccessfully)
            {
                var (window, frame, luminance) = completed.Result;
                if (window == host)
                {
                    content?.Dispose();
                    content = frame;
                    sampledTone = tone.Observe(luminance, now);
                    if (content is null) StopPresentation();
                }
                else frame?.Dispose();
            }
            capture = null;
        }
        if (host is not { } windowHost) return;
        if (capture is null && now >= nextCapture)
        {
            var plate = content?.Plate.Bounds;
            var readTone = appearance.TextTone == TextTone.Auto && hidden is not null;
            var selectedTone = appearance.TextTone == TextTone.Auto ? sampledTone : appearance.TextTone;
            nextCapture = now + (plate?.Contains(mouse) == true ? 110 : 215);
            capture = Task.Run(() =>
            {
                var luminance = readTone && plate is { } box ? BackdropCapture.Sample(new Rectangle(box.X + box.Width / 4,
                    box.Y + box.Height / 2, box.Width / 2, Math.Min(box.Height / 3, 540))) : null;
                return (windowHost, WidgetBoard.Capture(windowHost, selectedTone == TextTone.Light), luminance);
            });
        }
        if (content is not { } visual) return;
        try
        {
            if (hidden is null && !watchdogFailed)
            {
                if (watchdog is null)
                {
                    watchdog = WidgetWatchdog.Start(windowHost);
                    watchStarted = now;
                    watchdogFailed = watchdog is null;
                }
                if (watchdog?.IsReady == true)
                {
                    watchdog.KeepAlive();
                    lastPulse = now;
                    hidden = NativeTranslucency.TryCreate(windowHost.Handle);
                    if (hidden?.Apply(1) != true)
                    {
                        watchdogFailed = true;
                        StopPresentation();
                    }
                    nextPaint = 0;
                }
                else if (watchdog is not null && now - watchStarted > 1500)
                {
                    watchdogFailed = true;
                    StopPresentation();
                }
            }
            if (hidden is not null && now - lastPulse >= 450)
            {
                if (NativeTranslucency.ReadOpacity(windowHost.Handle) != 1 || watchdog?.IsReady != true)
                {
                    watchdogFailed = true;
                    StopPresentation();
                }
                else watchdog.KeepAlive();
                lastPulse = now;
            }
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

    private void StopPresentation()
    {
        hidden?.Dispose();
        hidden = null;
        watchdog?.Dispose();
        watchdog = null;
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
    }

    public void Dispose()
    {
        Reset();
        if (capture is { } pending)
            _ = pending.ContinueWith(completed =>
            {
                if (completed.IsCompletedSuccessfully) completed.Result.Frame?.Dispose();
            }, TaskScheduler.Default);
    }
}
