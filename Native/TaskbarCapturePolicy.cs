namespace DesktopGlass;

internal static class TaskbarCapturePolicy
{
    // Upper-strip overlaps are masked by the native sampler before copying.
    // The lower native taskbar, or an unknown popup bound, is still unsafe.

    public static bool CanShare(Rectangle bar, IReadOnlyList<Rectangle> visibleOverflow)
    {
        if (bar.Width <= 0 || bar.Height <= 0) return false;
        foreach (var window in visibleOverflow)
            if (window.Width <= 0 || window.Height <= 0 || window.IntersectsWith(bar)) return false;
        return true;
    }
}
