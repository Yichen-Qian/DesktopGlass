using System.Runtime.InteropServices;

namespace DesktopGlass;

internal sealed class NativeTranslucency : IDisposable
{
    private const int ExtendedStyle = -20;
    private const int Layered = 0x00080000;
    private const uint AlphaOnly = 2;
    private readonly IntPtr handle;
    private readonly uint owner;
    private byte applied;

    private NativeTranslucency(IntPtr handle, uint owner)
    {
        this.handle = handle;
        this.owner = owner;
    }

    public static NativeTranslucency? TryCreate(IntPtr handle)
    {
        if (GetWindowThreadProcessId(handle, out var owner) == 0) return null;
        var style = GetWindowStyle(handle, ExtendedStyle);
        if (style == 0 && Marshal.GetLastWin32Error() != 0 || (style & Layered) != 0) return null;
        if (SetWindowStyle(handle, ExtendedStyle, style | Layered) == 0 &&
            Marshal.GetLastWin32Error() != 0) return null;
        return new(handle, owner);
    }

    public bool Apply(byte opacity)
    {
        if (!IsAvailable || (GetWindowStyle(handle, ExtendedStyle) & Layered) == 0) return false;
        if (applied == opacity) return true;
        if (!SetLayeredWindowAttributes(handle, 0, opacity, AlphaOnly)) return false;
        applied = opacity;
        return true;
    }

    public bool IsAvailable => GetWindowThreadProcessId(handle, out var current) != 0 && current == owner;

    public static byte? ReadOpacity(IntPtr handle) =>
        GetLayeredWindowAttributes(handle, out _, out var alpha, out var flags) && flags == AlphaOnly ? alpha : null;

    public static void RestoreWidgetWindow(IntPtr handle, uint owner)
    {
        if (ReadOpacity(handle) == 1 && GetWindowThreadProcessId(handle, out var current) != 0 && owner == current)
            new NativeTranslucency(handle, owner) { applied = 1 }.Dispose();
    }

    public void Dispose()
    {
        if (!IsAvailable) return;
        var style = GetWindowStyle(handle, ExtendedStyle);
        if ((style & Layered) == 0) return;
        if (GetLayeredWindowAttributes(handle, out _, out var alpha, out var flags) &&
            applied != 0 && (alpha != applied || flags != AlphaOnly)) return;
        SetLayeredWindowAttributes(handle, 0, 255, AlphaOnly);
        SetWindowStyle(handle, ExtendedStyle, style & ~Layered);
        const uint frameChanged = 0x0020;
        const uint keepPositionAndFocus = 0x0017;
        SetWindowPos(handle, IntPtr.Zero, 0, 0, 0, 0, frameChanged | keepPositionAndFocus);
    }

    [DllImport("user32.dll")]
    private static extern uint GetWindowThreadProcessId(IntPtr handle, out uint processId);
    [DllImport("user32.dll", EntryPoint = "GetWindowLongW", SetLastError = true)]
    private static extern int GetWindowStyle(IntPtr handle, int index);
    [DllImport("user32.dll", EntryPoint = "SetWindowLongW", SetLastError = true)]
    private static extern int SetWindowStyle(IntPtr handle, int index, int value);
    [DllImport("user32.dll", SetLastError = true)]
    private static extern bool SetLayeredWindowAttributes(IntPtr handle, uint key, byte alpha, uint flags);
    [DllImport("user32.dll")]
    private static extern bool GetLayeredWindowAttributes(IntPtr handle, out uint key, out byte alpha, out uint flags);
    [DllImport("user32.dll")]
    private static extern bool SetWindowPos(IntPtr handle, IntPtr after, int x, int y, int width, int height, uint flags);
}
