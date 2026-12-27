using System.Text.Json;

namespace DesktopGlass;

internal static class PreferencesStore
{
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
                    var legacy = json.RootElement.GetProperty(nameof(Preferences.Start));
                    folder = Preferences.Default.Folder with
                    {
                        BodyOpacity = LegacyInt(legacy, "FolderOpacity") ?? Preferences.Default.Folder.BodyOpacity,
                        Refraction = LegacyInt(legacy, "FolderRefraction") ?? Preferences.Default.Folder.Refraction,
                        Tint = LegacyInt(legacy, "FolderTint")
                    };
                }
                return new Preferences(value.Taskbar.Validated(), value.Start.Validated(), folder.Validated(),
                    value.Tray?.Validated() ?? Preferences.Default.Tray)
                {
                    GlobalFrameRate = FrameCadence.Normalize(value.GlobalFrameRate),
                    Groups = value.Groups,
                    HasSearchMenuBlur = value.HasSearchMenuBlur,
                    Configurations = value.Configurations?.Where(pair => Enum.IsDefined(pair.Key) && pair.Value is not null)
                        .ToDictionary(pair => pair.Key, pair => pair.Value.Take(Preferences.ConfigurationLimit)
                            .Select(entry => entry?.Validated()).ToArray())
                }.MigrateGroups();
            }
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or JsonException)
        {
            System.Diagnostics.Trace.TraceWarning($"DesktopGlass settings unavailable: {error.GetType().Name}");
        }
        return Preferences.Default;
    }

    private static int? LegacyInt(JsonElement source, string name) =>
        source.TryGetProperty(name, out var value) && value.ValueKind == JsonValueKind.Number &&
        value.TryGetInt32(out var number) ? number : null;

    public static void Save(string path, Preferences preferences)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        var temporary = path + ".new";
        File.WriteAllText(temporary, JsonSerializer.Serialize(preferences, new JsonSerializerOptions { WriteIndented = true }));
        File.Move(temporary, path, overwrite: true);
    }
}
