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
            if (material!.GetPixel(x, y).A != 0) changedRim++;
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
        GlassFinish finish = GlassFinish.Pointer, Bitmap? widgetContent = null)
    {
        var box = window.Bounds;
        if (area.Size != box.Size)
        {
            ReleaseBitmap();
            var header = new BitmapHeader
            {
                Size = Marshal.SizeOf<BitmapHeader>(), Width = box.Width, Height = -box.Height,
                Planes = 1, BitCount = 32
            };
            bitmap = CreateDIBSection(memoryDc, ref header, 0, out var pixels, IntPtr.Zero, 0);
            if (bitmap == IntPtr.Zero || pixels == IntPtr.Zero)
                throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
            framePixels = pixels;
            originalBitmap = SelectObject(memoryDc, bitmap);
            frame = new Bitmap(box.Width, box.Height, box.Width * 4, PixelFormat.Format32bppPArgb, pixels);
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
            material?.Dispose();
            material = window.Surface == Surface.Tray
                ? new Bitmap(box.Width, box.Height, PixelFormat.Format32bppPArgb)
                : GlassPainter.MakeRims(window, appearance, rimPointer ?? new Point(int.MinValue / 2, int.MinValue / 2),
                    finish, widgetContent is not null);
            lastRimPointer = rimPointer;
            nextRimFrame = now + 50;
        }
        using (var graphics = Graphics.FromImage(frame!))
        {
            graphics.CompositingMode = CompositingMode.SourceCopy;
            graphics.DrawImageUnscaled(material!, 0, 0);
            graphics.CompositingMode = CompositingMode.SourceOver;
            if (widgetContent is not null) graphics.DrawImageUnscaled(widgetContent, 0, 0);
            if (glint) GlassPainter.PaintGlints(graphics, window, controls, appearance, local);
        }
        if (widgetContent is not null) ClipWidgetCorners(box.Size, window.Scale);
        var origin = area.Location;
        var dimensions = area.Size;
        var source = Point.Empty;
        var blend = new Blend { SourceAlpha = 255, AlphaFormat = 1 };
        if (!UpdateLayeredWindow(Handle, IntPtr.Zero, ref origin, ref dimensions, memoryDc, ref source, 0, ref blend, 2))
            throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
        if (!IsWindowVisible(Handle)) RaiseAbove(window.Handle);
        lastPointer = local;
        hadGlint = glint;
        previousContent = widgetContent;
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

internal static class GlassPainter
{
    internal const float PanelRadius = 16;
    private static Rectangle SurfaceBounds(ShellWindow window) =>
        new(Point.Empty, window.Bounds.Size);

    private static float CornerRadius(ShellWindow window) =>
        PanelRadius * window.Scale;

    private static Rectangle Local(Rectangle rect, Point origin)
    {
        rect.Offset(-origin.X, -origin.Y);
        return rect;
    }

    public static Bitmap MakeRims(ShellWindow window, Appearance appearance, Point pointer, GlassFinish finish, bool widgetBody)
    {
        var size = window.Bounds.Size;
        var output = new Bitmap(size.Width, size.Height, PixelFormat.Format32bppPArgb);
        var margin = (int)Math.Ceiling(32 * window.Scale);
        var captureBounds = Rectangle.Intersect(Rectangle.Inflate(window.Bounds, margin, margin),
            Screen.FromRectangle(window.Bounds).Bounds);
        if (!captureBounds.Contains(window.Bounds)) return output;

        // GDI capture without CAPTUREBLT excludes layered windows. Pixels stay in memory.
        using var source = new Bitmap(captureBounds.Width, captureBounds.Height, PixelFormat.Format32bppRgb);
        using (var capture = Graphics.FromImage(source))
        {
            try { capture.CopyFromScreen(captureBounds.Location, Point.Empty, captureBounds.Size, CopyPixelOperation.SourceCopy); }
            catch (System.ComponentModel.Win32Exception) { return output; }
        }
        NativeGlassRenderer.Render(output, source, window.Bounds, captureBounds, window.Scale, CornerRadius(window),
            pointer, finish, appearance);
        if (widgetBody) DrawWidgetBody(output, source, window, captureBounds, appearance);
        return output;
    }

    public static bool IsNearRim(ShellWindow window, Point pointer) =>
        Math.Abs(Distance(SurfaceBounds(window), pointer, CornerRadius(window))) < window.Scale * 98;

    private static void DrawWidgetBody(Bitmap output, Bitmap backdrop, ShellWindow window, Rectangle captureBounds, Appearance appearance)
    {
        var size = output.Size;
        var plate = SurfaceBounds(window);
        var radius = Math.Min(CornerRadius(window), Math.Min(plate.Width, plate.Height) / 2f);
        var tint = appearance.Tint is int value ? Color.FromArgb(value) : Color.FromArgb(171, 190, 214);
        var tintOpacity = appearance.Material switch { Material.Frost => 52, Material.Contrast => 88, Material.Clear => 0, _ => 9 };
        if (appearance.Tint is not null) tintOpacity = Math.Max(tintOpacity, 22);
        using var body = new Bitmap(size.Width, size.Height, PixelFormat.Format32bppPArgb);
        using (var paint = Graphics.FromImage(body))
        {
            using var clip = new GraphicsPath();
            var d = radius * 2;
            clip.AddArc(plate.Left, plate.Top, d, d, 180, 90);
            clip.AddArc(plate.Right - d, plate.Top, d, d, 270, 90);
            clip.AddArc(plate.Right - d, plate.Bottom - d, d, d, 0, 90);
            clip.AddArc(plate.Left, plate.Bottom - d, d, d, 90, 90);
            clip.CloseFigure();
            paint.SetClip(clip);
            if (appearance.Blur > 0)
            {
                // Blend at low strengths so the live desktop still contributes between captures.
                var shrink = Math.Max(1.65, 1 + Math.Sqrt(appearance.Blur) * 1.35 * window.Scale);
                using var filtered = new Bitmap(Math.Max(1, (int)(size.Width / shrink)), Math.Max(1, (int)(size.Height / shrink)));
                using (var reduce = Graphics.FromImage(filtered))
                {
                    var crop = window.Bounds;
                    crop.Offset(-captureBounds.X, -captureBounds.Y);
                    reduce.InterpolationMode = InterpolationMode.HighQualityBilinear;
                    reduce.DrawImage(backdrop, new Rectangle(Point.Empty, filtered.Size), crop, GraphicsUnit.Pixel);
                }
                using var attributes = new ImageAttributes();
                attributes.SetColorMatrix(new ColorMatrix { Matrix33 = Math.Min(.9f, .15f * MathF.Sqrt(appearance.Blur)) });
                paint.InterpolationMode = InterpolationMode.Bilinear;
                paint.DrawImage(filtered, new Rectangle(Point.Empty, size), 0, 0, filtered.Width, filtered.Height, GraphicsUnit.Pixel, attributes);
            }
            using var wash = new SolidBrush(Color.FromArgb(tintOpacity, tint));
            paint.FillRectangle(wash, plate);
            paint.ResetClip();
            paint.DrawImageUnscaled(output, 0, 0);
        }
        using var canvas = Graphics.FromImage(output);
        canvas.CompositingMode = CompositingMode.SourceCopy;
        canvas.DrawImageUnscaled(body, 0, 0);
    }

    public static void PaintGlints(Graphics graphics, ShellWindow window, ShellControl[] controls, Appearance appearance, Point mouse)
    {
        graphics.SmoothingMode = SmoothingMode.AntiAlias;
        var local = controls.Select(control => Local(control.Bounds, window.Bounds.Location));
        foreach (var box in local)
        {
            var outside = Distance(box, mouse, 7 * window.Scale);
            var reach = 21 * window.Scale;
            if (outside >= reach) continue;
            var closeness = 1 - Math.Max(0, outside) / reach;
            var depth = Math.Clamp(-2 * outside / Math.Min(box.Width, box.Height), 0, 1);
            var radius = (16 + 16 * Math.Sqrt(depth)) * window.Scale + Math.Max(0, outside) * .75;
            var opacity = (appearance.Material == Material.Contrast ? 152 : 132) * Math.Pow(closeness, 1.35);
            var cornerRadius = box.Width > 2 * box.Height ? box.Height / 2f : 7 * window.Scale;
            if (outside <= 0)
                DrawLocal(graphics, box, new Point(box.Left + box.Width / 2, box.Top + box.Height / 2),
                    Math.Max(box.Width, box.Height) * 1.4, 100, cornerRadius, 1.1f * window.Scale, appearance);
            DrawLocal(graphics, box, mouse, radius, (int)opacity, cornerRadius, 1.25f * window.Scale, appearance);
        }

    }

    private static double Distance(Rectangle box, Point point, double radius)
    {
        radius = Math.Min(radius, Math.Min(box.Width, box.Height) / 2.0);
        var x = Math.Abs(point.X - box.Left - box.Width / 2.0) - box.Width / 2.0 + radius;
        var y = Math.Abs(point.Y - box.Top - box.Height / 2.0) - box.Height / 2.0 + radius;
        var ox = Math.Max(x, 0);
        var oy = Math.Max(y, 0);
        return Math.Sqrt(ox * ox + oy * oy) + Math.Min(Math.Max(x, y), 0) - radius;
    }

    private static void DrawLocal(Graphics graphics, Rectangle box, Point point, double spread,
        int opacity, float radius, float width, Appearance appearance)
    {
        if (opacity <= 0) return;
        using var circle = new GraphicsPath();
        circle.AddEllipse((float)(point.X - spread), (float)(point.Y - spread), (float)(2 * spread), (float)(2 * spread));
        using var gradient = new PathGradientBrush(circle)
        {
            CenterColor = Color.FromArgb(opacity, appearance.Tint is int tint ? Color.FromArgb(tint) : Color.White),
            SurroundColors = [Color.Transparent]
        };
        using var outline = new GraphicsPath();
        var rounded = new RectangleF(box.X + 1, box.Y + 1, box.Width - 2, box.Height - 2);
        var diameter = Math.Max(1, Math.Min(radius * 2, Math.Min(rounded.Width, rounded.Height)));
        outline.AddArc(rounded.Left, rounded.Top, diameter, diameter, 180, 90);
        outline.AddArc(rounded.Right - diameter, rounded.Top, diameter, diameter, 270, 90);
        outline.AddArc(rounded.Right - diameter, rounded.Bottom - diameter, diameter, diameter, 0, 90);
        outline.AddArc(rounded.Left, rounded.Bottom - diameter, diameter, diameter, 90, 90);
        outline.CloseFigure();
        using var penForPath = new Pen(Color.Black, width);
        outline.Widen(penForPath);
        graphics.FillPath(gradient, outline);
    }
}
