using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;
using GridOverlay.Native;

namespace GridOverlay.Services;

public record WindowInfo(IntPtr Handle, string Title, string ProcessName, uint ProcessId)
{
    public string DisplayLabel => string.IsNullOrWhiteSpace(ProcessName)
        ? Title
        : $"{Title}  [{ProcessName}]";
}

public static class WindowEnumerator
{
    private static readonly HashSet<string> ExcludedClassNames = new(StringComparer.OrdinalIgnoreCase)
    {
        "Progman",
        "WorkerW",
        "Shell_TrayWnd",
        "Shell_SecondaryTrayWnd",
        "Windows.UI.Core.CoreWindow",
        "NotifyIconOverflowWindow"
    };

    public static WindowInfo? TryGetWindowInfo(IntPtr hWnd, HashSet<IntPtr>? excludeHandles = null)
    {
        if (hWnd == IntPtr.Zero || !Win32.IsWindow(hWnd))
            return null;

        IntPtr root = Win32.GetAncestor(hWnd, Win32.GA_ROOT);
        if (root != IntPtr.Zero)
            hWnd = root;

        var shellHwnd = Win32.GetShellWindow();
        if (hWnd == shellHwnd) return null;
        if (excludeHandles != null && excludeHandles.Contains(hWnd)) return null;
        if (!Win32.IsWindowVisible(hWnd)) return null;

        // Skip tool windows (floating palettes, tooltips, etc.)
        int exStyle = Win32.GetWindowLong(hWnd, Win32.GWL_EXSTYLE);
        if ((exStyle & Win32.WS_EX_TOOLWINDOW) != 0) return null;

        // Skip desktop, taskbar, and system shell surfaces
        var classSb = new StringBuilder(128);
        if (Win32.GetClassName(hWnd, classSb, classSb.Capacity) > 0 &&
            ExcludedClassNames.Contains(classSb.ToString()))
            return null;

        // Skip DWM-cloaked windows (hidden UWP apps on other virtual desktops / suspended)
        if (Win32.DwmGetWindowAttribute(hWnd, Win32.DWMWA_CLOAKED, out int cloaked, Marshal.SizeOf<int>()) == 0 && cloaked != 0)
            return null;

        Win32.GetWindowThreadProcessId(hWnd, out uint pid);
        if (pid == (uint)Environment.ProcessId) return null;

        int length = Win32.GetWindowTextLength(hWnd);
        string title = string.Empty;
        if (length > 0)
        {
            var sb = new StringBuilder(length + 1);
            Win32.GetWindowText(hWnd, sb, sb.Capacity);
            title = sb.ToString().Trim();
        }

        string procName = string.Empty;
        try
        {
            using var proc = Process.GetProcessById((int)pid);
            procName = proc.ProcessName;
        }
        catch
        {
            // Access denied or exited
        }

        if (string.IsNullOrEmpty(title))
        {
            if (string.IsNullOrEmpty(procName)) return null;
            title = procName;
        }

        return new WindowInfo(hWnd, title, procName, pid);
    }

    public static List<WindowInfo> GetOpenWindows(HashSet<IntPtr>? excludeHandles = null)
    {
        var results = new List<WindowInfo>();
        var shellHwnd = Win32.GetShellWindow();
        var currentPid = (uint)Environment.ProcessId;

        Win32.EnumWindows((hWnd, _) =>
        {
            if (hWnd == shellHwnd) return true;
            if (excludeHandles != null && excludeHandles.Contains(hWnd)) return true;
            if (!Win32.IsWindowVisible(hWnd)) return true;

            // Skip tool windows (floating palettes, tooltips, etc.)
            int exStyle = Win32.GetWindowLong(hWnd, Win32.GWL_EXSTYLE);
            if ((exStyle & Win32.WS_EX_TOOLWINDOW) != 0) return true;

            // Skip DWM-cloaked windows (hidden UWP apps on other virtual desktops / suspended)
            if (Win32.DwmGetWindowAttribute(hWnd, Win32.DWMWA_CLOAKED, out int cloaked, Marshal.SizeOf<int>()) == 0 && cloaked != 0)
                return true;

            int length = Win32.GetWindowTextLength(hWnd);
            if (length <= 0) return true;

            Win32.GetWindowThreadProcessId(hWnd, out uint pid);
            if (pid == currentPid) return true;

            var sb = new StringBuilder(length + 1);
            Win32.GetWindowText(hWnd, sb, sb.Capacity);
            var title = sb.ToString().Trim();
            if (string.IsNullOrEmpty(title)) return true;

            string procName = string.Empty;
            try
            {
                using var proc = Process.GetProcessById((int)pid);
                procName = proc.ProcessName;
            }
            catch
            {
                // Access denied or exited
            }

            results.Add(new WindowInfo(hWnd, title, procName, pid));
            return true;
        }, IntPtr.Zero);

        return results.OrderBy(w => w.ProcessName).ThenBy(w => w.Title).ToList();
    }
}
