using System.IO.MemoryMappedFiles;

namespace DesktopGlass;

// One coherent render snapshot. Neither appearance nor a moving upper limit restarts a schedule.
internal readonly record struct PanelRenderProfile(int Opacity, int Blur, int Refraction, uint Tint, int TopMargin = 0)
{
    // Material identifies a preset, not the renderer. User edits can turn
    // a glass appearance into Custom without changing any optical values.
    public static bool HasOptics(Appearance? appearance) => appearance is not null;

    public static PanelRenderProfile From(Appearance a) => new(
        100 - Math.Clamp(a.Transparency, 0, 100), Math.Clamp(a.Blur, 0, 30),
        Math.Clamp(a.Refraction, 0, 100), unchecked((uint)(a.Tint ?? 0)));

    // Mirrored by PanelAppearance.h. The lower half contains integer controls;
    // bits 19..24 hold the available top strip (0 = full). The upper half carries ARGB exactly.
    public long Word => unchecked((long)(((ulong)Tint << 32) |
        ((ulong)TopMargin << 19) | ((ulong)Opacity << 12) | ((ulong)Refraction << 5) | (uint)Blur));
}

// The private mapping is created before launch and owned by the child lifecycle.
// Page-aligned x64 loads/stores publish all controls as one coherent snapshot.
internal sealed unsafe class PanelRenderChannel : IDisposable
{
    private readonly MemoryMappedFile map;
    private readonly MemoryMappedViewAccessor view;
    private long? current;

    public static string Name(string token) => $"Local\\DesktopGlass.Split.{token}.Appearance";

    public PanelRenderChannel(string token, PanelRenderProfile initial, string? feed = null)
    {
        map = MemoryMappedFile.CreateNew(Name(token), 72);
        try
        {
            view = map.CreateViewAccessor(0, 72, MemoryMappedFileAccess.ReadWrite);
            try
            {
                if (feed != null) view.WriteArray(8, System.Text.Encoding.Unicode.GetBytes(feed), 0, 64);
                Publish(initial);
            }
            catch { view.Dispose(); throw; }
        }
        catch { map.Dispose(); throw; }
    }

    public void Publish(PanelRenderProfile appearance)
    {
        var word = appearance.Word;
        if (current == word) return;
        byte* pointer = null;
        view.SafeMemoryMappedViewHandle.AcquirePointer(ref pointer);
        try { Volatile.Write(ref *(long*)(pointer + view.PointerOffset), word); }
        finally { view.SafeMemoryMappedViewHandle.ReleasePointer(); }
        current = word;
    }

    public void Dispose()
    {
        view.Dispose();
        map.Dispose();
    }
}
