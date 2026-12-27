using System.Buffers;
using System.Buffers.Binary;
using System.ComponentModel;
using System.Diagnostics;
using System.Drawing.Imaging;
using System.IO.MemoryMappedFiles;
using System.Runtime.InteropServices;
using DesktopGlass;

CheckProductContracts();
CheckMenuMigration();
static void CheckProductContracts()
{
    var wireBudget = MaterialWire.Current;
    Require(wireBudget.FitsFrame(2400, 400) && wireBudget.FitsFrame(400, 2400));
    Require(wireBudget.FitsFrame(4400, 1100) && !wireBudget.FitsFrame(4400, 1101));
    Require(!wireBudget.FitsFrame(int.MaxValue, int.MaxValue) && !wireBudget.FitsFrame(31, 60));
    static long Wire(Rectangle r) => unchecked((long)((ulong)(ushort)r.Left |
        (ulong)(ushort)r.Top<<16 | (ulong)(ushort)r.Right<<32 | (ulong)(ushort)r.Bottom<<48));
    foreach (var monitor in new[]{new Rectangle(-3840,-2160,3840,2160), new Rectangle(-1920,0,1920,1080),
                                 new Rectangle(0,-2560,1440,2560),new Rectangle(0,0,7680,4320)})
    foreach (var scale in new[] { 1f, 1.25f, 1.5f, 2f, 2.5f, 3f }) {
        var box=new Rectangle(monitor.Left+20, monitor.Top+10, (int)(340*scale), (int)(245*scale));
        foreach (var role in Enum.GetValues<RimTrialRole>())
            Require(PickerRimGeometry.Read(Wire(box),monitor,monitor,role)==box);
        var panel=new ShellWindow((IntPtr)1,Surface.Start,box,scale,"StartMenuExperienceHost");
        Require(PanelPreviewPolicy.Supports(ShellArea.Start,panel,Preferences.Default.Start,monitor));
        Require(!PanelPreviewPolicy.Supports(ShellArea.Search,panel,Preferences.Default.Start,monitor));
    }
    Require(PickerRimGeometry.Decode(Wire(new(-80,-80,100,100)))==new Rectangle(-80,-80,100,100));
    foreach(int fps in new[]{30,60,120}){
        Require(!FrameDiagnostics.LateGpu(fps,fps,0,0,1000.0/fps));
        Require(FrameDiagnostics.LateGpu(fps,fps,0,0,2000.0/fps));
        Require(FrameDiagnostics.LateGpu(fps,fps/2,0,0,null));
        Require(FrameDiagnostics.LateGpu(fps,null,0,1,null));
        Require(FrameDiagnostics.LateGpu(fps,fps,1,0,null));
    }
    Console.WriteLine("Product contracts: signed virtual desktop, 192 roles/layouts, scale, owner, clock OK");
}

CheckPickerRimGeometry();

static void CheckMenuMigration()
{
    var path = Path.GetTempFileName();
    try
    {
        var legacy = Preferences.Default with { Groups = null, GlobalFrameRate = 120 };
        legacy = legacy.With(Surface.Tray, legacy.Tray with { Blur = 27, BodyOpacity = 39, Tint = -12345 });
        legacy = legacy.With(Surface.Start, legacy.Start with { Refraction = 9, TextTone = TextTone.Dark });
        legacy = legacy.SaveConfiguration(Surface.Start, 4, legacy.Start).SaveConfiguration(Surface.Tray, 1, legacy.Tray);
        PreferencesStore.Save(path, legacy);
        var now = PreferencesStore.Load(path);
        var all = Enum.GetValues<Surface>();
        foreach (var group in all)
        {
            var source = group.Source();
            DesktopGlass.Appearance? Upgraded(DesktopGlass.Appearance? item) =>
                group == Surface.SearchMenu && item != null ? item with { Blur = 3 } : item;
            Require(now.For(group) == Upgraded(legacy.For(source)));
            for (int i = 0; i < Preferences.ConfigurationLimit; ++i)
                Require(now.Saved(group, i) == Upgraded(legacy.Saved(source, i)));
            var change = now.For(group) with { Blur = 19, Refraction = 0, Transparency = 0, BodyOpacity = 0, Tint = -6421 };
            PreferencesStore.Save(path, now.With(group, change).SaveConfiguration(group, 1, change));
            var loaded = PreferencesStore.Load(path);
            Require(loaded.GlobalFrameRate == 120);
            foreach (var other in all)
            {
                Require(loaded.For(other) == (other == group ? change : now.For(other)));
                Require(loaded.Saved(other, 1) == (other == group ? change : now.Saved(other, 1)));
            }
        }
        var prior = now with { HasSearchMenuBlur = false };
        var oldMenu = prior.For(Surface.SearchMenu) with { Blur = 1, Transparency = 100 };
        PreferencesStore.Save(path, prior.With(Surface.SearchMenu, oldMenu).SaveConfiguration(Surface.SearchMenu, 0, oldMenu));
        var migrated = PreferencesStore.Load(path);
        Require(migrated.For(Surface.SearchMenu) == (oldMenu with { Blur = 3 }));
        Require(migrated.Saved(Surface.SearchMenu, 0)?.Blur == 3);
        Require(Preferences.Default.For(Surface.SearchMenu).Blur == 3);
        var zero = oldMenu with { Blur = 0 };
        PreferencesStore.Save(path, migrated.With(Surface.SearchMenu, zero).SaveConfiguration(Surface.SearchMenu, 0, zero));
        var reopened = PreferencesStore.Load(path);
        Require(reopened.For(Surface.SearchMenu) == zero && reopened.Saved(Surface.SearchMenu, 0) == zero);
        Require(reopened.For(Surface.Search) == now.For(Surface.Search));
        Console.WriteLine($"Migration, preset slots and independent round-trip for {all.Length} surfaces OK");
    }
    finally { File.Delete(path); }
}
CheckPanelPreviewPolicy();
CheckPanelTopology();
CheckIndependentPanelWork();
CheckRendererBoundaries();
CheckSplitPreviewPolicy();
CheckSplitRimHandoff();
CheckIdleTaskbarDeadline();
CheckPanelSampling();
CheckWidgetCaptureGeneration();
CheckComponentIsolation();
CheckFramePublication();
CheckBackdropFrameOwnership();
CheckTargetMap();
CheckLuminance();
CheckSharedCaptureLuminance();
CheckCellMedian();
CheckGlintReuse();
CheckTrayLifecycle();
CheckTaskbarControlLayer();
CheckRimReuse();
CheckRimBuffers();
Console.WriteLine("Panel observation, widget capture generation, component isolation, protocol revision, frame publication, target map and luminance: OK");

if (args.Contains("--benchmark"))
{
    MeasureBackdropBufferAllocation();
    foreach (var size in new[] { new Size(1000, 900), new Size(2048, 2048) })
    {
        using var image = MakeSample(size);
        Measure("copy", size, () => SampleWithCopy(image));
        Measure("direct", size, () => BackdropCapture.MeasureLuminance(image));
    }
}

static void CheckPickerRimGeometry()
{
    var display = new Rectangle(0, 0, 3840, 2160);
    var plate = Rectangle.FromLTRB(3350, 1450, 3790, 2040);
    var enclosure = Rectangle.FromLTRB(3330, 1430, 3800, 2070);
    var packed = unchecked((long)((ulong)3350 | (ulong)1450 << 16 | (ulong)3790 << 32 | (ulong)2040 << 48));
    void Require(bool passed, string description)
    {
        if (!passed) throw new Exception("Picker geometry: " + description);
    }
    Require(PickerRimGeometry.Read(packed, enclosure, display) == plate, "native validated plate accepted");
    Require(PickerRimGeometry.Read(0, enclosure, display) is null, "closed plate rejected");
    static long Stamp(Rectangle box) => (long)(ushort)box.Left | (long)(ushort)box.Top << 16 |
        (long)(ushort)box.Right << 32 | (long)(ushort)box.Bottom << 48;
    foreach (var (role, box) in new[] {
        (RimTrialRole.Menu, new Rectangle(1617,1405,122,47)),
        (RimTrialRole.ImeChild, new Rectangle(3703,1759,122,87)),
        (RimTrialRole.Jump, new Rectangle(1571,1961,369,123)) })
    {
        Require(PickerRimGeometry.Read(Stamp(box),box,display,role)==box,role+" measured size");
        Require(PickerRimGeometry.Read(Stamp(box),Rectangle.Empty,display,role)==null,role+" outside host");
        Require(PickerRimGeometry.Read(Stamp(box),box,display,RimTrialRole.Folder)==box,role+" uses shared exterior guard");
    }
    var flush = new Rectangle(3643,1998,197,87);
    Require(PickerRimGeometry.Read(Stamp(flush),flush,display,RimTrialRole.Menu)==flush,"clock menu may touch display edge");
    foreach (var left in new[] { -1,0,1,2,3,4,3642,3643,3644 })
    {
        var edge = flush with { X = left };
        Require(PickerRimGeometry.Read(Stamp(edge),edge,display,RimTrialRole.Menu).HasValue ==
            display.Contains(edge), "side clipping must stay on screen");
    }
    Require(PickerRimGeometry.Read(Stamp(flush),flush,display,RimTrialRole.Ime)==flush,"valid adjacent exterior");
    var overflow = Rectangle.FromLTRB(3357, 1907, 3650, 2100);
    var overflowWord = unchecked((long)((ulong)3357 | (ulong)1907 << 16 | (ulong)3650 << 32 | (ulong)2100 << 48));
    Require(PickerRimGeometry.Read(overflowWord, overflow, display, RimTrialRole.Overflow) == overflow, "measured tray size accepted");
    Require(PickerRimGeometry.Read(overflowWord, overflow, display) == overflow, "role-independent physical bounds");
    Require(PickerRimGeometry.Prefix(RimTrialRole.Ime) != PickerRimGeometry.Prefix(RimTrialRole.ImeChild), "separate menu ownership");
    Require(PickerRimGeometry.Apart(new(100,100,200,100), new(306,100,200,120)), "horizontal peer exclusion can be rendered");
    Require(PickerRimGeometry.Apart(new(100,100,200,100), new(300,100,200,120)), "touching plates use clipped peer strips");
    Require(!PickerRimGeometry.Apart(new(100,100,200,100), new(299,100,200,120)), "overlap keeps single owner");
    var picker = new ShellWindow((IntPtr)30, Surface.Tray, plate, 1.25f, "explorer", "Pinyin");
    Require(SplitTaskbarPreview.LaunchArguments(SplitTargetKind.Panel, 7, "trial", picker, -1, 99, null)[^1] == "--sub=0", "picker worker requires native claim");
    var start = new ShellWindow((IntPtr)30, Surface.Start, plate, 1.25f, "StartMenuExperienceHost");
    Require(SplitTaskbarPreview.LaunchArguments(SplitTargetKind.Panel, 7, "trial", start, -1, 99, null).Count == 9, "normal Start worker protocol unchanged");
    Require(PickerRimGeometry.Read(packed, Rectangle.FromLTRB(3370,1450,3800,2060), display) is null, "stale plate rejected");
    Require(PickerRimGeometry.Read(packed, enclosure, new Rectangle(0,0,3700,2160)) is null, "off-monitor plate rejected");
    Require(PickerRimGeometry.Read(packed, enclosure, new Rectangle(-80,0,4000,2160)) == plate, "nonzero monitor origin accepted");
}

static void CheckPanelTopology()
{
    var host = new ShellWindow(new IntPtr(7), Surface.Taskbar, new Rectangle(3300, 900, 540, 1200), 1.25f, "ShellExperienceHost");
    var top = host with { Bounds = new Rectangle(3375, 1309, 450, 223) };
    var bottom = host with { Bounds = new Rectangle(3375, 1547, 450, 538) };
    var one = PanelTopology.Resolve(ShellArea.Flyouts, host, [bottom]);
    var pair = PanelTopology.Resolve(ShellArea.Flyouts, host, [bottom, top]);
    Require(one is { First: not null, Second: null } && one.First == bottom);
    Require(pair == PanelTopology.Resolve(ShellArea.Flyouts, host, [top, bottom]));
    Require(pair.First == top && pair.Second == bottom);
    var jitter = new PanelTopology(top, bottom with {Bounds = new Rectangle(3375,1547,451,539)});
    Require(jitter.Stabilize(pair,host.Bounds)==jitter);
    Require(pair.Stabilize(jitter,host.Bounds)==jitter);
    var rounded = new PanelTopology(top with { Bounds=new Rectangle(3375,1309,451,224) }, jitter.Second);
    Require(rounded.WithLayout(bottom.Bounds,top.Bounds,host.Bounds)==pair);
    Require(rounded.WithLayout(default,default,host.Bounds)==rounded);
    Require(rounded.WithLayout(top.Bounds,bottom.Bounds,top.Bounds)==new PanelTopology(top,jitter.Second));
    Require(rounded.WithLayout(top.Bounds with { X=3376 },default,host.Bounds)==rounded);
    Require(rounded.WithLayout(top.Bounds with { Width=449 },default,host.Bounds)==rounded);
    Require(rounded.WithLayout(top.Bounds,top.Bounds,host.Bounds)==rounded);
    Require(pair.Stabilize(rounded,host.Bounds)==rounded);
    Require(rounded.Stabilize(pair,host.Bounds)==rounded);
    Require(pair.Stabilize(rounded with {First=top with { Bounds=new Rectangle(3375,1309,450,226) }},host.Bounds)==pair);
    Require(jitter.Stabilize(one,host.Bounds)==jitter);
    Require(jitter.Stabilize(pair with { Second = bottom with { Scale=1.5f } },host.Bounds)==jitter);
    Require(jitter.Stabilize(pair with { Second = bottom with { Bounds=new Rectangle(3375,1548,450,538) } },host.Bounds)==jitter);
    Require(jitter.Stabilize(pair with { Second = bottom with { Bounds=new Rectangle(3375,1547,453,538) } },host.Bounds)==jitter);
    Require(jitter.Stabilize(pair,top.Bounds)==jitter);
    Require(PanelTopology.Resolve(ShellArea.Flyouts, host, [top, top, bottom]) == pair);
    Require(PanelTopology.Resolve(ShellArea.Flyouts, host, [top, bottom with { Handle = new IntPtr(8) }]).First is null);
    Require(PanelTopology.Resolve(ShellArea.Flyouts, host, [top, bottom with { Bounds = bottom.Bounds with { Y = 1525 } }]).First is null);
    Require(PanelTopology.Resolve(ShellArea.Flyouts, host, [top, bottom with { Bounds = bottom.Bounds with { X = 10 } }]).First is null);
    Require(PanelTopology.Resolve(ShellArea.Flyouts, null, [bottom]).First is null);
    var third = host with { Bounds = new Rectangle(3375, 1010, 450, 223) };
    Require(PanelTopology.Resolve(ShellArea.Flyouts, host, [top, bottom, third]).First is null);
    var control = bottom with { PlateId = "ControlCenterRegion" };
    var media = top with { PlateId = "MediaTransportControlsRegion" };
    Require(new PanelTopology(control, null).TryControlCenter(out var single, out _, out var full) && full == 0);
    Require(new PanelTopology(media, control).TryControlCenter(out var same, out var other, out var gap)
        && single == same && other == media && gap == 13);
    ShellWindow WithGap(int pixels) => media with {Bounds = media.Bounds with {Y=control.Bounds.Top-pixels-media.Bounds.Height}};
    Require(new PanelTopology(WithGap(5), control).TryControlCenter(out _,out _,out var narrow) && narrow==3);
    Require(!new PanelTopology(WithGap(4), control).TryControlCenter(out _,out _,out _));
    Require(!new PanelTopology(top, control).TryControlCenter(out _, out _, out _));
    Require(!new PanelTopology(control, media).TryControlCenter(out _, out _, out _));
    Require((new PanelRenderProfile(0, 0, 0, 0, 13).Word >> 19) == 13);
    var slide = new PanelTopologyGate();
    Require(!slide.Update(one,64,60,true,false));
    Require(!slide.Update(one,66,60,true,false));
    Require(!slide.Update(pair,98,60,true,false));
    Require(!slide.Update(pair,104,60,true,true));
    Require(!slide.Update(pair,135,60,true,false));
    Require(slide.Update(pair,150,60,true,true));
    Require(slide.Update(pair,155,60,true,false));
    Require(!slide.Update(one,200,60,true,false));
    Require(slide.Update(one,325,60,true,false));
    var stable = new PanelTopologyGate();
    Require(!stable.Update(one, 100, 165, true));
    Require(stable.Update(one, 549, 165, true));
    Require(stable.Update(one, 550, 165, true));
    Require(!stable.Update(pair, 551, 165, true));
    Require(stable.Update(pair, 1001, 165, true));
    Require(!stable.Update(one, 1002, 165, true));
    Require(stable.Update(one, 1452, 165, true));
    Require(!stable.Update(one, 1453, 60, true));
    Require(!stable.Update(one, 1903, 60, false));
    Require(!stable.Update(one, 1904, 60, true));
    Console.WriteLine("Panel topology and ownership-boundary regression passed.");
}
static void CheckPanelPreviewPolicy()
{
    var p = Preferences.Default;
    Require(p.GlobalFrameRate == 60);
    var box = new Rectangle(900, 1000, 803, 908);
    var display = new Rectangle(0, 0, 3840, 2160);
    var app = p.Start;
    var start = new ShellWindow(new IntPtr(1), Surface.Start, box, 1.25f, "StartMenuExperienceHost");
    var search = start with { Host = "SearchHost" };
    var flyout = start with { Host = "ShellExperienceHost", Surface = Surface.Taskbar };
    var nested = new Rectangle(1200,1300,210,305);
    Require(PanelPreviewPolicy.ParentVisible(box,nested, p => p.X<1200 && p.Y<1300));
    Require(!PanelPreviewPolicy.ParentVisible(box,nested, _ => false));
    Require(!PanelPreviewPolicy.ParentVisible(box,box, _ => true));
    Require(!PanelPreviewPolicy.ParentVisible(box,new(900,1000,80,80), _ => true));
    Require(PanelPreviewPolicy.Supports(ShellArea.Start, start, app, display));
    Require(PanelPreviewPolicy.Supports(ShellArea.Search, search, app, display));
    Require(PanelPreviewPolicy.Supports(ShellArea.Flyouts, flyout, app, display));
    Require(!PanelPreviewPolicy.Supports(ShellArea.Start, search, app, display));
    Require(!PanelPreviewPolicy.Supports(ShellArea.Taskbar, flyout, app, display));
    Require(!PanelPreviewPolicy.Supports(ShellArea.Flyouts, flyout with { Bounds = display }, app, display));
    Require(PanelPreviewPolicy.Supports(ShellArea.Start, start with { Scale = 1f }, app, display));
    Require(PanelPreviewPolicy.Supports(ShellArea.Start, start with { Bounds = box with { X = 0 } }, app, display));
    foreach (var blur in new[] {0, 1, 3, 15, 30})
    foreach (var strength in new[] {0, 1, 40, 80, 100})
    {
        var adjusted = app with { Blur = blur, Refraction = strength, Tint = unchecked((int)0xff123456) };
        if (!PanelPreviewPolicy.Supports(ShellArea.Start, start, adjusted, display) ||
            !PanelPreviewPolicy.Supports(ShellArea.Search, search, adjusted, display) ||
            !PanelPreviewPolicy.Supports(ShellArea.Flyouts, flyout, adjusted, display))
            throw new InvalidOperationException($"A valid glass profile fell back: blur={blur}, strength={strength}");
    }
    foreach (var preset in Enum.GetValues<Material>())
    {
        var daily = app with { Material = preset, Blur = 1, Transparency = 92, Refraction = 80 };
        Require(PanelPreviewPolicy.Supports(ShellArea.Start, start, daily, display));
        Require(PanelPreviewPolicy.Supports(ShellArea.Flyouts, flyout, daily, display));
        Require(PanelPreviewPolicy.Supports(ShellArea.Search, search, daily, display));
        Require(PanelRenderProfile.From(daily) == PanelRenderProfile.From(daily with { Material = Material.Glass }));
    }
    Require(!PanelRenderProfile.HasOptics(null));
    foreach (var surface in Enum.GetValues<Surface>())
        Require(PanelRenderProfile.HasOptics(Preferences.Default.For(surface) with { Material = Material.Custom }));
    var profile = PanelRenderProfile.From(app with
        { Transparency = 0, Blur = 30, Refraction = 20, Tint = unchecked((int)0xff123456) });
    Require(unchecked((ulong)profile.Word) == 0xff1234560006429eUL);
    var token = Guid.NewGuid().ToString("N");
    using (var writer = new PanelRenderChannel(token, profile))
    using (var map = System.IO.MemoryMappedFiles.MemoryMappedFile.OpenExisting(
        PanelRenderChannel.Name(token), System.IO.MemoryMappedFiles.MemoryMappedFileRights.Read))
    using (var reader = map.CreateViewAccessor(0, sizeof(long), System.IO.MemoryMappedFiles.MemoryMappedFileAccess.Read))
    {
        Require(reader.ReadInt64(0) == profile.Word);
        writer.Publish(default);
        Require(reader.ReadInt64(0) == 0);
        writer.Publish(profile);
        Require(reader.ReadInt64(0) == profile.Word);
    }
    var peer = flyout with { Bounds = new Rectangle(900, 450, 803, 535) };
    Require(PanelPreviewPolicy.PairAllowed(flyout.Bounds, peer.Bounds));
    Require(!PanelPreviewPolicy.PairAllowed(flyout.Bounds, flyout.Bounds));
    Require(PanelPreviewPolicy.PairAllowed(flyout.Bounds, peer.Bounds with { Y = 465 }));
    var gate = new PanelTopologyGate();
    var single = new PanelTopology(start, null);
    Require(!gate.Update(single, 100, 60, true));
    Require(gate.Update(single, 549, 60, true));
    Require(gate.Update(single, 550, 60, true));
    Require(!gate.Update(single, 551, 60, false));
    Require(!gate.Update(single, 552, 60, true));
    Require(!gate.Update(new PanelTopology(search, null), 1100, 60, true));
    Require(!gate.Update(new PanelTopology(search, null), 1150, 0, true));
    var dir = Path.Combine(Path.GetTempPath(), Guid.NewGuid().ToString("N"));
    var path = Path.Combine(dir, "settings.json");
    try
    {
        Directory.CreateDirectory(dir);
        var fields = System.Text.Json.JsonSerializer.SerializeToNode(p)!.AsObject();
        fields.Remove(nameof(Preferences.GlobalFrameRate));
        fields["TaskbarPreviewRate"] = 30;
        fields["PanelPreviewRate"] = 120;
        File.WriteAllText(path, fields.ToJsonString());
        Require(PreferencesStore.Load(path).GlobalFrameRate == 60);
        fields[nameof(Preferences.GlobalFrameRate)] = 60;
        File.WriteAllText(path, fields.ToJsonString());
        var singleRate = PreferencesStore.Load(path);
        Require(singleRate.GlobalFrameRate == 60);
        PreferencesStore.Save(path, singleRate);
        var written = System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(path))!.AsObject();
        Require(!written.ContainsKey("TaskbarPreviewRate") && !written.ContainsKey("PanelPreviewRate"));
        Require(written[nameof(Preferences.GlobalFrameRate)]!.GetValue<int>() == 60);
        Console.WriteLine("Only GlobalFrameRate controls cadence. Obsolete rate keys ignored and omitted: OK");
        foreach (var rate in new[] { 30, 60, 120 })
        {
            foreach (var group in Enum.GetValues<Surface>())
            {
                var value = p.For(group);
                foreach (var appearance in new[] { value with { Blur = 0 }, value with { Blur = 30 },
                    value with { Refraction = 0 }, value with { Transparency = 100 }, value with { Tint = -100 },
                    value with { BodyOpacity = 70 }, value with { TextTone = TextTone.Light },
                    value with { Blur = 30, Refraction = 100, Transparency = 0, TextTone = TextTone.Dark } })
                {
                    var updated = (p with { GlobalFrameRate = rate }).With(group, appearance).SaveConfiguration(group, 0, appearance);
                    PreferencesStore.Save(path, updated);
                    var loaded = PreferencesStore.Load(path);
                    Require(loaded.GlobalFrameRate == rate);
                    foreach (var other in Enum.GetValues<Surface>())
                    {
                        Require(loaded.For(other) == (group == other ? appearance : p.For(other)));
                        Require(loaded.Saved(other, 0) == (group == other ? appearance : null));
                    }
                }
            }
        }
    }
    finally
    {
        if (File.Exists(path)) File.Delete(path);
        if (Directory.Exists(dir)) Directory.Delete(dir);
    }
    Console.WriteLine("Global rate, 264 appearance/slot roundtrips and group isolation: OK");
}

static void CheckRendererBoundaries()
{
    var taskbar = new Rectangle(0, 2100, 3840, 60);
    Require(TaskbarCapturePolicy.CanShare(taskbar, []));
    Require(TaskbarCapturePolicy.CanShare(taskbar, [new Rectangle(3300, 1850, 350, 210)]));
    Require(TaskbarCapturePolicy.CanShare(taskbar, [new Rectangle(3300, 1850, 350, 211)]));
    Require(!TaskbarCapturePolicy.CanShare(taskbar, [new Rectangle(3300, 2130, 200, 20)]));
    Require(!TaskbarCapturePolicy.CanShare(taskbar, [Rectangle.Empty])); // Unknown visible obstruction.

    var w = new ShellWindow((IntPtr)4, Surface.Start, new Rectangle(250, 150, 700, 800), 1.25f, "SearchHost");
    var schedule = new PanelWorkSchedule();
    schedule.Observe(w);
    var both = PanelSamplePurpose.Backdrop | PanelSamplePurpose.Ink;
    var first = schedule.SampleDue(1000, both) ?? throw new Exception("Both samples due");
    Require(first.Purpose == both);
    schedule.SampleStarted(1000, first.Purpose);
    schedule.SampleFailed(first, 1000, PanelSamplePurpose.Ink);
    Require(schedule.SampleDue(1125, both)?.Purpose == PanelSamplePurpose.Backdrop);
    schedule.SampleFailed(first, 1125, PanelSamplePurpose.Backdrop);
    Require(schedule.SampleDue(1375, both)?.Purpose == PanelSamplePurpose.Ink);
    Require(schedule.SampleDue(1375, PanelSamplePurpose.Backdrop) is null);
    Require(schedule.SampleDue(1500, PanelSamplePurpose.Ink)?.Purpose == PanelSamplePurpose.Ink);
    Console.WriteLine("Tray is gated by real capture overlap; backdrop and ink have separate failure clocks: OK");
}

static void CheckIndependentPanelWork()
{
    Rectangle left = new(-1440,-100,1440,900), right = new(0,-100,1920,1200);
    Require(ShellReader.FindOpeningEdge(new(0,-100), [left,right]) is null);
    Require(ShellReader.FindOpeningEdge(new(-1440,-100), [left,right]) is {Left:-1440, Height:900});
    Require(ShellReader.FindOpeningEdge(new(1920,-100), [left,right]) is {Right:1920, Height:1200});
    Require(ShellReader.FindOpeningEdge(new(200,-100), [left,right]) is null);
    var activation = new OpeningWindow();
    int attempts = 0, captures = 0;
    bool TryCalendar(IntPtr hwnd)
    {
        Require(hwnd == 7);
        if (++attempts < 6) return false;
        ++captures;
        return true;
    }
    // Replay v219's cold calendar: foreground at 66 ms, usable size only at 147 ms.
    foreach (long at in new long[]{66,82,98,116,144,147,159,200,450})
        activation.Observe(7,at,TryCalendar);
    Require(attempts == 6 && captures == 1);
    activation.Observe(0,451,_ => throw new Exception());
    activation.Observe(7,460,TryCalendar);
    Require(captures == 2);
    activation.Observe(8,480,_ => false);
    activation.Observe(8,800,_ => throw new Exception());
    activation.Observe(9,810,_ => false);
    activation.Observe(10,815,h => h == 10);
    activation.Observe(10,820,_ => throw new Exception());
    var state = new PanelWorkSchedule();
    var win = new ShellWindow(new IntPtr(4), Surface.Start, new Rectangle(240, 150, 600, 800), 1.25f, "SearchHost");
    state.Observe(win);
    Require(state.CanDiscover(1000));
    state.DiscoveryStarted(1000);
    Require(!state.CanConfirm(1015,1800) && state.CanConfirm(1016,1800) && !state.CanConfirm(1016,1016));
    var first = state.SampleDue(1000) ?? throw new Exception("First sample should be ready");
    state.SampleStarted(1000);
    state.SampleFailed(first, 1000);
    Require(state.CanDiscover(1125)); // Optional capture failure cannot postpone discovery.
    Require(state.SampleDue(1125) is null);
    state.Observe(null);
    state.Observe(win);
    Require(!state.Accept(first)); // Same handle after a close is still a new opening.
    var second = state.SampleDue(1125) ?? throw new Exception("New opening cannot inherit old backoff");
    Require(state.Accept(second));
    state.SampleFailed(first, 1125); // Late failed work from an old opening must not poison the new one.
    Require(state.SampleDue(1125) == second);
    state.Reset();
    Require(!state.Accept(second) && state.CanDiscover(0) && state.SampleDue(10000) is null);
}

static void CheckSplitPreviewPolicy()
{
    Require(Preferences.Default.GlobalFrameRate == 60);
    foreach (var fps in new[] { 30, 60, 120 })
    {
        Require(FrameCadence.Normalize(fps) == fps);
        Require(FrameCadence.Glint(fps) == (fps == 30 ? 30 : 60));
    }
    foreach (var invalid in new[] { -1, 0, 15, 59, 90, 144, 165, 360, 999 })
        Require(FrameCadence.Normalize(invalid) == 60);
    var target = new ShellWindow(new IntPtr(1), Surface.Taskbar, new Rectangle(0, 2100, 3840, 60), 1.25f, "explorer");
    var optics = Preferences.Default.Taskbar;
    Require(SplitTaskbarPreview.Supported(target, optics));
    Require(!SplitTaskbarPreview.Supported(target with { Surface = Surface.Start }, optics));
    foreach(var dpi in new[]{1f,1.25f,1.5f,2f})foreach(var width in new[]{1366,1920,2560,3840,5120}){
        Require(SplitTaskbarPreview.Supported(target with { Scale=dpi,Bounds=new(0,1000,width,(int)(48*dpi))},optics));
        Require(!SplitTaskbarPreview.Supported(target with { Bounds=Rectangle.Empty },optics));
    }
    foreach (var blur in new[] { 0, 1, 7, 15, 30 })
    foreach (var refraction in new[] { 0, 20, 80, 100 })
    foreach (var transparency in new[] { 0, 24, 76, 100 })
    {
        var edited = optics with { Blur = blur, Refraction = refraction, Transparency = transparency,
            Tint = unchecked((int)0xff123456), TextTone = TextTone.Dark, BodyOpacity = 65 };
        if (!SplitTaskbarPreview.Supported(target, edited))
            throw new InvalidOperationException($"Taskbar slider accidentally changed renderer: {edited}");
    }
    foreach (var preset in Enum.GetValues<Material>())
        Require(SplitTaskbarPreview.Supported(target, optics with { Material = preset }));
    var calendar = target with { Host = "ShellExperienceHost", Bounds = new Rectangle(3405, 1550, 420, 595) };
    Require(calendar.Surface == target.Surface);
    var barArgs = SplitTaskbarPreview.LaunchArguments(SplitTargetKind.Taskbar, 41, "token", target, 30, 0, null);
    var calendarArgs = SplitTaskbarPreview.LaunchArguments(SplitTargetKind.Panel, 41, "token", calendar, 120, 44,
        new Rectangle(3405, 10, 420, 1525));
    Require(barArgs.Count == 4 && barArgs[3] == "30");
    Require(calendarArgs.Count == 13 && calendarArgs[3] == "120" && calendarArgs[4] == "3405" && calendarArgs[8] == "44" && calendarArgs[12] == "1535");
    var dir = Path.Combine(Path.GetTempPath(), "DesktopGlass.SplitPreview.Tests." + Guid.NewGuid().ToString("N"));
    var file = Path.Combine(dir, "preview.json");
    try
    {
        PreferencesStore.Save(file, Preferences.Default with { GlobalFrameRate = 120 });
        Require(PreferencesStore.Load(file).GlobalFrameRate == 120);
        PreferencesStore.Save(file, Preferences.Default with { GlobalFrameRate = 999 });
        Require(PreferencesStore.Load(file).GlobalFrameRate == 60);
    }
    finally
    {
        File.Delete(file);
        if (Directory.Exists(dir)) Directory.Delete(dir);
    }
    Console.WriteLine("Taskbar preview defaults, rate persistence and geometry fallback: OK");
}

static void CheckIdleTaskbarDeadline()
{
    var gate = new IdleTaskbarFrame();
    var still = new Point(40, 50);
    var moved = new Point(41, 50);
    Require(!gate.CanSkip(0, () => still));
    gate.Publish(still, 105, 720, 1000, 380);
    Require(gate.CanSkip(90, () => still));
    Require(!gate.CanSkip(90, () => moved));
    Require(!gate.CanSkip(105, () => throw new InvalidOperationException("Due work must not query the pointer.")));
    gate.Publish(still, 600, 800, 900, 380);
    Require(gate.CanSkip(379, () => still) && !gate.CanSkip(380, () => still));
    gate.Clear();
    Require(!gate.CanSkip(90, () => still));
    Console.WriteLine("Idle taskbar dispatch timing, cursor movement, and invalidation: OK");
}

static void CheckPanelSampling()
{
    var panel = new ShellWindow((IntPtr)1, Surface.Start, new(32, 32, 160, 120), 1, "test");
    var frameSize = MaterialWire.Current.FrameHeaderBytes;
    var failedToneFrame = BackdropFrame.Rent(frameSize);
    using var noTone = PanelObservation.Read(panel, true, _ => throw new Win32Exception(5), (_, sampleTone) =>
    {
        Require(sampleTone);
        return (failedToneFrame, null);
    });
    Require(noTone.Panel == panel && noTone.Luminance is null && noTone.Glass == failedToneFrame && noTone.CaptureFailed);
    var noFrame = PanelObservation.Read(panel, true, _ => .25f, (_, _) => throw new ExternalException("GDI test failure"));
    Require(noFrame.Panel == panel && noFrame.Luminance == .25f && noFrame.Glass is null && noFrame.CaptureFailed);
    var covered = PanelObservation.Read(panel, false, _ => throw new InvalidOperationException(), (_, _) => throw new InvalidOperationException());
    Require(covered.Panel == panel && covered.Glass is null && !covered.CaptureFailed);
    Require(PanelObservation.Read(null, false, null, null).Panel is null);
    var sharedFrame = BackdropFrame.Rent(frameSize);
    using var shared = PanelObservation.Read(panel, true, _ => throw new InvalidOperationException("Unexpected second capture"),
        (_, sampleTone) => (sharedFrame, sampleTone ? .375f : null));
    Require(shared.Luminance == .375f && shared.Glass == sharedFrame && !shared.CaptureFailed);

    var fixedToneFrame = BackdropFrame.Rent(frameSize);
    using var fixedTone = PanelObservation.Read(panel, true, null, (_, sampleTone) =>
    {
        Require(!sampleTone);
        return (fixedToneFrame, null);
    });
    Require(fixedTone.Luminance is null && fixedTone.Glass == fixedToneFrame && !fixedTone.CaptureFailed);

    var pool = new CountingFramePool();
    var abandoned = BackdropFrame.Rent(frameSize, pool);
    try
    {
        using var unexpected = PanelObservation.Read(panel, true,
            _ => throw new InvalidOperationException("Unexpected tone error"), (_, _) => (abandoned, null));
        throw new Exception("An unexpected sampling error was swallowed.");
    }
    catch (InvalidOperationException error) when (error.Message == "Unexpected tone error") { }
    Require(pool.Returns == 1);
}

static void CheckSharedCaptureLuminance()
{
    using var original = MakeSample(new Size(161, 123));
    using var padded = new Bitmap(221, 167, PixelFormat.Format32bppArgb);
    using (var graphics = Graphics.FromImage(padded)) graphics.Clear(Color.White);
    var panel = new Rectangle(17, 13, original.Width, original.Height);
    for (var y = 0; y < original.Height; y++)
    for (var x = 0; x < original.Width; x++)
        padded.SetPixel(panel.X + x, panel.Y + y, original.GetPixel(x, y));
    Require(BitConverter.SingleToInt32Bits(BackdropCapture.MeasureLuminance(original)) ==
        BitConverter.SingleToInt32Bits(BackdropCapture.MeasureLuminance(padded, panel)));
}

static void CheckBackdropFrameOwnership()
{
    var pool = new CountingFramePool();
    var length = MaterialWire.Current.FrameHeaderBytes + 64;
    var frame = BackdropFrame.Rent(length, pool);
    Require(frame.Bytes.Length == length && pool.Rents == 1 && pool.Returns == 0);
    frame.WritableBytes.Fill(0x35);
    var memory = Marshal.AllocHGlobal(MaterialWire.Current.MapHeaderBytes + length + 1);
    try
    {
        Marshal.WriteInt32(memory, 0);
        Marshal.WriteByte(memory, MaterialWire.Current.MapHeaderBytes + length, 0x77);
        var sequence = 0;
        GlassFramePublisher.WriteFrame(memory, frame.Bytes, ref sequence);
        Require(Marshal.ReadInt32(memory, 4) == length);
        Require(Marshal.ReadByte(memory, MaterialWire.Current.MapHeaderBytes + length - 1) == 0x35);
        Require(Marshal.ReadByte(memory, MaterialWire.Current.MapHeaderBytes + length) == 0x77);
    }
    finally { Marshal.FreeHGlobal(memory); }

    var finishing = new TaskCompletionSource<PanelObservation>(TaskCreationOptions.RunContinuationsAsynchronously);
    var cleanup = PanelObservation.DisposeDiscarded(finishing.Task);
    finishing.SetResult(new(null, null, frame, false));
    cleanup.GetAwaiter().GetResult();
    frame.Dispose(); // Duplicate release is harmless.
    Require(pool.Returns == 1);
    try
    {
        _ = frame.Bytes.Length;
        throw new InvalidOperationException("Disposed frame remains readable.");
    }
    catch (ObjectDisposedException) {}

    using (var completed = new PanelObservation(null, null, BackdropFrame.Rent(length, pool), false))
        Require(completed.Glass!.Bytes.Length == length);
    Require(pool.Rents == 2 && pool.Returns == 2);
    PanelObservation.DisposeDiscarded(Task.FromCanceled<PanelObservation>(new CancellationToken(true)))
        .GetAwaiter().GetResult();
    Require(pool.Returns == 2);

    var src = Marshal.AllocHGlobal(4);
    try
    {
        Marshal.WriteInt32(src, 0x40302010);
        using var encoded = BackdropFrame.FromPixels(new Rectangle(-28, 7, 1, 1), src, 4);
        var bytes = encoded.Bytes;
        Require(BinaryPrimitives.ReadInt32LittleEndian(bytes) == -28);
        Require(BinaryPrimitives.ReadInt32LittleEndian(bytes[4..]) == 7);
        Require(BinaryPrimitives.ReadInt32LittleEndian(bytes[8..]) == 1);
        Require(BinaryPrimitives.ReadInt32LittleEndian(bytes[12..]) == 1);
        Require(bytes[MaterialWire.Current.FrameHeaderBytes..].SequenceEqual(new byte[] { 0x10, 0x20, 0x30, 0x40 }));
    }
    finally { Marshal.FreeHGlobal(src); }
    Console.WriteLine("Backdrop frame: exact wire bytes, bounded copy, consumed/discarded lease ownership: OK");
}

static void MeasureBackdropBufferAllocation()
{
    const int count = 80, frameBytes = 1_048_576;
    static void NewBuffer()
    {
        var bytes = new byte[frameBytes];
        bytes[^1] = 1;
        GC.KeepAlive(bytes);
    }
    static void RentBuffer()
    {
        using var frame = BackdropFrame.Rent(frameBytes);
        frame.WritableBytes[^1] = 1;
    }
    NewBuffer();
    RentBuffer();
    var start = GC.GetAllocatedBytesForCurrentThread();
    for (var i = 0; i < count; i++) NewBuffer();
    var allocated = GC.GetAllocatedBytesForCurrentThread() - start;
    start = GC.GetAllocatedBytesForCurrentThread();
    for (var i = 0; i < count; i++) RentBuffer();
    var pooled = GC.GetAllocatedBytesForCurrentThread() - start;
    Console.WriteLine($"Backdrop buffer only ({count} x {frameBytes} bytes): new={allocated} B, pooled={pooled} B managed allocation (warm)");
}

static void CheckWidgetCaptureGeneration()
{
    Require(WidgetEffect.IsCurrentOpening(7, 7, hasHost: true));
    Require(!WidgetEffect.IsCurrentOpening(6, 7, hasHost: true));
    Require(!WidgetEffect.IsCurrentOpening(7, 7, hasHost: false));
}

static void CheckComponentIsolation()
{
    const string currentName = "DesktopGlass.StartMaterial.v83.dll";
    const string currentPath = @"C:\DesktopGlass\Material\DesktopGlass.StartMaterial.v83.dll";
    // Start can connect to a running validated host even before a menu HWND is visible.
    var fallbackCalls = 0;
    uint RunningHost() { fallbackCalls++; return 42; }
    Require(ShellHostConnection.ResolveHostPid(ShellArea.Start, 0, RunningHost) == 42 && fallbackCalls == 1);
    Require(ShellHostConnection.ResolveHostPid(ShellArea.Start, 77, RunningHost) == 77 && fallbackCalls == 1);
    Require(ShellHostConnection.ResolveHostPid(ShellArea.Start, 0, () => 0) == 0);
    Require(ShellHostConnection.ResolveHostPid(ShellArea.Search, 0, RunningHost) == 42 && fallbackCalls == 2);
    Require(ShellHostConnection.ResolveHostPid(ShellArea.Taskbar, 0, RunningHost) == 0 && fallbackCalls == 2);
    Require(ShellHostConnection.ResolveHostPid(ShellArea.Flyouts, 0, RunningHost) == 42 && fallbackCalls == 3);
    Require(ShellHostConnection.VisibleOpening(ShellArea.Flyouts, 42));
    Require(!ShellHostConnection.VisibleOpening(ShellArea.Flyouts, 0));
    Require(!ShellHostConnection.VisibleOpening(ShellArea.Taskbar, 42));
    Require(ShellHostConnection.ShouldAttempt(42, 0, 10, 1000, false, false));
    Require(!ShellHostConnection.ShouldAttempt(42, 42, 10, 1000, false, false));
    Require(ShellHostConnection.ShouldAttempt(42, 42, 10, 1000, true, false));
    Require(!ShellHostConnection.ShouldAttempt(42, 42, 20, 1000, true, true));
    Require(ShellHostConnection.ShouldAttempt(91, 42, 20, 1000, false, true));
    Require(!ShellHostConnection.ShouldAttempt(0, 42, 20, 1000, true, false));
    Require(ShellHostConnection.IsVersionedComponentName(currentName));
    Require(ShellHostConnection.IsVersionedComponentName("DesktopGlass.StartMaterial.v77.dll"));
    Require(!ShellHostConnection.IsVersionedComponentName("DesktopGlass.StartMaterial.dll"));
    Require(ShellHostConnection.IsExpectedComponent(currentName, currentPath, currentName, currentPath));
    string Address(string root, char digit) => Path.Combine(root, "Material", new string(digit,64), currentName);
    var bundled = Address(@"D:\Candidate", 'F');
    Require(ShellHostConnection.IsExpectedComponent(currentName, Address(@"D:\Previous",'F'), currentName, bundled));
    Require(!ShellHostConnection.IsExpectedComponent(currentName, Address(@"D:\Previous",'5'), currentName, bundled));
    Require(!ShellHostConnection.IsExpectedComponent(currentName, Address(@"D:\Previous",'F').Replace(@"\Material\", @"\Other\"), currentName, bundled));
    Require(!ShellHostConnection.IsExpectedComponent(currentName, Address(@"D:\Previous",'F')+".old", currentName, bundled));
    Require(!ShellHostConnection.IsExpectedComponent("DesktopGlass.StartMaterial.v77.dll", currentPath, currentName, currentPath));
    Require(!ShellHostConnection.IsExpectedComponent(currentName, @"C:\Old\DesktopGlass.StartMaterial.v83.dll", currentName, currentPath));
}

static void CheckFramePublication()
{
    Require(MaterialWire.Current.ProtocolRevision == 72);
    var contract = MaterialWire.Current;
    var frame = new byte[contract.FrameHeaderBytes + 4 * 32 * 32];
    BinaryPrimitives.WriteInt32LittleEndian(frame.AsSpan(0), -30);
    BinaryPrimitives.WriteInt32LittleEndian(frame.AsSpan(8), 32);
    BinaryPrimitives.WriteInt32LittleEndian(frame.AsSpan(12), 32);
    frame[^1] = 0xAF;
    var memory = Marshal.AllocHGlobal(contract.MapHeaderBytes + frame.Length);
    try
    {
        Marshal.WriteInt32(memory, 100);
        var sequence = 0;
        GlassFramePublisher.WriteFrame(memory, frame, ref sequence);
        Require(Marshal.ReadInt32(memory) == 102 && Marshal.ReadInt32(memory, 4) == frame.Length);
        Require(Marshal.ReadInt32(memory, contract.MapHeaderBytes) == -30);
        Marshal.WriteInt32(memory, 103); // Simulate a discarded in-progress publication.
        sequence = 0;
        GlassFramePublisher.WriteFrame(memory, frame, ref sequence);
        Require(Marshal.ReadInt32(memory) == 104);
        var actual = new byte[frame.Length];
        Marshal.Copy(memory + contract.MapHeaderBytes, actual, 0, actual.Length);
        Require(actual.SequenceEqual(frame));
    }
    finally { Marshal.FreeHGlobal(memory); }
}

static void CheckTargetMap()
{
    using var map = MemoryMappedFile.CreateNew(null, 40);
    using var view = map.CreateViewAccessor(0, 40);
    view.Write(0, 2);
    view.Write(4, 1);
    int[] rects = [20, 30, 520, 80, 40, 35, 90, 70];
    view.WriteArray(8, rects, 0, rects.Length);
    var (bounds, controls) = NativeTargetMap.Read(view);
    Require(bounds == Rectangle.FromLTRB(20, 30, 520, 80) &&
        controls.Single().Bounds == Rectangle.FromLTRB(40, 35, 90, 70));
    view.Write(0, 3);
    Require(NativeTargetMap.Read(view).Controls.Length == 0);
    view.Write(0, 4);
    view.Write(4, 2);
    Require(NativeTargetMap.Read(view).Controls.Length == 0);
}

static void CheckCellMedian()
{
    // Every relative order and all two-valued cells, including ties.
    float[] cell = [0, 1, 2, 3, 4, 5, 6, 7, 8];
    void Permute(int start)
    {
        if (start == cell.Length)
        {
            Require(BackdropCapture.MedianOfNine(cell) == 4);
            return;
        }
        for (var i = start; i < cell.Length; i++)
        {
            (cell[start], cell[i]) = (cell[i], cell[start]);
            Permute(start + 1);
            (cell[start], cell[i]) = (cell[i], cell[start]);
        }
    }
    Permute(0);
    for (var mask = 0; mask < 512; mask++)
    {
        for (var i = 0; i < cell.Length; i++) cell[i] = (mask >> i) & 1;
        Require(BackdropCapture.MedianOfNine(cell) == cell.Order().ElementAt(4));
    }
    Console.WriteLine("Median of nine: 362880 permutations and 512 binary cells OK");
}

static void CheckGlintReuse()
{
    var layer = new GlassPainter.ControlGlints();
    var window = new ShellWindow(1, Surface.Taskbar, new(-300, 50, 160, 60), 1, "test");
    var button = new ShellControl(new(-300, 55, 40, 40), "button");
    Require(layer.Prepare(window, [button], new(10, 20)) == new Rectangle(0, 3, 42, 44));
    Require(layer.Prepare(window, [button], new(61, 20)).IsEmpty);
    Require(!layer.Prepare(window with { Scale = 1.25f }, [button], new(61, 20)).IsEmpty);
    Require(layer.Prepare(window, [], new(10, 20)).IsEmpty);
    using var image = new Bitmap(160, 60, PixelFormat.Format32bppPArgb);
    using (var graphics = Graphics.FromImage(image))
        layer.Paint(graphics, DesktopGlass.Appearance.Preset(Surface.Taskbar, Material.Clear));
    for (var y = 0; y < image.Height; y++)
    for (var x = 0; x < image.Width; x++) Require(image.GetPixel(x, y).A == 0);
    Console.WriteLine("Glint clipping, reach, scale and clearing OK");
}

static void CheckTrayLifecycle()
{
    // Test a real layered HWND away from the desktop. Do not send shell input.
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr hwnd);
    [DllImport("user32.dll", EntryPoint="GetWindowLongW")] static extern int Style(IntPtr hwnd,int index);
    const int required = 0x20 | 0x08000000 | 0x80000;
    var bounds = new Rectangle(-6000, -6000, 293, 143);
    var tray = new ShellWindow(IntPtr.Zero, Surface.Tray, bounds, 1.25f, "test");
    var skin = Preferences.Default.Tray;
    var controls = new ShellControl[] {
        new(new(bounds.X+8,bounds.Y+6,48,48),"icon"),
        new(new(bounds.X+58,bounds.Y+6,48,48),"icon"),
        new(new(bounds.Right-48,bounds.Bottom-48,48,48),"icon")
    };
    using var layer = new GlassLayer();
    Require((Style(layer.Handle,-20) & required)==required);
    var flags = System.Reflection.BindingFlags.Instance | System.Reflection.BindingFlags.NonPublic;
    var frameField=typeof(GlassLayer).GetField("frame",flags)!;
    var areaField=typeof(GlassLayer).GetField("area",flags)!;
    var blankVisible=0;
    var visible=0;
    var hashes=new List<string>();
    void Step(Point pointer,ShellControl[] targets,bool lit,bool dirty=false)
    {
        var mouse=new Point(bounds.X+pointer.X,bounds.Y+pointer.Y);
        if (layer.Paint(tray,targets,skin,mouse,dirty)) layer.RaiseAbove(tray.Handle);
        var shown=IsWindowVisible(layer.Handle);
        if(lit) {Require(shown);visible++;}
        else if(shown)blankVisible++;
        var img=(Bitmap?)frameField.GetValue(layer);
        var rect=(Rectangle)areaField.GetValue(layer)!;
        var pixels=new int[bounds.Width*bounds.Height];
        if (img is not null)
            for(int y=0;y<img.Height;y++)for(int x=0;x<img.Width;x++)
                pixels[(rect.Top-bounds.Top+y)*bounds.Width+rect.Left-bounds.Left+x]=img.GetPixel(x,y).ToArgb();
        Require(pixels.Any(pixel=>pixel!=0)==lit);
        hashes.Add(Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(MemoryMarshal.AsBytes(pixels.AsSpan()))));
    }
    Step(new(-2907,201),[],false,true);
    Step(new(-2907,201),controls,false,true);
    Step(new(164,88),controls,false);
    Step(new(31,35),controls,true);
    Step(new(31,35),controls,true);
    Step(new(55,21),controls,true);
    Step(new(288,130),controls,true);
    Step(new(288,130),[],false,true);
    Step(new(288,130),controls,true,true);
    Step(new(-19,30),controls,false);
    Step(new(-2907,201),controls,false);
    Step(new(31,35),controls,true);
    Require(hashes[3]==hashes[4] && hashes[3]==hashes[11] && hashes[6]==hashes[8]);
    Console.WriteLine($"Tray blank visible={blankVisible}/6, glint={visible}/6, pixel hash={Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(System.Text.Encoding.ASCII.GetBytes(string.Concat(hashes))))}");
    Require(blankVisible==0 && visible==6);
}


static void CheckTaskbarControlLayer()
{
    using var layer = new GlassLayer();
    var bounds = new Rectangle(-5000, -5000, 160, 60);
    var w = new ShellWindow(IntPtr.Zero, Surface.Taskbar, bounds, 1, "test");
    var c = new ShellControl(new Rectangle(-4980, -4995, 35, 40), "Button");
    var skin = Preferences.Default.Taskbar;
    Require(layer.PaintInteraction(w, [], skin, new(-4920, -4970), true));
    Require(layer.CountRenderedSamples() > 0);
    Require(!layer.PaintInteraction(w, [], skin, new(-4920,-5001), false));
    Require(!layer.PaintInteraction(w with { Surface = Surface.Tray }, [], skin, new(-4920,-4970), true));
    var wide=w with { Bounds = new(-5000, -5000, 3840, 60), Scale = 1.25f };
    foreach (var x in new[]{0,26,650,1920,3300,3839})
    foreach (var y in new[]{1,30,59})
    {
        var cursor=new Point(x,y);
        var clip=GlassPainter.TaskbarGlintBounds(wide,cursor);
        Require(clip.Width<=185 && clip.Height==10);
        using var image=new Bitmap(clip.Width,60,PixelFormat.Format32bppPArgb);
        using (var graphics=Graphics.FromImage(image))
        {
            graphics.TranslateTransform(-clip.X,0);
            GlassPainter.PaintTaskbarGlint(graphics,wide,cursor,skin);
        }
        var peak=0;
        for(int i=0;i<clip.Width;++i)
        for(int row=0;row<60;++row)
        {
            var a=image.GetPixel(i,row).A;
            if(row>=10)Require(a==0);
            peak=Math.Max(peak,a);
        }
        Require(peak>0);
    }
    Require(layer.PaintInteraction(w, [c], skin, new(-4965, -4992), true));
    Require(layer.CountRenderedSamples() > 0);
    Require(layer.PaintInteraction(w, [c], skin, new(-4850, -4950), false));
    Require(layer.CountRenderedSamples() > 0);
    Require(!layer.PaintInteraction(w, [c], skin, new(-4839, -4950), false));
    Require(layer.CountRenderedSamples() == 0);
    Console.WriteLine("Taskbar rim, blank area, corners, controls, static lower seam and pointer exit: OK");
}

static void CheckRimReuse()
{
    var window = new ShellWindow(1, Surface.Taskbar, new(-1920, 1020, 1920, 60), 1.25f, "test");
    var appearance = Preferences.Default.Taskbar;
    var region = new Rectangle(-1920, 980, 1920, 100);
    Bitmap Capture() => new(region.Width, region.Height, PixelFormat.Format32bppRgb);
    GlassPainter.RimFrame Frame() => new(new Bitmap(1920, 60), new RimBuffers.Buffer(region.Size), region, window, appearance);
    using var previous = Frame();
    using var next = Capture();
    Require(previous.Matches(window, appearance, next, region));
    var same = GlassPainter.BuildRimFrame(window, appearance, new RimBuffers.Buffer(region.Size), region, previous);
    Require(same.Unchanged && same.Frame is null);
    Require(!previous.Matches(window with { Scale = 1 }, appearance, next, region));
    Require(!previous.Matches(window with { Handle = 2 }, appearance, next, region));
    Require(!previous.Matches(window, appearance with { Blur = 2 }, next, region));
    Require(!previous.Matches(window, appearance, next, region with { X = 1 }));
    using var resized = new Bitmap(80, 60, PixelFormat.Format32bppRgb);
    Require(!previous.Matches(window, appearance, resized, region));
    foreach (var p in new[] { new Point(0, 0), new Point(721, 35), new Point(1919, 99) })
    {
        using var changed = Capture();
        changed.SetPixel(p.X, p.Y, Color.FromArgb(0, 0, 1));
        Require(!previous.Matches(window, appearance, changed, region));
    }

    // A window can go away while a detached capture compares an older frame.
    for (var i = 0; i < 64; i++)
    {
        using var old = Frame();
        var reading = Task.Run(() => old.Matches(window, appearance, next, region));
        if (i % 2 == 0) Thread.Yield();
        old.Dispose();
        reading.GetAwaiter().GetResult();
        Require(!old.Matches(window, appearance, next, region));
    }
    Console.WriteLine("Rim reuse: duplicate, one-byte changes, geometry, appearance, disposal OK");
}

static void CheckRimBuffers()
{
    var size = new Size(360, 80);
    using var pool = new RimBuffers();
    var w = new ShellWindow(1, Surface.Taskbar, new Rectangle(0, 40, 360, 40), 1f, "fixture");
    var bounds = new Rectangle(Point.Empty, size);
    var prefs = Preferences.Default.Taskbar;
    var a = pool.Take(size)!;
    using var frame = new GlassPainter.RimFrame(new Bitmap(360, 40), a, bounds, w, prefs);
    var b = pool.Take(size)!;
    Require(a != b && a.Image != b.Image);
    var duplicate = GlassPainter.BuildRimFrame(w, prefs, b, bounds, frame);
    Require(duplicate.Unchanged && duplicate.Frame == null);
    var spare = pool.Take(size)!;
    Require(spare == b);
    spare.Image.SetPixel(41, 22, Color.AliceBlue);
    Require(!frame.Matches(w, prefs, spare.Image, bounds));
    Require(a.Image.GetPixel(41, 22).ToArgb() != Color.AliceBlue.ToArgb());
    frame.Dispose();
    frame.Dispose();
    Require(pool.Take(size) == a);
    spare.Recycle();
    a.Recycle();
    Require(Disposed(a));
    var changed = pool.Take(new Size(340, 80))!;
    Require(Disposed(spare) && changed.Image.Width == 340);
    changed.Recycle();
    pool.Dispose();
    Require(Disposed(changed) && pool.Take(size) is null);

    for (int i = 0; i < 128; i++)
    {
        using var transient = new RimBuffers();
        var buffers = Enumerable.Range(0, 3).Select(_ => transient.Take(size)!).ToArray();
        Parallel.Invoke(transient.Dispose, buffers[0].Recycle, buffers[1].Recycle, buffers[2].Recycle);
        Require(buffers.All(Disposed));
    }
    Console.WriteLine("Rim buffers: ownership, duplicate, size changes, detached return and teardown OK");

    static bool Disposed(RimBuffers.Buffer item)
    {
        try { _ = item.Image.Width; return false; }
        catch (ArgumentException) { return true; }
        catch (ObjectDisposedException) { return true; }
    }
}


static void CheckLuminance()
{
    using var image = MakeSample(new(319, 247));
    Require(BitConverter.SingleToInt32Bits(SampleWithCopy(image)) ==
        BitConverter.SingleToInt32Bits(BackdropCapture.MeasureLuminance(image)));
}

static Bitmap MakeSample(Size size)
{
    var image = new Bitmap(size.Width, size.Height, PixelFormat.Format32bppArgb);
    using var paint = Graphics.FromImage(image);
    paint.Clear(Color.DimGray);
    paint.FillEllipse(Brushes.Orange, 17, 22, 4 * size.Width / 5, 3 * size.Height / 4);
    paint.FillRectangle(Brushes.Navy, size.Width / 3, 0, size.Width / 6, size.Height);
    return image;
}

static float SampleWithCopy(Bitmap image)
{
    const int Columns = 32, Rows = 36;
    var data = image.LockBits(new(Point.Empty, image.Size), ImageLockMode.ReadOnly, image.PixelFormat);
    var pixels = new byte[data.Stride * data.Height];
    try { Marshal.Copy(data.Scan0, pixels, 0, pixels.Length); }
    finally { image.UnlockBits(data); }

    var width = data.Width;
    var height = data.Height;
    var linear = BaselineTransfer.Linear;
    var total = 0f;
    Span<float> samples = stackalloc float[9];
    for (var row = 0; row < Rows; row++)
    for (var column = 0; column < Columns; column++)
    {
        for (var sampleRow = 0; sampleRow < 3; sampleRow++)
        for (var sampleColumn = 0; sampleColumn < 3; sampleColumn++)
        {
            var y = (2 * (row * 3 + sampleRow) + 1) * height / (Rows * 6);
            var x = (2 * (column * 3 + sampleColumn) + 1) * width / (Columns * 6);
            var offset = y * data.Stride + x * 4;
            samples[sampleRow * 3 + sampleColumn] = .2126f * linear[pixels[offset + 2]] +
                .7152f * linear[pixels[offset + 1]] + .0722f * linear[pixels[offset]];
        }
        samples.Sort();
        total += samples[4];
    }
    return total / (Columns * Rows);
}

static void Measure(string name, Size size, Func<float> sample)
{
    for (var i = 0; i < 15; i++) sample();
    const int count = 30;
    var durations = new double[count];
    var expected = sample();
    var before = GC.GetAllocatedBytesForCurrentThread();
    for (var i = 0; i < count; i++)
    {
        var start = Stopwatch.GetTimestamp();
        Require(sample() == expected);
        durations[i] = Stopwatch.GetElapsedTime(start).TotalMilliseconds;
    }
    var allocated = GC.GetAllocatedBytesForCurrentThread() - before;
    Array.Sort(durations);
    Console.WriteLine(FormattableString.Invariant(
        $"{name} {size.Width}x{size.Height}: median {durations[count / 2]:F3} ms, {allocated / count} managed B/sample"));
}

static void Require(bool condition)
{
    if (!condition) throw new InvalidOperationException("DesktopGlass regression check failed.");
}

static void CheckSplitRimHandoff()
{
    const long start = 1000;
    var handoff = new SplitRimHandoff();
    Require(!handoff.OwnsRim && !handoff.IsStopping && !handoff.CanYieldLegacy);
    handoff.Begin(start);
    Require(handoff.CanYieldLegacy && !handoff.OwnsRim);
    Require(!handoff.Expired(5499) && handoff.Expired(5500));
    handoff.BeginStop(5500);
    Require(!handoff.OwnsRim && handoff.IsStopping && !handoff.CanYieldLegacy);
    Require(!handoff.Expired(6199) && handoff.Expired(6200));
    Require(handoff.RetryAfterExit(6201) == 6551);

    handoff.Reset();
    handoff.Begin(start);
    handoff.BeginHandoff(5000);
    Require(handoff.OwnsRim && !handoff.IsStopping && !handoff.CanYieldLegacy);
    Require(!handoff.Expired(9499) && handoff.Expired(9500));
    handoff.ObserveReady();
    Require(!handoff.Expired(100000));
    Require(handoff.RetryAfterExit(100000) == 102500);
    Require(handoff.RetryAfterExit(100000, 8) == 100000);
    Require(handoff.RetryAfterExit(100000, 8, "dg_reason,host_hidden") == 100000);
    Require(handoff.RetryAfterExit(100000, 0, "dg_reason,host_pid_mismatch") == 102500);
    Require(handoff.RetryAfterExit(100000, 0, "dg_reason,host_visibility_unknown") == 102500);
    Require(handoff.RetryAfterExit(100000, 4, "dg_reason,claim_invalid") == 102500);
    foreach (var cause in new[] { "window_rect_changed", "claim_changed", "claim_missing" })
    {
        Require(handoff.RetryAfterExit(100000, 0, "dg_reason," + cause) == 100000);
        Require(handoff.RetryAfterExit(100000, 20, "dg_reason," + cause) == 102500);
    }
    Require(handoff.RetryAfterExit(100000, 0, "dg_reason,unsafe_capture") == 102500);
    handoff.BeginStop(100001);
    Require(handoff.OwnsRim && handoff.IsStopping);
    Require(!handoff.Expired(100700) && handoff.Expired(100701));
    handoff.Reset();
    Require(!handoff.OwnsRim && !handoff.IsStopping && !handoff.CanYieldLegacy);
    Console.WriteLine("Split rim handoff: fallback ownership, ready, stop and retry deadlines OK");
}

internal static class BaselineTransfer
{
    public static readonly float[] Linear = Enumerable.Range(0, 256).Select(value =>
    {
        var s = value / 255f;
        return s <= .04045f ? s / 12.92f : MathF.Pow((s + .055f) / 1.055f, 2.4f);
    }).ToArray();
}


sealed class CountingFramePool : ArrayPool<byte>
{
    public int Rents { get; private set; }
    public int Returns { get; private set; }

    public override byte[] Rent(int minimumLength)
    {
        Rents++;
        return new byte[minimumLength + 17];
    }

    public override void Return(byte[] array, bool clearArray = false) => Returns++;
}
