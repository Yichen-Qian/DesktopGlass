namespace DesktopGlass;

// An observed group, independent of effect settings, capture and presentation.
// The current worker supports up to two independent vertical surfaces. Unknown
// layouts keep the existing native material rather than taking partial ownership.
internal readonly record struct PanelTopology(ShellWindow? First, ShellWindow? Second)
{
    public static PanelTopology Resolve(ShellArea area, ShellWindow? host, ShellWindow[]? observations)
    {
        if (host is null) return default;
        if (area != ShellArea.Flyouts) return new(host, null);
        if (observations is null || observations.Length == 0) return default;
        ShellWindow? first = null, second = null;
        foreach (var panel in observations)
        {
            if (panel.Handle != host.Handle || panel.Host != host.Host || panel.Scale != host.Scale ||
                panel.Bounds.Width <= 0 || panel.Bounds.Height <= 0 || !host.Bounds.Contains(panel.Bounds))
                return default;
            if (panel == first || panel == second) continue;
            if (first is null) first = panel;
            else if (second is null) second = panel;
            else return default;
        }
        if (second is null) return new(first, null);
        if (!PanelPreviewPolicy.PairAllowed(first!.Bounds, second.Bounds)) return default;
        return second.Bounds.Top < first.Bounds.Top ? new(second, first) : new(first, second);
    }

    public PanelTopology WithLayout(Rectangle first, Rectangle second, Rectangle host)
    {
        ShellWindow? Match(ShellWindow? w)
        {
            if (w is null) return null;
            var r = w.Bounds;
            bool Matches(Rectangle x) => x.Width > 0 && x.Height > 0 && x.Location == r.Location &&
                Math.Abs(x.Width - r.Width) <= 1 && Math.Abs(x.Height - r.Height) <= 1 && host.Contains(x);
            var a = Matches(first);
            if (a == Matches(second)) return w;
            return w with { Bounds = a ? first : second };
        }
        var top = Match(First);
        var bottom = Match(Second);
        if (top != null && bottom != null && !PanelPreviewPolicy.PairAllowed(top.Bounds,bottom.Bounds)) return this;
        return new(top,bottom);
    }

    // UIA's outward rounding can add one pixel at the right/bottom when a
    // XAML brush changes. Never shift an origin or narrow the source gap of a pair.
    public PanelTopology Stabilize(PanelTopology prior, Rectangle host)
    {
        static bool SameOrigin(ShellWindow? a, ShellWindow? b)
        {
            if (a is null || b is null) return a == b;
            return a with { Bounds = b.Bounds } == b &&
                a.Bounds.Location == b.Bounds.Location &&
                b.Bounds.Contains(a.Bounds) && b.Bounds.Width - a.Bounds.Width <= 1 &&
                b.Bounds.Height - a.Bounds.Height <= 1;
        }
        if (First is null || !SameOrigin(First, prior.First) || !SameOrigin(Second, prior.Second) ||
            !host.Contains(prior.First!.Bounds)) return this;
        if (Second != null && !host.Contains(prior.Second!.Bounds)) return this;
        return prior;
    }

    // A media card can enter or leave without moving the control center.
    // Only a verified pair may use the mutable upper exclusion.
    public bool TryControlCenter(out ShellWindow? lower, out ShellWindow? media, out int margin)
    {
        lower = Second ?? First;
        media = Second is null ? null : First;
        margin = 0;
        if (lower?.PlateId != "ControlCenterRegion" ||
            (media is not null && media.PlateId != "MediaTransportControlsRegion")) return false;
        if (media is not null)
        {
            var available = lower.Bounds.Top - media.Bounds.Bottom - 2;
            if (available <= 2) return false; // No source row after both two-pixel guards.
            margin = Math.Min(available, 40);
        }
        return true;
    }

    public bool CanUse(Func<ShellWindow, bool> supports) =>
        First is not null && supports(First) && (Second is null || supports(Second));
}

internal sealed class PanelTopologyGate
{
    private PanelTopology tracked;
    private int selected;
    private long firstSeen;
    private bool confirmed;


    public bool Update(PanelTopology topology, long now, int rate, bool eligible, bool layoutPublished = true)
    {
        if (!eligible || rate == 0 || topology.First is null)
        {
            tracked = default;
            return false;
        }
        if (tracked != topology || selected != rate)
        {
            tracked = topology;
            selected = rate;
            firstSeen = now;
            confirmed = false;
            return false;
        }
        // UIA can give two answers for one compositor frame during slide-in.
        // Fast confirmation needs independent XAML geometry. When no surface
        // can be published retain the ordinary discovery interval. A transient
        // property change alone must not evict a running worker.
        if (!confirmed && now - firstSeen >= (layoutPublished ? 16 : 125)) confirmed = true;
        return confirmed;
    }
}
