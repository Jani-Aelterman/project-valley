using System;
using System.Runtime.InteropServices;
using Microsoft.UI.Dispatching;

namespace NextValleyDock.Helpers
{
    public static class TaskbarManager
    {
        [DllImport("user32.dll", SetLastError = true)]
        private static extern IntPtr FindWindow(string lpClassName, string? lpWindowName);

        [DllImport("user32.dll")]
        private static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);

        [DllImport("user32.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool SystemParametersInfo(uint uiAction, uint uiParam, ref NativeMethods.RECT pvParam, uint fWinIni);

        [DllImport("user32.dll")]
        private static extern bool SetWindowPos(IntPtr hWnd, IntPtr hWndInsertAfter, int X, int Y, int cx, int cy, uint uFlags);

        private const uint SPI_SETWORKAREA = 0x002F;
        private const uint SPI_GETWORKAREA = 0x0030;
        private const uint SPIF_UPDATEINIFILE = 0x01;
        private const uint SPIF_SENDCHANGE = 0x02;

        private const int SW_HIDE = 0;
        private const int SW_SHOW = 5;

        private static readonly IntPtr HWND_BOTTOM = new IntPtr(1);
        private const uint SWP_HIDEWINDOW = 0x0080;
        private const uint SWP_SHOWWINDOW = 0x0040;
        private const uint SWP_NOMOVE = 0x0002;
        private const uint SWP_NOSIZE = 0x0001;
        private const uint SWP_NOACTIVATE = 0x0010;

        private static DispatcherQueueTimer? _hideTimer;
        private static bool _shouldBeHidden = false;

        public static void SetVisibility(bool visible)
        {
            _shouldBeHidden = !visible;
            
            IntPtr taskbarWnd = FindWindow("Shell_TrayWnd", null);
            if (taskbarWnd != IntPtr.Zero)
            {
                ShowWindow(taskbarWnd, visible ? SW_SHOW : SW_HIDE);
                UpdateWorkArea(visible);
            }

            // Also handle the Start button
            IntPtr startBtnWnd = FindWindow("Button", "Start");
            if (startBtnWnd == IntPtr.Zero) 
                startBtnWnd = FindWindow("CommonWindow", null);

            if (startBtnWnd != IntPtr.Zero)
            {
                ShowWindow(startBtnWnd, visible ? SW_SHOW : SW_HIDE);
            }

            if (_shouldBeHidden)
            {
                StartHideTimer();
            }
            else
            {
                StopHideTimer();
            }
        }

        private static void StartHideTimer()
        {
            if (_hideTimer == null)
            {
                var dispatcher = DispatcherQueue.GetForCurrentThread();
                if (dispatcher != null)
                {
                    _hideTimer = dispatcher.CreateTimer();
                    _hideTimer.Interval = TimeSpan.FromMilliseconds(500);
                    _hideTimer.Tick += (s, e) => ForceHideTaskbar();
                }
            }
            _hideTimer?.Start();
        }

        private static void StopHideTimer()
        {
            _hideTimer?.Stop();
        }

        private static void ForceHideTaskbar()
        {
            if (!_shouldBeHidden) return;

            IntPtr taskbarWnd = FindWindow("Shell_TrayWnd", null);
            if (taskbarWnd != IntPtr.Zero)
            {
                // SWP_HIDEWINDOW is very aggressive
                SetWindowPos(taskbarWnd, HWND_BOTTOM, 0, 0, 0, 0, SWP_HIDEWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            }

            // Secondary taskbars
            IntPtr secTaskbarWnd = IntPtr.Zero;
            while ((secTaskbarWnd = FindWindow("Shell_SecondaryTrayWnd", null)) != IntPtr.Zero)
            {
                 ShowWindow(secTaskbarWnd, SW_HIDE);
                 // To avoid infinite loop if FindWindow keeps returning same window, though usually it doesn't
                 break; 
            }
        }

        private static void UpdateWorkArea(bool showTaskbar)
        {
            IntPtr taskbarWnd = FindWindow("Shell_TrayWnd", null);
            if (taskbarWnd != IntPtr.Zero)
            {
                APPBARDATA abd = new APPBARDATA();
                abd.cbSize = (uint)Marshal.SizeOf(abd);
                abd.hWnd = taskbarWnd;
                abd.lParam = (IntPtr)(showTaskbar ? ABS_ALWAYSONTOP : ABS_AUTOHIDE);
                SHAppBarMessage(ABM_SETSTATE, ref abd);
            }

            NativeMethods.RECT rect = new NativeMethods.RECT();
            
            if (!showTaskbar)
            {
                IntPtr hMonitor = MonitorFromWindow(IntPtr.Zero, MONITOR_DEFAULTTOPRIMARY);
                MONITORINFO mi = new MONITORINFO();
                mi.cbSize = (uint)Marshal.SizeOf(mi);
                if (GetMonitorInfo(hMonitor, ref mi))
                {
                    rect = mi.rcMonitor;
                    // Preserve any top AppBar (e.g. Project Valley Top Panel) reserved work area
                    if (mi.rcWork.top > mi.rcMonitor.top && mi.rcWork.top < mi.rcMonitor.top + 200)
                    {
                        rect.top = mi.rcWork.top;
                    }
                }
                else
                {
                    rect.left = 0; rect.top = 0;
                    rect.right = GetSystemMetrics(0);
                    rect.bottom = GetSystemMetrics(1);
                }
            }
            else
            {
                IntPtr hMonitor = MonitorFromWindow(IntPtr.Zero, MONITOR_DEFAULTTOPRIMARY);
                MONITORINFO mi = new MONITORINFO();
                mi.cbSize = (uint)Marshal.SizeOf(mi);
                if (GetMonitorInfo(hMonitor, ref mi))
                {
                    rect = mi.rcWork;
                }
                else return;
            }

            if (rect.right > 0)
            {
                SystemParametersInfo(SPI_SETWORKAREA, 0, ref rect, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
                SendMessageTimeout((IntPtr)HWND_BROADCAST, WM_SETTINGCHANGE, (IntPtr)SPI_SETWORKAREA, "WorkArea", SMTO_ABORTIFHUNG, 2000, out _);
            }
        }

        [DllImport("shell32.dll", CharSet = CharSet.Auto)]
        private static extern IntPtr SHAppBarMessage(uint dwMessage, ref APPBARDATA pData);

        [StructLayout(LayoutKind.Sequential)]
        private struct APPBARDATA
        {
            public uint cbSize;
            public IntPtr hWnd;
            public uint uCallbackMessage;
            public uint uEdge;
            public NativeMethods.RECT rc;
            public IntPtr lParam;
        }

        private const uint ABM_SETSTATE = 0x0000000A;
        private const int ABS_AUTOHIDE = 0x01;
        private const int ABS_ALWAYSONTOP = 0x02;

        [DllImport("user32.dll")]
        private static extern int GetSystemMetrics(int nIndex);

        [DllImport("user32.dll")]
        private static extern IntPtr MonitorFromWindow(IntPtr hwnd, uint dwFlags);

        [DllImport("user32.dll", CharSet = CharSet.Auto)]
        private static extern bool GetMonitorInfo(IntPtr hMonitor, ref MONITORINFO lpmi);

        [DllImport("user32.dll", CharSet = CharSet.Auto)]
        private static extern IntPtr SendMessageTimeout(IntPtr hWnd, uint Msg, IntPtr wParam, string lParam, uint fuFlags, uint uTimeout, out IntPtr lpdwResult);

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Auto)]
        private struct MONITORINFO
        {
            public uint cbSize;
            public NativeMethods.RECT rcMonitor;
            public NativeMethods.RECT rcWork;
            public uint dwFlags;
        }

        private const uint MONITOR_DEFAULTTOPRIMARY = 1;
        private const uint HWND_BROADCAST = 0xFFFF;
        private const uint WM_SETTINGCHANGE = 0x001A;
        private const uint SMTO_ABORTIFHUNG = 0x0002;

        public static void Show() => SetVisibility(true);
        public static void Hide() => SetVisibility(false);
    }
}
