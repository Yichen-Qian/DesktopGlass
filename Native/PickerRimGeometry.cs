namespace DesktopGlass;

internal enum RimTrialRole { Pinyin, Ime, ImeChild, Overflow, Folder, Menu, Jump, Inset }

// Keep the already tested Pinyin geometry codec and the remaining routes on
// one guarded contract. Native hosts publish the actual plate, never a guessed rect.
internal static class PickerRimGeometry
{
    // Pass the peer into Layout, which clips the exterior against its guard
    // even for touching plates. Only genuine overlap is ambiguous.
    public static bool Apart(Rectangle a, Rectangle b) => !a.IntersectsWith(b);

    public static string Prefix(RimTrialRole role) => $"DesktopGlass.SubRim.{role}.";
    internal static Rectangle Decode(long value)
    {
        int Edge(int shift) => unchecked((short)(value >> shift));
        return Rectangle.FromLTRB(Edge(0), Edge(16), Edge(32), Edge(48));
    }

    public static Rectangle? Read(long value, Rectangle enclosure, Rectangle monitor,
        RimTrialRole role = RimTrialRole.Pinyin)
    {
        if (value == 0) return null;
        var r = Decode(value);
        return enclosure.Contains(r) && PanelPreviewPolicy.HasExterior(r,monitor) ? r : null;
    }
}

internal sealed class SmallSurfaceRimTrial : IDisposable
{
    private sealed class Slot(RimTrialRole role)
    {
        public SplitTaskbarPreview Rim { get; } = new(SplitTargetKind.Panel);
        public RimTrialRole Role { get; } = role;
        public bool Armed;
        public ShellWindow? Rejected;
        public string? Rejection;
        public (IntPtr Window, long Stamp) Ready;
    }

    private readonly Slot[] slots;
    private readonly string diagnosticArea;
    private readonly Action<string, IntPtr> publish;
    public SmallSurfaceRimTrial(ShellArea area, Action<string, IntPtr> publish)
    {
        this.publish = publish;
        diagnosticArea=area.ToString();
        slots = Enum.GetValues<RimTrialRole>().Where(r => r switch
        {
            RimTrialRole.Menu => area != ShellArea.Search,
            RimTrialRole.Inset => area is ShellArea.Search or ShellArea.Start,
            RimTrialRole.Jump => area == ShellArea.Flyouts,
            RimTrialRole.Folder => area == ShellArea.Start,
            _ => area == ShellArea.Taskbar
        })
            .Select(r => new Slot(r)).ToArray();
    }

    private void PublishReady(Slot slot, (IntPtr Window, long Stamp) next)
    {
        if (slot.Ready == next) return;
        var key = PickerRimGeometry.Prefix(slot.Role);
        publish(key + "Ready", IntPtr.Zero);
        publish(key + "Owner", next.Window);
        if (next.Stamp != 0) publish(key + "Ready", new IntPtr(next.Stamp));
        slot.Ready = next;
    }

    public void Tick(long now, uint owner, Func<RimTrialRole, Appearance?> style, int rate)
    {
        rate = FrameCadence.Normalize(rate);
        var observations = new (ShellWindow? Window, long Stamp)[slots.Length];
        for (var i = 0; i < slots.Length; ++i)
        {
            var slot = slots[i];
            var enabled = owner != 0 && rate != 0 && PanelRenderProfile.HasOptics(style(slot.Role));
            if (enabled != slot.Armed)
                publish(PickerRimGeometry.Prefix(slot.Role) + "Armed", (slot.Armed = enabled) ? new IntPtr(1) : IntPtr.Zero);
            slot.Rejected=null;slot.Rejection=null;
            if (enabled) {
                var found=ShellReader.ReadSmallSurfaceTrial(slot.Role,owner,out slot.Rejected,out slot.Rejection);
                observations[i]=found;
            }
        }
        ShellWindow? Sibling(RimTrialRole role)
        {
            for (var i = 0; i < slots.Length; ++i)
                if (slots[i].Role == role) return observations[i].Window;
            return null;
        }
        for (var i = 0; i < slots.Length; ++i)
        {
            var slot = slots[i];
            var (next, stamp) = observations[i];
            var peer = slot.Role switch
            {
                RimTrialRole.Ime => Sibling(RimTrialRole.ImeChild),
                RimTrialRole.ImeChild => Sibling(RimTrialRole.Ime),
                _ => null
            };
            if (next is not null && peer is not null && !PickerRimGeometry.Apart(next.Bounds, peer.Bounds))
            {
                // Overlapping menus cannot sample one another recursively. The child
                // owns the live rim until it closes. The parent keeps native glass.
                if (slot.Role == RimTrialRole.ImeChild) peer = null;
                else next = null;
            }
            // A second optical layer inside Start may otherwise sample the
            // context menu that is itself refracting this grid. Keep the
            // regular inset path until these two sampling regions separate.
            if (slot.Role == RimTrialRole.Inset && next is not null &&
                Sibling(RimTrialRole.Menu) is { } menu &&
                Rectangle.Inflate(next.Bounds, 40, 40).IntersectsWith(menu.Bounds))
                next = null;
            var exclude = next is null ? null : peer?.Bounds;
            var accepted=slot.Rim.ReadyFor(next,rate,exclude);
            slot.Rim.Probe.Observe(observations[i].Window??slot.Rejected,diagnosticArea,rate,style(slot.Role)?.Blur??0,accepted,
                observations[i].Window==null?slot.Rejection??"窗口关闭":next==null?"防止相邻或重叠菜单互采":accepted?"Ready":"等待就绪");
            slot.Rim.Tick(next, rate, now, static () => { },
                next is not null ? PanelRenderProfile.From(style(slot.Role)!) : null, exclude);
            PublishReady(slot, slot.Rim.ReadyFor(next, rate, exclude) ? (next!.Handle, stamp) : default);
        }
    }

    public void Dispose()
    {
        foreach (var slot in slots)
        {
            PublishReady(slot, default);
            publish(PickerRimGeometry.Prefix(slot.Role) + "Armed", IntPtr.Zero);
            slot.Rim.Dispose();
        }
    }
}
