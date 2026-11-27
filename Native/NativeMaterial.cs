using System.Runtime.InteropServices;
using System.Security.AccessControl;
using System.Security.Cryptography;
using System.Security.Principal;
using System.Text.Json;

namespace DesktopGlass;

internal static class NativeMaterial
{
    private sealed record Protocol(int Revision, int PanelRadius);
    private sealed record Image(byte[] Bytes, byte[] Digest);
    private static readonly Protocol protocol = ReadProtocol();
    private static readonly Lazy<Image?> image = new(ReadImage);
    private static readonly object provisionLock = new();

    public static bool IsAvailable => image.Value is not null;
    public static int PanelRadius => protocol.PanelRadius;
    public static string Suffix { get; } = "." + protocol.Revision;
    public static string ComponentName { get; } = $"DesktopGlass.StartMaterial.v{protocol.Revision}.dll";

    public static string? Provision(string? packageFamily = null)
    {
        if (image.Value is not { } asset) return null;
        lock (provisionLock)
        {
            var folder = Directory.CreateDirectory(Path.Combine(AppContext.BaseDirectory, "Material", Convert.ToHexString(asset.Digest)));
            if ((folder.Attributes & FileAttributes.ReparsePoint) != 0 || (folder.Parent!.Attributes & FileAttributes.ReparsePoint) != 0)
                throw new IOException("The material directory must be local.");
            var path = Path.Combine(folder.FullName, ComponentName);
            if (!File.Exists(path))
            {
                var temporary = Path.Combine(folder.FullName, Guid.NewGuid().ToString("N") + ".tmp");
                try
                {
                    using (var target = new FileStream(temporary, FileMode.CreateNew, FileAccess.Write, FileShare.None))
                    {
                        target.Write(asset.Bytes);
                        target.Flush(flushToDisk: true);
                    }
                    try { File.Move(temporary, path); }
                    catch (IOException) when (File.Exists(path)) { }
                }
                finally { File.Delete(temporary); }
            }
            if (!HasExpectedImage(path)) throw new IOException("The bundled material failed verification.");
            if (!string.IsNullOrEmpty(packageFamily)) GrantPackage(folder, new FileInfo(path), packageFamily);
            return path;
        }
    }

    public static bool HasExpectedImage(string path)
    {
        if (image.Value is not { } asset || (File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0) return false;
        using var file = File.OpenRead(path);
        return SHA256.HashData(file).AsSpan().SequenceEqual(asset.Digest);
    }

    private static void GrantPackage(DirectoryInfo folder, FileInfo file, string family)
    {
        Marshal.ThrowExceptionForHR(DeriveAppContainerSidFromAppContainerName(family, out var package));
        try
        {
            var sid = new SecurityIdentifier(package);
            var directoryAccess = folder.GetAccessControl(AccessControlSections.Access);
            var fileAccess = file.GetAccessControl(AccessControlSections.Access);
            var rule = new FileSystemAccessRule(sid, FileSystemRights.ReadAndExecute, AccessControlType.Allow);
            directoryAccess.SetAccessRule(rule);
            fileAccess.SetAccessRule(rule);
            folder.SetAccessControl(directoryAccess);
            file.SetAccessControl(fileAccess);
        }
        finally { FreeSid(package); }
    }

    private static Protocol ReadProtocol()
    {
        using var resource = typeof(NativeMaterial).Assembly.GetManifestResourceStream("DesktopGlass.MaterialProtocol");
        return resource is not null && JsonSerializer.Deserialize<Protocol>(resource) is { Revision: > 0, PanelRadius: > 0 } version
            ? version : throw new InvalidOperationException("The material protocol metadata is missing or invalid.");
    }

    private static Image? ReadImage()
    {
        using var resource = typeof(NativeMaterial).Assembly.GetManifestResourceStream("DesktopGlass.StartMaterial");
        if (resource is null) return null;
        using var data = new MemoryStream();
        resource.CopyTo(data);
        var bytes = data.ToArray();
        return new(bytes, SHA256.HashData(bytes));
    }

    [DllImport("userenv.dll", CharSet = CharSet.Unicode)]
    internal static extern int DeriveAppContainerSidFromAppContainerName(string name, out IntPtr sid);

    [DllImport("advapi32.dll")]
    internal static extern IntPtr FreeSid(IntPtr sid);
}
