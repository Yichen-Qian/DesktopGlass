using System.Drawing.Imaging;
using System.Runtime.InteropServices;
using System.Security.Cryptography;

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
        in Point pointer, int finish, in Optics settings, IntPtr source, int sourceStride, in Bounds input);

    private static readonly Lazy<RenderFrame?> renderer = new(Load);

    public static bool Render(Bitmap canvas, Bitmap backdrop, Rectangle panel, Rectangle capture, float scale,
        float radius, Point pointer, GlassFinish finish, Appearance appearance)
    {
        if (renderer.Value is not { } render) return false;
        var input = backdrop.LockBits(new(Point.Empty, backdrop.Size), ImageLockMode.ReadOnly, backdrop.PixelFormat);
        try
        {
            var output = canvas.LockBits(new(Point.Empty, canvas.Size), ImageLockMode.WriteOnly, canvas.PixelFormat);
            try { return render(output.Scan0, output.Stride, new(panel), scale, radius, pointer, (int)finish,
                new(appearance), input.Scan0, input.Stride, new(capture)) != 0; }
            finally { canvas.UnlockBits(output); }
        }
        finally { backdrop.UnlockBits(input); }
    }

    private static RenderFrame? Load()
    {
        using var resource = typeof(NativeGlassRenderer).Assembly.GetManifestResourceStream("DesktopGlass.StartMaterial");
        if (resource is null) return null;
        try
        {
            using var image = new MemoryStream();
            resource.CopyTo(image);
            var bytes = image.ToArray();
            var digest = SHA256.HashData(bytes);
            var root = Directory.CreateDirectory(Path.Combine(AppContext.BaseDirectory, "GlassRenderer", Convert.ToHexString(digest)));
            if ((root.Attributes & FileAttributes.ReparsePoint) != 0 ||
                (root.Parent!.Attributes & FileAttributes.ReparsePoint) != 0) return null;
            var path = Path.Combine(root.FullName, "DesktopGlass.Optics.dll");
            if (!File.Exists(path))
            {
                var temporary = Path.Combine(root.FullName, Guid.NewGuid().ToString("N") + ".tmp");
                try { File.WriteAllBytes(temporary, bytes); File.Move(temporary, path); }
                finally { File.Delete(temporary); }
            }
            if ((File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0 ||
                !SHA256.HashData(File.ReadAllBytes(path)).AsSpan().SequenceEqual(digest)) return null;
            var library = NativeLibrary.Load(path);
            return Marshal.GetDelegateForFunctionPointer<RenderFrame>(NativeLibrary.GetExport(library, "RenderDesktopGlass"));
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or DllNotFoundException or
            EntryPointNotFoundException or BadImageFormatException) { return null; }
    }
}
