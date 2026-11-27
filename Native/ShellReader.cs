using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Windows.Automation;

namespace DesktopGlass;

internal sealed record ShellWindow(IntPtr Handle, Surface Surface, Rectangle Bounds, float Scale, string Host);
internal sealed record ShellControl(Rectangle Bounds, string Class);

internal static class ShellReader
{
    private const int Cloaked = 14;
    private const int FrameBounds = 9;
    private const string StartHost = "StartMenuExperienceHost";
    private const string SearchHost = "SearchHost";

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string? windowClass, string? title);
    [DllImport("user32.dll")]
    private static extern uint GetWindowThreadProcessId(IntPtr handle, out uint pid);
    [DllImport("user32.dll")]
    private static extern bool IsWindowVisible(IntPtr handle);
    [DllImport("user32.dll")]
    private static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")]
    private static extern IntPtr WindowFromPoint(Point point);
    [DllImport("user32.dll")]
    private static extern IntPtr GetAncestor(IntPtr handle, uint flag);
    [DllImport("user32.dll")]
    private static extern uint GetDpiForWindow(IntPtr handle);
    [DllImport("user32.dll")]
    private static extern bool GetWindowRect(IntPtr handle, out Rect rect);
    [DllImport("dwmapi.dll", EntryPoint = "DwmGetWindowAttribute")]
    private static extern int GetAttribute(IntPtr handle, int attribute, out int value, int size);
    [DllImport("dwmapi.dll", EntryPoint = "DwmGetWindowAttribute")]
    private static extern int GetBounds(IntPtr handle, int attribute, out Rect value, int size);

    [StructLayout(LayoutKind.Sequential)]
    private struct Rect { public int Left, Top, Right, Bottom; }

    public static List<ShellWindow> VisibleWindows()
    {
        var windows = new List<ShellWindow>();
        foreach (var handle in TaskbarHandles())
        {
            if (!IsVisibleAndUncloaked(handle)) continue;
            if (GetBounds(handle, FrameBounds, out var bounds, Marshal.SizeOf<Rect>()) != 0 &&
                !GetWindowRect(handle, out bounds)) continue;
            var box = Rectangle.FromLTRB(bounds.Left, bounds.Top, bounds.Right, bounds.Bottom);
            if (box.Width < 80 || box.Height < 25) continue;
            var displayed = Rectangle.Intersect(Screen.FromRectangle(box).Bounds, box);
            if (displayed.Width < box.Width * .85 || displayed.Height < box.Height * .85 ||
                !Exposed(handle, displayed)) continue;
            windows.Add(new(handle, Surface.Taskbar, displayed, Scale(handle), "explorer"));
        }
        foreach (var handle in WindowsOfClass("TopLevelWindowForOverflowXamlIsland"))
        {
            if (!IsVisibleAndUncloaked(handle) ||
                !string.Equals(ReadProcessName(OwnerProcessId(handle)), "explorer", StringComparison.OrdinalIgnoreCase) ||
                !GetWindowRect(handle, out var rect)) continue;
            var native = Rectangle.FromLTRB(rect.Left, rect.Top, rect.Right, rect.Bottom);
            var targets = ReadNativeTargets("TrayTargets");
            if (native.Contains(targets.Bounds) && targets.Controls.Length > 0)
                windows.Add(new(handle, Surface.Tray, targets.Bounds, Scale(handle), "explorer"));
        }
        return windows;
    }

    public static ShellWindow? ReadVisiblePrimaryTaskbar()
    {
        var handles = TaskbarHandles().Take(2).ToArray();
        return handles.Length == 1 ? VisibleWindows().Find(window => window.Handle == handles[0]) : null;
    }

    public static bool IsVisibleAndUncloaked(IntPtr handle) => IsWindowVisible(handle) &&
        GetAttribute(handle, Cloaked, out var cloaked, sizeof(int)) == 0 && cloaked == 0;

    public static uint OwnerProcessId(IntPtr handle)
    {
        GetWindowThreadProcessId(handle, out var processId);
        return processId;
    }

    // Start's CoreWindow is a screen-sized host. XAML reports the actual panel bounds.
    // This method must run on the UI Automation worker.
    public static ShellWindow? ReadVisibleStart(bool requirePinned = false)
    {
        foreach (var handle in WindowsOfClass("Windows.UI.Core.CoreWindow"))
        {
            if (!IsVisibleAndUncloaked(handle)) continue;
            GetWindowThreadProcessId(handle, out var pid);
            if (!string.Equals(ReadProcessName(pid), StartHost, StringComparison.OrdinalIgnoreCase)) continue;
            try
            {
                var root = AutomationElement.FromHandle(handle);
                var id = new PropertyCondition(AutomationElement.AutomationIdProperty, "LauncherFrameXAMLWindow");
                var frame = root.FindFirst(TreeScope.Children, id);
                if (frame is null || frame.Current.IsOffscreen || frame.Current.ProcessId != pid) continue;
                if (requirePinned)
                {
                    var pinnedId = new PropertyCondition(AutomationElement.AutomationIdProperty, "StartMenuPinnedList");
                    var pinned = frame.FindFirst(TreeScope.Descendants, pinnedId);
                    if (pinned is null || pinned.Current.IsOffscreen) continue;
                }
                var bounds = frame.Current.BoundingRectangle;
                var scale = Scale(handle);
                if (bounds.IsEmpty || !double.IsFinite(bounds.Left) || !double.IsFinite(bounds.Top) ||
                    !double.IsFinite(bounds.Right) || !double.IsFinite(bounds.Bottom) ||
                    bounds.Width < 240 * scale || bounds.Height < 240 * scale) continue;
                var box = Rectangle.FromLTRB((int)Math.Floor(bounds.Left), (int)Math.Floor(bounds.Top),
                    (int)Math.Ceiling(bounds.Right), (int)Math.Ceiling(bounds.Bottom));
                var screen = Screen.FromRectangle(box).Bounds;
                if (!screen.Contains(box) || box.Width > screen.Width * .94 || box.Height > screen.Height * .95 ||
                    !IsVisibleAndUncloaked(handle)) continue;
                return new(handle, Surface.Start, box, scale, StartHost);
            }
            catch (Exception error) when (error is ElementNotAvailableException or InvalidOperationException or
                COMException or System.ComponentModel.Win32Exception or UnauthorizedAccessException)
            {
                // The shell can close the menu while its accessibility provider is being read.
            }
        }
        return null;
    }

    public static ShellWindow? ReadVisibleSearch()
    {
        var foreground = GetForegroundWindow();
        if (ReadSearchWindow(foreground) is { } focused) return focused;
        foreach (var handle in WindowsOfClass("Windows.UI.Core.CoreWindow"))
            if (handle != foreground && ReadSearchWindow(handle) is { } search) return search;
        return null;
    }

    public static ShellWindow? ReadVisibleSystemPanel()
    {
        var foreground = GetForegroundWindow();
        foreach (var handle in WindowsOfClass(null).Prepend(foreground).Distinct())
        {
            if (!IsVisibleAndUncloaked(handle) || !GetWindowRect(handle, out var rect) ||
                rect.Right - rect.Left < 100 || rect.Bottom - rect.Top < 80 ||
                !string.Equals(ReadProcessName(OwnerProcessId(handle)), "ShellExperienceHost", StringComparison.OrdinalIgnoreCase))
                continue;
            var bounds = Rectangle.FromLTRB(rect.Left, rect.Top, rect.Right, rect.Bottom);
            return new(handle, Surface.Taskbar, bounds, Scale(handle), "ShellExperienceHost");
        }
        return null;
    }

    public static ShellWindow? ReadVisibleWidgetHost()
    {
        var foreground = GetForegroundWindow();
        if (!WindowsOfClass("WindowsDashboard").Contains(foreground) || !IsVisibleAndUncloaked(foreground) ||
            !GetWindowRect(foreground, out var bounds)) return null;
        try
        {
            using var process = Process.GetProcessById((int)OwnerProcessId(foreground));
            var packages = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles), "WindowsApps");
            if (process.MainModule?.FileName is not { } image) return null;
            var components = Path.GetRelativePath(packages, image).Split(Path.DirectorySeparatorChar);
            if (components.Length != 3 ||
                !components[0].StartsWith("MicrosoftWindows.Client.WebExperience_", StringComparison.OrdinalIgnoreCase) ||
                !components[0].EndsWith("_cw5n1h2txyewy", StringComparison.OrdinalIgnoreCase) ||
                !string.Equals(Path.Combine(components[1], components[2]), @"Dashboard\Widgets.exe", StringComparison.OrdinalIgnoreCase)) return null;
            var area = Rectangle.FromLTRB(bounds.Left, bounds.Top, bounds.Right, bounds.Bottom);
            return new(foreground, Surface.Start, area, Scale(foreground), WidgetBoard.Host);
        }
        catch (Exception error) when (error is ArgumentException or InvalidOperationException or System.ComponentModel.Win32Exception)
        {
            return null;
        }
    }

    private static ShellWindow? ReadSearchWindow(IntPtr handle)
    {
        if (handle == IntPtr.Zero || !IsVisibleAndUncloaked(handle) ||
            !string.Equals(ReadProcessName(OwnerProcessId(handle)), SearchHost, StringComparison.OrdinalIgnoreCase)) return null;
        try
        {
            var root = AutomationElement.FromHandle(handle);
            var search = root.FindFirst(TreeScope.Children,
                new PropertyCondition(AutomationElement.AutomationIdProperty, "SearchTextBox"));
            var content = root.FindFirst(TreeScope.Children,
                new PropertyCondition(AutomationElement.ClassNameProperty, "WebView"));
            if (search is null || search.Current.IsOffscreen || content is null || content.Current.IsOffscreen ||
                !GetWindowRect(handle, out var enclosing)) return null;
            var body = content.Current.BoundingRectangle;
            var field = search.Current.BoundingRectangle;
            var scale = Scale(handle);
            if (body.IsEmpty || field.IsEmpty || !double.IsFinite(body.Left + body.Right + body.Top + body.Bottom) ||
                body.Width < 240 * scale || body.Height < 240 * scale) return null;
            var margin = (int)Math.Round((body.Left - enclosing.Left + enclosing.Right - body.Right) / 2);
            var box = Rectangle.FromLTRB((int)Math.Round(body.Left), enclosing.Top + margin,
                (int)Math.Round(body.Right), (int)Math.Round(body.Bottom));
            if (margin < 0 || margin > 32 * scale || field.Top < box.Top || field.Bottom > body.Top ||
                !Screen.FromRectangle(box).Bounds.Contains(box)) return null;
            var panel = new ShellWindow(handle, Surface.Start, box, scale, SearchHost);
            var topInterior = new Point(box.Left + box.Width / 2, box.Top + (int)(16 * scale));
            return OwnsPoint(panel, topInterior) ? panel : null;
        }
        catch (Exception error) when (error is ElementNotAvailableException or InvalidOperationException or
            COMException or System.ComponentModel.Win32Exception or UnauthorizedAccessException) { return null; }
    }

    public static IEnumerable<IntPtr> TaskbarHandles()
    {
        foreach (var windowClass in new[] { "Shell_TrayWnd", "Shell_SecondaryTrayWnd" })
        foreach (var handle in WindowsOfClass(windowClass))
        {
            GetWindowThreadProcessId(handle, out var pid);
            if (string.Equals(ReadProcessName(pid), "explorer", StringComparison.OrdinalIgnoreCase))
                yield return handle;
        }
    }

    private static IEnumerable<IntPtr> WindowsOfClass(string? windowClass)
    {
        var handle = IntPtr.Zero;
        for (var index = 0; index < 64; index++)
        {
            handle = FindWindowEx(IntPtr.Zero, handle, windowClass, null);
            if (handle == IntPtr.Zero) yield break;
            yield return handle;
        }
    }

    private static float Scale(IntPtr handle) => Math.Max(96, GetDpiForWindow(handle)) / 96f;

    private static string? ReadProcessName(uint pid)
    {
        try
        {
            using var process = Process.GetProcessById((int)pid);
            return process.ProcessName;
        }
        catch (Exception error) when (error is ArgumentException or InvalidOperationException or System.ComponentModel.Win32Exception)
        {
            return null;
        }
    }

    private static bool Exposed(IntPtr handle, Rectangle box)
    {
        // Respect full-screen and other windows on top of the bar.
        var horizontal = box.Width >= box.Height;
        for (var part = 1; part < 4; part++)
        {
            var point = horizontal ? new Point(box.Left + box.Width * part / 4, box.Top + box.Height / 2)
                : new Point(box.Left + box.Width / 2, box.Top + box.Height * part / 4);
            if (GetAncestor(WindowFromPoint(point), 2) != handle) return false;
        }
        return true;
    }

    public static bool OwnsPoint(ShellWindow window, Point point) =>
        GetAncestor(WindowFromPoint(point), 2) == window.Handle;

    public static ShellControl[] ReadControls(ShellWindow window)
    {
        if (window.Surface is Surface.Taskbar or Surface.Tray)
        {
            var frame = ReadNativeTargets(window.Surface == Surface.Taskbar ? "TaskbarTargets" : "TrayTargets");
            if (frame.Bounds == window.Bounds && frame.Controls.Length > 0) return frame.Controls;
            if (window.Surface == Surface.Tray) return [];
        }
        try
        {
            var root = AutomationElement.FromHandle(window.Handle);
            var request = new CacheRequest { TreeScope = TreeScope.Element, AutomationElementMode = AutomationElementMode.None };
            request.Add(AutomationElement.BoundingRectangleProperty);
            request.Add(AutomationElement.IsOffscreenProperty);
            request.Add(AutomationElement.ClassNameProperty);
            var types = new[] { ControlType.Button, ControlType.Edit, ControlType.ListItem, ControlType.Hyperlink,
                ControlType.MenuItem, ControlType.SplitButton, ControlType.TabItem, ControlType.Text };
            var query = new OrCondition(types.Distinct().Select(type =>
                (Condition)new PropertyCondition(AutomationElement.ControlTypeProperty, type)).ToArray());
            using var cache = request.Activate();
            var found = root.FindAll(TreeScope.Descendants, query);
            var controls = new List<ShellControl>();
            foreach (AutomationElement item in found)
            {
                if (item.Cached.IsOffscreen) continue;
                var area = item.Cached.BoundingRectangle;
                if (area.IsEmpty || !double.IsFinite(area.Left) || !double.IsFinite(area.Top) ||
                    area.Width < 12 * window.Scale || area.Height < 10 * window.Scale) continue;
                var rect = Rectangle.FromLTRB((int)area.Left, (int)area.Top, (int)area.Right, (int)area.Bottom);
                if (!window.Bounds.Contains(rect) || window.Surface == Surface.Start && rect.Height > window.Bounds.Height * .75 ||
                    rect.Width > window.Bounds.Width * .97) continue;
                var kind = item.Cached.ClassName;
                if (controls.Exists(entry => entry.Bounds.Equals(rect))) continue;
                controls.Add(new(rect, kind));
            }
            // Ignore contained text and glyphs when their parent exposes the full hit target.
            return controls.Where(control => !controls.Any(other => other != control &&
                other.Bounds.Contains(control.Bounds))).ToArray();
        }
        catch (Exception error) when (error is ElementNotAvailableException or InvalidOperationException or
            COMException or System.ComponentModel.Win32Exception or UnauthorizedAccessException)
        {
            return [];
        }
    }

    private static (Rectangle Bounds, ShellControl[] Controls) ReadNativeTargets(string name)
    {
        try
        {
            using var map = System.IO.MemoryMappedFiles.MemoryMappedFile.OpenExisting(
                @"Local\DesktopGlass." + name + NativeMaterial.Suffix, System.IO.MemoryMappedFiles.MemoryMappedFileRights.Read);
            using var view = map.CreateViewAccessor(0, 0, System.IO.MemoryMappedFiles.MemoryMappedFileAccess.Read);
            var sequence = view.ReadInt32(0);
            var count = view.ReadInt32(4);
            Rectangle ReadRect(int position) => Rectangle.FromLTRB(view.ReadInt32(position), view.ReadInt32(position + 4),
                view.ReadInt32(position + 8), view.ReadInt32(position + 12));
            if (sequence == 0 || (sequence & 1) != 0 || count is < 1 or > 128) return (Rectangle.Empty, []);
            var bounds = ReadRect(8);
            var result = new ShellControl[count];
            for (var index = 0; index < count; index++)
                result[index] = new(ReadRect(24 + index * 16), "NativeTaskbarButton");
            Thread.MemoryBarrier();
            return sequence == view.ReadInt32(0) ? (bounds, result) : (Rectangle.Empty, []);
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException) { return (Rectangle.Empty, []); }
    }
}
