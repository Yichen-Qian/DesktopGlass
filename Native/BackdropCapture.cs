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
        using var image = new Bitmap(region.Width, region.Height, PixelFormat.Format32bppArgb);
        using (var graphics = Graphics.FromImage(image))
            graphics.CopyFromScreen(region.Location, Point.Empty, region.Size);
        return MeasureLuminance(image);
    }

    internal static unsafe float MeasureLuminance(Bitmap image)
    {
        var data = image.LockBits(new(Point.Empty, image.Size), ImageLockMode.ReadOnly, image.PixelFormat);
        try { return MeasureLuminance(data, (byte*)data.Scan0); }
        finally { image.UnlockBits(data); }
    }

    private static unsafe float MeasureLuminance(BitmapData data, byte* pixels)
    {
        // Average equally sized cells; the median in each cell limits the influence of icons and glyphs.
        var total = 0f;
        Span<float> samples = stackalloc float[9];
        for (var row = 0; row < Rows; row++)
        for (var column = 0; column < Columns; column++)
        {
            for (var sampleRow = 0; sampleRow < 3; sampleRow++)
            for (var sampleColumn = 0; sampleColumn < 3; sampleColumn++)
            {
                var y = (2 * (row * 3 + sampleRow) + 1) * data.Height / (Rows * 6);
                var x = (2 * (column * 3 + sampleColumn) + 1) * data.Width / (Columns * 6);
                var offset = y * data.Stride + x * 4;
                samples[sampleRow * 3 + sampleColumn] = .2126f * Linear[pixels[offset + 2]] +
                    .7152f * Linear[pixels[offset + 1]] + .0722f * Linear[pixels[offset]];
            }
            samples.Sort();
            total += samples[4];
    }
    return total / (Columns * Rows);
    }

    public static byte[]? CaptureGlass(ShellWindow panel)
    {
        var padding = (int)Math.Ceiling(24 * panel.Scale);
        var region = Rectangle.Intersect(Rectangle.Inflate(panel.Bounds, padding, padding),
            Screen.FromRectangle(panel.Bounds).Bounds);
        if (!region.Contains(panel.Bounds)) return null;
        var wire = MaterialWire.Current;
        if (region.Width < wire.MinFrameDimension || region.Width > wire.MaxFrameDimension ||
            region.Height < wire.MinFrameDimension || region.Height > wire.MaxFrameDimension) return null;
        using var image = new Bitmap(region.Width, region.Height, PixelFormat.Format32bppArgb);
        using (var graphics = Graphics.FromImage(image))
            graphics.CopyFromScreen(region.Location, Point.Empty, region.Size);
        var bitmap = image.LockBits(new(Point.Empty, region.Size), ImageLockMode.ReadOnly, image.PixelFormat);
        try
        {
            if (bitmap.Stride != region.Width * 4) return null;
            var result = new byte[wire.FrameHeaderBytes + bitmap.Stride * bitmap.Height];
            BinaryPrimitives.WriteInt32LittleEndian(result.AsSpan(0), region.X);
            BinaryPrimitives.WriteInt32LittleEndian(result.AsSpan(4), region.Y);
            BinaryPrimitives.WriteInt32LittleEndian(result.AsSpan(8), region.Width);
            BinaryPrimitives.WriteInt32LittleEndian(result.AsSpan(12), region.Height);
            Marshal.Copy(bitmap.Scan0, result, wire.FrameHeaderBytes, result.Length - wire.FrameHeaderBytes);
            return result;
        }
        finally { image.UnlockBits(bitmap); }
    }
}
