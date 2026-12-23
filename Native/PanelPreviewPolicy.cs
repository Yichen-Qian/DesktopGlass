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
        return owner.Length!=0 && panel.Host==owner && panel.Handle!=IntPtr.Zero &&
            panel.Scale>0 && float.IsFinite(panel.Scale) && PanelRenderProfile.HasOptics(value) && HasExterior(panel.Bounds,monitor);
    }

    // The sampler needs at least one pixel outside the two-pixel exclusion.
    public static bool HasExterior(Rectangle b,Rectangle monitor) =>
        b.Width>0 && b.Height>0 && monitor.Contains(b) &&
        (b.Left-monitor.Left>2 || b.Top-monitor.Top>2 || monitor.Right-b.Right>2 || monitor.Bottom-b.Bottom>2);

    public static bool ParentVisible(Rectangle parent, Rectangle popup, Func<Point,bool> owns)
    {
        if (!popup.Contains(parent.Left+parent.Width/2,parent.Top+parent.Height/2)) return false;
        foreach (int i in new[] { 1,3 })
            foreach (int j in new[] { 1,3 })
            {
                var p = new Point(parent.Left+i*parent.Width/4,parent.Top+j*parent.Height/4);
                if (!popup.Contains(p) && owns(p)) return true;
            }
        return false;
    }

    public static bool PairAllowed(Rectangle a,Rectangle b) => !a.IntersectsWith(b);

}
