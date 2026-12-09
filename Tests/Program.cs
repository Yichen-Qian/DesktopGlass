using System.Buffers;
using System.Buffers.Binary;
using System.ComponentModel;
using System.Diagnostics;
using System.Drawing.Imaging;
using System.IO.MemoryMappedFiles;
using System.Runtime.InteropServices;
using DesktopGlass;

CheckIdleTaskbarDeadline();
CheckPanelSampling();
CheckWidgetCaptureGeneration();
CheckComponentIsolation();
CheckFramePublication();
CheckBackdropFrameOwnership();
CheckTargetMap();
CheckLuminance();
CheckSharedCaptureLuminance();
Console.WriteLine("Panel observation, widget capture generation, component isolation, protocol revision, frame publication, target map and luminance: OK");

if (args.Contains("--benchmark"))
{
    MeasureBackdropBufferAllocation();
    foreach (var size in new[] { new Size(1000, 900), new Size(2048, 2048) })
    {
        using var image = MakeSample(size);
        Measure("copy", size, () => SampleWithCopy(image));
        Measure("direct", size, () => BackdropCapture.MeasureLuminance(image));
    }
}

static void CheckIdleTaskbarDeadline()
{
    var gate = new IdleTaskbarFrame();
    var still = new Point(40, 50);
    var moved = new Point(41, 50);
    Require(!gate.CanSkip(0, () => still));
    gate.Publish(still, 105, 720, 1000, 380);
    Require(gate.CanSkip(90, () => still));
    Require(!gate.CanSkip(90, () => moved));
    Require(!gate.CanSkip(105, () => throw new InvalidOperationException("Due work must not query the pointer.")));
    gate.Publish(still, 600, 800, 900, 380);
    Require(gate.CanSkip(379, () => still) && !gate.CanSkip(380, () => still));
    gate.Clear();
    Require(!gate.CanSkip(90, () => still));
    Console.WriteLine("Idle taskbar dispatch timing, cursor movement, and invalidation: OK");
}

static void CheckPanelSampling()
{
    var panel = new ShellWindow((IntPtr)1, Surface.Start, new(32, 32, 160, 120), 1, "test");
    var frameSize = MaterialWire.Current.FrameHeaderBytes;
    var failedToneFrame = BackdropFrame.Rent(frameSize);
    using var noTone = PanelObservation.Read(panel, true, _ => throw new Win32Exception(5), (_, sampleTone) =>
    {
        Require(sampleTone);
        return (failedToneFrame, null);
    });
    Require(noTone.Panel == panel && noTone.Luminance is null && noTone.Glass == failedToneFrame && noTone.CaptureFailed);
    var noFrame = PanelObservation.Read(panel, true, _ => .25f, (_, _) => throw new ExternalException("GDI test failure"));
    Require(noFrame.Panel == panel && noFrame.Luminance == .25f && noFrame.Glass is null && noFrame.CaptureFailed);
    var covered = PanelObservation.Read(panel, false, _ => throw new InvalidOperationException(), (_, _) => throw new InvalidOperationException());
    Require(covered.Panel == panel && covered.Glass is null && !covered.CaptureFailed);
    Require(PanelObservation.Read(null, false, null, null).Panel is null);
    var sharedFrame = BackdropFrame.Rent(frameSize);
    using var shared = PanelObservation.Read(panel, true, _ => throw new InvalidOperationException("Unexpected second capture"),
        (_, sampleTone) => (sharedFrame, sampleTone ? .375f : null));
    Require(shared.Luminance == .375f && shared.Glass == sharedFrame && !shared.CaptureFailed);

    var fixedToneFrame = BackdropFrame.Rent(frameSize);
    using var fixedTone = PanelObservation.Read(panel, true, null, (_, sampleTone) =>
    {
        Require(!sampleTone);
        return (fixedToneFrame, null);
    });
    Require(fixedTone.Luminance is null && fixedTone.Glass == fixedToneFrame && !fixedTone.CaptureFailed);

    var pool = new CountingFramePool();
    var abandoned = BackdropFrame.Rent(frameSize, pool);
    try
    {
        using var unexpected = PanelObservation.Read(panel, true,
            _ => throw new InvalidOperationException("Unexpected tone error"), (_, _) => (abandoned, null));
        throw new Exception("An unexpected sampling error was swallowed.");
    }
    catch (InvalidOperationException error) when (error.Message == "Unexpected tone error") { }
    Require(pool.Returns == 1);
}

static void CheckSharedCaptureLuminance()
{
    using var original = MakeSample(new Size(161, 123));
    using var padded = new Bitmap(221, 167, PixelFormat.Format32bppArgb);
    using (var graphics = Graphics.FromImage(padded)) graphics.Clear(Color.White);
    var panel = new Rectangle(17, 13, original.Width, original.Height);
    for (var y = 0; y < original.Height; y++)
    for (var x = 0; x < original.Width; x++)
        padded.SetPixel(panel.X + x, panel.Y + y, original.GetPixel(x, y));
    Require(BitConverter.SingleToInt32Bits(BackdropCapture.MeasureLuminance(original)) ==
        BitConverter.SingleToInt32Bits(BackdropCapture.MeasureLuminance(padded, panel)));
}

static void CheckBackdropFrameOwnership()
{
    var pool = new CountingFramePool();
    var length = MaterialWire.Current.FrameHeaderBytes + 64;
    var frame = BackdropFrame.Rent(length, pool);
    Require(frame.Bytes.Length == length && pool.Rents == 1 && pool.Returns == 0);
    frame.WritableBytes.Fill(0x35);
    var memory = Marshal.AllocHGlobal(MaterialWire.Current.MapHeaderBytes + length + 1);
    try
    {
        Marshal.WriteInt32(memory, 0);
        Marshal.WriteByte(memory, MaterialWire.Current.MapHeaderBytes + length, 0x77);
        var sequence = 0;
        GlassFramePublisher.WriteFrame(memory, frame.Bytes, ref sequence);
        Require(Marshal.ReadInt32(memory, 4) == length);
        Require(Marshal.ReadByte(memory, MaterialWire.Current.MapHeaderBytes + length - 1) == 0x35);
        Require(Marshal.ReadByte(memory, MaterialWire.Current.MapHeaderBytes + length) == 0x77);
    }
    finally { Marshal.FreeHGlobal(memory); }

    var finishing = new TaskCompletionSource<PanelObservation>(TaskCreationOptions.RunContinuationsAsynchronously);
    var cleanup = PanelObservation.DisposeDiscarded(finishing.Task);
    finishing.SetResult(new(null, null, frame, false));
    cleanup.GetAwaiter().GetResult();
    frame.Dispose(); // Duplicate release is harmless.
    Require(pool.Returns == 1);
    try
    {
        _ = frame.Bytes.Length;
        throw new InvalidOperationException("Disposed frame remains readable.");
    }
    catch (ObjectDisposedException) {}

    using (var completed = new PanelObservation(null, null, BackdropFrame.Rent(length, pool), false))
        Require(completed.Glass!.Bytes.Length == length);
    Require(pool.Rents == 2 && pool.Returns == 2);
    PanelObservation.DisposeDiscarded(Task.FromCanceled<PanelObservation>(new CancellationToken(true)))
        .GetAwaiter().GetResult();
    Require(pool.Returns == 2);

    var src = Marshal.AllocHGlobal(4);
    try
    {
        Marshal.WriteInt32(src, 0x40302010);
        using var encoded = BackdropFrame.FromPixels(new Rectangle(-28, 7, 1, 1), src, 4);
        var bytes = encoded.Bytes;
        Require(BinaryPrimitives.ReadInt32LittleEndian(bytes) == -28);
        Require(BinaryPrimitives.ReadInt32LittleEndian(bytes[4..]) == 7);
        Require(BinaryPrimitives.ReadInt32LittleEndian(bytes[8..]) == 1);
        Require(BinaryPrimitives.ReadInt32LittleEndian(bytes[12..]) == 1);
        Require(bytes[MaterialWire.Current.FrameHeaderBytes..].SequenceEqual(new byte[] { 0x10, 0x20, 0x30, 0x40 }));
    }
    finally { Marshal.FreeHGlobal(src); }
    Console.WriteLine("Backdrop frame: exact wire bytes, bounded copy, consumed/discarded lease ownership: OK");
}

static void MeasureBackdropBufferAllocation()
{
    const int count = 80, frameBytes = 1_048_576;
    static void NewBuffer()
    {
        var bytes = new byte[frameBytes];
        bytes[^1] = 1;
        GC.KeepAlive(bytes);
    }
    static void RentBuffer()
    {
        using var frame = BackdropFrame.Rent(frameBytes);
        frame.WritableBytes[^1] = 1;
    }
    NewBuffer();
    RentBuffer();
    var start = GC.GetAllocatedBytesForCurrentThread();
    for (var i = 0; i < count; i++) NewBuffer();
    var allocated = GC.GetAllocatedBytesForCurrentThread() - start;
    start = GC.GetAllocatedBytesForCurrentThread();
    for (var i = 0; i < count; i++) RentBuffer();
    var pooled = GC.GetAllocatedBytesForCurrentThread() - start;
    Console.WriteLine($"Backdrop buffer only ({count} x {frameBytes} bytes): new={allocated} B, pooled={pooled} B managed allocation (warm)");
}

static void CheckWidgetCaptureGeneration()
{
    Require(WidgetEffect.IsCurrentOpening(7, 7, hasHost: true));
    Require(!WidgetEffect.IsCurrentOpening(6, 7, hasHost: true));
    Require(!WidgetEffect.IsCurrentOpening(7, 7, hasHost: false));
}

static void CheckComponentIsolation()
{
    const string currentName = "DesktopGlass.StartMaterial.v83.dll";
    const string currentPath = @"C:\DesktopGlass\Material\DesktopGlass.StartMaterial.v83.dll";
    // Start can connect to a running validated host even before a menu HWND is visible.
    var fallbackCalls = 0;
    uint RunningHost() { fallbackCalls++; return 42; }
    Require(ShellHostConnection.ResolveHostPid(ShellArea.Start, 0, RunningHost) == 42 && fallbackCalls == 1);
    Require(ShellHostConnection.ResolveHostPid(ShellArea.Start, 77, RunningHost) == 77 && fallbackCalls == 1);
    Require(ShellHostConnection.ResolveHostPid(ShellArea.Start, 0, () => 0) == 0);
    Require(ShellHostConnection.ResolveHostPid(ShellArea.Search, 0, RunningHost) == 42 && fallbackCalls == 2);
    Require(ShellHostConnection.ResolveHostPid(ShellArea.Taskbar, 0, RunningHost) == 0 && fallbackCalls == 2);
    Require(ShellHostConnection.ResolveHostPid(ShellArea.Flyouts, 0, RunningHost) == 42 && fallbackCalls == 3);
    Require(ShellHostConnection.ShouldAttempt(42, 0, 10, 1000, false, false));
    Require(!ShellHostConnection.ShouldAttempt(42, 42, 10, 1000, false, false));
    Require(ShellHostConnection.ShouldAttempt(42, 42, 10, 1000, true, false));
    Require(!ShellHostConnection.ShouldAttempt(42, 42, 20, 1000, true, true));
    Require(ShellHostConnection.ShouldAttempt(91, 42, 20, 1000, false, true));
    Require(!ShellHostConnection.ShouldAttempt(0, 42, 20, 1000, true, false));
    Require(ShellHostConnection.IsVersionedComponentName(currentName));
    Require(ShellHostConnection.IsVersionedComponentName("DesktopGlass.StartMaterial.v77.dll"));
    Require(!ShellHostConnection.IsVersionedComponentName("DesktopGlass.StartMaterial.dll"));
    Require(ShellHostConnection.IsExpectedComponent(currentName, currentPath, currentName, currentPath));
    Require(!ShellHostConnection.IsExpectedComponent("DesktopGlass.StartMaterial.v77.dll", currentPath, currentName, currentPath));
    Require(!ShellHostConnection.IsExpectedComponent(currentName, @"C:\Old\DesktopGlass.StartMaterial.v83.dll", currentName, currentPath));
}

static void CheckFramePublication()
{
    Require(MaterialWire.Current.ProtocolRevision == 72);
    var contract = MaterialWire.Current;
    var frame = new byte[contract.FrameHeaderBytes + 4 * 32 * 32];
    BinaryPrimitives.WriteInt32LittleEndian(frame.AsSpan(0), -30);
    BinaryPrimitives.WriteInt32LittleEndian(frame.AsSpan(8), 32);
    BinaryPrimitives.WriteInt32LittleEndian(frame.AsSpan(12), 32);
    frame[^1] = 0xAF;
    var memory = Marshal.AllocHGlobal(contract.MapHeaderBytes + frame.Length);
    try
    {
        Marshal.WriteInt32(memory, 100);
        var sequence = 0;
        GlassFramePublisher.WriteFrame(memory, frame, ref sequence);
        Require(Marshal.ReadInt32(memory) == 102 && Marshal.ReadInt32(memory, 4) == frame.Length);
        Require(Marshal.ReadInt32(memory, contract.MapHeaderBytes) == -30);
        Marshal.WriteInt32(memory, 103); // Simulate a discarded in-progress publication.
        sequence = 0;
        GlassFramePublisher.WriteFrame(memory, frame, ref sequence);
        Require(Marshal.ReadInt32(memory) == 104);
        var actual = new byte[frame.Length];
        Marshal.Copy(memory + contract.MapHeaderBytes, actual, 0, actual.Length);
        Require(actual.SequenceEqual(frame));
    }
    finally { Marshal.FreeHGlobal(memory); }
}

static void CheckTargetMap()
{
    using var map = MemoryMappedFile.CreateNew(null, 40);
    using var view = map.CreateViewAccessor(0, 40);
    view.Write(0, 2);
    view.Write(4, 1);
    int[] rects = [20, 30, 520, 80, 40, 35, 90, 70];
    view.WriteArray(8, rects, 0, rects.Length);
    var (bounds, controls) = NativeTargetMap.Read(view);
    Require(bounds == Rectangle.FromLTRB(20, 30, 520, 80) &&
        controls.Single().Bounds == Rectangle.FromLTRB(40, 35, 90, 70));
    view.Write(0, 3);
    Require(NativeTargetMap.Read(view).Controls.Length == 0);
    view.Write(0, 4);
    view.Write(4, 2);
    Require(NativeTargetMap.Read(view).Controls.Length == 0);
}

static void CheckLuminance()
{
    using var image = MakeSample(new(319, 247));
    Require(BitConverter.SingleToInt32Bits(SampleWithCopy(image)) ==
        BitConverter.SingleToInt32Bits(BackdropCapture.MeasureLuminance(image)));
}

static Bitmap MakeSample(Size size)
{
    var image = new Bitmap(size.Width, size.Height, PixelFormat.Format32bppArgb);
    using var paint = Graphics.FromImage(image);
    paint.Clear(Color.DimGray);
    paint.FillEllipse(Brushes.Orange, 17, 22, 4 * size.Width / 5, 3 * size.Height / 4);
    paint.FillRectangle(Brushes.Navy, size.Width / 3, 0, size.Width / 6, size.Height);
    return image;
}

static float SampleWithCopy(Bitmap image)
{
    const int Columns = 32, Rows = 36;
    var data = image.LockBits(new(Point.Empty, image.Size), ImageLockMode.ReadOnly, image.PixelFormat);
    var pixels = new byte[data.Stride * data.Height];
    try { Marshal.Copy(data.Scan0, pixels, 0, pixels.Length); }
    finally { image.UnlockBits(data); }

    var width = data.Width;
    var height = data.Height;
    var linear = BaselineTransfer.Linear;
    var total = 0f;
    Span<float> samples = stackalloc float[9];
    for (var row = 0; row < Rows; row++)
    for (var column = 0; column < Columns; column++)
    {
        for (var sampleRow = 0; sampleRow < 3; sampleRow++)
        for (var sampleColumn = 0; sampleColumn < 3; sampleColumn++)
        {
            var y = (2 * (row * 3 + sampleRow) + 1) * height / (Rows * 6);
            var x = (2 * (column * 3 + sampleColumn) + 1) * width / (Columns * 6);
            var offset = y * data.Stride + x * 4;
            samples[sampleRow * 3 + sampleColumn] = .2126f * linear[pixels[offset + 2]] +
                .7152f * linear[pixels[offset + 1]] + .0722f * linear[pixels[offset]];
        }
        samples.Sort();
        total += samples[4];
    }
    return total / (Columns * Rows);
}

static void Measure(string name, Size size, Func<float> sample)
{
    for (var i = 0; i < 15; i++) sample();
    const int count = 30;
    var durations = new double[count];
    var expected = sample();
    var before = GC.GetAllocatedBytesForCurrentThread();
    for (var i = 0; i < count; i++)
    {
        var start = Stopwatch.GetTimestamp();
        Require(sample() == expected);
        durations[i] = Stopwatch.GetElapsedTime(start).TotalMilliseconds;
    }
    var allocated = GC.GetAllocatedBytesForCurrentThread() - before;
    Array.Sort(durations);
    Console.WriteLine(FormattableString.Invariant(
        $"{name} {size.Width}x{size.Height}: median {durations[count / 2]:F3} ms, {allocated / count} managed B/sample"));
}

static void Require(bool condition)
{
    if (!condition) throw new InvalidOperationException("DesktopGlass regression check failed.");
}

internal static class BaselineTransfer
{
    public static readonly float[] Linear = Enumerable.Range(0, 256).Select(value =>
    {
        var s = value / 255f;
        return s <= .04045f ? s / 12.92f : MathF.Pow((s + .055f) / 1.055f, 2.4f);
    }).ToArray();
}


sealed class CountingFramePool : ArrayPool<byte>
{
    public int Rents { get; private set; }
    public int Returns { get; private set; }

    public override byte[] Rent(int minimumLength)
    {
        Rents++;
        return new byte[minimumLength + 17];
    }

    public override void Return(byte[] array, bool clearArray = false) => Returns++;
}
