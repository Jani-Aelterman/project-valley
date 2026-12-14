using Microsoft.UI.Xaml;
using Microsoft.UI;
using System;
using NextValleyDock.Helpers;
using Windows.Graphics;
using System.Runtime.InteropServices;
using Microsoft.Win32;
using System.IO;
using System.Reflection;
using System.Diagnostics;
using System.Text;
using Microsoft.UI.Xaml.Media.Imaging;
using Microsoft.UI.Xaml.Media;
using NAudio.CoreAudioApi;
using Windows.Networking.Connectivity;

namespace NextValleyDock
{
    public sealed partial class MainWindow : WinUIEx.WindowEx
    {
        private DispatcherTimer? dispatcherTimer;

        [DllImport("user32.dll")]
        private static extern uint GetDpiForWindow(IntPtr hwnd);

        [StructLayout(LayoutKind.Sequential)]
        private struct MARGINS { public int Left, Right, Top, Bottom; }

        [DllImport("dwmapi.dll")]
        private static extern int DwmExtendFrameIntoClientArea(IntPtr hWnd, ref MARGINS pMarInset);

        [DllImport("dwmapi.dll", CharSet = CharSet.Unicode, PreserveSig = false)]
        private static extern int DwmSetWindowAttribute(IntPtr hwnd, DWMWINDOWATTRIBUTE dwAttribute, ref uint pvAttribute, uint cbAttribute);

        private enum DWMWINDOWATTRIBUTE : uint
        {
            DWMWA_WINDOW_CORNER_PREFERENCE = 33,
            DWMWA_BORDER_COLOR = 34,
            DWMWA_VISIBLE_FRAME_BORDER_THICKNESS = 37
        }

        private enum DWM_WINDOW_CORNER_PREFERENCE
        {
            DWMWCP_DEFAULT = 0,
            DWMWCP_DONOTROUND = 1,
            DWMWCP_ROUND = 2,
            DWMWCP_ROUNDSMALL = 3
        }

        [DllImport("user32.dll")]
        private static extern int GetWindowLong(IntPtr hwnd, int nIndex);
        [DllImport("user32.dll")]
        private static extern int SetWindowLong(IntPtr hwnd, int nIndex, int dwNewLong);
        private const int GWL_EXSTYLE = -20;
        private const int GWL_STYLE = -16;
        private const int WS_EX_NOREDIRECTIONBITMAP = 0x00200000;
        private const int WS_EX_TOOLWINDOW = 0x00000080;
        private const int WS_EX_APPWINDOW = 0x00040000;
        private const int WS_POPUP = unchecked((int)0x80000000);
        private const int WS_CAPTION = 0x00C00000;
        private const int WS_THICKFRAME = 0x00040000;

        // SetWindowCompositionAttribute for true transparency (same as TranslucentTB)
        private enum AccentState { DISABLED = 0, EnableGradient = 1, EnableBlurBehind = 2, EnableAcrylicBlurBehind = 4, InvalidState = 5 }

        [StructLayout(LayoutKind.Sequential)]
        private struct AccentPolicy { public AccentState AccentState; public int AccentFlags; public int GradientColor; public int AnimationId; }

        [StructLayout(LayoutKind.Sequential)]
        private struct WindowCompositionAttributeData { public int Attribute; public IntPtr Data; public int SizeOfData; }

        // --- Shell_NotifyIcon (PowerToys pattern) ---
        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        private struct NOTIFYICONDATA { public uint cbSize; public IntPtr hWnd; public uint uID; public uint uFlags; public uint uCallbackMessage; public IntPtr hIcon; [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string szTip; }
        [DllImport("shell32.dll")] private static extern bool Shell_NotifyIcon(uint dwMessage, ref NOTIFYICONDATA lpdata);
        private const uint NIM_ADD = 0, NIM_DELETE = 2, NIF_MESSAGE = 1, NIF_ICON = 2, NIF_TIP = 4;
        private const uint WM_APP_TRAY = 0x0401; // WM_USER+1, same as H.NotifyIcon registers
        private const uint WM_RBUTTONUP_TRAY = 0x0205;

        // --- Win32 popup menu ---
        [DllImport("user32.dll")] private static extern IntPtr CreatePopupMenu();
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern bool InsertMenuW(IntPtr hMenu, uint uPos, uint uFlags, UIntPtr uID, string text);
        [DllImport("user32.dll")] private static extern uint TrackPopupMenuEx(IntPtr hmenu, uint fuFlags, int x, int y, IntPtr hwnd, IntPtr lptpm);
        [DllImport("user32.dll")] private static extern bool GetCursorPos(out POINT pt);
        [DllImport("user32.dll")] private static extern bool DestroyMenu(IntPtr hMenu);
        [DllImport("user32.dll")] private static extern bool ClientToScreen(IntPtr hWnd, ref POINT lpPoint);
        [DllImport("user32.dll")] private static extern bool GetWindowRect(IntPtr hWnd, out Helpers.NativeMethods.RECT lpRect);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern IntPtr FindWindow(string lpClassName, string? lpWindowName);
        [StructLayout(LayoutKind.Sequential)] private struct MSG { public IntPtr hwnd; public uint message; public IntPtr wParam; public IntPtr lParam; public uint time; public POINT pt; }
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern bool PeekMessageW(out MSG lpMsg, IntPtr hWnd, uint wMsgFilterMin, uint wMsgFilterMax, uint wRemoveMsg);
        [StructLayout(LayoutKind.Sequential)] private struct POINT { public int X, Y; }
        private const uint MF_BYPOSITION = 0x400, MF_STRING = 0x0, MF_SEPARATOR = 0x800;
        private const uint TPM_BOTTOMALIGN = 0x20, TPM_RETURNCMD = 0x100;
        private const uint IDM_SETTINGS = 1001, IDM_EXIT = 1002;

        // --- WndProc subclassing ---
        private delegate IntPtr WndProcDelegate(IntPtr hwnd, uint msg, IntPtr wParam, IntPtr lParam);
        [DllImport("user32.dll", EntryPoint = "SetWindowLongPtrW")] private static extern IntPtr SetWindowLongPtrW(IntPtr hWnd, int i, IntPtr v);
        [DllImport("user32.dll")] private static extern IntPtr CallWindowProc(IntPtr prev, IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);
        private const int GWLP_WNDPROC = -4;
        private WndProcDelegate? _wndProc;
        private IntPtr _prevWndProc = IntPtr.Zero;

        private IntPtr _popupMenu = IntPtr.Zero;
        private IntPtr _hWnd = IntPtr.Zero;   // main window
        private IntPtr _trayHwnd = IntPtr.Zero; // hidden tray message window
        public IntPtr MessageHwnd => _trayHwnd;
        private Helpers.AcrylicBackdropWindow? _topPanelBackdrop;
        private Helpers.AcrylicBackdropWindow? _dockBackdrop;
        public IntPtr TopPanelBackdropHwnd => _topPanelBackdrop?.Hwnd ?? IntPtr.Zero;
        public IntPtr DockBackdropHwnd => _dockBackdrop?.Hwnd ?? IntPtr.Zero;
        private Microsoft.UI.Xaml.Window? _trayWindow;
        private static string GetAppIconPath() => Path.Combine(AppContext.BaseDirectory, "Assets", "Project-Valley-Logo-Rounded.ico");

        public MainWindow()
        {
            this.InitializeComponent();
            this.Closed += MainWindow_Closed;
            this.AppWindow.SetIcon(GetAppIconPath());

            this.ExtendsContentIntoTitleBar = true;

            this.MinHeight = 16;
            this.MinWidth = 16;

            // Set up the custom dock behavior FIRST (changes presenter)
            SetupDock();
            // Use native in-process C++ Windows.UI.Composition backdrops in NextValleyFluidDock (zero cross-process IPC lag)
            SetupClock();
            SetupForegroundAppTracker();
            SetupStatusIcons();
            SetupWeather();

            // Use custom Desktop Acrylic that stays active even when unfocused (like the Taskbar)
            this.SystemBackdrop = new AlwaysActiveDesktopAcrylic();

            // Load settings and listen for changes
            Helpers.SettingsManager.SettingChanged += OnSettingChanged;
            ApplyPanelSettings();
            ApplyCurrentTheme();

            // Keep the active app name from overlapping the left/right panel sections
            TopBarGrid.Loaded += (_, _) =>
            {
                _legacyPanelLoaded = true;
                if (_pendingLegacySlideIn) StartLegacySlideIn();
            };
            TopBarGrid.SizeChanged += (_, _) => UpdateActiveAppNameMaxWidth();
            WeatherButton.SizeChanged += (_, _) => UpdateActiveAppNameMaxWidth();
            StatusArea.SizeChanged += (_, _) => UpdateActiveAppNameMaxWidth();
            CenterSearchBorder.SizeChanged += (_, _) => UpdateActiveAppNameMaxWidth();
        }

        /// <summary>
        /// The search pill is centered, so it can only grow until it reaches the wider of the
        /// left (weather) or right (status) sections. Cap the app name so it trims with "..." instead.
        /// </summary>
        private void UpdateActiveAppNameMaxWidth()
        {
            const double gap = 12; // breathing room between center pill and side sections

            double contentWidth = TopBarGrid.ActualWidth - TopBarGrid.Padding.Left - TopBarGrid.Padding.Right;
            if (contentWidth <= 0) return;

            double sideWidth = Math.Max(WeatherButton.ActualWidth, StatusArea.ActualWidth) + gap;
            double centerAvailable = contentWidth - 2 * sideWidth;

            // Everything in the center pill except the app name text (search box, icons, paddings)
            double fixedCenterWidth = CenterSearchBorder.ActualWidth - ActiveAppName.ActualWidth;

            double maxText = Math.Max(0, centerAvailable - fixedCenterWidth);
            if (Math.Abs(ActiveAppName.MaxWidth - maxText) > 0.5)
                ActiveAppName.MaxWidth = maxText;
        }

        private void OnSettingChanged(object? sender, string settingName)
        {
            if (settingName == "ShowTopPanel" || settingName == "UseNativeTopPanel" || settingName == "PanelHeight")
            {
                this.DispatcherQueue.TryEnqueue(() =>
                {
                    ApplyPanelSettings();
                    if (!Helpers.SettingsManager.ShowTopPanel || !Helpers.SettingsManager.UseNativeTopPanel)
                    {
                        _topPanelBackdrop?.Hide();
                    }
                });
            }
            else if (settingName == "ShowDock")
            {
                this.DispatcherQueue.TryEnqueue(() =>
                {
                    if (!Helpers.SettingsManager.ShowDock) _dockBackdrop?.Hide();
                });
            }
            else if (settingName == "DockCorners")
            {
                this.DispatcherQueue.TryEnqueue(() => _dockBackdrop?.UpdateCorners(Helpers.SettingsManager.DockCorners));
            }
            else if (settingName == "Theme")
            {
                this.DispatcherQueue.TryEnqueue(() => ApplyCurrentTheme());
            }
        }

        private void ApplyCurrentTheme()
        {
            try
            {
                var theme = Helpers.SettingsManager.GetResolvedTheme();
                ThemeRoot.RequestedTheme = theme;
                if (_trayWindow?.Content is FrameworkElement tfe) tfe.RequestedTheme = theme;
                if (_quickSettingsWindow != null && _quickSettingsWindow.Content is FrameworkElement qfe) qfe.RequestedTheme = theme;
                
                if (this.SystemBackdrop is Helpers.AlwaysActiveDesktopAcrylic backdrop)
                {
                    backdrop.UpdateTheme();
                }
                _topPanelBackdrop?.UpdateTheme();
                _dockBackdrop?.UpdateTheme();
            }
            catch (Exception ex)
            {
                System.IO.File.AppendAllText("theme_crash.log", "MainWindow Theme crash: " + ex.ToString() + "\n");
            }
        }

        public void EnsurePanelVisibility() => ApplyPanelSettings();

        private bool _legacyPanelLoaded = false;
        private bool _pendingLegacySlideIn = false;
        private Microsoft.UI.Dispatching.DispatcherQueueTimer? _legacySlideTimer;
        private int _legacyTargetTop = 0;
        private int _legacyPanelHeight = 32;
        private int _legacyPanelWidth = 1920;
        private DateTime _legacySlideStart;

        private void StartLegacySlideIn()
        {
            _pendingLegacySlideIn = false;
            _legacySlideTimer?.Stop();
            _legacySlideStart = DateTime.UtcNow;
            this.AppWindow.MoveAndResize(new RectInt32(0, _legacyTargetTop - _legacyPanelHeight, _legacyPanelWidth, _legacyPanelHeight));
            this.AppWindow.Show();

            if (_legacySlideTimer == null)
            {
                _legacySlideTimer = this.DispatcherQueue.CreateTimer();
                _legacySlideTimer.Interval = TimeSpan.FromMilliseconds(16);
                _legacySlideTimer.Tick += (_, _) =>
                {
                    double u = Math.Clamp((DateTime.UtcNow - _legacySlideStart).TotalSeconds / 0.26, 0.0, 1.0);
                    double eased = 1.0 - Math.Pow(1.0 - u, 3.5);
                    int y = _legacyTargetTop - (int)Math.Round(_legacyPanelHeight * (1.0 - eased));
                    this.AppWindow.MoveAndResize(new RectInt32(0, y, _legacyPanelWidth, _legacyPanelHeight));
                    if (u >= 1.0)
                    {
                        _legacySlideTimer?.Stop();
                    }
                };
            }
            _legacySlideTimer.Start();
        }

        private void ApplyPanelSettings()
        {
            bool showLegacy = Helpers.SettingsManager.ShowTopPanel && !Helpers.SettingsManager.UseNativeTopPanel;
            if (showLegacy)
            {
                UpdateDockPosition();
                if (_legacyPanelLoaded)
                {
                    StartLegacySlideIn();
                }
                else
                {
                    _pendingLegacySlideIn = true;
                    this.AppWindow.MoveAndResize(new RectInt32(0, _legacyTargetTop - _legacyPanelHeight, _legacyPanelWidth, _legacyPanelHeight));
                    this.AppWindow.Show();
                }
            }
            else
            {
                _legacySlideTimer?.Stop();
                _pendingLegacySlideIn = false;
                UnregisterAppBar();
                this.AppWindow.Hide();
            }
        }
        private Views.SettingsWindow? _settingsWindow;
        private Views.QuickSettingsWindow? _quickSettingsWindow;

        private const uint WM_DISPLAYCHANGE = 0x007E;
        private const uint WM_DPICHANGED = 0x02E0;
        private const uint WM_SETTINGCHANGE = 0x001A;

        // Custom WndProc: intercepts tray icon right-click notification (runs on UI thread)
        private IntPtr CustomWndProc(IntPtr hwnd, uint msg, IntPtr wParam, IntPtr lParam)
        {
            if (msg == WM_APP_TRAY && ((uint)lParam.ToInt32() & 0xFFFF) == WM_RBUTTONUP_TRAY)
            {
                GetCursorPos(out var pos);
                // TrackPopupMenuEx runs its own modal loop — safe to call directly on UI thread
                uint cmd = TrackPopupMenuEx(_popupMenu, TPM_BOTTOMALIGN | TPM_RETURNCMD, pos.X, pos.Y, hwnd, IntPtr.Zero);
                if (cmd == IDM_SETTINGS) OpenSettings();
                else if (cmd == IDM_EXIT) Application.Current.Exit();
                return IntPtr.Zero;
            }
            if (msg == Helpers.FluidDockService.WmOpenSettings && Helpers.FluidDockService.WmOpenSettings != 0)
            {
                OpenSettings();
                return IntPtr.Zero;
            }
            if (msg == Helpers.FluidDockService.WmExitApp && Helpers.FluidDockService.WmExitApp != 0)
            {
                Helpers.FluidDockService.Instance.Stop();
                Application.Current.Exit();
                return IntPtr.Zero;
            }
            if (msg == Helpers.FluidDockService.WmPositionChanged && Helpers.FluidDockService.WmPositionChanged != 0)
            {
                Helpers.SettingsManager.NotifyExternalSettingChanged("DockPositionExternal");
                return IntPtr.Zero;
            }
            if (msg == Helpers.FluidDockService.WmTrayClosed && Helpers.FluidDockService.WmTrayClosed != 0)
            {
                _isTrayOpen = false;
                _lastTrayCloseTime = DateTime.Now;
                AnimateChevron(0);
                return IntPtr.Zero;
            }
            if (msg == Helpers.FluidDockService.WmActionCenterClosed && Helpers.FluidDockService.WmActionCenterClosed != 0)
            {
                _lastActionCenterCloseTime = DateTime.Now;
                return IntPtr.Zero;
            }
            if (msg == Helpers.FluidDockService.WmSyncTopBackdrop && Helpers.FluidDockService.WmSyncTopBackdrop != 0)
            {
                while (PeekMessageW(out var next, hwnd, msg, msg, 0x0001))
                {
                    wParam = next.wParam;
                    lParam = next.lParam;
                }
                ulong wp = (ulong)wParam.ToInt64();
                ulong lp = (ulong)lParam.ToInt64();
                int x = unchecked((int)(uint)(wp >> 32));
                int y = unchecked((int)(uint)(wp & 0xFFFFFFFF));
                int w = unchecked((int)(uint)(lp >> 32));
                int h = unchecked((int)(uint)(lp & 0xFFFFFFFF));
                if (_topPanelBackdrop != null && _topPanelBackdrop.Sync(x, y, w, h))
                {
                    Helpers.FluidDockService.Instance.RaiseOverlays();
                }
                return IntPtr.Zero;
            }
            if (msg == Helpers.FluidDockService.WmSyncDockBackdrop && Helpers.FluidDockService.WmSyncDockBackdrop != 0)
            {
                while (PeekMessageW(out var next, hwnd, msg, msg, 0x0001))
                {
                    wParam = next.wParam;
                    lParam = next.lParam;
                }
                ulong wp = (ulong)wParam.ToInt64();
                ulong lp = (ulong)lParam.ToInt64();
                int x = unchecked((int)(uint)(wp >> 32));
                int y = unchecked((int)(uint)(wp & 0xFFFFFFFF));
                int w = unchecked((int)(uint)(lp >> 32));
                int h = unchecked((int)(uint)(lp & 0xFFFFFFFF));
                if (_dockBackdrop != null && _dockBackdrop.Sync(x, y, w, h))
                {
                    Helpers.FluidDockService.Instance.RaiseOverlays();
                }
                return IntPtr.Zero;
            }
            if (msg == WM_DISPLAYCHANGE || msg == WM_DPICHANGED || msg == WM_SETTINGCHANGE)
            {
                // Give Windows Shell a brief moment to stabilize the Work Area before querying
                var timer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(500) };
                timer.Tick += (s, e) => {
                    timer.Stop();
                    UpdateDockPosition();
                    if (Helpers.SettingsManager.Theme == "System")
                    {
                        Helpers.SettingsManager.NotifyThemeChanged();
                    }
                };
                timer.Start();
            }
            return CallWindowProc(_prevWndProc, hwnd, msg, wParam, lParam);
        }

        private void OpenSettings()
        {
            if (_settingsWindow == null)
            {
                _settingsWindow = new Views.SettingsWindow();
                // Icon is set inside SettingsWindow constructor
                _settingsWindow.Closed += (s, args) => _settingsWindow = null;
            }
            _settingsWindow.Activate();
            WinUIEx.WindowExtensions.SetForegroundWindow(_settingsWindow);
            WinUIEx.WindowExtensions.CenterOnScreen(_settingsWindow);
        }

        private void MainWindow_Closed(object sender, WindowEventArgs args)
        {
            if (_foregroundHook != IntPtr.Zero) UnhookWinEvent(_foregroundHook);

            // Clean up tray icon and menu
            if (_trayHwnd != IntPtr.Zero)
            {
                var nid = new NOTIFYICONDATA { cbSize = (uint)Marshal.SizeOf<NOTIFYICONDATA>(), hWnd = _trayHwnd, uID = 1 };
                Shell_NotifyIcon(NIM_DELETE, ref nid);
            }
            if (_popupMenu != IntPtr.Zero) DestroyMenu(_popupMenu);
            _topPanelBackdrop?.Close();
            _dockBackdrop?.Close();
            _trayWindow?.Close();
            UnregisterAppBar();
            Helpers.FluidDockService.Instance.Stop();
            Helpers.TaskbarManager.Show();
        }

        private void SetupDock()
        {
            var appWindow = this.AppWindow;
            
            // Hide from taskbar and Alt-Tab
            try
            {
                appWindow.IsShownInSwitchers = false;
            }
            catch { }

            var presenter = appWindow.Presenter as Microsoft.UI.Windowing.OverlappedPresenter;
            if (presenter != null)
            {
                presenter.IsMaximizable = false;
                presenter.IsMinimizable = false;
                presenter.IsResizable = false;
                presenter.SetBorderAndTitleBar(false, false);
            }

            // Get HWND and DPI
            IntPtr hWnd = Microsoft.UI.Win32Interop.GetWindowFromWindowId(appWindow.Id);
            uint dpi = GetDpiForWindow(hWnd);
            double scale = dpi / 96.0;

            // Remove native window styles that create invisible border hitboxes (which cause overlap)
            int style = GetWindowLong(hWnd, GWL_STYLE);
            style &= ~(WS_CAPTION | WS_THICKFRAME);
            style |= WS_POPUP;
            SetWindowLong(hWnd, GWL_STYLE, style);

            // Mark top panel as a tool window so it is treated as part of the desktop and never appears in Alt+Tab or the dock
            int exStyle = GetWindowLong(hWnd, GWL_EXSTYLE);
            exStyle |= WS_EX_TOOLWINDOW;
            exStyle &= ~WS_EX_APPWINDOW;
            SetWindowLong(hWnd, GWL_EXSTYLE, exStyle);

            // Screen dimensions
            var displayArea = Microsoft.UI.Windowing.DisplayArea.GetFromWindowId(appWindow.Id, Microsoft.UI.Windowing.DisplayAreaFallback.Primary);

            // Remove the corners and frame
            try {
                var attribute = DWMWINDOWATTRIBUTE.DWMWA_WINDOW_CORNER_PREFERENCE;
                var preference = (uint)DWM_WINDOW_CORNER_PREFERENCE.DWMWCP_DONOTROUND;
                DwmSetWindowAttribute(hWnd, attribute, ref preference, sizeof(uint));

                // Remove the default white 1px Windows 11 border (DWMWA_COLOR_NONE)
                var borderAttr = DWMWINDOWATTRIBUTE.DWMWA_BORDER_COLOR;
                uint borderColor = 0xFFFFFFFE; 
                DwmSetWindowAttribute(hWnd, borderAttr, ref borderColor, sizeof(uint));
            } catch { }

            // Create a hidden tray message window (CmdPal pattern — subclass a separate Window)
            _hWnd = hWnd;
            _trayWindow = new Microsoft.UI.Xaml.Window();
            _trayWindow.AppWindow.SetIcon(GetAppIconPath());
            if (_trayWindow.Content is FrameworkElement tfe) tfe.RequestedTheme = Helpers.SettingsManager.GetResolvedTheme();
            _trayHwnd = Microsoft.UI.Win32Interop.GetWindowFromWindowId(_trayWindow.AppWindow.Id);

            // Subclass the tray window's WndProc (separate window is subclassable; main window may not be)
            _wndProc = CustomWndProc;
            _prevWndProc = SetWindowLongPtrW(_trayHwnd, GWLP_WNDPROC, Marshal.GetFunctionPointerForDelegate(_wndProc));

            _popupMenu = CreatePopupMenu();
            InsertMenuW(_popupMenu, 0, MF_BYPOSITION | MF_STRING, (UIntPtr)IDM_SETTINGS, "Settings");
            InsertMenuW(_popupMenu, 1, MF_BYPOSITION | MF_SEPARATOR, UIntPtr.Zero, "");
            InsertMenuW(_popupMenu, 2, MF_BYPOSITION | MF_STRING, (UIntPtr)IDM_EXIT, "Exit");

            // Load tray icon from branding assets
            IntPtr hIcon = System.Drawing.SystemIcons.Application.Handle;
            try
            {
                string iconPath = System.IO.Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "Assets", "Project-Valley-Logo-Rounded.png");
                if (System.IO.File.Exists(iconPath))
                {
                    using var bmp = new System.Drawing.Bitmap(iconPath);
                    hIcon = bmp.GetHicon();
                }
            }
            catch { }

            // Register Shell_NotifyIcon with tray window's HWND as callback
            var nid = new NOTIFYICONDATA
            {
                cbSize = (uint)Marshal.SizeOf<NOTIFYICONDATA>(),
                hWnd = _trayHwnd,
                uID = 1,
                uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP,
                uCallbackMessage = WM_APP_TRAY,
                hIcon = hIcon,
                szTip = "Project Valley"
            };
            Shell_NotifyIcon(NIM_ADD, ref nid);

            // Calculate height in physical pixels 
            // Reduced to 64 for a slimmer look, compatible with 40px search bar
            UpdateDockPosition();
        }

        private void UpdateDockPosition()
        {
            var appWindow = this.AppWindow;
            IntPtr hWnd = Microsoft.UI.Win32Interop.GetWindowFromWindowId(appWindow.Id);
            uint dpi = GetDpiForWindow(hWnd);
            double scale = dpi / 96.0;
            var displayArea = Microsoft.UI.Windowing.DisplayArea.GetFromWindowId(appWindow.Id, Microsoft.UI.Windowing.DisplayAreaFallback.Primary);

            double logicalHeight = Helpers.SettingsManager.PanelHeight;
            if (logicalHeight < 32 || logicalHeight > 128) logicalHeight = 32;            int dockHeight = (int)Math.Ceiling(logicalHeight * scale);
            int screenWidth = displayArea.OuterBounds.Width;
            // Register as AppBar and resize window IF legacy WinUI3 top panel is enabled
            if (Helpers.SettingsManager.ShowTopPanel && !Helpers.SettingsManager.UseNativeTopPanel)
            {
                RegisterAppBar(hWnd, screenWidth, dockHeight, appWindow);
            }
            else
            {
                // Resize anyway so if the user shows it manually via WinUIEx tools it has a size, 
                // but don't call RegisterAppBar which moves the Work Area.
                appWindow.MoveAndResize(new RectInt32(0, 0, screenWidth, dockHeight));
            }
        }

        private void RegisterAppBar(IntPtr hWnd, int width, int height, Microsoft.UI.Windowing.AppWindow appWindow)
        {
            NativeMethods.APPBARDATA abd = new NativeMethods.APPBARDATA();
            abd.cbSize = Marshal.SizeOf(typeof(NativeMethods.APPBARDATA));
            abd.hWnd = hWnd;

            // Register
            NativeMethods.SHAppBarMessage(NativeMethods.ABM_NEW, ref abd);

            // Set Position
            abd.uEdge = NativeMethods.ABE_TOP;
            abd.rc.left = 0;
            abd.rc.top = 0;
            abd.rc.right = width;
            abd.rc.bottom = height;

            NativeMethods.SHAppBarMessage(NativeMethods.ABM_QUERYPOS, ref abd);

            // Ensure height remains exactly what we requested
            abd.rc.bottom = abd.rc.top + height;

            NativeMethods.SHAppBarMessage(NativeMethods.ABM_SETPOS, ref abd);

            _legacyTargetTop = abd.rc.top;
            _legacyPanelWidth = abd.rc.right - abd.rc.left;
            _legacyPanelHeight = abd.rc.bottom - abd.rc.top;
            // Keep offscreen until XAML finishes loading to avoid flashing a black panel at startup
            int initTop = _legacyPanelLoaded ? _legacyTargetTop : (_legacyTargetTop - _legacyPanelHeight);
            appWindow.MoveAndResize(new RectInt32(abd.rc.left, initTop, _legacyPanelWidth, _legacyPanelHeight));
        }

        private void UnregisterAppBar()
        {
            IntPtr hWnd = Microsoft.UI.Win32Interop.GetWindowFromWindowId(this.AppWindow.Id);
            NativeMethods.APPBARDATA abd = new NativeMethods.APPBARDATA();
            abd.cbSize = Marshal.SizeOf(typeof(NativeMethods.APPBARDATA));
            abd.hWnd = hWnd;
            NativeMethods.SHAppBarMessage(NativeMethods.ABM_REMOVE, ref abd);
        }

        private IntPtr _lastForegroundHwnd = IntPtr.Zero;

        [DllImport("user32.dll")]
        private static extern IntPtr GetForegroundWindow();

        [DllImport("user32.dll")]
        private static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint lpdwProcessId);

        [DllImport("user32.dll", CharSet = CharSet.Auto, SetLastError = true)]
        private static extern int GetWindowText(IntPtr hWnd, StringBuilder lpString, int nMaxCount);

        private WinEventDelegate? _foregroundDelegate;
        private IntPtr _foregroundHook = IntPtr.Zero;

        private delegate void WinEventDelegate(IntPtr hWinEventHook, uint eventType, IntPtr hwnd, int idObject, int idChild, uint dwEventThread, uint dwmsEventTime);

        [DllImport("user32.dll")]
        private static extern IntPtr SetWinEventHook(uint eventMin, uint eventMax, IntPtr hmodWinEventProc, WinEventDelegate lpfnWinEventProc, uint idProcess, uint idThread, uint dwFlags);

        [DllImport("user32.dll")]
        private static extern bool UnhookWinEvent(IntPtr hWinEventHook);

        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern IntPtr OpenProcess(uint dwDesiredAccess, bool bInheritHandle, uint dwProcessId);

        [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
        private static extern bool QueryFullProcessImageName(IntPtr hProcess, uint dwFlags, StringBuilder lpExeName, ref uint lpdwSize);

        [DllImport("kernel32.dll")]
        private static extern bool CloseHandle(IntPtr hObject);

        private const uint EVENT_SYSTEM_FOREGROUND = 3;
        private const uint WINEVENT_OUTOFCONTEXT = 0;
        private const uint PROCESS_QUERY_LIMITED_INFORMATION = 0x1000;

        private void SetupForegroundAppTracker()
        {
            _foregroundDelegate = new WinEventDelegate(WinEventProc);
            _foregroundHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, IntPtr.Zero, _foregroundDelegate, 0, 0, WINEVENT_OUTOFCONTEXT);
            UpdateForegroundApp(GetForegroundWindow());
        }

        private void WinEventProc(IntPtr hWinEventHook, uint eventType, IntPtr hwnd, int idObject, int idChild, uint dwEventThread, uint dwmsEventTime)
        {
            if (eventType == EVENT_SYSTEM_FOREGROUND)
            {
                UpdateForegroundApp(hwnd);
            }
        }

        private async void UpdateForegroundApp(IntPtr hwnd)
        {
            if (hwnd == IntPtr.Zero || hwnd == _hWnd || hwnd == _lastForegroundHwnd) return;
            _lastForegroundHwnd = hwnd;

            GetWindowThreadProcessId(hwnd, out uint pid);
            if (pid == 0) return;

            var sb = new StringBuilder(256);
            GetWindowText(hwnd, sb, 256);
            string windowTitle = sb.ToString();

            // Background task for icon extraction & lockbits coloring
            var result = await System.Threading.Tasks.Task.Run(() =>
            {
                string appName = windowTitle;
                string exePath = string.Empty;

                IntPtr hProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, pid);
                if (hProcess != IntPtr.Zero)
                {
                    uint size = 1024;
                    var pathBuffer = new StringBuilder(1024);
                    if (QueryFullProcessImageName(hProcess, 0, pathBuffer, ref size))
                    {
                        exePath = pathBuffer.ToString();
                        if (string.IsNullOrWhiteSpace(appName)) appName = Path.GetFileNameWithoutExtension(exePath);
                    }
                    else
                    {
                        try { appName = string.IsNullOrWhiteSpace(appName) ? Process.GetProcessById((int)pid).ProcessName : appName; } catch { }
                    }
                    CloseHandle(hProcess);
                }

                if (string.IsNullOrWhiteSpace(appName)) appName = "Unknown";

                byte[]? iconStream = null;
                Windows.UI.Color domColor = Windows.UI.Color.FromArgb(255, 128, 128, 128);

                if (!string.IsNullOrWhiteSpace(exePath) && File.Exists(exePath))
                {
                    try
                    {
                        var extractor = System.Drawing.Icon.ExtractAssociatedIcon(exePath);
                        if (extractor != null)
                        {
                            using var bmp = extractor.ToBitmap();
                            domColor = GetDominantColor(bmp);

                            using var ms = new MemoryStream();
                            bmp.Save(ms, System.Drawing.Imaging.ImageFormat.Png);
                            iconStream = ms.ToArray();
                        }
                    }
                    catch { } 
                }

                return new { AppName = appName, IconBytes = iconStream, Color = domColor };
            });

            ActiveAppName.Text = result.AppName;
            ActiveAppIconContainer.Background = new SolidColorBrush(result.Color);

            if (result.IconBytes != null)
            {
                using var ms = new MemoryStream(result.IconBytes);
                var bitmapImage = new BitmapImage();
                await bitmapImage.SetSourceAsync(ms.AsRandomAccessStream());
                ActiveAppIcon.Source = bitmapImage;
            }
            else
            {
                ActiveAppIcon.Source = new BitmapImage(new Uri("ms-appx:///Assets/Project-Valley-Logo-Rounded.png"));
            }
        }

        private Windows.UI.Color GetDominantColor(System.Drawing.Bitmap bmp)
        {
            long r = 0, g = 0, b = 0;
            int count = 0;
            
            var data = bmp.LockBits(new System.Drawing.Rectangle(0, 0, bmp.Width, bmp.Height), System.Drawing.Imaging.ImageLockMode.ReadOnly, System.Drawing.Imaging.PixelFormat.Format32bppArgb);
            int bytes = Math.Abs(data.Stride) * bmp.Height;
            byte[] rgbValues = new byte[bytes];
            Marshal.Copy(data.Scan0, rgbValues, 0, bytes);
            bmp.UnlockBits(data);

            for (int i = 0; i < bytes; i += 4)
            {
                if (rgbValues[i + 3] > 20)
                {
                    b += rgbValues[i];
                    g += rgbValues[i + 1];
                    r += rgbValues[i + 2];
                    count++;
                }
            }
            if (count == 0) return Windows.UI.Color.FromArgb(255, 128, 128, 128);
            return Windows.UI.Color.FromArgb(255, (byte)(r / count), (byte)(g / count), (byte)(b / count));
        }

        [DllImport("user32.dll")]
        private static extern void keybd_event(byte bVk, byte bScan, uint dwFlags, UIntPtr dwExtraInfo);
        
        private const byte VK_LWIN = 0x5B;
        private const uint KEYEVENTF_KEYUP = 0x0002;

        private void SimulateWinKey(byte key)
        {
            keybd_event(VK_LWIN, 0, 0, UIntPtr.Zero);
            keybd_event(key, 0, 0, UIntPtr.Zero);
            keybd_event(key, 0, KEYEVENTF_KEYUP, UIntPtr.Zero);
            keybd_event(VK_LWIN, 0, KEYEVENTF_KEYUP, UIntPtr.Zero);
        }

        private void OpenWidgets(object sender, RoutedEventArgs e) => SimulateWinKey(0x57); // Win + W
        private DateTime _lastActionCenterCloseTime = DateTime.MinValue;

        private void OpenActionCenter(object sender, RoutedEventArgs e)
        {
            if (!Helpers.SettingsManager.UseCustomActionCenter)
            {
                SimulateWinKey(0x41); // Win + A
                return;
            }

            if ((DateTime.Now - _lastActionCenterCloseTime).TotalMilliseconds < 250)
            {
                return;
            }

            if (Helpers.SettingsManager.UseNativeActionCenter)
            {
                if (_quickSettingsWindow != null)
                {
                    _quickSettingsWindow.Close();
                    _quickSettingsWindow = null;
                }

                try
                {
                    IntPtr hWnd = Microsoft.UI.Win32Interop.GetWindowFromWindowId(this.AppWindow.Id);
                    uint dpi = GetDpiForWindow(hWnd);
                    double scale = dpi / 96.0;

                    var btn = (sender as FrameworkElement) ?? QuickSettingsButton;
                    var transform = btn.TransformToVisual(this.Content);
                    var btnTopLeft = transform.TransformPoint(new Windows.Foundation.Point(0, 0));
                    POINT pt = new POINT
                    {
                        X = (int)Math.Round(btnTopLeft.X * scale),
                        Y = (int)Math.Round(btnTopLeft.Y * scale)
                    };
                    ClientToScreen(hWnd, ref pt);
                    int anchorX = pt.X + (int)Math.Round(btn.ActualWidth * scale / 2.0);
                    int anchorY = pt.Y + (int)Math.Round((btn.ActualHeight + 8) * scale);
                    if (Helpers.SettingsManager.ShowTopPanel && GetWindowRect(hWnd, out var panelRect))
                    {
                        anchorY = panelRect.bottom + (int)Math.Round(8 * scale);
                    }

                    if (Helpers.FluidDockService.Instance.ToggleActionCenterPopup(anchorX, anchorY, _trayHwnd))
                    {
                        return;
                    }
                }
                catch { }
            }

            if (_quickSettingsWindow != null)
            {
                _quickSettingsWindow.Close();
                _quickSettingsWindow = null;
                return;
            }

            _quickSettingsWindow = new Views.QuickSettingsWindow();
            _quickSettingsWindow.Closed += (s, ev) =>
            {
                _quickSettingsWindow = null;
                _lastActionCenterCloseTime = DateTime.Now;
            };

            PositionQuickSettingsWindow((sender as FrameworkElement) ?? QuickSettingsButton);

            _quickSettingsWindow.Activate();
            WinUIEx.WindowExtensions.SetForegroundWindow(_quickSettingsWindow);
        }

        private void PositionQuickSettingsWindow(FrameworkElement button)
        {
            if (_quickSettingsWindow == null) return;
            var appWindow = _quickSettingsWindow.AppWindow;
            if (appWindow == null) return;

            try
            {
                IntPtr hWnd = Microsoft.UI.Win32Interop.GetWindowFromWindowId(this.AppWindow.Id);
                uint dpi = GetDpiForWindow(hWnd);
                double scale = dpi / 96.0;

                double btnWidthDips = button.ActualWidth;
                double btnHeightDips = button.ActualHeight;

                var transform = button.TransformToVisual(this.Content);
                var btnTopLeft = transform.TransformPoint(new Windows.Foundation.Point(0, 0));

                POINT pt = new POINT
                {
                    X = (int)Math.Round(btnTopLeft.X * scale),
                    Y = (int)Math.Round(btnTopLeft.Y * scale)
                };
                ClientToScreen(hWnd, ref pt);

                int btnWidthPx = (int)Math.Round(btnWidthDips * scale);
                int btnHeightPx = (int)Math.Round(btnHeightDips * scale);
                int btnRightPx = pt.X + btnWidthPx;
                int btnBottomPx = pt.Y + btnHeightPx;
                int btnCenterXPx = pt.X + (btnWidthPx / 2);

                var displayArea = Microsoft.UI.Windowing.DisplayArea.GetFromPoint(
                    new Windows.Graphics.PointInt32(btnCenterXPx, pt.Y),
                    Microsoft.UI.Windowing.DisplayAreaFallback.Primary);
                var workArea = displayArea.WorkArea;

                int windowWidthDips = (int)Math.Round(_quickSettingsWindow.Width > 0 ? _quickSettingsWindow.Width : 360);
                int windowHeightDips = (int)Math.Round(_quickSettingsWindow.Height > 0 ? _quickSettingsWindow.Height : 322);
                int windowWidthPx = (int)Math.Round(windowWidthDips * scale);
                int windowHeightPx = (int)Math.Round(windowHeightDips * scale);

                int margin = (int)Math.Round(12 * scale);
                int minX = workArea.X + margin;
                int maxX = workArea.X + workArea.Width - windowWidthPx - margin;

                // Center horizontally relative to the trigger button
                int x = btnCenterXPx - (windowWidthPx / 2);
                x = Math.Clamp(x, minX, maxX);

                int gap = (int)Math.Round(8 * scale);
                int panelBottom = btnBottomPx;
                if (Helpers.SettingsManager.ShowTopPanel && GetWindowRect(hWnd, out var panelRect))
                {
                    panelBottom = panelRect.bottom;
                }
                int y = panelBottom + gap;

                if (y + windowHeightPx > workArea.Y + workArea.Height - margin)
                {
                    y = workArea.Y + workArea.Height - windowHeightPx - margin;
                }

                appWindow.MoveAndResize(new Windows.Graphics.RectInt32(x, y, windowWidthPx, windowHeightPx));
            }
            catch (Exception ex)
            {
                System.Diagnostics.Debug.WriteLine($"[MainWindow] PositionQuickSettingsWindow error: {ex}");
            }
        }

        private DateTime _lastTrayCloseTime = DateTime.MinValue;
        private bool _isTrayOpen = false;

        private async void OpenTrayMenu(object sender, RoutedEventArgs e)
        {
            if (!Helpers.SettingsManager.UseCustomTrayMenu)
            {
                SimulateWinKey(0x42); // Win + B
                await Task.Delay(100);
                keybd_event(0x0D, 0, 0, UIntPtr.Zero); // Enter
                keybd_event(0x0D, 0, KEYEVENTF_KEYUP, UIntPtr.Zero);
                return;
            }

            if ((DateTime.Now - _lastTrayCloseTime).TotalMilliseconds < 250)
            {
                return;
            }

            try
            {
                IntPtr hWnd = Microsoft.UI.Win32Interop.GetWindowFromWindowId(this.AppWindow.Id);
                uint dpi = GetDpiForWindow(hWnd);
                double scale = dpi / 96.0;

                int anchorX = 0;
                int anchorY = (int)Math.Round((Helpers.SettingsManager.PanelHeight + 8) * scale);

                if (sender is FrameworkElement btn)
                {
                    var transform = btn.TransformToVisual(this.Content);
                    var btnTopLeft = transform.TransformPoint(new Windows.Foundation.Point(0, 0));
                    POINT pt = new POINT
                    {
                        X = (int)Math.Round(btnTopLeft.X * scale),
                        Y = (int)Math.Round(btnTopLeft.Y * scale)
                    };
                    ClientToScreen(hWnd, ref pt);
                    int btnWidthPx = (int)Math.Round(btn.ActualWidth * scale);
                    anchorX = pt.X + (btnWidthPx / 2);

                    if (Helpers.SettingsManager.ShowTopPanel && GetWindowRect(hWnd, out var panelRect))
                    {
                        anchorY = panelRect.bottom + (int)Math.Round(8 * scale);
                    }
                    else
                    {
                        anchorY = pt.Y + (int)Math.Round((btn.ActualHeight + 8) * scale);
                    }
                }

                if (Helpers.FluidDockService.Instance.ToggleTrayPopup(anchorX, anchorY, _trayHwnd))
                {
                    _isTrayOpen = !_isTrayOpen;
                    AnimateChevron(_isTrayOpen ? 180 : 0);
                }
            }
            catch (Exception ex)
            {
                System.Diagnostics.Debug.WriteLine($"[MainWindow] OpenTrayMenu error: {ex}");
            }
        }

        private void AnimateChevron(double targetAngle)
        {
            var storyboard = new Microsoft.UI.Xaml.Media.Animation.Storyboard();
            var animation = new Microsoft.UI.Xaml.Media.Animation.DoubleAnimation
            {
                To = targetAngle,
                Duration = new Duration(TimeSpan.FromMilliseconds(200)),
                EnableDependentAnimation = true
            };
            Microsoft.UI.Xaml.Media.Animation.Storyboard.SetTarget(animation, TrayChevronRotation);
            Microsoft.UI.Xaml.Media.Animation.Storyboard.SetTargetProperty(animation, "Angle");
            storyboard.Children.Add(animation);
            storyboard.Begin();
        }

        private void OpenCalendar(object sender, RoutedEventArgs e) => SimulateWinKey(0x4E); // Win + N


        [StructLayout(LayoutKind.Sequential)]
        private struct SYSTEM_POWER_STATUS
        {
            public byte ACLineStatus;
            public byte BatteryFlag;
            public byte BatteryLifePercent;
            public byte SystemStatusFlag;
            public int BatteryLifeTime;
            public int BatteryFullLifeTime;
        }

        [DllImport("kernel32.dll")]
        private static extern bool GetSystemPowerStatus(out SYSTEM_POWER_STATUS sps);

        private DispatcherTimer? _weatherTimer;

        private void SetupWeather()
        {
            var dispatcher = this.DispatcherQueue;
            // Initial fetch
            System.Threading.Tasks.Task.Run(() => UpdateWeatherAsync(dispatcher));

            // Update every 30 minutes
            _weatherTimer = new DispatcherTimer { Interval = TimeSpan.FromMinutes(30) };
            _weatherTimer.Tick += (s, e) => System.Threading.Tasks.Task.Run(() => UpdateWeatherAsync(dispatcher));
            _weatherTimer.Start();
        }

        private async System.Threading.Tasks.Task UpdateWeatherAsync(Microsoft.UI.Dispatching.DispatcherQueue dispatcher)
        {
            try
            {
                using var client = new System.Net.Http.HttpClient();
                // Add an explicit user agent to avoid geoblocking or being flagged as a generic bot scraper.
                client.DefaultRequestHeaders.Add("User-Agent", "NextValleyDock/1.0");

                string latitude = Helpers.SettingsManager.Latitude;
                string longitude = Helpers.SettingsManager.Longitude;

                // Auto-detect the location based on IP if the user hasn't set one up yet.
                if (string.IsNullOrWhiteSpace(latitude) || string.IsNullOrWhiteSpace(longitude))
                {
                    try
                    {
                        var geoResponse = await client.GetAsync("https://get.geojs.io/v1/ip/geo.json");
                        if (geoResponse.IsSuccessStatusCode)
                        {
                            var geoJsonString = await geoResponse.Content.ReadAsStringAsync();
                            var geoJson = System.Text.Json.JsonDocument.Parse(geoJsonString);
                            latitude = geoJson.RootElement.GetProperty("latitude").GetString() ?? "50.8503";
                            longitude = geoJson.RootElement.GetProperty("longitude").GetString() ?? "4.3517";

                            // Cache the detected values in Settings so we only do this once
                            Helpers.SettingsManager.Latitude = latitude;
                            Helpers.SettingsManager.Longitude = longitude;
                        }
                        else
                        {
                            latitude = "50.8503"; // Failover coordinates
                            longitude = "4.3517";
                        }
                    }
                    catch
                    {
                        latitude = "50.8503";
                        longitude = "4.3517";
                    }
                }

                // InvariantCulture conversion to string just to be safe if a comma was stored
                latitude = latitude.Replace(",", ".");
                longitude = longitude.Replace(",", ".");

                var url = $"https://api.open-meteo.com/v1/forecast?latitude={latitude}&longitude={longitude}&current_weather=true";
                var response = await client.GetAsync(url);
                response.EnsureSuccessStatusCode();

                var jsonString = await response.Content.ReadAsStringAsync();
                var json = System.Text.Json.JsonDocument.Parse(jsonString);

                if (json.RootElement.TryGetProperty("current_weather", out var currentWeather))
                {
                    double temp = currentWeather.GetProperty("temperature").GetDouble();
                    int roundedTemp = (int)Math.Round(temp, MidpointRounding.AwayFromZero);
                    int weatherCode = currentWeather.GetProperty("weathercode").GetInt32();

                    var (icon, desc, color) = GetWeatherDisplayInfo(weatherCode);

                    dispatcher.TryEnqueue(() =>
                    {
                        WeatherTempTextBlock.Text = $"{roundedTemp}°C";
                        WeatherDescTextBlock.Text = desc;
                        WeatherIcon.Source = new Microsoft.UI.Xaml.Media.Imaging.BitmapImage(new Uri(icon));
                    });
                }
            }
            catch (Exception ex)
            {
                System.Diagnostics.Debug.WriteLine($"Error fetching weather: {ex.Message}");
                Console.WriteLine($"Error fetching weather: {ex.Message}");
                System.IO.File.WriteAllText("weather_error.txt", ex.ToString());
                
                dispatcher?.TryEnqueue(() =>
                {
                    WeatherDescTextBlock.Text = "Error";
                });
            }
        }

        private (string icon, string description, Windows.UI.Color color) GetWeatherDisplayInfo(int wmoc)
        {
            var loader = new Microsoft.Windows.ApplicationModel.Resources.ResourceLoader();
            string GetString(string key, string defaultVal) {
                try {
                    string val = loader.GetString(key);
                    return string.IsNullOrEmpty(val) ? defaultVal : val;
                } catch { return defaultVal; }
            }

            // WMO Weather interpretation codes (WW) mapped to Bing Weather icons
            return wmoc switch
            {
                0 => ("ms-appx:///Assets/WeatherIcons/Sunny.png", GetString("WeatherSunny", "Sunny"), Windows.UI.Color.FromArgb(255, 255, 165, 0)), // Clear sky
                1 => ("ms-appx:///Assets/WeatherIcons/DayPartlyCloudy.png", GetString("WeatherMostlySunny", "Mostly Sunny"), Windows.UI.Color.FromArgb(255, 255, 165, 0)),
                2 => ("ms-appx:///Assets/WeatherIcons/DayPartlyCloudy.png", GetString("WeatherPartlyCloudy", "Partly Cloudy"), Windows.UI.Color.FromArgb(255, 200, 200, 200)),
                3 => ("ms-appx:///Assets/WeatherIcons/Cloudy.png", GetString("WeatherOvercast", "Overcast"), Windows.UI.Color.FromArgb(255, 150, 150, 150)),
                45 or 48 => ("ms-appx:///Assets/WeatherIcons/Fog.png", GetString("WeatherFog", "Fog"), Windows.UI.Color.FromArgb(255, 180, 180, 180)),
                51 or 53 or 55 or 56 or 57 => ("ms-appx:///Assets/WeatherIcons/Rain.png", GetString("WeatherDrizzle", "Drizzle"), Windows.UI.Color.FromArgb(255, 150, 150, 150)),
                61 or 63 or 65 or 66 or 67 => ("ms-appx:///Assets/WeatherIcons/Rain.png", GetString("WeatherRain", "Rain"), Windows.UI.Color.FromArgb(255, 0, 120, 215)),
                71 or 73 or 75 or 77 => ("ms-appx:///Assets/WeatherIcons/LightSnow.png", GetString("WeatherSnow", "Snow"), Windows.UI.Color.FromArgb(255, 255, 255, 255)),
                80 or 81 or 82 => ("ms-appx:///Assets/WeatherIcons/DayRainShowers.png", GetString("WeatherShowers", "Showers"), Windows.UI.Color.FromArgb(255, 0, 120, 215)),
                85 or 86 => ("ms-appx:///Assets/WeatherIcons/DaySnowShowers.png", GetString("WeatherSnowShowers", "Snow Showers"), Windows.UI.Color.FromArgb(255, 255, 255, 255)),
                95 or 96 or 99 => ("ms-appx:///Assets/WeatherIcons/Thunderstorm.png", GetString("WeatherThunderstorm", "Thunderstorm"), Windows.UI.Color.FromArgb(255, 100, 100, 150)),
                _ => ("ms-appx:///Assets/WeatherIcons/Sunny.png", GetString("WeatherUnknown", "Unknown"), Windows.UI.Color.FromArgb(255, 150, 150, 150))
            };
        }

        private DispatcherTimer? _statusTimer;

        private void SetupStatusIcons()
        {
            _statusTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(2.5) };
            _statusTimer.Tick += (s, e) => UpdateStatusIcons();
            _statusTimer.Start();
            Helpers.HardwareService.AudioDeviceChanged += () => DispatcherQueue.TryEnqueue(UpdateStatusIcons);
            Helpers.HardwareService.VolumeChanged += (v) => DispatcherQueue.TryEnqueue(UpdateStatusIcons);
            UpdateStatusIcons();
        }

        private void UpdateStatusIcons()
        {
            // --- Battery ---
            if (GetSystemPowerStatus(out var sps))
            {
                if (sps.BatteryFlag == 128)
                {
                    PanelBatteryContainer.Visibility = Visibility.Collapsed;
                }
                else
                {
                    PanelBatteryContainer.Visibility = Visibility.Visible;
                    int pct = sps.BatteryLifePercent <= 100 ? sps.BatteryLifePercent : 100;
                    bool showPct = false;
                    try
                    {
                        using var key = Microsoft.Win32.Registry.CurrentUser.OpenSubKey("SOFTWARE\\NextValleyDock");
                        if (key?.GetValue("ShowBatteryPercentage") is int val) showPct = val == 1;
                    }
                    catch { }
                    
                    if (showPct)
                    {
                        BatteryPercentageText.Text = $"{pct}%";
                        BatteryPercentageText.Visibility = Visibility.Visible;
                    }
                    else
                    {
                        BatteryPercentageText.Visibility = Visibility.Collapsed;
                    }

                    double fillWidth = Math.Max(1.5, (pct / 100.0) * 15.0);
                    PanelBatteryFillBar.Width = fillWidth;

                    bool isBatterySaver = sps.SystemStatusFlag == 1;
                    Helpers.HardwareService.OnPowerSourceObserved(sps.ACLineStatus == 1);

                    if (sps.ACLineStatus == 1) // Plugged in
                    {
                        PanelBatteryPlugIcon.Visibility = Visibility.Visible;
                    }
                    else
                    {
                        PanelBatteryPlugIcon.Visibility = Visibility.Collapsed;
                    }

                    if (isBatterySaver)
                    {
                        // ONLY the inside level bar is orange, exactly like Windows 11 OEM!
                        PanelBatteryFillBar.Background = new Microsoft.UI.Xaml.Media.SolidColorBrush(Windows.UI.Color.FromArgb(255, 245, 158, 11));
                    }
                    else if (sps.ACLineStatus != 1 && pct <= 20)
                    {
                        // Red when discharging and low battery
                        PanelBatteryFillBar.Background = new Microsoft.UI.Xaml.Media.SolidColorBrush(Windows.UI.Color.FromArgb(255, 232, 17, 35));
                    }
                    else
                    {
                        // Solid crisp white / theme primary text fill, NEVER transparent null, NEVER dark green!
                        if (Application.Current.Resources.TryGetValue("TextFillColorPrimaryBrush", out var brushObj) && brushObj is Microsoft.UI.Xaml.Media.Brush textBrush)
                        {
                            PanelBatteryFillBar.Background = textBrush;
                        }
                        else
                        {
                            PanelBatteryFillBar.Background = new Microsoft.UI.Xaml.Media.SolidColorBrush(Windows.UI.Color.FromArgb(255, 255, 255, 255));
                        }
                    }
                }
            }

            // --- Network ---
            bool isWifi = false;
            byte signalBars = 4;
            var profiles = NetworkInformation.GetConnectionProfiles();
            
            if (profiles != null)
            {
                foreach (var p in profiles)
                {
                    if (p.IsWlanConnectionProfile && p.GetNetworkConnectivityLevel() != NetworkConnectivityLevel.None)
                    {
                        isWifi = true;
                        signalBars = p.GetSignalBars() ?? 4;
                        if (p.GetNetworkConnectivityLevel() == NetworkConnectivityLevel.InternetAccess) break;
                    }
                }
            }

            bool isPhysicalEthernetUp = false;
            bool isPhysicalWlanUp = false;
            try
            {
                foreach (var ni in System.Net.NetworkInformation.NetworkInterface.GetAllNetworkInterfaces())
                {
                    if (ni.OperationalStatus == System.Net.NetworkInformation.OperationalStatus.Up)
                    {
                        if (ni.NetworkInterfaceType == System.Net.NetworkInformation.NetworkInterfaceType.Wireless80211)
                        {
                            isPhysicalWlanUp = true;
                        }
                        else if (ni.NetworkInterfaceType == System.Net.NetworkInformation.NetworkInterfaceType.Ethernet)
                        {
                            string desc = ni.Description.ToLower();
                            if (!desc.Contains("virtual") && !desc.Contains("vethernet") && !desc.Contains("hyper") && 
                                !desc.Contains("pseudo") && !desc.Contains("vpn") && !desc.Contains("tap") &&
                                !desc.Contains("vmware") && !desc.Contains("wsl") && !desc.Contains("multiplexor") &&
                                !desc.Contains("bridge") && !desc.Contains("host-only") && !desc.Contains("bluetooth"))
                            {
                                var props = ni.GetIPProperties();
                                // If it has a gateway, it's a real active internet/LAN connection
                                if (props.GatewayAddresses.Count > 0)
                                {
                                    isPhysicalEthernetUp = true;
                                    break;
                                }
                            }
                        }
                    }
                }
            }
            catch { }

            var internetProfile = NetworkInformation.GetInternetConnectionProfile();

            if (isWifi || (isPhysicalWlanUp && !isPhysicalEthernetUp))
            {
                if (signalBars == 1) NetworkIcon.Glyph = "\xE872"; 
                else if (signalBars == 2) NetworkIcon.Glyph = "\xE873";
                else if (signalBars == 3) NetworkIcon.Glyph = "\xE874";
                else NetworkIcon.Glyph = "\xE701"; 
            }
            else if (isPhysicalEthernetUp)
            {
                NetworkIcon.Glyph = "\xE839"; // Ethernet
            }
            else if (internetProfile == null && !isWifi && !isPhysicalWlanUp)
            {
                NetworkIcon.Glyph = "\xEB55"; // Globe disconnected
            }
            else
            {
                NetworkIcon.Glyph = "\xE701"; // Fallback to Wi-Fi
            }

            // --- Audio Volume ---
            try
            {
                var dev = Helpers.HardwareService.GetDefaultAudioDevice();
                if (dev != null)
                {
                    if (dev.AudioEndpointVolume.Mute)
                    {
                        VolumeIcon.Glyph = "\xE74F";
                    }
                    else
                    {
                        string icon = Helpers.HardwareService.GetCurrentAudioDeviceIcon();
                        if (icon == "\xE7F6")
                        {
                            VolumeIcon.Glyph = "\xE7F6"; // Headphone icon
                        }
                        else
                        {
                            float vol = dev.AudioEndpointVolume.MasterVolumeLevelScalar;
                            if (vol == 0) VolumeIcon.Glyph = "\xE992";
                            else if (vol < 0.33) VolumeIcon.Glyph = "\xE993";
                            else if (vol < 0.66) VolumeIcon.Glyph = "\xE994";
                            else VolumeIcon.Glyph = "\xE767";
                        }
                    }
                }
                else
                {
                    VolumeIcon.Glyph = "\xE74F";
                }
            }
            catch
            {
                VolumeIcon.Glyph = "\xE74F";
            }
        }

        private void SetupClock()
        {
            // Initial call to set time right away
            UpdateTime(this, new object());

            // Timer for ticking the clock every second/minute
            dispatcherTimer = new DispatcherTimer();
            dispatcherTimer.Tick += UpdateTime;
            dispatcherTimer.Interval = TimeSpan.FromSeconds(1);
            dispatcherTimer.Start();
        }

        private void UpdateTime(object? sender, object? e)
        {
            TimeTextBlock.Text = DateTime.Now.ToString("HH:mm");
            DateTextBlock.Text = DateTime.Now.ToString("ddd d MMMM"); 

        }

        private void TaskManagerMenuItem_Click(object sender, RoutedEventArgs e)
        {
            try
            {
                Process.Start(new ProcessStartInfo("taskmgr") { UseShellExecute = true });
            }
            catch (Exception ex)
            {
                Debug.WriteLine($"Failed to launch task manager: {ex.Message}");
            }
        }

        private void SettingsMenuItem_Click(object sender, RoutedEventArgs e)
        {
            OpenSettings();
        }

        private void ExitMenuItem_Click(object sender, RoutedEventArgs e)
        {
            Application.Current.Exit();
        }
    }
}
