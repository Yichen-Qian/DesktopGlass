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

    // Eight vertical bands, from the host's interior before the slide-in.
    // Use the very same sRGB weights as Backdrop::MeanBrightness. No image
    // crosses the relay and no screen data is retained after the transition.
    internal static ulong OpeningBands(Rectangle region)
    {
        int width = Math.Min(region.Width, 96);
        if (width < 11 || region.Height < 8) return 0;
        using var image = new Bitmap(width, region.Height, PixelFormat.Format32bppArgb);
        using (var dc = Graphics.FromImage(image))
            dc.CopyFromScreen(region.Left + (region.Width-width)/3, region.Top, 0, 0, image.Size);
        ulong packed = 0;
        for (int band = 0; band < 8; ++band)
        {
            double total = 0;
            for (int j = 0; j < 7; ++j)
            for (int i = 0; i < 11; ++i)
            {
                var c = image.GetPixel((2*i+1)*width/22, (14*band+2*j+1)*region.Height/112);
                total += .2126*c.R + .7152*c.G + .0722*c.B;
            }
            packed |= (ulong)Math.Clamp((int)Math.Round(total / 77), 1, 255) << (8*band);
        }
        return packed;
    }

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
        Span<int> offsets = stackalloc int[Columns * 3];
        for (var x = 0; x < offsets.Length; x++)
            offsets[x] = ((2 * x + 1) * region.Width / (Columns * 6)) * 4;

        var total = 0f;
        Span<float> samples = stackalloc float[9];
        for (var row = 0; row < Rows; row++)
        {
            for (var column = 0; column < Columns; column++)
            {
                for (var y = 0; y < 3; y++)
                {
                    var line = (2 * (row * 3 + y) + 1) * region.Height / (Rows * 6);
                    var start = pixels + line * data.Stride;
                    for (var x = 0; x < 3; x++)
                    {
                        var pixel = start + offsets[column * 3 + x];
                        samples[y * 3 + x] = .2126f * Linear[pixel[2]] +
                            .7152f * Linear[pixel[1]] + .0722f * Linear[pixel[0]];
                    }
                }
                total += MedianOfNine(samples);
            }
        }
        return total / (Columns * Rows);
    }

    // For three sorted triples only the largest low, middle mid and smallest high
    // can determine the fifth element. All inputs are finite RGB luminances.
    internal static float MedianOfNine(ReadOnlySpan<float> samples)
    {
        static float Min(float a, float b) => a < b ? a : b;
        static float Max(float a, float b) => a > b ? a : b;
        static float Median(float a, float b, float c) => Max(Min(a, b), Min(Max(a, b), c));
        static (float Low, float Mid, float High) Sort3(float a, float b, float c) =>
            (Min(Min(a, b), c), Median(a, b, c), Max(Max(a, b), c));

        var a = Sort3(samples[0], samples[1], samples[2]);
        var b = Sort3(samples[3], samples[4], samples[5]);
        var c = Sort3(samples[6], samples[7], samples[8]);
        return Median(Max(Max(a.Low, b.Low), c.Low), Median(a.Mid, b.Mid, c.Mid), Min(Min(a.High, b.High), c.High));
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
