using System.Runtime.InteropServices;
using System.Text;
using Microsoft.Win32.SafeHandles;

namespace DesktopGlass;

internal sealed class GlassFramePublisher(string packageFamily, bool inset = false)
{
    private SafeFileHandle? glassMapping;
    private IntPtr glassView;
    private string? glassMappingPath;
    private int glassSequence;
    internal int Sequence => glassSequence;

    public int Publish(ReadOnlySpan<byte> frame)
    {
        var wire = MaterialWire.Current;
        if (frame.Length < wire.FrameHeaderBytes || frame.Length > wire.MaxFrameBytes)
            return -87; // ERROR_INVALID_PARAMETER
        if (glassView == IntPtr.Zero)
        {
            if (glassMappingPath is null)
            {
                if (NativeMaterial.DeriveAppContainerSidFromAppContainerName(packageFamily, out var package) < 0) return 0;
                try
                {
                    var path = new StringBuilder(512);
                    if (!GetAppContainerNamedObjectPath(IntPtr.Zero, package, (uint)path.Capacity, path, out _))
                    {
                        return -100 - Marshal.GetLastWin32Error();
                    }
                    glassMappingPath = path + "\\" + wire.FrameMapName + NativeMaterial.Suffix + (inset ? ".Insets" : "");
                }
                finally { NativeMaterial.FreeSid(package); }
            }
            var mapping = OpenFileMapping(2, false, glassMappingPath);
            if (mapping.IsInvalid)
            {
                var error = Marshal.GetLastWin32Error();
                mapping.Dispose();
                return -1000 - error;
            }
            var view = MapViewOfFile(mapping, 2, 0, 0, UIntPtr.Zero);
            if (view == IntPtr.Zero)
            {
                var error = Marshal.GetLastWin32Error();
                mapping.Dispose();
                return -2000 - error;
            }
            glassMapping = mapping;
            glassView = view;
        }
        WriteFrame(glassView, frame, ref glassSequence);
        return frame.Length;
    }

    internal static unsafe void WriteFrame(IntPtr glassView, ReadOnlySpan<byte> frame, ref int glassSequence)
    {
        // A restarted publisher may be attaching a view that the native reader already saw.
        if (glassSequence == 0) glassSequence = Marshal.ReadInt32(glassView) & ~1;
        Marshal.WriteInt32(glassView, unchecked(++glassSequence));
        Thread.MemoryBarrier();
        Marshal.WriteInt32(glassView, 4, frame.Length);
        frame.CopyTo(new Span<byte>((void*)(glassView + MaterialWire.Current.MapHeaderBytes), frame.Length));
        Thread.MemoryBarrier();
        Marshal.WriteInt32(glassView, unchecked(++glassSequence));
    }

    public void Close()
    {
        if (glassView != IntPtr.Zero) UnmapViewOfFile(glassView);
        glassView = IntPtr.Zero;
        glassMapping?.Dispose();
        glassMapping = null;
        glassSequence = 0;
    }

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool GetAppContainerNamedObjectPath(IntPtr token, IntPtr sid, uint length,
        StringBuilder path, out uint actualLength);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern SafeFileHandle OpenFileMapping(uint access, bool inherit, string name);
    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern IntPtr MapViewOfFile(SafeFileHandle file, uint access, uint offsetHigh, uint offsetLow, UIntPtr size);
    [DllImport("kernel32.dll")]
    private static extern bool UnmapViewOfFile(IntPtr address);
}
