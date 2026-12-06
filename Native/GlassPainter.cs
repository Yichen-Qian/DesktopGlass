using System.Drawing.Drawing2D;
using System.Drawing.Imaging;

namespace DesktopGlass;

internal static class GlassPainter
{
    internal static int PanelRadius => NativeMaterial.PanelRadius;
    private static Rectangle SurfaceBounds(ShellWindow window) =>
        new(Point.Empty, window.Bounds.Size);

    private static float CornerRadius(ShellWindow window) =>
        PanelRadius * window.Scale;

    private static Rectangle Local(Rectangle rect, Point origin)
    {
        rect.Offset(-origin.X, -origin.Y);
        return rect;
    }

    internal sealed record RimFrame(Bitmap Material, Bitmap Backdrop, Rectangle CaptureBounds) : IDisposable
    {
        public void Dispose()
        {
            Material.Dispose();
            Backdrop.Dispose();
        }
    }

    public static RimFrame? CaptureRims(ShellWindow window, Appearance appearance)
    {
        if (CaptureBackdrop(window) is not { } capture) return null;
        return BuildRimFrame(window, appearance, capture.Image, capture.Bounds);
    }

    // Takes ownership of the captured backdrop, including when the renderer rejects it.
    internal static RimFrame? BuildRimFrame(ShellWindow window, Appearance appearance, Bitmap backdrop, Rectangle bounds)
    {
        Bitmap? material = null;
        var transferred = false;
        try
        {
            material = new Bitmap(window.Bounds.Width, window.Bounds.Height, PixelFormat.Format32bppPArgb);
            if (!PaintRim(material, backdrop, window, bounds, Point.Empty, GlassFinish.Highlight, appearance))
                return null;
            var result = new RimFrame(material, backdrop, bounds);
            transferred = true;
            return result;
        }
        finally
        {
            if (!transferred)
            {
                material?.Dispose();
                backdrop.Dispose();
            }
        }
    }

    private static (Bitmap Image, Rectangle Bounds)? CaptureBackdrop(ShellWindow window)
    {
        var margin = (int)Math.Ceiling(32 * window.Scale);
        var bounds = Rectangle.Intersect(Rectangle.Inflate(window.Bounds, margin, margin),
            Screen.FromRectangle(window.Bounds).Bounds);
        if (!bounds.Contains(window.Bounds)) return null;

        // SRCCOPY omits our layered windows. Keep the sampled background separate from pointer rendering.
        var image = new Bitmap(bounds.Width, bounds.Height, PixelFormat.Format32bppRgb);
        try
        {
            using var capture = Graphics.FromImage(image);
            capture.CopyFromScreen(bounds.Location, Point.Empty, bounds.Size, CopyPixelOperation.SourceCopy);
            return (image, bounds);
        }
        catch (Exception error) when (error is System.ComponentModel.Win32Exception or System.Runtime.InteropServices.ExternalException)
        {
            image.Dispose();
            System.Diagnostics.Trace.TraceWarning($"DesktopGlass rim capture: {error.Message}");
            return null;
        }
    }

    public static Bitmap? MakeRims(ShellWindow window, Appearance appearance, Point pointer, GlassFinish finish, bool widgetBody)
    {
        var size = window.Bounds.Size;
        var output = new Bitmap(size.Width, size.Height, PixelFormat.Format32bppPArgb);
        try
        {
            if (CaptureBackdrop(window) is not { } capture) return null;
            using var source = capture.Image;
            if (!PaintRim(output, source, window, capture.Bounds, pointer, finish, appearance)) return null;
            if (widgetBody) DrawWidgetBody(output, source, window, capture.Bounds, appearance);
            var result = output;
            output = null;
            return result;
        }
        finally { output?.Dispose(); }
    }

    public static bool PaintRim(Bitmap output, Bitmap backdrop, ShellWindow window, Rectangle captureBounds,
        Point pointer, GlassFinish finish, Appearance appearance, Rectangle? dirty = null) =>
        NativeGlassRenderer.Render(output, backdrop, window.Bounds, captureBounds, window.Scale, CornerRadius(window),
            pointer, finish, appearance, dirty, preferGpu: window.Surface == Surface.Taskbar && finish == GlassFinish.Highlight);

    public static Rectangle PointerRimBounds(ShellWindow window, Point pointer)
    {
        var size = window.Bounds.Size;
        var reach = (int)Math.Ceiling(Math.Clamp(Math.Min(size.Width, size.Height) * .64f,
            33 * window.Scale, 98 * window.Scale)) + 1;
        return Clip(Rectangle.FromLTRB(pointer.X - reach, pointer.Y - reach, pointer.X + reach, pointer.Y + reach),
            new(Point.Empty, size));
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

    public static Rectangle ControlGlintBounds(ShellWindow window, ShellControl[] controls, Point mouse)
    {
        var affected = Rectangle.Empty;
        foreach (var control in controls)
        {
            var box = Local(control.Bounds, window.Bounds.Location);
            if (Distance(box, mouse, 7 * window.Scale) >= 21 * window.Scale) continue;
            var padded = Rectangle.Inflate(box, 2, 2);
            affected = affected.IsEmpty ? padded : Rectangle.Union(affected, padded);
        }
        return Clip(affected, SurfaceBounds(window));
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

    private static Rectangle Clip(Rectangle rect, Rectangle bounds)
    {
        var clipped = Rectangle.Intersect(rect, bounds);
        return clipped.Width > 0 && clipped.Height > 0 ? clipped : Rectangle.Empty;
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
