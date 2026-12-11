using Microsoft.UI;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using System;
using System.Numerics;
using System.Runtime.InteropServices;
using Windows.Graphics;
using Windows.UI.Composition;
using Windows.UI.Composition.Desktop;

namespace NextValleyDock.Helpers
{
    public sealed class AcrylicBackdropWindow
    {
        private readonly Window _window;
        private readonly AlwaysActiveDesktopAcrylic _backdrop;
        private readonly IntPtr _hwnd;
        private readonly bool _isDock;
        private readonly Border? _fallbackBorder;
        private int _lastX = int.MinValue, _lastY = int.MinValue, _lastW = -1, _lastH = -1;
        private bool _isShown = false;

        // Zero-resize GPU Composition host for the Dock backdrop
        private bool _useGpuSurface = false;
        private IntPtr _surfaceHwnd = IntPtr.Zero;
        private DesktopWindowTarget? _desktopTarget;
        private ContainerVisual? _rootVisual;
        private SpriteVisual? _pillVisual;
        private CompositionRoundedRectangleGeometry? _pillRect;
        private ShapeVisual? _borderVisual;
        private CompositionRoundedRectangleGeometry? _borderRect;
        private CompositionSpriteShape? _borderShape;
        private CompositionColorBrush? _borderBrush;
        private int _monX, _monY, _monW, _monH;
        private int _rgnL = int.MinValue, _rgnT = int.MinValue, _rgnR = int.MinValue, _rgnB = int.MinValue;
        private float _dpi = 1.0f;
        private float _cornerBaseDip = 8.0f;

        private static bool _dockHostClassRegistered = false;
        private static bool _topHostClassRegistered = false;
        private Microsoft.UI.Dispatching.DispatcherQueueTimer? _startupCheckTimer;
        private int _startupCheckCount = 0;

        public IntPtr Hwnd => _useGpuSurface ? _surfaceHwnd : _hwnd;

        public AcrylicBackdropWindow(bool isDock)
        {
            _isDock = isDock;
            _backdrop = new AlwaysActiveDesktopAcrylic();

            if (isDock)
            {
                _fallbackBorder = new Border
                {
                    Background = new SolidColorBrush(Colors.Transparent),
                    BorderThickness = new Thickness(1)
                };
            }

            _window = new Window
            {
                Title = "NextValley Backdrop",
                ExtendsContentIntoTitleBar = true,
                SystemBackdrop = _backdrop,
                Content = isDock ? (UIElement)_fallbackBorder! : new Grid { Background = new SolidColorBrush(Colors.Transparent) }
            };

            var appWindow = _window.AppWindow;
            try { appWindow.IsShownInSwitchers = false; } catch { }

            if (appWindow.Presenter is OverlappedPresenter presenter)
            {
                presenter.IsMaximizable = false;
                presenter.IsMinimizable = false;
                presenter.IsResizable = false;
                presenter.SetBorderAndTitleBar(false, false);
            }

            _hwnd = Microsoft.UI.Win32Interop.GetWindowFromWindowId(appWindow.Id);

            int style = GetWindowLong(_hwnd, GWL_STYLE);
            style &= ~(WS_CAPTION | WS_THICKFRAME);
            style |= WS_POPUP;
            SetWindowLong(_hwnd, GWL_STYLE, style);

            int exStyle = GetWindowLong(_hwnd, GWL_EXSTYLE);
            exStyle |= WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_TOPMOST;
            exStyle &= ~WS_EX_APPWINDOW;
            SetWindowLong(_hwnd, GWL_EXSTYLE, exStyle);

            uint noTrans = 1;
            DwmSetWindowAttribute(_hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, ref noTrans, sizeof(uint));

            uint noBorder = 0xFFFFFFFE; // DWMWA_COLOR_NONE
            DwmSetWindowAttribute(_hwnd, DWMWA_BORDER_COLOR, ref noBorder, sizeof(uint));

            if (isDock)
            {
                UpdateCorners(SettingsManager.DockCorners);
            }
            else
            {
                uint noRound = 1; // DWMWCP_DONOTROUND
                DwmSetWindowAttribute(_hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, ref noRound, sizeof(uint));
            }

            // Activate off-screen once so WinUI 3 initializes DesktopAcrylicController.
            _backdrop.BrushChanged += OnBackdropBrushChanged;
            appWindow.MoveAndResize(new RectInt32(-32000, -32000, 16, 16));
            _window.Activate();

            if (TryInitGpuSurface())
            {
                _useGpuSurface = true;
                StartStartupCheckTimer();
                UpdateTheme();
            }
            else
            {
                Hide();
                UpdateTheme();
            }
        }

        private void OnBackdropBrushChanged(CompositionBrush? newBrush)
        {
            if (newBrush == null || _surfaceHwnd == IntPtr.Zero) return;
            if (_desktopTarget == null)
            {
                AttachGpuVisuals(newBrush);
            }
            else if (_pillVisual != null)
            {
                _pillVisual.Brush = newBrush;
            }
        }

        private void StartStartupCheckTimer()
        {
            try
            {
                _startupCheckCount = 0;
                _startupCheckTimer = _window.DispatcherQueue.CreateTimer();
                _startupCheckTimer.Interval = TimeSpan.FromMilliseconds(150);
                _startupCheckTimer.Tick += (_, _) =>
                {
                    _startupCheckCount++;
                    if (!_useGpuSurface || _startupCheckCount > 10)
                    {
                        _startupCheckTimer?.Stop();
                        return;
                    }
                    var brush = _backdrop.CurrentBrush;
                    if (_desktopTarget == null && brush != null)
                    {
                        AttachGpuVisuals(brush);
                    }
                    else if (_pillVisual != null && brush != null)
                    {
                        _pillVisual.Brush = brush;
                        if (_isShown && _lastW > 0 && _lastH > 0)
                        {
                            if (_isDock) ApplyGpuGeometry(_lastX - _monX, _lastY - _monY, _lastW, _lastH);
                            else ApplyGpuGeometry(0, 0, _lastW, _lastH);
                        }
                    }
                    if (_desktopTarget != null && _pillVisual?.Brush != null)
                    {
                        _startupCheckTimer?.Stop();
                    }
                };
                _startupCheckTimer.Start();
            }
            catch { }
        }

        private bool TryInitGpuSurface()
        {
            try
            {
                IntPtr hInstance = GetModuleHandleW(null);
                string clsName = _isDock ? "NextValley.DockAcrylicHost" : "NextValley.TopAcrylicHost";
                bool isRegistered = _isDock ? _dockHostClassRegistered : _topHostClassRegistered;
                if (!isRegistered)
                {
                    IntPtr u32 = GetModuleHandleW("user32.dll");
                    IntPtr defProc = u32 != IntPtr.Zero ? GetProcAddress(u32, "DefWindowProcW") : IntPtr.Zero;
                    if (defProc == IntPtr.Zero) return false;

                    var wc = new WNDCLASSEXW
                    {
                        cbSize = (uint)Marshal.SizeOf<WNDCLASSEXW>(),
                        lpfnWndProc = defProc,
                        hInstance = hInstance,
                        lpszClassName = clsName
                    };
                    if (RegisterClassExW(ref wc) == 0 && Marshal.GetLastWin32Error() != 1410) // ERROR_CLASS_ALREADY_EXISTS
                    {
                        return false;
                    }
                    if (_isDock) _dockHostClassRegistered = true;
                    else _topHostClassRegistered = true;
                }

                _surfaceHwnd = CreateWindowExW(
                    WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_TOPMOST,
                    clsName,
                    "NextValley Backdrop",
                    WS_POPUP,
                    0, 0, 16, 16,
                    IntPtr.Zero, IntPtr.Zero, hInstance, IntPtr.Zero);

                if (_surfaceHwnd == IntPtr.Zero) return false;

                uint noTrans = 1;
                DwmSetWindowAttribute(_surfaceHwnd, DWMWA_TRANSITIONS_FORCEDISABLED, ref noTrans, sizeof(uint));
                uint useHost = 1;
                DwmSetWindowAttribute(_surfaceHwnd, DWMWA_USE_HOSTBACKDROPBRUSH, ref useHost, sizeof(uint));
                UpdateDockHitRegion(0, 0, 0, 0);

                var brush = _backdrop.CurrentBrush;
                if (brush != null && _desktopTarget == null)
                {
                    return AttachGpuVisuals(brush);
                }

                return true;
            }
            catch (Exception ex)
            {
                try { System.IO.File.WriteAllText(System.IO.Path.Combine(AppContext.BaseDirectory, "gpu_surface_err.txt"), ex.ToString()); } catch { }
                CleanupGpuSurface();
                return false;
            }
        }

        private bool AttachGpuVisuals(CompositionBrush brush)
        {
            try
            {
                if (_surfaceHwnd == IntPtr.Zero) return false;
                var compositor = brush.Compositor;
                if (!TryCreateDesktopWindowTarget(compositor, _surfaceHwnd, out _desktopTarget) || _desktopTarget == null)
                {
                    CleanupGpuSurface();
                    return false;
                }

                _rootVisual = compositor.CreateContainerVisual();
                if (_isDock && _monW > 0 && _monH > 0)
                {
                    _rootVisual.Size = new Vector2(_monW, _monH);
                }
                else if (!_isDock && _lastW > 0 && _lastH > 0)
                {
                    _rootVisual.Size = new Vector2(_lastW, _lastH);
                }

                _pillVisual = compositor.CreateSpriteVisual();
                _pillVisual.Brush = brush;
                _pillVisual.IsVisible = false;
                _rootVisual.Children.InsertAtTop(_pillVisual);

                if (_isDock)
                {
                    _pillRect = compositor.CreateRoundedRectangleGeometry();
                    _pillVisual.Clip = compositor.CreateGeometricClip(_pillRect);

                    _borderVisual = compositor.CreateShapeVisual();
                    _borderRect = compositor.CreateRoundedRectangleGeometry();
                    _borderShape = compositor.CreateSpriteShape(_borderRect);
                    _borderShape.StrokeThickness = 1.0f;
                    bool dark = SettingsManager.GetResolvedTheme() == ElementTheme.Dark;
                    var borderColor = dark
                        ? Windows.UI.Color.FromArgb(24, 255, 255, 255)
                        : Windows.UI.Color.FromArgb(20, 0, 0, 0);
                    _borderBrush = compositor.CreateColorBrush(borderColor);
                    _borderShape.StrokeBrush = _borderBrush;
                    _borderVisual.Shapes.Add(_borderShape);
                    _borderVisual.IsVisible = false;
                    _rootVisual.Children.InsertAtTop(_borderVisual);
                }

                _desktopTarget.Root = _rootVisual;

                if (_isShown && _lastW > 0 && _lastH > 0)
                {
                    if (_isDock)
                    {
                        ApplyGpuGeometry(_lastX - _monX, _lastY - _monY, _lastW, _lastH);
                    }
                    else
                    {
                        ApplyGpuGeometry(0, 0, _lastW, _lastH);
                    }
                }

                return true;
            }
            catch (Exception ex)
            {
                try { System.IO.File.WriteAllText(System.IO.Path.Combine(AppContext.BaseDirectory, "gpu_surface_err.txt"), ex.ToString()); } catch { }
                CleanupGpuSurface();
                return false;
            }
        }

        private void CleanupGpuSurface()
        {
            _useGpuSurface = false;
            try { _startupCheckTimer?.Stop(); } catch { }
            _startupCheckTimer = null;
            if (_desktopTarget != null)
            {
                try { _desktopTarget.Root = null; } catch { }
                try { _desktopTarget.Dispose(); } catch { }
                _desktopTarget = null;
            }
            _rootVisual = null;
            _pillVisual = null;
            _pillRect = null;
            _borderVisual = null;
            _borderRect = null;
            _borderShape = null;
            _borderBrush = null;
            _rgnL = _rgnT = _rgnR = _rgnB = int.MinValue;
            if (_surfaceHwnd != IntPtr.Zero)
            {
                DestroyWindow(_surfaceHwnd);
                _surfaceHwnd = IntPtr.Zero;
            }
        }

        public void UpdateTheme()
        {
            _backdrop.UpdateTheme();
            bool dark = SettingsManager.GetResolvedTheme() == ElementTheme.Dark;
            var borderColor = dark
                ? Windows.UI.Color.FromArgb(24, 255, 255, 255)
                : Windows.UI.Color.FromArgb(20, 0, 0, 0);

            if (_borderBrush != null)
            {
                _borderBrush.Color = borderColor;
            }
            if (_fallbackBorder != null)
            {
                _fallbackBorder.BorderBrush = new SolidColorBrush(borderColor);
            }
        }

        public void UpdateCorners(int dockCorners)
        {
            if (!_isDock) return;

            _cornerBaseDip = dockCorners switch
            {
                1 => 4.0f,
                2 => 0.0f,
                _ => 8.0f
            };

            if (_useGpuSurface)
            {
                if (_isShown && _lastW > 0 && _lastH > 0)
                {
                    ApplyGpuGeometry(_lastX - _monX, _lastY - _monY, _lastW, _lastH);
                }
                return;
            }

            if (_hwnd == IntPtr.Zero) return;
            uint pref = dockCorners switch
            {
                1 => 3, // DWMWCP_ROUNDSMALL
                2 => 1, // DWMWCP_DONOTROUND
                _ => 2  // DWMWCP_ROUND
            };
            DwmSetWindowAttribute(_hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, ref pref, sizeof(uint));
            if (_fallbackBorder != null)
            {
                _fallbackBorder.CornerRadius = new CornerRadius(_cornerBaseDip);
            }
        }

        private void UpdateDockHitRegion(int l, int t, int r, int b)
        {
            if (!_isDock || _surfaceHwnd == IntPtr.Zero) return;
            if (l == _rgnL && t == _rgnT && r == _rgnR && b == _rgnB) return;
            _rgnL = l;
            _rgnT = t;
            _rgnR = r;
            _rgnB = b;
            IntPtr hrgn = CreateRectRgn(l, t, r, b);
            if (hrgn != IntPtr.Zero)
            {
                if (SetWindowRgn(_surfaceHwnd, hrgn, false) == 0)
                {
                    DeleteObject(hrgn);
                }
            }
        }

        private void ApplyGpuGeometry(float rx, float ry, int w, int h)
        {
            if (_pillVisual == null) return;

            if (_isDock)
            {
                UpdateDockHitRegion((int)Math.Floor(rx), (int)Math.Floor(ry), (int)Math.Ceiling(rx + w), (int)Math.Ceiling(ry + h));
            }

            _pillVisual.Offset = new Vector3(rx, ry, 0f);
            _pillVisual.Size = new Vector2(w, h);
            if (_pillRect != null)
            {
                float r = Math.Min(Math.Min(w, h) * 0.5f, _cornerBaseDip * _dpi);
                _pillRect.Size = new Vector2(w, h);
                _pillRect.CornerRadius = new Vector2(r, r);
            }
            _pillVisual.IsVisible = true;

            if (_isDock && _borderVisual != null && _borderRect != null)
            {
                float r = Math.Min(Math.Min(w, h) * 0.5f, _cornerBaseDip * _dpi);
                float br = Math.Max(0f, r - 0.5f);
                _borderVisual.Offset = new Vector3(rx, ry, 0f);
                _borderVisual.Size = new Vector2(w, h);
                _borderRect.Offset = new Vector2(0.5f, 0.5f);
                _borderRect.Size = new Vector2(Math.Max(0f, w - 1f), Math.Max(0f, h - 1f));
                _borderRect.CornerRadius = new Vector2(br, br);
                _borderVisual.IsVisible = true;
            }
        }

        public bool Sync(int x, int y, int w, int h)
        {
            if (_useGpuSurface)
            {
                if (_surfaceHwnd == IntPtr.Zero) return false;
                if (w <= 0 || h <= 0)
                {
                    if (_pillVisual != null) _pillVisual.IsVisible = false;
                    if (_borderVisual != null) _borderVisual.IsVisible = false;
                    UpdateDockHitRegion(0, 0, 0, 0);
                    _lastW = 0;
                    _lastH = 0;
                    return false;
                }

                if (!_isDock)
                {
                    bool needRaiseTop = !_isShown;
                    if (needRaiseTop || x != _lastX || y != _lastY || w != _lastW || h != _lastH)
                    {
                        _lastX = x;
                        _lastY = y;
                        _lastW = w;
                        _lastH = h;
                        uint flags = needRaiseTop ? (SWP_NOACTIVATE | SWP_SHOWWINDOW) : (SWP_NOACTIVATE | SWP_NOZORDER);
                        IntPtr z = needRaiseTop ? new IntPtr(-1) : IntPtr.Zero;
                        SetWindowPos(_surfaceHwnd, z, x, y, w, h, flags);
                        if (_rootVisual != null)
                        {
                            _rootVisual.Size = new Vector2(w, h);
                        }
                        ApplyGpuGeometry(0, 0, w, h);
                        _isShown = true;
                    }
                    else if (_pillVisual != null && !_pillVisual.IsVisible)
                    {
                        ApplyGpuGeometry(0, 0, w, h);
                    }
                    return needRaiseTop;
                }

                var pt = new POINT { X = x + w / 2, Y = y + h / 2 };
                IntPtr mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
                var mi = new MONITORINFO { cbSize = (uint)Marshal.SizeOf<MONITORINFO>() };
                int mx = x, my = y, mw = w, mh = h;
                if (mon != IntPtr.Zero && GetMonitorInfoW(mon, ref mi))
                {
                    mx = mi.rcMonitor.Left;
                    my = mi.rcMonitor.Top;
                    mw = Math.Max(16, mi.rcMonitor.Right - mi.rcMonitor.Left);
                    mh = Math.Max(16, mi.rcMonitor.Bottom - mi.rcMonitor.Top);
                }

                bool needRaise = !_isShown;
                if (needRaise || mx != _monX || my != _monY || mw != _monW || mh != _monH)
                {
                    _monX = mx;
                    _monY = my;
                    _monW = mw;
                    _monH = mh;
                    uint winDpi = GetDpiForWindow(_surfaceHwnd);
                    _dpi = winDpi >= 96 ? winDpi / 96.0f : 1.0f;

                    SetWindowPos(_surfaceHwnd, new IntPtr(-1), _monX, _monY, _monW, _monH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
                    if (_rootVisual != null)
                    {
                        _rootVisual.Size = new Vector2(_monW, _monH);
                    }
                    _isShown = true;
                    needRaise = true;
                }

                if (x != _lastX || y != _lastY || w != _lastW || h != _lastH)
                {
                    _lastX = x;
                    _lastY = y;
                    _lastW = w;
                    _lastH = h;
                    ApplyGpuGeometry(x - _monX, y - _monY, w, h);
                }
                else if (_pillVisual != null && !_pillVisual.IsVisible)
                {
                    ApplyGpuGeometry(x - _monX, y - _monY, w, h);
                }

                return needRaise;
            }

            if (_hwnd == IntPtr.Zero) return false;
            if (w <= 0 || h <= 0)
            {
                Hide();
                return false;
            }
            bool needShow = !_isShown;
            if (needShow || x != _lastX || y != _lastY || w != _lastW || h != _lastH)
            {
                _lastX = x;
                _lastY = y;
                _lastW = w;
                _lastH = h;
                uint flags = SWP_NOACTIVATE | SWP_NOCOPYBITS | (needShow ? SWP_SHOWWINDOW : (SWP_NOZORDER | SWP_NOREDRAW));
                IntPtr z = needShow ? new IntPtr(-1) : IntPtr.Zero; // HWND_TOPMOST on first show only
                SetWindowPos(_hwnd, z, x, y, w, h, flags);
                _isShown = true;
            }
            return needShow;
        }

        public void Hide()
        {
            _isShown = false;
            _lastW = 0;
            _lastH = 0;
            if (_useGpuSurface)
            {
                if (_pillVisual != null) _pillVisual.IsVisible = false;
                if (_borderVisual != null) _borderVisual.IsVisible = false;
                UpdateDockHitRegion(0, 0, 0, 0);
                if (_surfaceHwnd != IntPtr.Zero)
                {
                    ShowWindow(_surfaceHwnd, SW_HIDE);
                }
                return;
            }
            if (_hwnd != IntPtr.Zero)
            {
                ShowWindow(_hwnd, SW_HIDE);
            }
        }

        public void Close()
        {
            CleanupGpuSurface();
            try { _window.Close(); } catch { }
        }

        private const int GWL_STYLE = -16;
        private const int GWL_EXSTYLE = -20;
        private const int WS_POPUP = unchecked((int)0x80000000);
        private const int WS_CAPTION = 0x00C00000;
        private const int WS_THICKFRAME = 0x00040000;
        private const int WS_EX_TOOLWINDOW = 0x00000080;
        private const int WS_EX_TOPMOST = 0x00000008;
        private const int WS_EX_TRANSPARENT = 0x00000020;
        private const int WS_EX_APPWINDOW = 0x00040000;
        private const int WS_EX_NOACTIVATE = 0x08000000;
        private const int WS_EX_NOREDIRECTIONBITMAP = 0x00200000;

        private const uint DWMWA_TRANSITIONS_FORCEDISABLED = 3;
        private const uint DWMWA_USE_HOSTBACKDROPBRUSH = 17;
        private const uint DWMWA_WINDOW_CORNER_PREFERENCE = 33;
        private const uint DWMWA_BORDER_COLOR = 34;
        private const int SW_HIDE = 0;
        private const uint SWP_NOZORDER = 0x0004;
        private const uint SWP_NOREDRAW = 0x0008;
        private const uint SWP_NOACTIVATE = 0x0010;
        private const uint SWP_SHOWWINDOW = 0x0040;
        private const uint SWP_NOCOPYBITS = 0x0100;
        private const uint MONITOR_DEFAULTTONEAREST = 2;

        [StructLayout(LayoutKind.Sequential)]
        private struct POINT { public int X, Y; }

        [StructLayout(LayoutKind.Sequential)]
        private struct RECT { public int Left, Top, Right, Bottom; }

        [StructLayout(LayoutKind.Sequential)]
        private struct MONITORINFO
        {
            public uint cbSize;
            public RECT rcMonitor;
            public RECT rcWork;
            public uint dwFlags;
        }

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        private struct WNDCLASSEXW
        {
            public uint cbSize;
            public uint style;
            public IntPtr lpfnWndProc;
            public int cbClsExtra;
            public int cbWndExtra;
            public IntPtr hInstance;
            public IntPtr hIcon;
            public IntPtr hCursor;
            public IntPtr hbrBackground;
            [MarshalAs(UnmanagedType.LPWStr)] public string? lpszMenuName;
            [MarshalAs(UnmanagedType.LPWStr)] public string lpszClassName;
            public IntPtr hIconSm;
        }

        [DllImport("user32.dll")]
        private static extern int GetWindowLong(IntPtr hWnd, int nIndex);

        [DllImport("user32.dll")]
        private static extern int SetWindowLong(IntPtr hWnd, int nIndex, int dwNewLong);

        [DllImport("user32.dll")]
        private static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);

        [DllImport("user32.dll")]
        private static extern bool SetWindowPos(IntPtr hWnd, IntPtr hWndInsertAfter, int X, int Y, int cx, int cy, uint uFlags);

        [DllImport("user32.dll")]
        private static extern int SetWindowRgn(IntPtr hWnd, IntPtr hRgn, [MarshalAs(UnmanagedType.Bool)] bool bRedraw);

        [DllImport("gdi32.dll")]
        private static extern IntPtr CreateRectRgn(int nLeftRect, int nTopRect, int nRightRect, int nBottomRect);

        [DllImport("gdi32.dll")]
        private static extern bool DeleteObject(IntPtr hObject);

        [DllImport("user32.dll")]
        private static extern uint GetDpiForWindow(IntPtr hwnd);

        [DllImport("user32.dll")]
        private static extern IntPtr MonitorFromPoint(POINT pt, uint dwFlags);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern bool GetMonitorInfoW(IntPtr hMonitor, ref MONITORINFO lpmi);

        [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern ushort RegisterClassExW(ref WNDCLASSEXW lpWndClass);

        [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern IntPtr CreateWindowExW(
            int dwExStyle, string lpClassName, string lpWindowName, int dwStyle,
            int x, int y, int nWidth, int nHeight,
            IntPtr hWndParent, IntPtr hMenu, IntPtr hInstance, IntPtr lpParam);

        [DllImport("user32.dll")]
        private static extern bool DestroyWindow(IntPtr hWnd);

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
        private static extern IntPtr GetModuleHandleW(string? lpModuleName);

        [DllImport("kernel32.dll", CharSet = CharSet.Ansi)]
        private static extern IntPtr GetProcAddress(IntPtr hModule, string lpProcName);

        [DllImport("dwmapi.dll")]
        private static extern int DwmSetWindowAttribute(IntPtr hwnd, uint dwAttribute, ref uint pvAttribute, uint cbAttribute);

        [UnmanagedFunctionPointer(CallingConvention.StdCall)]
        private delegate int CreateDesktopWindowTargetDelegate(
            IntPtr thisPtr,
            IntPtr hwndTarget,
            [MarshalAs(UnmanagedType.Bool)] bool isTopmost,
            out IntPtr result);

        private static bool TryCreateDesktopWindowTarget(Compositor compositor, IntPtr hwnd, out DesktopWindowTarget? target)
        {
            target = null;
            IntPtr compPtr = ((WinRT.IWinRTObject)compositor).NativeObject.ThisPtr;
            Guid iidDesktopInterop = new Guid("29E691FA-4567-4DCA-B319-D0F207EB6807");
            int hr = Marshal.QueryInterface(compPtr, ref iidDesktopInterop, out IntPtr interopPtr);
            if (hr != 0 || interopPtr == IntPtr.Zero) return false;
            try
            {
                IntPtr vtable = Marshal.ReadIntPtr(interopPtr);
                IntPtr fnPtr = Marshal.ReadIntPtr(vtable, 3 * IntPtr.Size);
                var fn = Marshal.GetDelegateForFunctionPointer<CreateDesktopWindowTargetDelegate>(fnPtr);
                hr = fn(interopPtr, hwnd, true, out IntPtr targetPtr);
                if (hr != 0 || targetPtr == IntPtr.Zero) return false;
                try
                {
                    target = DesktopWindowTarget.FromAbi(targetPtr);
                    return target != null;
                }
                finally
                {
                    Marshal.Release(targetPtr);
                }
            }
            finally
            {
                Marshal.Release(interopPtr);
            }
        }
    }
}
