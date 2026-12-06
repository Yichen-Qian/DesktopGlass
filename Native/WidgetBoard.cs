using System.Buffers;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;

namespace DesktopGlass;

internal static class WidgetBoard
{
    public const string Host = "Widgets";
    internal sealed record Frame(ShellWindow Plate, Bitmap Content) : IDisposable
    {
        public void Dispose() => Content.Dispose();
    }

    [DllImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool PrintWindow(IntPtr window, IntPtr dc, uint flags);

    public static Frame? Capture(ShellWindow host, bool useLightText)
    {
        var hostWidth = host.Bounds.Width;
        var height = host.Bounds.Height;
        if (hostWidth is < 500 or > 9000 || height is < 450 or > 6000 || (long)hostWidth * height > 26_000_000)
            return null;

        try
        {
            // Capture the leading board and its gutter first; a wider or right-docked board needs the full window.
            var cropWidth = Math.Min(hostWidth, (int)Math.Ceiling(1000 * host.Scale));
            var frame = CaptureRegion(host, cropWidth, useLightText, out var foundLeadingEdge);
            return frame ?? (cropWidth < hostWidth && !foundLeadingEdge
                ? CaptureRegion(host, hostWidth, useLightText, out _) : null);
        }
        catch (ExternalException) { return null; }
    }

    private static Frame? CaptureRegion(ShellWindow host, int width, bool useLightText, out bool foundLeadingEdge)
    {
        foundLeadingEdge = false;
        var hostWidth = host.Bounds.Width;
        var height = host.Bounds.Height;
        using var bitmap = new Bitmap(width, height, PixelFormat.Format32bppRgb);
        using (var graphics = Graphics.FromImage(bitmap))
        {
            var dc = graphics.GetHdc();
            try { if (!PrintWindow(host.Handle, dc, 2)) return null; }
            finally { graphics.ReleaseHdc(dc); }
        }

        var data = bitmap.LockBits(new(Point.Empty, bitmap.Size), ImageLockMode.ReadOnly, bitmap.PixelFormat);
        try
        {
            var left = width;
            var right = 0;
            var row = new int[width];
            var tolerance = (int)Math.Ceiling(5 * host.Scale);
            foreach (var y in new[] { height * 3 / 5, height * 4 / 5, height * 9 / 10 })
            {
                Marshal.Copy(data.Scan0 + data.Stride * y, row, 0, width);
                var start = Array.FindIndex(row, IsPanelPixel);
                var end = Array.FindLastIndex(row, IsPanelPixel) + 1;
                if (start < 0 || end <= start || end - start > hostWidth * .9 ||
                    Math.Min(start, hostWidth - end) > hostWidth / 25 ||
                    (width < hostWidth && end >= width - 2) ||
                    (right > 0 && (Math.Abs(start - left) > tolerance || Math.Abs(end - right) > tolerance)))
                    return null;
                left = start;
                right = end;
            }

            // Wait for a substantial live frame when the board is still sliding across the display edge.
            foundLeadingEdge = left <= hostWidth / 25;
            var clipped = left < 4 || hostWidth - right < 4;
            if (right - left < (clipped ? 480 : 220) * host.Scale) return null;

            var top = height;
            var bottom = 0;
            foreach (var x in new[] { left + (right - left) / 3, left + (right - left) * 2 / 3 })
            {
                var first = 0;
                while (first < height && !IsPanelPixel(Marshal.ReadInt32(data.Scan0, first * data.Stride + 4 * x))) first++;
                var last = height;
                while (last > first && !IsPanelPixel(Marshal.ReadInt32(data.Scan0, (last - 1) * data.Stride + 4 * x))) last--;
                if (first < 4 || first > height / 8 || last < height * .82 ||
                    (bottom > 0 && (Math.Abs(first - top) > tolerance || Math.Abs(last - bottom) > tolerance))) return null;
                top = first;
                bottom = last;
            }

            var plate = Rectangle.FromLTRB(left, top, right, bottom);
            var foreground = SeparateContent(data, plate, host.Scale, useLightText);
            if (foreground is null) return null;
            plate.Offset(host.Bounds.Location);
            return new(host with { Bounds = plate }, foreground);
        }
        finally { bitmap.UnlockBits(data); }
    }

    // PrintWindow renders the board onto black, without the desktop behind it.
    private static bool IsPanelPixel(int pixel) => (pixel & 0x00ffffff) != 0;

    private static Bitmap? SeparateContent(BitmapData source, Rectangle plate, float scale, bool useLightText)
    {
        var width = plate.Width;
        var height = plate.Height;
        var length = checked(width * height);
        var matte = Marshal.ReadInt32(source.Scan0, (plate.Top + height * 4 / 5) * source.Stride + (plate.Left + width / 2) * 4);
        matte &= 0x00ffffff;
        var blue = matte & 255;
        var green = (matte >> 8) & 255;
        var red = (matte >> 16) & 255;
        // The new board theme uses a warm matte. Use the actual RGB values and let the
        // connected edge area below validate that this is the board rather than a card.
        if (green < 12) return null;

        var pixels = ArrayPool<int>.Shared.Rent(length);
        var queue = ArrayPool<int>.Shared.Rent(length);
        try
        {
            for (var y = 0; y < height; y++)
                Marshal.Copy(source.Scan0 + (plate.Top + y) * source.Stride + 4 * plate.Left, pixels, y * width, width);
            for (var i = 0; i < length; i++) pixels[i] &= 0x00ffffff;
            var head = 0;
            var tail = 0;
            const int backdropPixel = 1 << 24;
            bool NearMatte(int color) => Math.Abs((color & 255) - blue) <= 2 &&
                Math.Abs(((color >> 8) & 255) - green) <= 2 && Math.Abs(((color >> 16) & 255) - red) <= 2;
            // Include soft shadows connected to the matte, while keeping the actual card pixels opaque.
            void MarkBackdrop(int index)
            {
                var pixel = pixels[index];
                if ((pixel & backdropPixel) != 0) return;
                var shade = green - ((pixel >> 8) & 255);
                if (shade is < -2 or > 68 || Math.Abs((pixel & 255) - blue + shade) > 3 ||
                    Math.Abs(((pixel >> 16) & 255) - red + shade) > 3) return;
                pixels[index] |= backdropPixel;
                queue[tail++] = index;
            }

            var edge = Math.Clamp((int)Math.Round(6 * scale), 1, width - 2);
            for (var y = edge; y < height - edge; y++)
            {
                MarkBackdrop(y * width + edge);
                MarkBackdrop(y * width + width - 1 - edge);
            }
            while (head < tail)
            {
                var pixel = queue[head++];
                var x = pixel % width;
                if (x > 0) MarkBackdrop(pixel - 1);
                if (x < width - 1) MarkBackdrop(pixel + 1);
                if (pixel >= width) MarkBackdrop(pixel - width);
                if (pixel < length - width) MarkBackdrop(pixel + width);
            }
            if (tail < length / 4) return null;

            var titleHeight = Math.Min(height, (int)Math.Round(66 * scale));
            var titleEnd = titleHeight * width;
            var corner = (int)Math.Ceiling(10 * scale);
            var nativeDarkText = green > 88;
            var ink = useLightText ? (Red: 250, Green: 251, Blue: 253) : (Red: 18, Green: 24, Blue: 34);
            for (var index = 0; index < length; index++)
            {
                var pixel = pixels[index] & 0x00ffffff;
                if ((pixels[index] & backdropPixel) != 0 && index >= titleEnd)
                {
                    var shade = green - ((pixel >> 8) & 255);
                    pixels[index] = shade <= 2 ? 0 : Math.Min(220, shade * 255 / green) << 24;
                    continue;
                }
                if (index < titleEnd && NearMatte(pixel) || IsEmptyCorner(index, pixel))
                {
                    pixels[index] = 0;
                    continue;
                }
                if (index < titleEnd)
                {
                    var r = (pixel >> 16) & 255;
                    var g = (pixel >> 8) & 255;
                    var b = pixel & 255;
                    var monochrome = Math.Max(r, Math.Max(g, b)) - Math.Min(r, Math.Min(g, b)) <= 24;
                    var difference = nativeDarkText ? green - g : g - green;
                    if (monochrome && difference > 2)
                    {
                        var alpha = Math.Min(255, difference * 255 / Math.Max(1, nativeDarkText ? green - 28 : 240 - green));
                        pixels[index] = (alpha << 24) | (ink.Red * alpha / 255 << 16) |
                            (ink.Green * alpha / 255 << 8) | ink.Blue * alpha / 255;
                        continue;
                    }
                }
                pixels[index] = pixel | unchecked((int)0xff000000);
            }

            var image = new Bitmap(width, height, PixelFormat.Format32bppPArgb);
            var destination = image.LockBits(new(Point.Empty, image.Size), ImageLockMode.WriteOnly, image.PixelFormat);
            try
            {
                for (var y = 0; y < height; y++) Marshal.Copy(pixels, y * width, destination.Scan0 + y * destination.Stride, width);
            }
            finally { image.UnlockBits(destination); }
            return image;

            bool IsEmptyCorner(int index, int pixel)
            {
                if (pixel != 0) return false;
                var row = index / width;
                var column = index - row * width;
                return (row < corner || row >= height - corner) && (column < corner || column >= width - corner);
            }
        }
        finally
        {
            ArrayPool<int>.Shared.Return(queue);
            ArrayPool<int>.Shared.Return(pixels);
        }
    }
}
