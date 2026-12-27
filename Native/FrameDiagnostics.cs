using System.Diagnostics;
using System.Globalization;

namespace DesktopGlass;

// Report state changes to the application's trace listeners. No desktop
// duplication session, cursor polling or on-disk frame recording in releases.
internal sealed class FrameDiagnostics
{
    private readonly object gate = new();
    private int worker;
    private string lastFault = "", previous = "", lastEvent = "";
    private bool warned;

    public static void Connection(ShellArea area, uint pid, string status) =>
        Trace.TraceInformation($"DesktopGlass {area} {pid}: {status}");

    public static void BodyFailure(IntPtr h, string why) =>
        Trace.TraceWarning($"DesktopGlass panel {h}: {why}");

    internal static bool LateGpu(int target, double? measured, int missed, int unknown, double? longest) =>
        target > 0 && (missed > 0 || unknown > 0 || measured is null || measured < target * .98 ||
                       longest > 1500.0 / target);
    static string Name(string id)=>id switch {
        "Taskbar"=>"任务栏","Start"=>"开始菜单","Search"=>"搜索主页","Overflow"=>"隐藏托盘",
        "CalendarCenterGrid"=>"日历","NotificationCenterGrid"=>"通知中心","ControlCenterRegion"=>"快速设置",
        "MediaTransportControlsRegion"=>"媒体卡片","Folder"=>"展开文件夹","Jump"=>"任务栏应用图标右键",
        "Ime"=>"中英右键","ImeChild"=>"输入法子菜单","Pinyin"=>"拼","Start/Inset"=>"未展开文件夹图块",
        "Search/Inset"=>"搜索页右键","Flyouts/Menu"=>"系统面板右键","Start/Menu"=>"开始右键",
        "Taskbar/Menu"=>"任务栏右键或Win+X","Flyouts"=>"系统浮层（未识别分区）",_=>id
    };

    public void Observe(ShellWindow? w, string area, int rate, int strength, bool on, string why)
    {
        lock (gate)
        {
            var role = w?.PlateId ?? area;
            if (role is "Menu" or "Inset") role = area + "/" + role;
            var state = w is null ? "" : $"{Name(role)} {w.Handle} {rate} FPS blur={strength} active={on} {why}";
            if (state == previous) return;
            previous = state;
            if (state != "") Trace.TraceInformation("DesktopGlass " + state);
        }
    }

    public void Event(string message)
    {
        lock (gate)
        {
            if (lastEvent == message) return;
            lastEvent = message;
            Trace.TraceWarning($"DesktopGlass {previous}: {message}");
        }
    }

    public void Attach(int pid)
    {
        lock (gate)
        {
            worker = pid;
            lastEvent = lastFault = "";
            warned = false;
        }
    }

    public void Output(int pid, string line)
    {
        lock (gate)
        {
            if (pid != worker) return;
            if (line.StartsWith("dg_background,",StringComparison.Ordinal) ||
                line.StartsWith("dg_path,",StringComparison.Ordinal) ||
                line.StartsWith("dg_compute,",StringComparison.Ordinal) ||
                line.StartsWith("dg_frames,",StringComparison.Ordinal) ||
                line.StartsWith("dg_feed,",StringComparison.Ordinal))
                Trace.WriteLine($"DG {pid} {line}");
            if (line.StartsWith("dg_background,",StringComparison.Ordinal))
                Trace.TraceInformation($"DesktopGlass {previous} background worker={pid} {line[14..]}");
            if (line.StartsWith("dg_reason,", StringComparison.Ordinal))
            {
                lastFault = line;
                Event(line);
                return;
            }
            if (line.StartsWith("error,") || line.StartsWith("fallback,")) Event(line);
            if (!line.StartsWith("dg_compute,", StringComparison.Ordinal)) return;
            var a = line.Split(',');
            if (a.Length != 10 || a[8] == "1" || !int.TryParse(a[1], out int target) ||
                !int.TryParse(a[4], out int missed) || !int.TryParse(a[5], out int unknown)) return;
            double sum = 0, max = 0;
            int count = 0;
            foreach (var word in a[9].Split(' ', StringSplitOptions.RemoveEmptyEntries))
                if (double.TryParse(word, CultureInfo.InvariantCulture, out var value))
                {
                    sum += value;
                    max = Math.Max(value, max);
                    count++;
                }
            double? fps = sum > 0 ? count * 1000d / sum : null;
            bool late = LateGpu(target, fps, missed, unknown, max);
            if (late && !warned) Trace.TraceWarning(
                $"DesktopGlass {previous} GPU completion: target={target} fps={fps:F2} max={max:F2}ms missed={missed} unknown={unknown}");
            warned = late;
        }
    }

    public string WorkerReason { get { lock (gate) return lastFault; } }

    public void Exit(int code, bool planned)
    {
        lock (gate)
        {
            if (!planned && (code != 0 || lastFault != "")) Event($"Exit {code} {lastFault}");
            worker = 0;
        }
    }

    public void HostLost() { Event("宿主进程退出"); End(); }
    public void End() { lock (gate) previous = ""; }
}
