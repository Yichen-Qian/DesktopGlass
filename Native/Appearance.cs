namespace DesktopGlass;

internal static class FrameCadence
{
    public const int Default = 60;
    public static int Normalize(int fps) => fps is 30 or 60 or 120 ? fps : Default;
    public static int Glint(int fps) => Math.Min(60, Normalize(fps));
}

internal enum Surface { Taskbar, Start, Folder, Tray, Panels, Search, Menu, Jump, Ime, Picker, SearchMenu }

// Keep v186 ordinal values and slot keys stable. Only the initial profile is inherited.
internal static class SurfaceGroups
{
    public static Surface Source(this Surface surface) => surface switch
    {
        Surface.Panels or Surface.Search or Surface.SearchMenu => Surface.Start,
        Surface.Menu or Surface.Jump or Surface.Ime or Surface.Picker => Surface.Tray,
        _ => surface
    };

    public static bool HasBody(this Surface s) => s == Surface.Folder || s.Source() == Surface.Tray;
    public static bool HasText(this Surface s) => s.Source() == Surface.Start ||
        (s.Source() == Surface.Tray && s != Surface.Tray);
}
internal enum Material { Clear, Frost, Contrast, Custom, Glass }
internal enum TextTone { Auto, Light, Dark }

internal sealed record Appearance(Material Material, int? Tint, int Transparency, int Blur, int Refraction,
    TextTone TextTone = TextTone.Auto, int BodyOpacity = 0)
{
    public static Appearance Preset(Surface surface, Material material) => (surface == Surface.SearchMenu ? surface : surface.Source(), material) switch
    {
        (Surface.SearchMenu, Material.Glass) => new(material, null, 92, 3, 80),
        (Surface.SearchMenu, _) => Preset(Surface.Start, material),
        (Surface.Taskbar, Material.Frost) => new(material, null, 86, 4, 72),
        (Surface.Start, Material.Frost) => new(material, null, 88, 7, 76),
        (Surface.Taskbar, Material.Contrast) => new(material, null, 88, 3, 58),
        (Surface.Start, Material.Contrast) => new(material, null, 90, 4, 61),
        (Surface.Taskbar, Material.Glass) => new(material, null, 76, 1, 80),
        (Surface.Start, Material.Glass) => new(material, null, 92, 1, 80),
        (Surface.Folder, Material.Frost) => new(material, null, 78, 9, 73, BodyOpacity: 65),
        (Surface.Folder, Material.Contrast) => new(material, null, 77, 5, 59, BodyOpacity: 82),
        (Surface.Folder, Material.Glass) => new(material, null, 65, 3, 78),
        (Surface.Folder, _) => new(Material.Clear, null, 64, 0, 78),
        (Surface.Tray, Material.Frost) => new(material, null, 78, 10, 72, BodyOpacity: 52),
        (Surface.Tray, Material.Contrast) => new(material, null, 76, 5, 60, BodyOpacity: 77),
        (Surface.Tray, Material.Glass) => new(material, null, 64, 1, 74),
        (Surface.Tray, _) => new(Material.Clear, null, 64, 0, 74),
        (Surface.Taskbar, _) => new(Material.Clear, null, 90, 0, 74),
        _ => new(Material.Clear, null, 92, 0, 80)
    };

    public Appearance Validated() => this with
    {
        Material = Enum.IsDefined(Material) ? Material : Material.Custom,
        TextTone = Enum.IsDefined(TextTone) ? TextTone : TextTone.Auto,
        Transparency = Math.Clamp(Transparency, 0, 100),
        Blur = Math.Clamp(Blur, 0, 30),
        Refraction = Math.Clamp(Refraction, 0, 100),
        BodyOpacity = Math.Clamp(BodyOpacity, 0, 100)
    };
}

internal sealed record Preferences(Appearance Taskbar, Appearance Start, Appearance Folder, Appearance Tray)
{
    public Dictionary<Surface, Appearance>? Groups { get; init; }

    // Before v196 the serialized SearchMenu.Blur was unused. Preserve explicit
    // zero after migration, including zero in a saved menu slot.
    public bool HasSearchMenuBlur { get; init; }

    public Preferences MigrateGroups()
    {
        var groups = new Dictionary<Surface, Appearance>();
        var slots = Configurations is null ? null : new Dictionary<Surface, Appearance?[]>(Configurations);
        foreach (var group in Enum.GetValues<Surface>())
        {
            var source = group.Source();
            if (group == source) continue;
            if (Groups?.TryGetValue(group, out var own) == true && own is not null)
                groups[group] = own.Validated();
            else
            {
                groups[group] = For(source) with { };
                if (slots is not null && !slots.ContainsKey(group) && slots.TryGetValue(source, out var original))
                    slots[group] = original.ToArray();
            }
        }
        if (!HasSearchMenuBlur || Groups?.ContainsKey(Surface.SearchMenu) != true)
        {
            var initial = Appearance.Preset(Surface.SearchMenu, Material.Glass).Blur;
            groups[Surface.SearchMenu] = groups[Surface.SearchMenu] with { Blur = initial };
            if (slots?.TryGetValue(Surface.SearchMenu, out var menuSlots) == true)
                slots[Surface.SearchMenu] = menuSlots.Select(a => a is null ? null : a with { Blur = initial }).ToArray();
        }
        return this with { Groups = groups, Configurations = slots, HasSearchMenuBlur = true };
    }

    public const int ConfigurationLimit = 5;
    public int GlobalFrameRate { get; init; } = FrameCadence.Default;
    public Dictionary<Surface, Appearance?[]>? Configurations { get; init; }
    public static Preferences Default => new Preferences(Appearance.Preset(Surface.Taskbar, Material.Glass),
        Appearance.Preset(Surface.Start, Material.Glass), Appearance.Preset(Surface.Folder, Material.Glass),
        Appearance.Preset(Surface.Tray, Material.Glass)).MigrateGroups();

    public Appearance For(Surface surface) => surface switch
    {
        Surface.Start => Start, Surface.Folder => Folder, Surface.Tray => Tray, Surface.Taskbar => Taskbar,
        _ when Groups?.TryGetValue(surface, out var group) == true => group,
        _ when surface.Source() != surface => For(surface.Source()),
        _ => throw new ArgumentOutOfRangeException(nameof(surface))
    };

    public Preferences With(Surface surface, Appearance appearance) => surface switch
    {
        Surface.Start => this with { Start = appearance },
        Surface.Folder => this with { Folder = appearance },
        Surface.Tray => this with { Tray = appearance },
        Surface.Taskbar => this with { Taskbar = appearance },
        _ when surface.Source() != surface => this with
            { Groups = new Dictionary<Surface, Appearance>(Groups ?? []) { [surface] = appearance } },
        _ => throw new ArgumentOutOfRangeException(nameof(surface))
    };

    public Appearance? Saved(Surface surface, int index) =>
        index >= 0 && index < ConfigurationLimit && Configurations?.TryGetValue(surface, out var entries) == true &&
        index < entries.Length ? entries[index] : null;

    public Preferences SaveConfiguration(Surface surface, int index, Appearance appearance)
    {
        ArgumentOutOfRangeException.ThrowIfNegative(index);
        ArgumentOutOfRangeException.ThrowIfGreaterThanOrEqual(index, ConfigurationLimit);
        var entries = Enumerable.Range(0, ConfigurationLimit).Select(slot => Saved(surface, slot)).ToArray();
        entries[index] = appearance.Validated();
        var configurations = Configurations is null ? new Dictionary<Surface, Appearance?[]>() : new(Configurations);
        configurations[surface] = entries;
        return this with { Configurations = configurations };
    }
}
