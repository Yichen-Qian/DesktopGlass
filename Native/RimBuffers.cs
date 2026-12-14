using System.Drawing.Imaging;

namespace DesktopGlass;

// One entry owns one spare. The other buffer stays with the displayed frame
// until both its pointer paint and any concurrent comparison have finished.
internal sealed class RimBuffers : IDisposable
{
    private readonly object gate = new();
    private Buffer? spare;
    private bool closed;

    internal Buffer? Take(Size size)
    {
        Buffer? candidate;
        lock (gate)
        {
            if (closed) return null;
            candidate = spare;
            spare = null;
        }
        if (candidate is not null && candidate.Image.Size == size) return candidate;
        candidate?.Dispose();
        return new Buffer(size, this);
    }

    private void Return(Buffer buffer)
    {
        lock (gate)
        {
            if (!closed && spare is null)
            {
                spare = buffer;
                return;
            }
        }
        // Detached captures may finish out of order or after the window is gone.
        buffer.Dispose();
    }

    public void Dispose()
    {
        Buffer? unused;
        lock (gate)
        {
            closed = true;
            unused = spare;
            spare = null;
        }
        unused?.Dispose();
    }

    internal sealed class Buffer(Size size, RimBuffers? owner = null) : IDisposable
    {
        public Bitmap Image { get; } = new(size.Width, size.Height, PixelFormat.Format32bppRgb);
        private Graphics? graphics;

        public void Capture(Point origin)
        {
            // Other surfaces are one-shot. Keep their graphics lifetime limited to the copy.
            if (owner is null)
            {
                using var once = Graphics.FromImage(Image);
                once.CopyFromScreen(origin, Point.Empty, Image.Size, CopyPixelOperation.SourceCopy);
                return;
            }
            graphics ??= Graphics.FromImage(Image);
            graphics.CopyFromScreen(origin, Point.Empty, Image.Size, CopyPixelOperation.SourceCopy);
        }

        // Transfer exactly once on success. Failed captures are always disposed.
        public void Recycle()
        {
            if (owner is null) Dispose();
            else owner.Return(this);
        }

        public void Dispose()
        {
            graphics?.Dispose();
            Image.Dispose();
        }
    }
}
