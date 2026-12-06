using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;

namespace DesktopGlass;

internal enum GlassFinish { Refraction, Highlight, Pointer }

internal sealed class GlassLayer : NativeWindow, IDisposable
{
    private const uint NextWindow = 2, PreviousWindow = 3;
    private const uint ShowWithoutMovingOrActivating = 0x0040 | 0x0010 | 0x0002 | 0x0001;
    private static readonly IntPtr Topmost = new(-1);
    private readonly IntPtr memoryDc;
    private IntPtr bitmap, originalBitmap;
    private IntPtr framePixels;
    private Bitmap? frame;
    private Bitmap? material;
    private Rectangle area;
    private Point lastPointer = new(int.MinValue, int.MinValue);
    private Point? lastRimPointer;
    private long nextRimFrame;
    private bool hadGlint;
    private GlassFinish paintedFinish;
    private Bitmap? previousContent;
    private Rectangle previousTaskbarLight;
    private GlassPainter.RimFrame? taskbarRims;
    public bool HasTaskbarRims => taskbarRims is not null;

    // Rim frames arrive from the capture worker and are owned by this window.
    public void ReplaceTaskbarRims(GlassPainter.RimFrame? next)
    {
        taskbarRims?.Dispose();
        taskbarRims = next;
    }

    public GlassLayer()
    {
        CreateHandle(new CreateParams
        {
            Caption = "DesktopGlass.EdgeLayer", Style = unchecked((int)0x80000000),
            ExStyle = 0x80000 | 0x20 | 0x80 | 0x08000000 | 8 // layered, transparent, tool window, no activate, topmost
        });
        memoryDc = CreateCompatibleDC(IntPtr.Zero);
        if (memoryDc == IntPtr.Zero)
        {
            DestroyHandle();
            throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
        }
    }

    public void RaiseAbove(IntPtr shell)
    {
        // Immersive panels can be absent from this HWND ordering even while composited.
        if (IsWindowVisible(Handle) && !ShellIsInOrder(shell, PreviousWindow)) return;
        if (!SetWindowPos(Handle, Topmost, 0, 0, 0, 0, ShowWithoutMovingOrActivating))
            throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
    }

    public bool IsAbove(IntPtr shell) => IsWindowVisible(Handle) && ShellIsInOrder(shell, NextWindow);

    public void Hide() => ShowWindow(Handle, 0);

    private bool ShellIsInOrder(IntPtr shell, uint direction)
    {
        var window = Handle;
        for (var steps = 0; steps < 512; steps++)
        {
            window = GetWindow(window, direction);
            if (window == shell) return true;
            if (window == IntPtr.Zero) break;
        }
        return false;
    }

    // Used by the live check to count composited screen changes at the painted rim.
    public (int ChangedRim, int ChangedOutside) MeasureScreenChanges(Bitmap before, Bitmap after)
    {
        int changedRim = 0, changedOutside = 0;
        for (var y = 1; y < area.Height; y += 3)
        for (var x = 1; x < area.Width; x += 3)
        {
            var a = before.GetPixel(x, y);
            var b = after.GetPixel(x, y);
            if (Math.Abs(a.R - b.R) + Math.Abs(a.G - b.G) + Math.Abs(a.B - b.B) < 15) continue;
            if ((taskbarRims?.Material ?? material)?.GetPixel(x, y).A > 0) changedRim++;
            else changedOutside++;
        }
        return (changedRim, changedOutside);
    }

    public int CountRenderedSamples()
    {
        if (frame is null) return 0;
        var count = 0;
        for (var y = 1; y < frame.Height; y += 3)
        for (var x = 1; x < frame.Width; x += 3)
            if (frame.GetPixel(x, y).A != 0) count++;
        return count;
    }

    public void Paint(ShellWindow window, ShellControl[] controls, Appearance appearance, Point mouse, bool rebuild,
        GlassFinish finish = GlassFinish.Pointer, Bitmap? widgetContent = null, bool cachedTaskbar = false)
    {
        var box = window.Bounds;
        EnsureBitmap(box.Size);
        if (cachedTaskbar)
        {
            PaintTaskbar(window, controls, appearance, mouse, rebuild || area != box);
            return;
        }
        rebuild |= box != area || material is null || finish != paintedFinish;
        paintedFinish = finish;
        area = box;
        var local = new Point(mouse.X - box.Left, mouse.Y - box.Top);
        // This follows cursor position directly and never starts a timed menu animation.
        var reach = (int)Math.Ceiling(14 * window.Scale);
        var glint = finish == GlassFinish.Pointer && Rectangle.Inflate(area, reach, reach).Contains(mouse);
        Point? rimPointer = finish == GlassFinish.Pointer && GlassPainter.IsNearRim(window, local) ? mouse : null;
        var now = Environment.TickCount64;
        var rimChanged = window.Surface != Surface.Tray && rimPointer != lastRimPointer && now >= nextRimFrame;
        rebuild |= rimChanged;
        if (!rebuild && previousContent == widgetContent && (!glint && !hadGlint || glint && lastPointer == local)) return;
        if (rebuild)
        {
            var next = window.Surface == Surface.Tray
                ? new Bitmap(box.Width, box.Height, PixelFormat.Format32bppPArgb)
                : GlassPainter.MakeRims(window, appearance, rimPointer ?? new Point(int.MinValue / 2, int.MinValue / 2),
                    finish, widgetContent is not null);
            if (next is not null)
            {
                material?.Dispose();
                material = next;
                lastRimPointer = rimPointer;
            }
            nextRimFrame = now + (next is null ? 375 : 50);
        }
        using (var graphics = Graphics.FromImage(frame!))
        {
            graphics.CompositingMode = CompositingMode.SourceCopy;
            if (material?.Size == box.Size) graphics.DrawImageUnscaled(material, 0, 0);
            else graphics.Clear(Color.Transparent);
            graphics.CompositingMode = CompositingMode.SourceOver;
            if (widgetContent is not null) graphics.DrawImageUnscaled(widgetContent, 0, 0);
            if (glint) GlassPainter.PaintGlints(graphics, window, controls, appearance, local);
        }
        if (widgetContent is not null) ClipWidgetCorners(box.Size, window.Scale);
        Present(window.Handle);
        lastPointer = local;
        hadGlint = glint;
        previousContent = widgetContent;
    }

    private void PaintTaskbar(ShellWindow window, ShellControl[] controls, Appearance appearance, Point mouse, bool rebuild)
    {
        area = window.Bounds;
        var local = new Point(mouse.X - area.Left, mouse.Y - area.Top);
        if (!rebuild && lastPointer == local) return;
        var rim = GlassPainter.PointerRimBounds(window, local);
        var control = GlassPainter.ControlGlintBounds(window, controls, local);
        var affected = Union(rim, control);
        if (!rebuild && affected.IsEmpty && previousTaskbarLight.IsEmpty) return;

        var dirty = rebuild ? new Rectangle(Point.Empty, area.Size) : Union(previousTaskbarLight, affected);
        using (var graphics = Graphics.FromImage(frame!))
        {
            graphics.CompositingMode = CompositingMode.SourceCopy;
            graphics.SetClip(dirty);
            var baseRim = taskbarRims?.Material ?? material;
            if (baseRim?.Size == area.Size) graphics.DrawImageUnscaled(baseRim, 0, 0);
            else graphics.Clear(Color.Transparent);
        }
        if (taskbarRims is { } source && source.Material.Size == area.Size && !rim.IsEmpty)
            GlassPainter.PaintRim(frame!, source.Backdrop, window, source.CaptureBounds, mouse, GlassFinish.Pointer, appearance, rim);
        if (!control.IsEmpty)
        {
            using var graphics = Graphics.FromImage(frame!);
            GlassPainter.PaintGlints(graphics, window, controls, appearance, local);
        }
        Present(window.Handle, rebuild ? null : dirty);
        previousTaskbarLight = affected;
        lastPointer = local;

        static Rectangle Union(Rectangle a, Rectangle b) => a.IsEmpty ? b : b.IsEmpty ? a : Rectangle.Union(a, b);
    }

    private void EnsureBitmap(Size size)
    {
        if (frame?.Size != size)
        {
            ReleaseBitmap();
            var header = new BitmapHeader
            {
                Size = Marshal.SizeOf<BitmapHeader>(), Width = size.Width, Height = -size.Height,
                Planes = 1, BitCount = 32
            };
            bitmap = CreateDIBSection(memoryDc, ref header, 0, out var pixels, IntPtr.Zero, 0);
            if (bitmap == IntPtr.Zero || pixels == IntPtr.Zero)
                throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
            framePixels = pixels;
            originalBitmap = SelectObject(memoryDc, bitmap);
            frame = new Bitmap(size.Width, size.Height, size.Width * 4, PixelFormat.Format32bppPArgb, pixels);
        }
    }

    private unsafe bool Present(IntPtr shell, Rectangle? dirty = null)
    {
        var origin = area.Location;
        var dimensions = area.Size;
        var source = Point.Empty;
        var blend = new Blend { SourceAlpha = 255, AlphaFormat = 1 };
        var updated = false;
        if (dirty is { } region)
        {
            var rect = new DirtyRect { Left = region.Left, Top = region.Top, Right = region.Right, Bottom = region.Bottom };
            var update = new LayerUpdate
            {
                Size = (uint)sizeof(LayerUpdate), Destination = &origin, Dimensions = &dimensions,
                SourceDc = memoryDc, Source = &source, Blend = &blend, Flags = 2 | 8, Dirty = &rect
            };
            updated = UpdateLayeredWindowIndirect(Handle, &update);
        }
        if (!updated && !UpdateLayeredWindow(Handle, IntPtr.Zero, ref origin, ref dimensions, memoryDc, ref source, 0, ref blend, 2))
            throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
        if (!IsWindowVisible(Handle)) RaiseAbove(shell);
        return updated;
    }

    internal void CheckPresentation(IntPtr owner, Rectangle bounds)
    {
        var dirty = new Rectangle(0, 0, 12, 12);
        area = bounds;
        EnsureBitmap(bounds.Size);
        Present(owner);
        ShowWindow(Handle, 0);
        if (!Present(owner, dirty) || !IsWindowVisible(Handle))
            throw new InvalidOperationException("Partial presentation did not restore a hidden test window.");

        area = new(bounds.X, bounds.Y, bounds.Width + 16, bounds.Height);
        EnsureBitmap(area.Size);
        if (Present(owner, dirty) || !IsWindowVisible(Handle) ||
            !GetWindowRect(Handle, out var actual) || actual.Right - actual.Left != area.Width)
            throw new InvalidOperationException("Resizing a layered test window did not use the full-update fallback.");
    }

    private void ClipWidgetCorners(Size size, float scale)
    {
        var radius = GlassPainter.PanelRadius * scale;
        const float inset = 0;
        var border = (int)Math.Ceiling(radius + inset);
        for (var y = 0; y < border; y++)
        for (var x = 0; x < border; x++)
        {
            var dx = radius + inset - x - .5f;
            var dy = radius + inset - y - .5f;
            var alpha = Math.Clamp(radius + .5f - MathF.Sqrt(dx * dx + dy * dy), 0, 1);
            if (alpha >= 1) continue;
            Trim(x, y, alpha);
            Trim(size.Width - x - 1, y, alpha);
            Trim(x, size.Height - y - 1, alpha);
            Trim(size.Width - x - 1, size.Height - y - 1, alpha);
        }

        void Trim(int x, int y, float coverage)
        {
            var offset = 4 * (y * size.Width + x);
            var value = Marshal.ReadInt32(framePixels, offset);
            var premultiplied = 0;
            for (var channel = 0; channel < 32; channel += 8)
                premultiplied |= (int)MathF.Round(((value >> channel) & 255) * coverage) << channel;
            Marshal.WriteInt32(framePixels, offset, premultiplied);
        }
    }

    private void ReleaseBitmap()
    {
        frame?.Dispose();
        frame = null;
        if (bitmap == IntPtr.Zero) return;
        if (originalBitmap != IntPtr.Zero) SelectObject(memoryDc, originalBitmap);
        DeleteObject(bitmap);
        bitmap = IntPtr.Zero;
    }

    public void Dispose()
    {
        ReleaseBitmap();
        material?.Dispose();
        ReplaceTaskbarRims(null);
        DeleteDC(memoryDc);
        DestroyHandle();
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct BitmapHeader
    {
        public int Size, Width, Height;
        public ushort Planes, BitCount;
        public int Compression, SizeImage, XPelsPerMeter, YPelsPerMeter, ColorsUsed, ColorsImportant;
    }
    [StructLayout(LayoutKind.Sequential)]
    private struct Blend { public byte Operation, Flags, SourceAlpha, AlphaFormat; }
    [StructLayout(LayoutKind.Sequential)]
    private struct DirtyRect { public int Left, Top, Right, Bottom; }
    [StructLayout(LayoutKind.Sequential)]
    private unsafe struct LayerUpdate
    {
        public uint Size;
        public IntPtr DestinationDc;
        public Point* Destination;
        public Size* Dimensions;
        public IntPtr SourceDc;
        public Point* Source;
        public uint Key;
        public Blend* Blend;
        public uint Flags;
        public DirtyRect* Dirty;
    }
    [DllImport("user32.dll")] private static extern bool ShowWindow(IntPtr handle, int command);
    [DllImport("user32.dll")] private static extern bool GetWindowRect(IntPtr handle, out DirtyRect bounds);
    [DllImport("user32.dll", SetLastError = true)] private static extern unsafe bool UpdateLayeredWindowIndirect(
        IntPtr window, LayerUpdate* update);
    [DllImport("gdi32.dll", SetLastError = true)] private static extern IntPtr CreateCompatibleDC(IntPtr dc);
    [DllImport("gdi32.dll", SetLastError = true)] private static extern IntPtr CreateDIBSection(IntPtr dc,
        ref BitmapHeader header, uint usage, out IntPtr bits, IntPtr section, uint offset);
    [DllImport("gdi32.dll")] private static extern IntPtr SelectObject(IntPtr dc, IntPtr obj);
    [DllImport("gdi32.dll")] private static extern bool DeleteObject(IntPtr obj);
    [DllImport("gdi32.dll")] private static extern bool DeleteDC(IntPtr dc);
    [DllImport("user32.dll", SetLastError = true)] private static extern bool UpdateLayeredWindow(IntPtr handle, IntPtr screen,
        ref Point destination, ref Size size, IntPtr source, ref Point origin, uint key, ref Blend blend, uint flags);
    [DllImport("user32.dll", SetLastError = true)] private static extern bool SetWindowPos(IntPtr handle,
        IntPtr insertAfter, int x, int y, int width, int height, uint flags);
    [DllImport("user32.dll")] private static extern bool IsWindowVisible(IntPtr handle);
    [DllImport("user32.dll")] private static extern IntPtr GetWindow(IntPtr handle, uint command);
}
