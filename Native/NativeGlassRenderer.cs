using System.Diagnostics;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;

namespace DesktopGlass;

internal static class NativeGlassRenderer
{
    [StructLayout(LayoutKind.Sequential)]
    private readonly struct Bounds(Rectangle box)
    {
        private readonly int left = box.Left, top = box.Top, right = box.Right, bottom = box.Bottom;
    }

    [StructLayout(LayoutKind.Sequential)]
    private readonly struct Optics(Appearance appearance)
    {
        private readonly float opacity = 1 - appearance.Transparency / 100f;
        private readonly float refraction = appearance.Refraction / 100f;
        private readonly float blur = appearance.Blur;
        private readonly uint tint = unchecked((uint)(appearance.Tint ?? 0));
        private readonly uint bodyTint = 0;
    }

    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    private delegate int RenderFrame(IntPtr output, int outputStride, in Bounds panel, float scale, float radius,
        in Point pointer, int finish, in Optics settings, IntPtr source, int sourceStride, in Bounds input, in Bounds dirty);

    private static readonly object LoadGate = new();
    private static RenderFrame? renderer;
    private static readonly bool GpuDisabled = Environment.GetEnvironmentVariable("DESKTOPGLASS_DISABLE_GPU") == "1";
    private static readonly Lazy<RenderFrame?> GpuRenderer = new(LoadGpuRenderer);
    private static int loggedBackends;
    private static long retryAfter;
    private static bool permanentFailure;

    public static bool Render(Bitmap canvas, Bitmap backdrop, Rectangle panel, Rectangle capture, float scale,
        float radius, Point pointer, GlassFinish finish, Appearance appearance, Rectangle? dirty = null, bool preferGpu = false)
    {
        if (GetRenderer() is not { } render) return false;
        var input = backdrop.LockBits(new(Point.Empty, backdrop.Size), ImageLockMode.ReadOnly, backdrop.PixelFormat);
        try
        {
            var output = canvas.LockBits(new(Point.Empty, canvas.Size), dirty.HasValue ? ImageLockMode.ReadWrite : ImageLockMode.WriteOnly, canvas.PixelFormat);
            try
            {
                var panelBounds = new Bounds(panel);
                var captureBounds = new Bounds(capture);
                var clip = new Bounds(dirty ?? new Rectangle(Point.Empty, canvas.Size));
                var optics = new Optics(appearance);
                if (preferGpu)
                {
                    var gpuClip = new Bounds(new Rectangle(Point.Empty, canvas.Size));
                    var backend = !GpuDisabled && GpuRenderer.Value is { } gpu
                        ? gpu(output.Scan0, output.Stride, panelBounds, scale, radius, pointer, (int)finish,
                            optics, input.Scan0, input.Stride, captureBounds, gpuClip)
                        : 0;
                    RecordBackend(backend);
                    if (backend != 0) return true;
                }
                return render(output.Scan0, output.Stride, panelBounds, scale, radius, pointer, (int)finish,
                    optics, input.Scan0, input.Stride, captureBounds, clip) != 0;
            }
            finally { canvas.UnlockBits(output); }
        }
        finally { backdrop.UnlockBits(input); }
    }

    private static RenderFrame? LoadGpuRenderer()
    {
        var library = IntPtr.Zero;
        try
        {
            if (!NativeLibrary.TryLoad(Path.Combine(AppContext.BaseDirectory, "DesktopGlass.GpuTaskbar.dll"), out library) ||
                !NativeLibrary.TryGetExport(library, "RenderTaskbarGpu", out var entry)) return null;
            var gpu = Marshal.GetDelegateForFunctionPointer<RenderFrame>(entry);
            library = IntPtr.Zero;
            return gpu;
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or BadImageFormatException or DllNotFoundException)
        {
            Trace.TraceWarning($"DesktopGlass GPU taskbar: {error.Message}");
            return null;
        }
        finally { if (library != IntPtr.Zero) NativeLibrary.Free(library); }
    }

    private static void RecordBackend(int backend)
    {
        var bit = backend switch { 1 => 2, 2 => 4, _ => 1 };
        if ((Interlocked.Or(ref loggedBackends, bit) & bit) != 0) return;
        var target = Environment.GetEnvironmentVariable("DESKTOPGLASS_GPU_LOG");
        if (string.IsNullOrWhiteSpace(target)) return;
        var kind = backend switch { 1 => "GPU_DISCRETE", 2 => "GPU_INTEGRATED", _ => GpuDisabled ? "CPU_FORCED" : "CPU_FALLBACK" };
        try { File.AppendAllText(target, $"{DateTime.Now:O} {kind}{Environment.NewLine}"); }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or ArgumentException)
        {
            Trace.TraceWarning($"DesktopGlass GPU backend log: {error.Message}");
        }
    }

    private static RenderFrame? GetRenderer()
    {
        if (Volatile.Read(ref renderer) is { } ready) return ready;
        lock (LoadGate)
        {
            if (renderer is not null || permanentFailure || Environment.TickCount64 < retryAfter) return renderer;
            var library = IntPtr.Zero;
            try
            {
                if (NativeMaterial.Provision() is not { } path)
                {
                    permanentFailure = true;
                    Trace.TraceWarning("DesktopGlass native renderer: no embedded material.");
                    return null;
                }
                library = NativeLibrary.Load(path);
                var loaded = Marshal.GetDelegateForFunctionPointer<RenderFrame>(
                    NativeLibrary.GetExport(library, "RenderDesktopGlass"));
                Volatile.Write(ref renderer, loaded);
                library = IntPtr.Zero; // The delegate needs its library for the process lifetime.
                return loaded;
            }
            catch (Exception error) when (error is IOException or UnauthorizedAccessException or DllNotFoundException or
                EntryPointNotFoundException or BadImageFormatException)
            {
                permanentFailure = error is EntryPointNotFoundException or BadImageFormatException;
                retryAfter = Environment.TickCount64 + 5000;
                Trace.TraceWarning($"DesktopGlass native renderer: {error.Message}");
                return null;
            }
            finally { if (library != IntPtr.Zero) NativeLibrary.Free(library); }
        }
    }
}
