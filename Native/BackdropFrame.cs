using System.Buffers;
using System.Buffers.Binary;
using System.Runtime.InteropServices;

namespace DesktopGlass;

// A capture task owns this frame until it hands the result to its session.
// Publication reads only Bytes (not the capacity); every success or discard
// path must dispose it. The private bounded pool is not shared with callers.
internal sealed class BackdropFrame : IDisposable
{
    private const int LargestPooledFrame = 8 * 1024 * 1024;
    private static readonly ArrayPool<byte> Pool = ArrayPool<byte>.Create(LargestPooledFrame, 2);
    private readonly ArrayPool<byte>? owner;
    private readonly int length;
    private byte[]? buffer;

    private BackdropFrame(int length, ArrayPool<byte>? owner)
    {
        this.length = length;
        this.owner = owner;
        buffer = owner?.Rent(length) ?? new byte[length];
    }

    public ReadOnlySpan<byte> Bytes => WritableBytes;
    internal Span<byte> WritableBytes =>
        (buffer ?? throw new ObjectDisposedException(nameof(BackdropFrame))).AsSpan(0, length);

    internal static BackdropFrame Rent(int length) => Rent(length, Pool);

    internal static BackdropFrame Rent(int length, ArrayPool<byte> pool)
    {
        var wire = MaterialWire.Current;
        if (length < wire.FrameHeaderBytes || length > wire.MaxFrameBytes)
            throw new ArgumentOutOfRangeException(nameof(length));
        return new(length, length <= LargestPooledFrame ? pool : null);
    }

    public static BackdropFrame FromPixels(Rectangle bounds, nint pixels, int pixelBytes)
    {
        var headerSize = MaterialWire.Current.FrameHeaderBytes;
        var frame = Rent(checked(headerSize + pixelBytes));
        try
        {
            var header = frame.WritableBytes[..headerSize];
            BinaryPrimitives.WriteInt32LittleEndian(header, bounds.X);
            BinaryPrimitives.WriteInt32LittleEndian(header[4..], bounds.Y);
            BinaryPrimitives.WriteInt32LittleEndian(header[8..], bounds.Width);
            BinaryPrimitives.WriteInt32LittleEndian(header[12..], bounds.Height);
            Marshal.Copy(pixels, frame.buffer!, headerSize, pixelBytes);
            return frame;
        }
        catch
        {
            frame.Dispose();
            throw;
        }
    }

    public void Dispose()
    {
        var rented = Interlocked.Exchange(ref buffer, null);
        if (rented is not null) owner?.Return(rented);
    }
}
