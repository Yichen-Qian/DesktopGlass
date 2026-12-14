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
    private readonly GlassPainter.ControlGlints glints = new();
    private GlassPainter.RimFrame? taskbarRims;
    public GlassPainter.RimFrame? TaskbarRims => taskbarRims;
    public bool HasTaskbarRims => taskbarRims is not null;

    // Rim frames arrive from the capture worker and are owned by this window.
    public void ReplaceTaskbarRims(GlassPainter.RimFrame? next)
    {
        taskbarRims?.Dispose();
        taskbarRims = next;
    }

    private bool controlVisible;
    private Rectangle controlDamage;
    private Appearance? controlAppearance;
    private Point controlPointer;

    public GlassLayer(bool interactionOnly = false)
    {
        CreateHandle(new CreateParams
        {
            Caption = interactionOnly ? "DesktopGlass.ControlGlintLayer" : "DesktopGlass.EdgeLayer", Style = unchecked((int)0x80000000),
            ExStyle = 0x80000 | 0x20 | 0x80 | 0x08000000 | 8 // layered, transparent, tool window, no activate, topmost
        });
        // The independent interaction layer must not become input to the
        // worker's BitBlt recapture of the lower taskbar.
        if (interactionOnly && !SetWindowDisplayAffinity(Handle, 0x11))
        {
            var error = Marshal.GetLastWin32Error();
            DestroyHandle();
            throw new System.ComponentModel.Win32Exception(error);
        }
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

    public int CountRenderedSamples()
    {
        if (frame is null) return 0;
        var count = 0;
        for (var y = 1; y < frame.Height; y += 3)
        for (var x = 1; x < frame.Width; x += 3)
            if (frame.GetPixel(x, y).A != 0) count++;
        return count;
    }

    // False means the overlay has no content. A scan must not show it again.
    public bool Paint(ShellWindow window, ShellControl[] controls, Appearance appearance, Point mouse, bool rebuild,
        GlassFinish finish = GlassFinish.Pointer, Bitmap? widgetContent = null, bool cachedTaskbar = false)
    {
        var box = window.Bounds;
        if (cachedTaskbar)
        {
            EnsureBitmap(box.Size);
            PaintTaskbar(window, controls, appearance, mouse, rebuild || area != box);
            return true;
        }
        // The tray body belongs to Explorer. Its only local pixels are control glints.
        var reach = (int)Math.Ceiling(14 * window.Scale);
        var glint = finish == GlassFinish.Pointer && Rectangle.Inflate(box, reach, reach).Contains(mouse);
        if (window.Surface == Surface.Tray)
        {
            if (glint) return PaintControlOnly(window, controls, appearance, mouse, rebuild);
            ClearControlOnly();
            return false;
        }
        EnsureBitmap(box.Size);
        rebuild |= box != area || material is null || finish != paintedFinish;
        paintedFinish = finish;
        area = box;
        var local = new Point(mouse.X - box.Left, mouse.Y - box.Top);
        Point? rimPointer = finish == GlassFinish.Pointer && GlassPainter.IsNearRim(window, local) ? mouse : null;
        var now = Environment.TickCount64;
        var rimChanged = rimPointer != lastRimPointer && now >= nextRimFrame;
        rebuild |= rimChanged;
        if (!rebuild && previousContent == widgetContent && (!glint && !hadGlint || glint && lastPointer == local)) return true;
        if (rebuild)
        {
            var next = GlassPainter.MakeRims(window, appearance, rimPointer ?? new Point(int.MinValue / 2, int.MinValue / 2),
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
            if (glint)
            {
                glints.Prepare(window, controls, local);
                glints.Paint(graphics, appearance);
            }
        }
        if (widgetContent is not null) ClipWidgetCorners(box.Size, window.Scale);
        Present(window.Handle);
        lastPointer = local;
        hadGlint = glint;
        previousContent = widgetContent;
        return true;
    }

    internal bool PaintControlOnly(ShellWindow window, ShellControl[] controls, Appearance appearance,
        Point mouse, bool rebuild)
    {
        var local = new Point(mouse.X - window.Bounds.Left, mouse.Y - window.Bounds.Top);
        var clip = Rectangle.Intersect(new Rectangle(Point.Empty, window.Bounds.Size),
            glints.Prepare(window, controls, local));
        if (clip.IsEmpty)
        {
            ClearControlOnly();
            return false;
        }
        var nextArea = new Rectangle(window.Bounds.Left + clip.Left, window.Bounds.Top + clip.Top, clip.Width, clip.Height);
        if (!rebuild && controlVisible && controlPointer == local && controlDamage == clip &&
            area == nextArea && controlAppearance == appearance) return true;
        area = nextArea;
        EnsureBitmap(clip.Size);
        using (var graphics = Graphics.FromImage(frame!))
        {
            graphics.Clear(Color.Transparent);
            graphics.TranslateTransform(-clip.Left, -clip.Top);
            glints.Paint(graphics, appearance);
        }
        Present(window.Handle);
        controlVisible = true;
        controlDamage = clip;
        controlPointer = local;
        controlAppearance = appearance;
        return true;
    }

    internal void ClearControlOnly()
    {
        if (!controlVisible && frame is null) return;
        Hide();
        controlVisible = false;
        ReleaseBitmap();
    }

    private void PaintTaskbar(ShellWindow window, ShellControl[] controls, Appearance appearance, Point mouse, bool rebuild)
    {
        area = window.Bounds;
        var local = new Point(mouse.X - area.Left, mouse.Y - area.Top);
        if (!rebuild && lastPointer == local) return;
        var rim = GlassPainter.PointerRimBounds(window, local);
        var control = glints.Prepare(window, controls, local);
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
            source.PaintPointer(frame!, mouse, appearance, rim);
        if (!control.IsEmpty)
        {
            using var graphics = Graphics.FromImage(frame!);
            glints.Paint(graphics, appearance);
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
    [DllImport("user32.dll", SetLastError = true)]
    private static extern bool SetWindowDisplayAffinity(IntPtr handle, uint affinity);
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
