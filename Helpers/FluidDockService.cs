using System;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;

namespace NextValleyDock.Helpers
{
    public sealed class FluidDockService
    {
        public static FluidDockService Instance { get; } = new();

        public static readonly uint WmReloadSettings = RegisterWindowMessage("NextValley.FluidDock.ReloadSettings");
        public static readonly uint WmQuit = RegisterWindowMessage("NextValley.FluidDock.Quit");
        public static readonly uint WmOpenSettings = RegisterWindowMessage("NextValley.FluidDock.OpenSettings");
        public static readonly uint WmExitApp = RegisterWindowMessage("NextValley.FluidDock.ExitApp");
        public static readonly uint WmPositionChanged = RegisterWindowMessage("NextValley.FluidDock.PositionChanged");
        public static readonly uint WmToggleTray = RegisterWindowMessage("NextValley.FluidDock.ToggleTray");
        public static readonly uint WmTrayClosed = RegisterWindowMessage("NextValley.FluidDock.TrayClosed");
        public static readonly uint WmToggleActionCenter = RegisterWindowMessage("NextValley.FluidDock.ToggleActionCenter");
        public static readonly uint WmActionCenterClosed = RegisterWindowMessage("NextValley.FluidDock.ActionCenterClosed");
        public static readonly uint WmSyncTopBackdrop = RegisterWindowMessage("NextValley.FluidDock.SyncTopBackdrop");
        public static readonly uint WmSyncDockBackdrop = RegisterWindowMessage("NextValley.FluidDock.SyncDockBackdrop");
        public static readonly uint WmRaiseOverlays = RegisterWindowMessage("NextValley.FluidDock.RaiseOverlays");

        private const string HostClassName = "NextValley.FluidDockHost";

        private readonly object _lock = new();
        private Process? _process;
        private IntPtr _jobHandle = IntPtr.Zero;
        private IntPtr _parentHwnd = IntPtr.Zero;
        private IntPtr _topBgHwnd = IntPtr.Zero;
        private IntPtr _dockBgHwnd = IntPtr.Zero;
        private bool _shouldRun = false;

        private FluidDockService()
        {
            CreateKillOnCloseJob();
            AppDomain.CurrentDomain.ProcessExit += (_, _) => { if (!Program.SettingsOnly) Stop(); };
        }

        public bool IsRunning
        {
            get
            {
                lock (_lock)
                {
                    return _process != null && !_process.HasExited;
                }
            }
        }

        public void Start(IntPtr parentHwnd, IntPtr topBgHwnd = default, IntPtr dockBgHwnd = default)
        {
            lock (_lock)
            {
                _parentHwnd = parentHwnd;
                _topBgHwnd = topBgHwnd;
                _dockBgHwnd = dockBgHwnd;
                _shouldRun = true;

                if (_process != null && !_process.HasExited)
                {
                    NotifySettingsChangedInternal();
                    return;
                }

                StartProcessLocked();
            }
        }

        public void Stop()
        {
            Process? proc;
            lock (_lock)
            {
                _shouldRun = false;
                proc = _process;
                _process = null;
            }

            try
            {
                if (proc != null || !Program.SettingsOnly)
                {
                    IntPtr hostHwnd = FindWindow(HostClassName, null);
                    if (hostHwnd != IntPtr.Zero && WmQuit != 0)
                    {
                        PostMessage(hostHwnd, WmQuit, IntPtr.Zero, IntPtr.Zero);
                    }
                }

                if (proc != null)
                {
                    if (!proc.HasExited && !proc.WaitForExit(2000))
                    {
                        try { proc.Kill(entireProcessTree: true); } catch { }
                    }
                    proc.Dispose();
                }
            }
            catch { }
        }

        public void NotifySettingsChanged()
        {
            lock (_lock)
            {
                if (_process == null || _process.HasExited) return;
                NotifySettingsChangedInternal();
            }
        }

        private static string ResolveNativeExePath()
        {
            string primary = Path.Combine(AppContext.BaseDirectory, "FluidDock", "ProjectValley.exe");
            if (File.Exists(primary)) return primary;
            return Path.Combine(AppContext.BaseDirectory, "FluidDock", "NextValleyFluidDock.exe");
        }

        public static void BroadcastReloadSettings()
        {
            IntPtr hostHwnd = FindWindow(HostClassName, null);
            if (hostHwnd != IntPtr.Zero && WmReloadSettings != 0)
            {
                PostMessage(hostHwnd, WmReloadSettings, IntPtr.Zero, IntPtr.Zero);
            }
        }

        public bool ToggleTrayPopup(int anchorX, int anchorY, IntPtr parentHwnd)
        {
            IntPtr hostHwnd = FindWindow(HostClassName, null);
            if (hostHwnd != IntPtr.Zero && WmToggleTray != 0)
            {
                AllowForegroundForHost(hostHwnd);
                PostMessage(hostHwnd, WmToggleTray, (IntPtr)anchorX, (IntPtr)anchorY);
                return true;
            }

            // Dock is disabled: launch lightweight standalone C++ tray flyout
            string exePath = ResolveNativeExePath();
            if (!File.Exists(exePath)) return false;

            try
            {
                var psi = new ProcessStartInfo
                {
                    FileName = exePath,
                    Arguments = $"--tray-only {anchorX} {anchorY} --parent-hwnd {(ulong)parentHwnd.ToInt64()}",
                    WorkingDirectory = Path.GetDirectoryName(exePath) ?? AppContext.BaseDirectory,
                    UseShellExecute = false,
                    CreateNoWindow = true
                };
                Process.Start(psi);
                return true;
            }
            catch (Exception ex)
            {
                Debug.WriteLine($"[FluidDockService] Failed to launch tray flyout: {ex.Message}");
                return false;
            }
        }

        public bool ToggleActionCenterPopup(int anchorX, int anchorY, IntPtr parentHwnd)
        {
            IntPtr hostHwnd = FindWindow(HostClassName, null);
            if (hostHwnd != IntPtr.Zero && WmToggleActionCenter != 0)
            {
                AllowForegroundForHost(hostHwnd);
                PostMessage(hostHwnd, WmToggleActionCenter, (IntPtr)anchorX, (IntPtr)anchorY);
                return true;
            }

            // Dock is disabled: launch lightweight standalone C++ Action Center flyout
            string exePath = ResolveNativeExePath();
            if (!File.Exists(exePath)) return false;

            try
            {
                var psi = new ProcessStartInfo
                {
                    FileName = exePath,
                    Arguments = $"--action-center-only {anchorX} {anchorY} --parent-hwnd {(ulong)parentHwnd.ToInt64()}",
                    WorkingDirectory = Path.GetDirectoryName(exePath) ?? AppContext.BaseDirectory,
                    UseShellExecute = false,
                    CreateNoWindow = true
                };
                Process.Start(psi);
                return true;
            }
            catch (Exception ex)
            {
                Debug.WriteLine($"[FluidDockService] Failed to launch Action Center flyout: {ex.Message}");
                return false;
            }
        }

        public void RaiseOverlays()
        {
            IntPtr hostHwnd = FindWindow(HostClassName, null);
            if (hostHwnd != IntPtr.Zero && WmRaiseOverlays != 0)
            {
                PostMessage(hostHwnd, WmRaiseOverlays, IntPtr.Zero, IntPtr.Zero);
            }
        }

        private void NotifySettingsChangedInternal()
        {
            IntPtr hostHwnd = FindWindow(HostClassName, null);
            if (hostHwnd != IntPtr.Zero && WmReloadSettings != 0)
            {
                PostMessage(hostHwnd, WmReloadSettings, IntPtr.Zero, IntPtr.Zero);
            }
        }

        private void StartProcessLocked()
        {
            string exePath = ResolveNativeExePath();
            if (!File.Exists(exePath))
            {
                Debug.WriteLine($"[FluidDockService] Executable not found: {exePath}");
                return;
            }

            // Ensure any leftover instance from a previous run exits first
            IntPtr existing = FindWindow(HostClassName, null);
            if (existing != IntPtr.Zero && WmQuit != 0)
            {
                PostMessage(existing, WmQuit, IntPtr.Zero, IntPtr.Zero);
                System.Threading.Thread.Sleep(250);
            }

            string extraArgs = "";
            if (_topBgHwnd != IntPtr.Zero) extraArgs += $" --top-bg-hwnd {(ulong)_topBgHwnd.ToInt64()}";
            if (_dockBgHwnd != IntPtr.Zero) extraArgs += $" --dock-bg-hwnd {(ulong)_dockBgHwnd.ToInt64()}";

            var psi = new ProcessStartInfo
            {
                FileName = exePath,
                Arguments = $"--parent-pid {Environment.ProcessId} --parent-hwnd {(ulong)_parentHwnd.ToInt64()}{extraArgs}",
                WorkingDirectory = Path.GetDirectoryName(exePath) ?? AppContext.BaseDirectory,
                UseShellExecute = false,
                CreateNoWindow = true
            };

            try
            {
                var proc = Process.Start(psi);
                if (proc == null) return;

                if (_jobHandle != IntPtr.Zero)
                {
                    AssignProcessToJobObject(_jobHandle, proc.Handle);
                }

                proc.EnableRaisingEvents = true;
                proc.Exited += (_, _) => OnProcessExited(proc);
                _process = proc;
            }
            catch (Exception ex)
            {
                Debug.WriteLine($"[FluidDockService] Failed to start NextValleyFluidDock.exe: {ex.Message}");
            }
        }

        private void OnProcessExited(Process exitedProc)
        {
            int exitCode = 0;
            try { exitCode = exitedProc.ExitCode; } catch { }

            lock (_lock)
            {
                if (_process != exitedProc) return;
                _process = null;

                // Exit code 2 indicates GPU reset or DPI change: auto-restart cleanly
                if (_shouldRun && exitCode == 2)
                {
                    StartProcessLocked();
                }
            }

            try { exitedProc.Dispose(); } catch { }
        }

        private void CreateKillOnCloseJob()
        {
            try
            {
                IntPtr job = CreateJobObject(IntPtr.Zero, null);
                if (job == IntPtr.Zero) return;

                var info = new JOBOBJECT_EXTENDED_LIMIT_INFORMATION
                {
                    BasicLimitInformation = new JOBOBJECT_BASIC_LIMIT_INFORMATION
                    {
                        LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_BREAKAWAY_OK
                    }
                };

                int length = Marshal.SizeOf<JOBOBJECT_EXTENDED_LIMIT_INFORMATION>();
                IntPtr ptr = Marshal.AllocHGlobal(length);
                try
                {
                    Marshal.StructureToPtr(info, ptr, false);
                    if (SetInformationJobObject(job, JobObjectExtendedLimitInformation, ptr, (uint)length))
                    {
                        _jobHandle = job;
                    }
                    else
                    {
                        CloseHandle(job);
                    }
                }
                finally
                {
                    Marshal.FreeHGlobal(ptr);
                }
            }
            catch { }
        }

        private const int JobObjectExtendedLimitInformation = 9;
        private const uint JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE = 0x2000;
        private const uint JOB_OBJECT_LIMIT_BREAKAWAY_OK = 0x0800;

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern uint RegisterWindowMessage(string lpString);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern IntPtr FindWindow(string lpClassName, string? lpWindowName);

        private static void AllowForegroundForHost(IntPtr hostHwnd)
        {
            try
            {
                GetWindowThreadProcessId(hostHwnd, out uint pid);
                if (pid != 0) AllowSetForegroundWindow((int)pid);
            }
            catch { }
        }

        [DllImport("user32.dll")]
        private static extern bool PostMessage(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);

        [DllImport("user32.dll")]
        private static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint lpdwProcessId);

        [DllImport("user32.dll")]
        private static extern bool AllowSetForegroundWindow(int dwProcessId);

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
        private static extern IntPtr CreateJobObject(IntPtr lpJobAttributes, string? lpName);

        [DllImport("kernel32.dll")]
        private static extern bool SetInformationJobObject(IntPtr hJob, int infoType, IntPtr lpJobObjectInfo, uint cbJobObjectInfoLength);

        [DllImport("kernel32.dll")]
        private static extern bool AssignProcessToJobObject(IntPtr hJob, IntPtr hProcess);

        [DllImport("kernel32.dll")]
        private static extern bool CloseHandle(IntPtr hObject);

        [StructLayout(LayoutKind.Sequential)]
        private struct IO_COUNTERS
        {
            public ulong ReadOperationCount;
            public ulong WriteOperationCount;
            public ulong OtherOperationCount;
            public ulong ReadTransferCount;
            public ulong WriteTransferCount;
            public ulong OtherTransferCount;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct JOBOBJECT_BASIC_LIMIT_INFORMATION
        {
            public long PerProcessUserTimeLimit;
            public long PerJobUserTimeLimit;
            public uint LimitFlags;
            public UIntPtr MinimumWorkingSetSize;
            public UIntPtr MaximumWorkingSetSize;
            public uint ActiveProcessLimit;
            public UIntPtr Affinity;
            public uint PriorityClass;
            public uint SchedulingClass;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct JOBOBJECT_EXTENDED_LIMIT_INFORMATION
        {
            public JOBOBJECT_BASIC_LIMIT_INFORMATION BasicLimitInformation;
            public IO_COUNTERS IoInfo;
            public UIntPtr ProcessMemoryLimit;
            public UIntPtr JobMemoryLimit;
            public UIntPtr PeakProcessMemoryUsed;
            public UIntPtr PeakJobMemoryUsed;
        }
    }
}
