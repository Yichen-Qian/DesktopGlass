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
    private static long retryAfter;
    private static bool permanentFailure;

    public static bool Render(Bitmap canvas, Bitmap backdrop, Rectangle panel, Rectangle capture, float scale,
        float radius, Point pointer, GlassFinish finish, Appearance appearance, Rectangle? dirty = null)
    {
        if (GetRenderer() is not { } render) return false;
        var input = backdrop.LockBits(new(Point.Empty, backdrop.Size), ImageLockMode.ReadOnly, backdrop.PixelFormat);
        try
        {
            var output = canvas.LockBits(new(Point.Empty, canvas.Size), dirty.HasValue ? ImageLockMode.ReadWrite : ImageLockMode.WriteOnly, canvas.PixelFormat);
            try { return render(output.Scan0, output.Stride, new(panel), scale, radius, pointer, (int)finish,
                new(appearance), input.Scan0, input.Stride, new(capture), new(dirty ?? new Rectangle(Point.Empty, canvas.Size))) != 0; }
            finally { canvas.UnlockBits(output); }
        }
        finally { backdrop.UnlockBits(input); }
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
