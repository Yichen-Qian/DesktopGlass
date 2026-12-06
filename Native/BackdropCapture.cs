using System.Drawing.Imaging;

namespace DesktopGlass;

internal static class BackdropCapture
{
    private const int Columns = 32, Rows = 36;
    private static readonly float[] Linear = Enumerable.Range(0, 256).Select(value =>
    {
        var s = value / 255f;
        return s <= .04045f ? s / 12.92f : MathF.Pow((s + .055f) / 1.055f, 2.4f);
    }).ToArray();

    public static float? Sample(Rectangle region)
    {
        if (!CanSample(region)) return null;
        using var image = new Bitmap(region.Width, region.Height, PixelFormat.Format32bppArgb);
        using (var graphics = Graphics.FromImage(image))
            graphics.CopyFromScreen(region.Location, Point.Empty, region.Size);
        return MeasureLuminance(image);
    }

    private static bool CanSample(Rectangle region) =>
        region.Width is >= Columns and <= 8192 && region.Height is >= Rows and <= 2048 &&
        (long)region.Width * region.Height <= 2048L * 2048;

    internal static float MeasureLuminance(Bitmap image) =>
        MeasureLuminance(image, new(Point.Empty, image.Size));

    internal static float MeasureLuminance(Bitmap image, Rectangle region)
    {
        var data = image.LockBits(new(Point.Empty, image.Size), ImageLockMode.ReadOnly, image.PixelFormat);
        try { return MeasureLuminance(data, region); }
        finally { image.UnlockBits(data); }
    }

    private static unsafe float MeasureLuminance(BitmapData data, Rectangle region)
    {
        var pixels = (byte*)data.Scan0 + region.Y * data.Stride + region.X * 4;
        // Average equally sized cells; the median in each cell limits the influence of icons and glyphs.
        var total = 0f;
        Span<float> samples = stackalloc float[9];
        for (var row = 0; row < Rows; row++)
        for (var column = 0; column < Columns; column++)
        {
            for (var sampleRow = 0; sampleRow < 3; sampleRow++)
            for (var sampleColumn = 0; sampleColumn < 3; sampleColumn++)
            {
                var y = (2 * (row * 3 + sampleRow) + 1) * region.Height / (Rows * 6);
                var x = (2 * (column * 3 + sampleColumn) + 1) * region.Width / (Columns * 6);
                var offset = y * data.Stride + x * 4;
                samples[sampleRow * 3 + sampleColumn] = .2126f * Linear[pixels[offset + 2]] +
                    .7152f * Linear[pixels[offset + 1]] + .0722f * Linear[pixels[offset]];
            }
            samples.Sort();
            total += samples[4];
        }
        return total / (Columns * Rows);
    }

    public static (BackdropFrame? Frame, float? Luminance) CaptureGlass(ShellWindow panel, bool sampleTone)
    {
        var padding = (int)Math.Ceiling(24 * panel.Scale);
        var region = Rectangle.Intersect(Rectangle.Inflate(panel.Bounds, padding, padding),
            Screen.FromRectangle(panel.Bounds).Bounds);
        if (!region.Contains(panel.Bounds)) return default;
        var wire = MaterialWire.Current;
        if (region.Width < wire.MinFrameDimension || region.Width > wire.MaxFrameDimension ||
            region.Height < wire.MinFrameDimension || region.Height > wire.MaxFrameDimension) return default;
        using var image = new Bitmap(region.Width, region.Height, PixelFormat.Format32bppArgb);
        using (var graphics = Graphics.FromImage(image))
            graphics.CopyFromScreen(region.Location, Point.Empty, region.Size);
        var bitmap = image.LockBits(new(Point.Empty, region.Size), ImageLockMode.ReadOnly, image.PixelFormat);
        try
        {
            if (bitmap.Stride != region.Width * 4) return default;
            // The glass needs padding; automatic text tone must still sample only the panel.
            var inner = new Rectangle(panel.Bounds.X - region.X, panel.Bounds.Y - region.Y,
                panel.Bounds.Width, panel.Bounds.Height);
            float? luminance = sampleTone && CanSample(inner) ? MeasureLuminance(bitmap, inner) : null;
            return (BackdropFrame.FromPixels(region, bitmap.Scan0, bitmap.Stride * bitmap.Height), luminance);
        }
        finally { image.UnlockBits(bitmap); }
    }
}
