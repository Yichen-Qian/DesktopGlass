using System.ComponentModel;
using System.Diagnostics;
using System.Runtime.InteropServices;

namespace DesktopGlass;

internal readonly record struct PanelObservation(ShellWindow? Panel, float? Luminance, byte[]? Glass, bool CaptureFailed)
{
    public static PanelObservation Read(ShellWindow? panel, bool exposed, Func<Rectangle, float?>? tone,
        Func<ShellWindow, byte[]?>? glass)
    {
        if (panel is null || !exposed) return new(panel, null, null, false);

        var luminance = tone is null ? null : ReadOptional(() => tone(panel.Bounds), "panel luminance");
        var frame = glass is null ? null : ReadOptional(() => glass(panel), "panel backdrop");
        return new(panel, luminance, frame, tone is not null && luminance is null || glass is not null && frame is null);
    }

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
