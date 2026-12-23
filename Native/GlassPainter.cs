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

    internal sealed class RimFrame(Bitmap material, RimBuffers.Buffer backdrop, Rectangle bounds,
        ShellWindow window, Appearance appearance) : IDisposable
    {
        public Bitmap Material { get; } = material;
        private readonly object gate = new();
        private bool disposed;

        public void PaintPointer(Bitmap output, Point mouse, Appearance current, Rectangle dirty)
        {
            lock (gate)
            {
                if (!disposed)
                    PaintRim(output, backdrop.Image, window, bounds, mouse, GlassFinish.Pointer, current, dirty);
            }
        }

        // The worker never waits on a pointer paint. On contention or invalidation, render normally.
        internal bool Matches(ShellWindow next, Appearance settings, Bitmap image, Rectangle region)
        {
            if (next != window || settings != appearance || region != bounds || !Monitor.TryEnter(gate))
                return false;
            try { return !disposed && SamePixels(backdrop.Image, image); }
            finally { Monitor.Exit(gate); }
        }

        private static unsafe bool SamePixels(Bitmap a, Bitmap b)
        {
            if (a.Size != b.Size || a.PixelFormat != b.PixelFormat || a.PixelFormat != PixelFormat.Format32bppRgb)
                return false;
            var area = new Rectangle(Point.Empty, a.Size);
            var left = a.LockBits(area, ImageLockMode.ReadOnly, PixelFormat.Format32bppRgb);
            try
            {
                var right = b.LockBits(area, ImageLockMode.ReadOnly, PixelFormat.Format32bppRgb);
                try
                {
                    if (left.Stride != area.Width * 4 || right.Stride != left.Stride) return false;
                    var bytes = checked(left.Stride * area.Height);
                    var x = new ReadOnlySpan<byte>((void*)left.Scan0, bytes);
                    var y = new ReadOnlySpan<byte>((void*)right.Scan0, bytes);
                    // Check the far edge first so a change there does not require a full scan.
                    var tail = bytes - left.Stride;
                    return x[tail..].SequenceEqual(y[tail..]) && x[..tail].SequenceEqual(y[..tail]);
                }
                finally { b.UnlockBits(right); }
            }
            finally { a.UnlockBits(left); }
        }

        public void Dispose()
        {
            lock (gate)
            {
                if (disposed) return;
                disposed = true;
                Material.Dispose();
                backdrop.Recycle();
            }
        }
    }

    // An unchanged result borrows nothing. Only a new frame transfers ownership to the UI.
    internal readonly record struct RimUpdate(RimFrame? Frame, bool Unchanged = false);

    public static RimUpdate CaptureRims(ShellWindow window, Appearance appearance, RimFrame? previous, RimBuffers buffers)
    {
        if (CaptureBackdrop(window, buffers) is not { } capture) return default;
        return BuildRimFrame(window, appearance, capture.Buffer, capture.Bounds, previous);
    }

    internal static RimUpdate BuildRimFrame(ShellWindow window, Appearance appearance, RimBuffers.Buffer backdrop,
        Rectangle bounds, RimFrame? previous)
    {
        Bitmap? material = null;
        var transferred = false;
        try
        {
            if (previous?.Matches(window, appearance, backdrop.Image, bounds) == true)
            {
                transferred = true;
                backdrop.Recycle();
                return new(null, Unchanged: true);
            }

            material = new Bitmap(window.Bounds.Width, window.Bounds.Height, PixelFormat.Format32bppPArgb);
            if (!PaintRim(material, backdrop.Image, window, bounds, Point.Empty, GlassFinish.Highlight, appearance))
                return default;
            var result = new RimFrame(material, backdrop, bounds, window, appearance);
            transferred = true;
            return new(result);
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

    private static (RimBuffers.Buffer Buffer, Rectangle Bounds)? CaptureBackdrop(ShellWindow window, RimBuffers? pool = null)
    {
        var margin = (int)Math.Ceiling(32 * window.Scale);
        var bounds = Rectangle.Intersect(Rectangle.Inflate(window.Bounds, margin, margin),
            Screen.FromRectangle(window.Bounds).Bounds);
        if (!bounds.Contains(window.Bounds)) return null;

        // SRCCOPY omits our layered windows. Keep the sampled background separate from pointer rendering.
        var buffer = pool is null ? new RimBuffers.Buffer(bounds.Size) : pool.Take(bounds.Size);
        if (buffer is null) return null;
        var captured = false;
        try
        {
            buffer.Capture(bounds.Location);
            captured = true;
            return (buffer, bounds);
        }
        catch (Exception error) when (error is System.ComponentModel.Win32Exception or System.Runtime.InteropServices.ExternalException)
        {
            System.Diagnostics.Trace.TraceWarning($"DesktopGlass rim capture: {error.Message}");
            return null;
        }
        finally { if (!captured) buffer.Dispose(); }
    }

    public static Bitmap? MakeRims(ShellWindow window, Appearance appearance, Point pointer, GlassFinish finish, bool widgetBody)
    {
        var size = window.Bounds.Size;
        var output = new Bitmap(size.Width, size.Height, PixelFormat.Format32bppPArgb);
        try
        {
            if (CaptureBackdrop(window) is not { } capture) return null;
            using var buffer = capture.Buffer;
            var source = buffer.Image;
            if (!PaintRim(output, source, window, capture.Bounds, pointer, finish, appearance)) return null;
            if (widgetBody) DrawWidgetBody(output, source, window, capture.Bounds, appearance);
            var result = output;
            output = null;
            return result;
        }
        finally { output?.Dispose(); }
    }

    public static bool PaintRim(Bitmap output, Bitmap backdrop, ShellWindow window, Rectangle captureBounds,
        Point pointer, GlassFinish finish, Appearance appearance, Rectangle? dirty = null)
    {
        if (window.Surface != Surface.Taskbar)
            return NativeGlassRenderer.Render(output, backdrop, window.Bounds, captureBounds, window.Scale,
                CornerRadius(window), pointer, finish, appearance, dirty);

        // Keep the compatibility renderer on the same material policy as the
        // high-refresh path: refraction on the upper rim, decoration elsewhere.
        var bounds = SurfaceBounds(window);
        var clip = Rectangle.Intersect(dirty ?? bounds, bounds);
        var seam = Math.Min(bounds.Height, (int)Math.Ceiling(8 * window.Scale));
        var upper = Rectangle.Intersect(clip, new Rectangle(0, 0, bounds.Width, seam));
        if (upper.Width > 0 && upper.Height > 0 &&
            !NativeGlassRenderer.Render(output, backdrop, window.Bounds, captureBounds, window.Scale,
                CornerRadius(window), pointer, finish, appearance, upper,
                preferGpu: !dirty.HasValue && finish == GlassFinish.Highlight)) return false;
        var decoration = Rectangle.Intersect(clip,
            Rectangle.FromLTRB(0, seam, bounds.Width, bounds.Height));
        if (decoration.Width > 0 && decoration.Height > 0)
            PaintStaticTaskbarRim(output, bounds, decoration, window.Scale, appearance);
        return true;
    }

    private static void PaintStaticTaskbarRim(Bitmap output, Rectangle bounds, Rectangle clip, float scale, Appearance appearance)
    {
        using var graphics = Graphics.FromImage(output);
        graphics.SetClip(clip);
        graphics.CompositingMode = CompositingMode.SourceCopy;
        using var clear = new SolidBrush(Color.Transparent);
        graphics.FillRectangle(clear, clip);
        graphics.CompositingMode = CompositingMode.SourceOver;
        graphics.SmoothingMode = SmoothingMode.AntiAlias;

        var inset = Math.Max(.5f, scale * .6f);
        var left = bounds.Left + inset; var right = bounds.Right - inset;
        var top = bounds.Top + inset; var bottom = bounds.Bottom - inset;
        if (right <= left || bottom <= top) return;
        var radius = Math.Min(16 * scale, Math.Min(right - left, bottom - top) * .5f);
        using var shape = new GraphicsPath();
        var d = radius * 2;
        shape.AddArc(left, top, d, d, 180, 90);
        shape.AddArc(right - d, top, d, d, 270, 90);
        shape.AddArc(right - d, bottom - d, d, d, 0, 90);
        shape.AddArc(left, bottom - d, d, d, 90, 90);
        shape.CloseFigure();
        var color = appearance.Tint is int tint ? Color.FromArgb(tint) : Color.White;
        using var pen = new Pen(Color.FromArgb(27, color), Math.Max(1f, scale));
        graphics.DrawPath(pen, shape);
    }

    // The split renderer owns refraction. The interaction layer paints just
    // the moving highlight along its upper rim, even between controls.
    private static float TaskbarReach(ShellWindow window) =>
        Math.Clamp(window.Bounds.Height * 1.5f, 33 * window.Scale, 98 * window.Scale);

    internal static Rectangle TaskbarGlintBounds(ShellWindow window, Point local)
    {
        var plate = SurfaceBounds(window);
        if (window.Surface != Surface.Taskbar || !plate.Contains(local)) return Rectangle.Empty;
        var radius = (int)Math.Ceiling(TaskbarReach(window)) + 2;
        return Clip(new Rectangle(local.X - radius, 0, radius * 2 + 1,
            (int)Math.Ceiling(8 * window.Scale)), plate);
    }

    internal static void PaintTaskbarGlint(Graphics graphics, ShellWindow window, Point local, Appearance appearance)
    {
        var strip = TaskbarGlintBounds(window, local);
        if (strip.IsEmpty) return;
        var state = graphics.Save();
        try
        {
            graphics.SetClip(strip, CombineMode.Intersect);
            graphics.SmoothingMode = SmoothingMode.AntiAlias;
            DrawLocal(graphics, SurfaceBounds(window), local, TaskbarReach(window),
                132, CornerRadius(window),
                1.25f * window.Scale, appearance);
        }
        finally { graphics.Restore(state); }
    }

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
        var tintOpacity = appearance.Tint is null ? 9 : 22;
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

    // One instance per layer. Only value data for the current frame is retained.
    internal sealed class ControlGlints
    {
        private readonly List<(Rectangle Box, double Outside)> hits = new();
        private Point mouse;
        private float scale;

        public Rectangle Prepare(ShellWindow window, ShellControl[] controls, Point pointer)
        {
            hits.Clear();
            mouse = pointer;
            scale = window.Scale;
            var affected = Rectangle.Empty;
            foreach (var control in controls)
            {
                var box = Local(control.Bounds, window.Bounds.Location);
                var outside = Distance(box, mouse, 7 * scale);
                if (outside >= 21 * scale) continue;
                hits.Add((box, outside));
                var padded = Rectangle.Inflate(box, 2, 2);
                affected = affected.IsEmpty ? padded : Rectangle.Union(affected, padded);
            }
            return Clip(affected, SurfaceBounds(window));
        }

        public void Paint(Graphics graphics, Appearance appearance)
        {
            graphics.SmoothingMode = SmoothingMode.AntiAlias;
            var reach = 21 * scale;
            foreach (var (box, outside) in hits)
            {
                var closeness = 1 - Math.Max(0, outside) / reach;
                var depth = Math.Clamp(-2 * outside / Math.Min(box.Width, box.Height), 0, 1);
                var radius = (16 + 16 * Math.Sqrt(depth)) * scale + Math.Max(0, outside) * .75;
                var opacity = (132) * Math.Pow(closeness, 1.35);
                var cornerRadius = box.Width > 2 * box.Height ? box.Height / 2f : 7 * scale;
                if (outside <= 0)
                    DrawLocal(graphics, box, new Point(box.Left + box.Width / 2, box.Top + box.Height / 2),
                        Math.Max(box.Width, box.Height) * 1.4, 100, cornerRadius, 1.1f * scale, appearance);
                DrawLocal(graphics, box, mouse, radius, (int)opacity, cornerRadius, 1.25f * scale, appearance);
            }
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
