namespace DesktopGlass;

internal static class PanelPreviewPolicy
{
    public static bool Supports(ShellArea area, ShellWindow panel, Appearance value, Rectangle monitor)
    {
        var owner = area switch
        {
            ShellArea.Start => "StartMenuExperienceHost",
            ShellArea.Search => "SearchHost",
            ShellArea.Flyouts => "ShellExperienceHost",
            _ => ""
        };
        if (owner.Length == 0 || panel.Host != owner || panel.Handle == IntPtr.Zero ||
            Math.Abs(panel.Scale - 1.25f) >= .001f) return false;
        var box = panel.Bounds;
        var guard = Rectangle.Inflate(box, 4, 4);
        return box.Width is >= 300 and <= 2000 && box.Height is >= 200 and <= 2000 &&
            monitor.Contains(guard) && box.Width < monitor.Width * .9 && box.Height < monitor.Height * .95 &&
            value.Material == Material.Glass;
    }

    // The flyout host places two separate plates in a vertical stack. The open gap
    // must include both exclusion margins; arbitrarily overlapping plates fall back.
    public static bool PairAllowed(Rectangle a, Rectangle b) =>
        a.Bottom + 8 <= b.Top || b.Bottom + 8 <= a.Top;

    internal sealed class VisibilityGate
    {
        private ShellWindow? tracked;
        private int selected;
        private long since;

        public bool Update(ShellWindow? panel, long now, int rate, bool eligible)
        {
            if (!eligible || rate == 0 || panel is null)
            {
                tracked = null;
                return false;
            }
            if (tracked != panel || selected != rate)
            {
                tracked = panel;
                selected = rate;
                since = now;
            }
            return now - since >= 450;
        }
    }
}
