using System.Text.Json;

namespace DesktopGlass;

internal sealed record MaterialWire(int ProtocolRevision, int ComponentRevision, int PanelRadius, string FrameMapName, int FrameHeaderBytes,
    int MapHeaderBytes, int MinFrameDimension, int MaxFrameDimension, string TaskbarMapName, string TrayMapName,
    int TargetCapacity)
{
    private const int SupportedProtocolRevision = 72;

    public static MaterialWire Current { get; } = Load();

    public int MaxFrameBytes => FrameHeaderBytes + MaxFrameDimension * MaxFrameDimension * sizeof(int);

    // V72 maps have a fixed byte budget. The historical square side is not a stride.
    public bool FitsFrame(int width, int height) =>
        width >= MinFrameDimension && height >= MinFrameDimension &&
        (long)width * height <= (MaxFrameBytes - FrameHeaderBytes) / sizeof(int);

    private static MaterialWire Load()
    {
        using var resource = typeof(MaterialWire).Assembly.GetManifestResourceStream("DesktopGlass.MaterialProtocol");
        return resource is not null && JsonSerializer.Deserialize<MaterialWire>(resource) is
            { ProtocolRevision: SupportedProtocolRevision, ComponentRevision: > 0, PanelRadius: > 0, FrameMapName.Length: > 0, FrameHeaderBytes: 16, MapHeaderBytes: 8,
                MinFrameDimension: > 0 and <= 2200, MaxFrameDimension: > 0 and <= 2200, TargetCapacity: > 0 and <= 128,
                TaskbarMapName.Length: > 0, TrayMapName.Length: > 0 } wire &&
            wire.MinFrameDimension <= wire.MaxFrameDimension
                ? wire : throw new InvalidOperationException("The material protocol metadata is missing or invalid.");
    }
}
