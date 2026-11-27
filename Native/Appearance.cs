using System.Text.Json;

namespace DesktopGlass;

internal enum Surface { Taskbar, Start, Folder, Tray }
internal enum Material { Clear, Frost, Contrast, Custom, Glass }
internal enum TextTone { Auto, Light, Dark }

internal sealed record Appearance(Material Material, int? Tint, int Transparency, int Blur, int Refraction,
    TextTone TextTone = TextTone.Auto, int BodyOpacity = 0)
{
    public static Appearance Preset(Surface surface, Material material) => (surface, material) switch
    {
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
    public const int ConfigurationLimit = 5;
    public Dictionary<Surface, Appearance?[]>? Configurations { get; init; }
    public static Preferences Default => new(Appearance.Preset(Surface.Taskbar, Material.Glass),
        Appearance.Preset(Surface.Start, Material.Glass), Appearance.Preset(Surface.Folder, Material.Glass),
        Appearance.Preset(Surface.Tray, Material.Glass));

    public Appearance For(Surface surface) => surface switch
    {
        Surface.Start => Start, Surface.Folder => Folder, Surface.Tray => Tray, _ => Taskbar
    };

    public Preferences With(Surface surface, Appearance appearance) => surface switch
    {
        Surface.Start => this with { Start = appearance },
        Surface.Folder => this with { Folder = appearance },
        Surface.Tray => this with { Tray = appearance },
        _ => this with { Taskbar = appearance }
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

    public static Preferences Load(string path)
    {
        try
        {
            using var json = JsonDocument.Parse(File.ReadAllText(path));
            var value = json.RootElement.Deserialize<Preferences>();
            if (value?.Taskbar is not null && value.Start is not null)
            {
                var folder = value.Folder;
                if (folder is null)
                {
                    var legacy = json.RootElement.GetProperty(nameof(Start));
                    folder = Default.Folder with
                    {
                        BodyOpacity = LegacyInt(legacy, "FolderOpacity") ?? Default.Folder.BodyOpacity,
                        Refraction = LegacyInt(legacy, "FolderRefraction") ?? Default.Folder.Refraction,
                        Tint = LegacyInt(legacy, "FolderTint")
                    };
                }
                return new(value.Taskbar.Validated(), value.Start.Validated(), folder.Validated(),
                    value.Tray?.Validated() ?? Default.Tray)
                {
                    Configurations = value.Configurations?.Where(pair => Enum.IsDefined(pair.Key) && pair.Value is not null)
                        .ToDictionary(pair => pair.Key, pair => pair.Value.Take(ConfigurationLimit)
                            .Select(entry => entry?.Validated()).ToArray())
                };
            }
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or JsonException) { }
        return Default;
    }

    private static int? LegacyInt(JsonElement source, string name) =>
        source.TryGetProperty(name, out var value) && value.ValueKind == JsonValueKind.Number &&
        value.TryGetInt32(out var number) ? number : null;

    public void Save(string path)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        var temporary = path + ".new";
        File.WriteAllText(temporary, JsonSerializer.Serialize(this, new JsonSerializerOptions { WriteIndented = true }));
        File.Move(temporary, path, overwrite: true);
    }
}
