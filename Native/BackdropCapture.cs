using System.Drawing.Imaging;
using System.Runtime.InteropServices;
using System.Buffers.Binary;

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
        if (region.Width is < Columns or > 8192 || region.Height is < Rows or > 2048 ||
            (long)region.Width * region.Height > 2048L * 2048) return null;
        try
        {
            using var image = new Bitmap(region.Width, region.Height, PixelFormat.Format32bppArgb);
            using (var graphics = Graphics.FromImage(image))
                graphics.CopyFromScreen(region.Location, Point.Empty, region.Size);
            var data = image.LockBits(new(Point.Empty, region.Size), ImageLockMode.ReadOnly, image.PixelFormat);
            var pixels = new byte[data.Stride * data.Height];
            try { Marshal.Copy(data.Scan0, pixels, 0, pixels.Length); }
            finally { image.UnlockBits(data); }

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
        catch (ExternalException)
        {
            return null;
        }
    }

    public static byte[]? CaptureGlass(ShellWindow panel)
    {
        var padding = (int)Math.Ceiling(24 * panel.Scale);
        var region = Rectangle.Inflate(panel.Bounds, padding, padding);
        if (region.Width is < 32 or > 2200 || region.Height is < 32 or > 2200) return null;
        try
        {
            using var image = new Bitmap(region.Width, region.Height, PixelFormat.Format32bppArgb);
            using (var graphics = Graphics.FromImage(image))
                graphics.CopyFromScreen(region.Location, Point.Empty, region.Size);
            var bitmap = image.LockBits(new(Point.Empty, region.Size), ImageLockMode.ReadOnly, image.PixelFormat);
            try
            {
                if (bitmap.Stride != region.Width * 4) return null;
                var result = new byte[16 + bitmap.Stride * bitmap.Height];
                BinaryPrimitives.WriteInt32LittleEndian(result.AsSpan(0), region.X);
                BinaryPrimitives.WriteInt32LittleEndian(result.AsSpan(4), region.Y);
                BinaryPrimitives.WriteInt32LittleEndian(result.AsSpan(8), region.Width);
                BinaryPrimitives.WriteInt32LittleEndian(result.AsSpan(12), region.Height);
                Marshal.Copy(bitmap.Scan0, result, 16, result.Length - 16);
                return result;
            }
            finally { image.UnlockBits(bitmap); }
        }
        catch (ExternalException) { return null; }
    }
}

internal sealed class SurfaceToneTracker
{
    private const float InitialThreshold = .19f, DarkThreshold = .22f, LightThreshold = .17f;
    private const int HoldMilliseconds = 120, MaximumSampleGap = 500;
    private TextTone tone;
    private long firstCrossing, lastCrossing;
    private int samples;

    public TextTone Observe(float? luminance, long now)
    {
        if (luminance is not float value)
        {
            samples = 0;
            return tone;
        }
        if (tone == TextTone.Auto) tone = value >= InitialThreshold ? TextTone.Dark : TextTone.Light;
        var towardOtherTone = tone == TextTone.Light ? value >= DarkThreshold : value <= LightThreshold;
        if (!towardOtherTone) samples = 0;
        else
        {
            if (samples == 0 || now - lastCrossing > MaximumSampleGap)
            {
                firstCrossing = now;
                samples = 0;
            }
            lastCrossing = now;
            if (++samples >= 2 && now - firstCrossing >= HoldMilliseconds)
            {
                tone = tone == TextTone.Light ? TextTone.Dark : TextTone.Light;
                samples = 0;
            }
        }
        return tone;
    }
}
