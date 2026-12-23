using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Windows.Automation;

namespace DesktopGlass;

internal sealed record ShellWindow(IntPtr Handle, Surface Surface, Rectangle Bounds, float Scale, string Host, string? PlateId = null);
internal sealed record ShellControl(Rectangle Bounds, string Class);

internal static class ShellReader
{
    private const int Cloaked = 14;
    private const int FrameBounds = 9;
    private const uint GetAppBarState = 4, GetTaskbarPosition = 5, AutoHideState = 1;
    private const string StartHost = "StartMenuExperienceHost";
    private const string SearchHost = "SearchHost";

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string? windowClass, string? title);
    [DllImport("user32.dll")]
    private static extern uint GetWindowThreadProcessId(IntPtr handle, out uint pid);
    [DllImport("user32.dll")]
    private static extern bool IsWindowVisible(IntPtr handle);
    [DllImport("user32.dll")]
    internal static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern int GetClassName(IntPtr handle, System.Text.StringBuilder name, int capacity);
    [DllImport("user32.dll")]
    private static extern IntPtr WindowFromPoint(Point point);
    [DllImport("user32.dll")]
    private static extern IntPtr GetAncestor(IntPtr handle, uint flag);
    [DllImport("user32.dll")]
    private static extern uint GetDpiForWindow(IntPtr handle);
    [DllImport("user32.dll")]
    private static extern bool GetWindowRect(IntPtr handle, out Rect rect);
    [DllImport("shell32.dll")]
    private static extern nuint SHAppBarMessage(uint message, ref AppBarData data);
    [DllImport("dwmapi.dll", EntryPoint = "DwmGetWindowAttribute")]
    private static extern int GetAttribute(IntPtr handle, int attribute, out int value, int size);
    [DllImport("dwmapi.dll", EntryPoint = "DwmGetWindowAttribute")]
    private static extern int GetBounds(IntPtr handle, int attribute, out Rect value, int size);

    [StructLayout(LayoutKind.Sequential)]
    private struct Rect { public int Left, Top, Right, Bottom; }

    [StructLayout(LayoutKind.Sequential)]
    private struct AppBarData
    {
        public uint Size;
        public IntPtr Window;
        public uint CallbackMessage, Edge;
        public Rect Bounds;
        public IntPtr Parameter;
    }

    public static List<ShellWindow> ScanWindows(out ShellWindow? autohideTaskbar, out List<Rectangle> overflowBounds)
    {
        var windows = new List<ShellWindow>();
        overflowBounds = [];
        var taskbars = TaskbarHandles().ToArray();
        var primary = taskbars.FirstOrDefault(IsPrimaryTaskbar);
        autohideTaskbar = primary == IntPtr.Zero ? null : ReadAutohideTaskbar(primary);
        foreach (var handle in taskbars)
            if (handle != autohideTaskbar?.Handle && ReadVisibleTaskbar(handle) is { } taskbar)
                windows.Add(taskbar);
        foreach (var handle in WindowsOfClass("TopLevelWindowForOverflowXamlIsland"))
        {
            if (!IsVisibleAndUncloaked(handle) ||
                !string.Equals(ReadProcessName(OwnerProcessId(handle)), "explorer", StringComparison.OrdinalIgnoreCase)) continue;
            if (!GetWindowRect(handle, out var rect))
            {
                overflowBounds.Add(Rectangle.Empty);
                continue;
            }
            var native = Rectangle.FromLTRB(rect.Left, rect.Top, rect.Right, rect.Bottom);
            overflowBounds.Add(native);
            var targets = NativeTargetMap.Read(tray: true);
            if (native.Contains(targets.Bounds) && targets.Controls.Length > 0)
                windows.Add(new(handle, Surface.Tray, targets.Bounds, Scale(handle), "explorer"));
        }
        // Keep the shown bounds while Explorer slides the bar. Preserve tray-first ordering.
        if (autohideTaskbar is not null) windows.Add(autohideTaskbar);
        return windows;
    }

    public static ShellWindow? ReadPrimaryTaskbarMaterial()
    {
        var primary = TaskbarHandles().FirstOrDefault(IsPrimaryTaskbar);
        return primary == IntPtr.Zero ? null : ReadAutohideTaskbar(primary) ?? ReadVisibleTaskbar(primary);
    }

    internal static bool IsPrimaryTaskbar(IntPtr handle)
    {
        var name = new System.Text.StringBuilder(64);
        return GetClassName(handle, name, name.Capacity) > 0 && name.ToString() == "Shell_TrayWnd";
    }

    private static ShellWindow? ReadVisibleTaskbar(IntPtr handle)
    {
        if (!IsVisibleAndUncloaked(handle)) return null;
        if (GetBounds(handle, FrameBounds, out var bounds, Marshal.SizeOf<Rect>()) != 0 &&
            !GetWindowRect(handle, out bounds)) return null;
        var box = Rectangle.FromLTRB(bounds.Left, bounds.Top, bounds.Right, bounds.Bottom);
        if (box.Width < 80 || box.Height < 25) return null;
        var displayed = Rectangle.Intersect(Screen.FromRectangle(box).Bounds, box);
        if (displayed.Width < box.Width * .85 || displayed.Height < box.Height * .85 ||
            !Exposed(handle, displayed)) return null;
        return new(handle, Surface.Taskbar, displayed, Scale(handle), "explorer");
    }

    private static ShellWindow? ReadAutohideTaskbar(IntPtr handle)
    {
        AppBarData data = new() { Size = (uint)Marshal.SizeOf<AppBarData>() };
        if ((SHAppBarMessage(GetAppBarState, ref data) & AutoHideState) == 0 ||
            SHAppBarMessage(GetTaskbarPosition, ref data) == 0 || !GetWindowRect(handle, out var actual)) return null;

        var shown = ToRectangle(data.Bounds);
        if (shown.Width < 80 || shown.Height < 25 || shown.Size != ToRectangle(actual).Size ||
            !Screen.FromRectangle(shown).Bounds.Contains(shown)) return null;
        return new(handle, Surface.Taskbar, shown, Scale(handle), "explorer");
    }

    public static bool IsAutohideTaskbarExposed(ShellWindow window) =>
        GetWindowRect(window.Handle, out var actual) && ToRectangle(actual).Contains(window.Bounds) &&
        IsVisibleAndUncloaked(window.Handle) && Exposed(window.Handle, window.Bounds);

    private static Rectangle ToRectangle(Rect rect) => Rectangle.FromLTRB(rect.Left, rect.Top, rect.Right, rect.Bottom);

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
                    bounds.Width <= 0 || bounds.Height <= 0) continue;
                var box = Rectangle.FromLTRB((int)Math.Floor(bounds.Left), (int)Math.Floor(bounds.Top),
                    (int)Math.Ceiling(bounds.Right), (int)Math.Ceiling(bounds.Bottom));
                var screen = Screen.FromRectangle(box).Bounds;
                if (!PanelPreviewPolicy.HasExterior(box, screen) ||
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

    public static ShellWindow? ReadVisibleSystemPanel(uint connectedPid = 0)
    {
        var foreground = GetForegroundWindow();
        if (ReadSystemPanel(foreground, connectedPid) is { } focused) return focused;
        foreach (var handle in WindowsOfClass(null))
            if (handle != foreground && ReadSystemPanel(handle, connectedPid) is { } panel) return panel;
        return null;
    }

    // Unlike the host HWND, these UI Automation peers have the actual visible plate bounds.
    private static readonly Condition flyoutPlateIds = new OrCondition(
        new PropertyCondition(AutomationElement.AutomationIdProperty, "CalendarCenterGrid"),
        new PropertyCondition(AutomationElement.AutomationIdProperty, "NotificationCenterGrid"),
        new PropertyCondition(AutomationElement.AutomationIdProperty, "ControlCenterRegion"),
        new PropertyCondition(AutomationElement.AutomationIdProperty, "MediaTransportControlsRegion"));

    [DllImport("user32.dll", CharSet = CharSet.Unicode, EntryPoint = "GetPropW")]
    private static extern IntPtr GetPickerProperty(IntPtr window, string property);

    internal static (ShellWindow? Surface, long Key) ReadSmallSurfaceTrial(RimTrialRole role, uint owner,
        out ShellWindow? rejected,out string? rejection)
    {
        rejected=null;rejection=null;
        var className = role switch
        {
            RimTrialRole.Pinyin => "Shell_InputSwitchTopLevelWindow",
            RimTrialRole.Ime or RimTrialRole.ImeChild or RimTrialRole.Menu => "Xaml_WindowedPopupClass",
            RimTrialRole.Overflow => "TopLevelWindowForOverflowXamlIsland",
            _ => "Windows.UI.Core.CoreWindow"
        };
        var property = PickerRimGeometry.Prefix(role) + "Bounds";
        ShellWindow? found = null;
        long key = 0;
        for (var h = FindWindowEx(IntPtr.Zero, IntPtr.Zero, className, null);
            h != IntPtr.Zero; h = FindWindowEx(IntPtr.Zero, h, className, null))
        {
            if (OwnerProcessId(h) != owner || !IsVisibleAndUncloaked(h) || !GetWindowRect(h, out var ownerRect)) continue;
            var stamp = GetPickerProperty(h, property).ToInt64();
            // Only record host-authenticated claims. The diagnostic rectangle never reaches the renderer.
            if(stamp==0)continue;
            var dpi=GetDpiForWindow(h);
            var monitor=Screen.FromHandle(h).Bounds;
            if (dpi==0 || PickerRimGeometry.Read(stamp, ToRectangle(ownerRect), monitor, role) is not { } bounds){
                var claimed=PickerRimGeometry.Decode(stamp);
                rejected=new(h,Surface.Tray,claimed,Scale(h),"",role.ToString());
                rejection=dpi==0?"无法读取 DPI":
                    !ToRectangle(ownerRect).Contains(claimed)?"小菜单超出宿主范围":
                    !monitor.Contains(claimed)?"小菜单超出显示器":"小菜单无安全采样区域";
                continue;
            }
            if (found is not null){rejected=found;rejection="同一角色出现多个窗口";return default;}
            found = new(h, role == RimTrialRole.Folder ? Surface.Folder : Surface.Tray, bounds, Scale(h),
                role == RimTrialRole.Folder ? "StartMenuExperienceHost" : "explorer", role.ToString());
            key = stamp;
        }
        return (found, key);
    }

    public static ShellWindow[] ReadFlyoutPlates(ShellWindow? panel, uint owner)
    {
        if (panel is null || OwnerProcessId(panel.Handle) != owner ||
            OwnerProcessId(GetForegroundWindow()) != owner ||
            !IsVisibleAndUncloaked(panel.Handle)) return [];
        try
        {
            var root = AutomationElement.FromHandle(panel.Handle);
            var visible = new List<ShellWindow>(2);
            foreach (AutomationElement element in root.FindAll(TreeScope.Children, flyoutPlateIds))
            {
                var value = element.Current;
                var rect = value.BoundingRectangle;
                if (value.ProcessId != owner || value.IsOffscreen || rect.IsEmpty ||
                    !double.IsFinite(rect.Left + rect.Top + rect.Right + rect.Bottom)) continue;
                var box = Rectangle.FromLTRB((int)Math.Floor(rect.Left), (int)Math.Floor(rect.Top),
                    (int)Math.Ceiling(rect.Right), (int)Math.Ceiling(rect.Bottom));
                if (!panel.Bounds.Contains(box)) return [];
                visible.Add(panel with { Bounds = box, PlateId = value.AutomationId });
            }
            return visible.OrderBy(window => window.Bounds.Top).ToArray();
        }
        catch (Exception e) when (e is ElementNotAvailableException or InvalidOperationException or COMException
            or System.ComponentModel.Win32Exception or UnauthorizedAccessException) { return []; }
    }

    // A cold island can be anchored at the edge before it gets a width.
    // Never use this work area as panel geometry or as a capture target for optics.
    internal static Rectangle? OpeningWorkArea(IntPtr window)
    {
        if (!GetWindowRect(window, out var box) || box.Right - box.Left > 1) return null;
        return FindOpeningEdge(new Point(box.Left, box.Top), Screen.AllScreens.Select(s => s.WorkingArea));
    }

    internal static Rectangle? FindOpeningEdge(Point origin, IEnumerable<Rectangle> areas)
    {
        Rectangle? candidate = null;
        foreach (var area in areas)
        {
            if (origin.Y != area.Top || (origin.X != area.Right && origin.X != area.Left)) continue;
            if (candidate.HasValue) return null; // shared monitor boundary
            int width = Math.Min(area.Width, area.Height / 4);
            candidate = new Rectangle(origin.X == area.Right ? area.Right - width : area.Left,
                area.Top, width, area.Height);
        }
        return candidate;
    }

    internal static ShellWindow? ReadSystemPanel(IntPtr handle, uint connectedPid)
    {
        // A bound session already verified the host image and only accepts this process's frames.
        // Reject unrelated windows before the more expensive visibility and geometry queries.
        if (handle == IntPtr.Zero || connectedPid != 0 && OwnerProcessId(handle) != connectedPid ||
            !IsVisibleAndUncloaked(handle) || !GetWindowRect(handle, out var rect) ||
            rect.Right - rect.Left < 100 || rect.Bottom - rect.Top < 80 ||
            connectedPid == 0 &&
            !string.Equals(ReadProcessName(OwnerProcessId(handle)), "ShellExperienceHost", StringComparison.OrdinalIgnoreCase))
            return null;
        return new(handle, Surface.Taskbar, Rectangle.FromLTRB(rect.Left, rect.Top, rect.Right, rect.Bottom),
            Scale(handle), "ShellExperienceHost");
    }

    public static ShellWindow? ReadVisibleWidgetHost()
    {
        var foreground = GetForegroundWindow();
        return IsVisibleAndUncloaked(foreground) ? ReadWidgetHost(foreground) : null;
    }

    public static ShellWindow? ReadWidgetHost()
    {
        foreach (var window in WindowsOfClass("WindowsDashboard"))
            if (ReadWidgetHost(window) is { } host) return host;
        return null;
    }

    public static ShellWindow? ReadWidgetHost(IntPtr window)
    {
        var name = new System.Text.StringBuilder(32);
        if (GetClassName(window, name, name.Capacity) == 0 || name.ToString() != "WindowsDashboard" ||
            !GetWindowRect(window, out var bounds)) return null;
        try
        {
            using var process = Process.GetProcessById((int)OwnerProcessId(window));
            var packages = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles), "WindowsApps");
            if (process.MainModule?.FileName is not { } image) return null;
            var components = Path.GetRelativePath(packages, image).Split(Path.DirectorySeparatorChar);
            if (components.Length != 3 ||
                !components[0].StartsWith("MicrosoftWindows.Client.WebExperience_", StringComparison.OrdinalIgnoreCase) ||
                !components[0].EndsWith("_cw5n1h2txyewy", StringComparison.OrdinalIgnoreCase) ||
                !string.Equals(Path.Combine(components[1], components[2]), @"Dashboard\Widgets.exe", StringComparison.OrdinalIgnoreCase)) return null;
            var area = Rectangle.FromLTRB(bounds.Left, bounds.Top, bounds.Right, bounds.Bottom);
            return new(window, Surface.Start, area, Scale(window), WidgetBoard.Host);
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
                body.Width <= 0 || body.Height <= 0) return null;
            var margin = (int)Math.Round((body.Left - enclosing.Left + enclosing.Right - body.Right) / 2);
            var box = Rectangle.FromLTRB((int)Math.Round(body.Left), enclosing.Top + margin,
                (int)Math.Round(body.Right), (int)Math.Round(body.Bottom));
            if (margin < 0 || !double.IsFinite(field.Top + field.Bottom) || field.Top < box.Top || field.Bottom > body.Top ||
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
            if (!TaskbarOwnsPoint(handle, point)) return false;
        }
        return true;
    }

    private static bool TaskbarOwnsPoint(IntPtr taskbar, Point point)
    {
        var hit = GetAncestor(WindowFromPoint(point), 2);
        if (hit == taskbar) return true;
        if (hit == IntPtr.Zero) return false;

        // The IME menu's transparent dismiss surface temporarily owns taskbar hit tests.
        var name = new System.Text.StringBuilder(64);
        if (GetClassName(hit, name, name.Capacity) == 0 || name.ToString() != "Shell_InputSwitchDismissOverlay")
            return false;
        var thread = GetWindowThreadProcessId(hit, out var owner);
        if (thread == 0 || owner != OwnerProcessId(taskbar)) return false;
        if (thread == GetWindowThreadProcessId(taskbar, out _)) return true;

        // The expanded keyboard layout uses its own Explorer UI thread and dismiss surface.
        return WindowsOfClass("Shell_InputSwitchTopLevelWindow").Any(window =>
            IsVisibleAndUncloaked(window) && GetWindowThreadProcessId(window, out var inputOwner) == thread &&
            inputOwner == owner);
    }

    // A nested popup may hide the centre. Check its host claim before
    // looking for exposed parent pixels. Never bypass a foreign window.
    internal static bool PanelExposed(ShellWindow panel)
    {
        var b = panel.Bounds;
        var middle = new Point(b.Left + b.Width / 2, b.Top + b.Height / 2);
        var obstacle = GetAncestor(WindowFromPoint(middle), 2);
        if (obstacle == panel.Handle) return obstacle != IntPtr.Zero;
        if (obstacle == IntPtr.Zero || !IsVisibleAndUncloaked(obstacle) ||
            OwnerProcessId(obstacle) != OwnerProcessId(panel.Handle) ||
            !GetWindowRect(obstacle, out var popup)) return false;
        var name = new System.Text.StringBuilder(64);
        if (GetClassName(obstacle,name,name.Capacity)==0 || name.ToString()!="Xaml_WindowedPopupClass") return false;
        var stamp = GetPickerProperty(obstacle, PickerRimGeometry.Prefix(RimTrialRole.Menu) + "Bounds");
        if (PickerRimGeometry.Read(stamp.ToInt64(),ToRectangle(popup),Screen.FromHandle(obstacle).Bounds,
            RimTrialRole.Menu) is null) return false;
        return PanelPreviewPolicy.ParentVisible(b,ToRectangle(popup),p => OwnsPoint(panel,p));
    }

    public static bool OwnsPoint(ShellWindow window, Point point) =>
        window.Surface == Surface.Taskbar ? TaskbarOwnsPoint(window.Handle, point) :
        GetAncestor(WindowFromPoint(point), 2) == window.Handle;

    public static ShellControl[] ReadControls(ShellWindow window)
    {
        if (window.Surface is Surface.Taskbar or Surface.Tray)
        {
            var frame = NativeTargetMap.Read(window.Surface == Surface.Tray);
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
}
