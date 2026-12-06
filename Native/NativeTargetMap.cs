using System.IO.MemoryMappedFiles;

namespace DesktopGlass;

internal static class NativeTargetMap
{
    private const int RectangleBytes = 4 * sizeof(int);

    public static (Rectangle Bounds, ShellControl[] Controls) Read(bool tray)
    {
        var wire = MaterialWire.Current;
        var name = tray ? wire.TrayMapName : wire.TaskbarMapName;
        try
        {
            using var map = MemoryMappedFile.OpenExisting(
                @"Local\DesktopGlass." + name + NativeMaterial.Suffix, MemoryMappedFileRights.Read);
            using var view = map.CreateViewAccessor(0, 0, MemoryMappedFileAccess.Read);
            return Read(view);
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException) { return (Rectangle.Empty, []); }
    }

    internal static (Rectangle Bounds, ShellControl[] Controls) Read(MemoryMappedViewAccessor view)
    {
        var wire = MaterialWire.Current;
        var firstTarget = wire.MapHeaderBytes + RectangleBytes;
        if (view.Capacity < firstTarget) return (Rectangle.Empty, []);
        var sequence = view.ReadInt32(0);
        if (sequence == 0 || (sequence & 1) != 0) return (Rectangle.Empty, []);
        Thread.MemoryBarrier();
        var count = view.ReadInt32(sizeof(int));
        if (count < 1 || count > wire.TargetCapacity ||
            firstTarget + count * RectangleBytes > view.Capacity) return (Rectangle.Empty, []);

        var bounds = ReadRect(wire.MapHeaderBytes);
        var result = new ShellControl[count];
        for (var index = 0; index < count; index++)
            result[index] = new(ReadRect(firstTarget + index * RectangleBytes), "NativeTaskbarButton");
        Thread.MemoryBarrier();
        return sequence == view.ReadInt32(0) ? (bounds, result) : (Rectangle.Empty, []);

        Rectangle ReadRect(int offset) => Rectangle.FromLTRB(view.ReadInt32(offset), view.ReadInt32(offset + 4),
            view.ReadInt32(offset + 8), view.ReadInt32(offset + 12));
    }
}
