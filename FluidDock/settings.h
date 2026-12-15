// Native C++20 Windows 11 Mica Settings window (ms-settings: style) for Project Valley.
// Uses WS_OVERLAPPEDWINDOW + WS_EX_NOREDIRECTIONBITMAP + DirectComposition (dcomp::Surface) +
// DWMWA_SYSTEMBACKDROP_TYPE = 2 (DWMSBT_MAINWINDOW = genuine Windows 11 Mica) + WinUI 3 NavigationView.
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <wincodec.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "fabbriche.h"
#include "dcomp_surface.h"
#include "vetro.h"
#include "menu.h"
#include "testi.h"
#include "autostart.h"
#include "updater.h"

namespace settings {

inline constexpr const wchar_t* REG_ROOT = L"SOFTWARE\\NextValleyDock";
inline constexpr const wchar_t* RUN_ROOT = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
inline constexpr const wchar_t* SETTINGS_CLASS = L"ProjectValley.SettingsWindow";

class Window {
public:
    enum UpdateUiState {
        UPD_IDLE = 0,
        UPD_CHECKING,
        UPD_UP_TO_DATE,
        UPD_AVAILABLE,
        UPD_DOWNLOADING,
        UPD_READY_RESTART,
        UPD_ERROR
    };

    std::function<void()> onSettingsChanged;
    std::function<void(bool)> onRecordingChanged;
    std::function<void()> onRestartApp;
    std::function<void()> onExitApp;
    std::function<void()> onWindowStateChanged;
    std::function<void()> onCheckUpdates;
    std::function<void()> onInstallUpdate;
    std::function<void()> onOpenReleasePage;

    void setUpdateStatus(UpdateUiState state, const std::wstring& detail,
                         const std::wstring& version = L"", int progressPct = 0,
                         bool downloadFailed = false) {
        updState = state;
        updDetail = detail;
        if (!version.empty()) updVersion = version;
        updProgressPct = std::clamp(progressPct, 0, 100);
        updDownloadFailed = downloadFailed;
        if (isOpen()) {
            rebuildLayout();
            redraw();
        }
    }

    ~Window() { destroy(); }

    HWND handle() const { return hwnd; }
    bool isOpen() const { return hwnd != nullptr && IsWindow(hwnd); }

    void open(HINSTANCE inst) {
        if (isOpen()) {
            if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
            SetForegroundWindow(hwnd);
            return;
        }
        hInst = inst ? inst : GetModuleHandleW(nullptr);
        registerClass();
        loadAllState();

        // Determine target monitor & initial centered DIP size (960 x 680)
        RECT area = vetro::areaPrincipale(true);
        HMONITOR mon = MonitorFromRect(&area, MONITOR_DEFAULTTOPRIMARY);
        dpi = vetro::dpiMonitor(mon);
        W = std::max(760, (int)std::lround(960.0f * dpi));
        H = std::max(520, (int)std::lround(680.0f * dpi));
        int aw = area.right - area.left;
        int ah = area.bottom - area.top;
        if (W > aw - 40) W = std::max(640, aw - 40);
        if (H > ah - 40) H = std::max(480, ah - 40);
        int x = area.left + (aw - W) / 2;
        int y = area.top + (ah - H) / 2;

        hwnd = CreateWindowExW(
            WS_EX_NOREDIRECTIONBITMAP | WS_EX_APPWINDOW,
            SETTINGS_CLASS,
            windowTitle().c_str(),
            WS_OVERLAPPED | WS_CAPTION | WS_THICKFRAME,
            x, y, W, H,
            nullptr, nullptr, hInst, this);
        if (!hwnd) return;

        // Set native taskbar/dock/Alt+Tab icon from embedded app.rc resource #1 (256x256 for crisp dock rendering)
        HICON hBig = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, 256, 256, LR_DEFAULTCOLOR);
        HICON hSmall = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR);
        if (hBig) SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)hBig);
        if (hSmall) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)hSmall);
        iconBigOwned = hBig;
        iconSmallOwned = hSmall;

        applyDwmAttributes();
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);

        RECT cr{};
        GetClientRect(hwnd, &cr);
        W = std::max(1, (int)(cr.right - cr.left));
        H = std::max(1, (int)(cr.bottom - cr.top));

        if (!surf.create(hwnd, W, H)) {
            DestroyWindow(hwnd);
            hwnd = nullptr;
            return;
        }
        rebuildIconBitmap();
        rebuildTextFormats();
        rebuildLayout();

        // Render first frame before ShowWindow so there is zero black/white flash
        redraw();
        ShowWindow(hwnd, SW_SHOWNORMAL);
        SetForegroundWindow(hwnd);
    }

    void destroy() {
        if (recordingShortcut) {
            recordingShortcut = false;
            if (onRecordingChanged) onRecordingChanged(false);
        }
        if (hwnd && IsWindow(hwnd)) {
            DestroyWindow(hwnd);
        }
        hwnd = nullptr;
    }

    void refreshAppearance() {
        if (!isOpen()) return;
        loadAllState();
        SetWindowTextW(hwnd, windowTitle().c_str());
        applyDwmAttributes();
        rebuildLayout();
        redraw();
    }

    bool isAnimating() const {
        if (!isOpen()) return false;
        if (std::fabs(scrollTarget - scrollY) > 0.35f) return true;
        for (const auto& kv : toggleAnim) {
            if (kv.second.animating) return true;
        }
        return false;
    }

    void stepAnimation(double nowSec) {
        if (!isOpen()) return;
        bool changed = false;
        if (std::fabs(scrollTarget - scrollY) > 0.35f) {
            scrollY += (scrollTarget - scrollY) * 0.28f;
            if (std::fabs(scrollTarget - scrollY) <= 0.35f) scrollY = scrollTarget;
            clampScroll();
            changed = true;
        }
        for (auto& kv : toggleAnim) {
            auto& st = kv.second;
            if (!st.animating) continue;
            double u = std::clamp((nowSec - st.startT) / 0.14, 0.0, 1.0);
            float ease = (float)(1.0 - std::pow(1.0 - u, 3.0));
            st.pos = st.from + (st.to - st.from) * ease;
            if (u >= 1.0) {
                st.pos = st.to;
                st.animating = false;
            }
            changed = true;
        }
        if (changed) {
            rebuildLayout();
            redraw();
        }
    }

private:
    enum Page {
        PAGE_GENERAL = 0,
        PAGE_TOP_PANEL = 1,
        PAGE_DOCK = 2,
        PAGE_START_MENU = 3,
        PAGE_SEARCH = 4,
        PAGE_DYNAMIC_DOCK = 5,
        PAGE_ABOUT = 6,
        PAGE_COUNT = 7
    };

    enum CustomIcon {
        ICON_NONE = 0,
        ICON_PANEL,
        ICON_DOCK,
        ICON_DYNAMIC_DOCK,
        ICON_PANEL_HEIGHT,
        ICON_TRAY_FLYOUT,
        ICON_ACTION_CENTER,
        ICON_HIDE_TASKBAR,
        ICON_AUTOHIDE,
        ICON_RESERVE_SPACE,
        ICON_PREVIEWS,
        ICON_DOCK_POSITION,
        ICON_ICON_SIZE,
        ICON_ICON_SPACING,
        ICON_CORNERS,
        ICON_BLUR,
        ICON_OPACITY,
        ICON_START_MENU,
        ICON_EDGE_GLOW
    };

    enum CtrlKind {
        CTRL_NONE = 0,
        CTRL_TOGGLE,
        CTRL_COMBO,
        CTRL_SLIDER,
        CTRL_TEXTBOX,
        CTRL_BUTTON,
        CTRL_SHORTCUT,
        CTRL_SHORTCUT_RESET,
        CTRL_MOD_UP,
        CTRL_MOD_DOWN,
        CTRL_MOD_ZONE
    };

    struct ToggleAnim {
        float pos = 0.0f;
        float from = 0.0f;
        float to = 0.0f;
        double startT = 0.0;
        bool animating = false;
    };

    struct HitItem {
        std::string id;
        CtrlKind kind = CTRL_NONE;
        D2D1_RECT_F rect{};      // full interactive/card hit rect in DIPs
        D2D1_RECT_F ctrlRect{};  // exact control rect in DIPs
        std::wstring label;
        std::wstring desc;
        std::wstring extra;      // module key or text
        wchar_t glyph = 0;
        CustomIcon customIcon = ICON_NONE;
        bool boolVal = false;
        int intVal = 0;
        int minVal = 0;
        int maxVal = 100;
        int stepVal = 1;
        bool enabled = true;
        bool primaryBtn = false;
        std::wstring unit;
    };

    struct SectionHeader {
        float y = 0.0f;
        std::wstring title;
        bool hasReset = false;
        std::string resetId;
        D2D1_RECT_F resetRect{};
    };

    struct ModuleGroupHeader {
        float y = 0.0f;
        std::wstring title;
    };

    struct ModuleRow {
        D2D1_RECT_F rect{};
        std::string modKey;
        std::wstring name;
        wchar_t glyph = 0;
        uint32_t badgeRgb = 0x2563EB;
        std::string zone;
        int indexInZone = 0;
        int zoneCount = 0;
        D2D1_RECT_F upRect{};
        D2D1_RECT_F downRect{};
        D2D1_RECT_F comboRect{};
    };

    struct NavItem {
        Page page = PAGE_GENERAL;
        wchar_t glyph = 0;
        CustomIcon customIcon = ICON_NONE;
        std::wstring title;
        D2D1_RECT_F rect{};
    };

    HINSTANCE hInst = nullptr;
    HWND hwnd = nullptr;
    HICON iconBigOwned = nullptr;
    HICON iconSmallOwned = nullptr;
    dcomp::Surface surf;
    ID2D1Bitmap* appIconBmp = nullptr;
    ID2D1StrokeStyle* roundStroke = nullptr;

    IDWriteTextFormat* tfTitleBar = nullptr;
    IDWriteTextFormat* tfPageTitle = nullptr;
    IDWriteTextFormat* tfSection = nullptr;
    IDWriteTextFormat* tfCardTitle = nullptr;
    IDWriteTextFormat* tfCardDesc = nullptr;
    IDWriteTextFormat* tfNav = nullptr;
    IDWriteTextFormat* tfSmall = nullptr;
    IDWriteTextFormat* tfSmallBold = nullptr;
    IDWriteTextFormat* tfIcon = nullptr;
    IDWriteTextFormat* tfIconSm = nullptr;
    IDWriteTextFormat* tfHero = nullptr;

    int W = 960;
    int H = 680;
    float dpi = 1.0f;
    bool scuro = true;
    bool hasMica = true;
    bool isActive = true;
    D2D1_COLOR_F accent{0.376f, 0.804f, 1.0f, 1.0f};
    D2D1_COLOR_F accentTextOnFill{0.0f, 0.0f, 0.0f, 1.0f};

    Page curPage = PAGE_GENERAL;
    float scrollY = 0.0f;
    float scrollTarget = 0.0f;
    float contentHeight = 0.0f;

    // Interaction state
    std::string hoverId;
    int hoverNavIdx = -1;
    int hoverCapIdx = -1;   // 0=min, 1=max, 2=close
    int pressCapIdx = -1;
    std::string activeSliderId;
    std::string focusedTextId;
    bool draggingScrollbar = false;
    float scrollbarDragOffset = 0.0f;
    bool caretVisible = true;
    ULONGLONG lastSliderNotifyMs = 0;
    bool recordingShortcut = false;

    // Cached settings values (live synced with HKCU\SOFTWARE\NextValleyDock)
    autostart::Mode stAutostartMode = autostart::MODE_OFF;
    bool stAutostartElevated = false;
    std::wstring stLanguage = L"Default";
    std::wstring stTheme = L"System";

    bool stShowTopPanel = true;
    bool stShowBatteryPct = false;
    int stPanelHeight = 32;
    bool stUseCustomTray = true;
    bool stUseCustomAC = true;
    std::wstring stLat;
    std::wstring stLon;
    std::vector<std::string> stModLeft;
    std::vector<std::string> stModCenter;
    std::vector<std::string> stModRight;

    bool stShowDock = true;
    bool stHideTaskbar = false;
    bool stDockAutoHide = true;
    bool stDockReserveSpace = false;
    bool stDockShowPreviews = true;
    bool stDockMultiMonitor = true;
    bool stDockShowMedia = true;
    int stDockPosition = 0;
    int stDockIconSize = 42;
    int stDockIconSpacing = 6;
    int stDockCorners = 0;
    int stDockBlur = 56;
    int stDockOpacity = 62;
    int stDockSaturation = 145;
    int stDockEdgeLight = 15;

    bool stDockStartMenu = true;
    bool stSearchEnabled = true;
    DWORD stSearchMods = 1;
    DWORD stSearchVk = VK_SPACE;
    bool stSearchEdgeGlow = true;
    bool stAutoCheckUpdates = true;

    UpdateUiState updState = UPD_IDLE;
    std::wstring updDetail;
    std::wstring updVersion;
    std::wstring updCurrentVer;
    int updProgressPct = 0;
    bool updDownloadFailed = false;

    std::unordered_map<std::string, ToggleAnim> toggleAnim;
    std::vector<NavItem> navItems;
    std::vector<SectionHeader> sections;
    std::vector<HitItem> items;
    std::vector<ModuleGroupHeader> modGroups;
    std::vector<ModuleRow> modRows;
    D2D1_RECT_F scrollThumbRect{};

    static constexpr float SIDEBAR_W = 236.0f;
    static constexpr float TITLEBAR_H = 40.0f;
    static constexpr float HEADER_H = 56.0f;
    static constexpr float CAP_BTN_W = 46.0f;
    static constexpr float CAP_BTN_H = 34.0f;
    static constexpr UINT_PTR TIMER_CARET = 101;

    static bool isNl() { return testi::attuale() == testi::NEDERLANDS; }
    static std::wstring L(const wchar_t* nl, const wchar_t* en) { return isNl() ? nl : en; }

    static double qpcSec() {
        static double freq = [] {
            LARGE_INTEGER f{};
            QueryPerformanceFrequency(&f);
            return f.QuadPart > 0 ? (double)f.QuadPart : 1.0;
        }();
        LARGE_INTEGER c{};
        QueryPerformanceCounter(&c);
        return (double)c.QuadPart / freq;
    }

    static DWORD regDword(const wchar_t* name, DWORD defVal) {
        DWORD v = defVal, sz = sizeof(v);
        if (RegGetValueW(HKEY_CURRENT_USER, REG_ROOT, name, RRF_RT_REG_DWORD, nullptr, &v, &sz) == ERROR_SUCCESS) return v;
        return defVal;
    }

    static void setRegDword(const wchar_t* name, DWORD val) {
        RegSetKeyValueW(HKEY_CURRENT_USER, REG_ROOT, name, REG_DWORD, &val, sizeof(val));
    }

    static std::wstring regStr(const wchar_t* name, const wchar_t* defVal) {
        wchar_t buf[512] = L"";
        DWORD sz = sizeof(buf);
        if (RegGetValueW(HKEY_CURRENT_USER, REG_ROOT, name, RRF_RT_REG_SZ, nullptr, buf, &sz) == ERROR_SUCCESS) return buf;
        return defVal ? defVal : L"";
    }

    static void setRegStr(const wchar_t* name, const std::wstring& val) {
        RegSetKeyValueW(HKEY_CURRENT_USER, REG_ROOT, name, REG_SZ, val.c_str(), (DWORD)((val.size() + 1) * sizeof(wchar_t)));
    }

    std::wstring windowTitle() const {
        return isNl() ? L"Project Valley — Instellingen" : L"Project Valley — Settings";
    }

    void registerClass() {
        WNDCLASSEXW wc{};
        if (GetClassInfoExW(hInst, SETTINGS_CLASS, &wc)) return;
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = wndProc;
        wc.hInstance = hInst;
        wc.lpszClassName = SETTINGS_CLASS;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, 256, 256, LR_DEFAULTCOLOR);
        wc.hIconSm = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR);
        RegisterClassExW(&wc);
    }

    static void rgbToHsl(float r, float g, float b, float& h, float& s, float& l) {
        float mx = std::max({r, g, b}), mn = std::min({r, g, b});
        l = (mx + mn) * 0.5f;
        if (mx == mn) { h = s = 0.0f; return; }
        float d = mx - mn;
        s = l > 0.5f ? d / (2.0f - mx - mn) : d / (mx + mn);
        if (mx == r) h = (g - b) / d + (g < b ? 6.0f : 0.0f);
        else if (mx == g) h = (b - r) / d + 2.0f;
        else h = (r - g) / d + 4.0f;
        h /= 6.0f;
    }

    static float hue2rgb(float p, float q, float t) {
        if (t < 0.0f) t += 1.0f;
        if (t > 1.0f) t -= 1.0f;
        if (t < 1.0f / 6.0f) return p + (q - p) * 6.0f * t;
        if (t < 0.5f) return q;
        if (t < 2.0f / 3.0f) return p + (q - p) * (2.0f / 3.0f - t) * 6.0f;
        return p;
    }

    static D2D1_COLOR_F hslToRgb(float h, float s, float l) {
        if (s == 0.0f) return D2D1::ColorF(l, l, l, 1.0f);
        float q = l < 0.5f ? l * (1.0f + s) : l + s - l * s;
        float p = 2.0f * l - q;
        return D2D1::ColorF(hue2rgb(p, q, h + 1.0f / 3.0f), hue2rgb(p, q, h), hue2rgb(p, q, h - 1.0f / 3.0f), 1.0f);
    }

    void loadAccentAndTheme() {
        if (_wcsicmp(stTheme.c_str(), L"Light") == 0) scuro = false;
        else if (_wcsicmp(stTheme.c_str(), L"Dark") == 0) scuro = true;
        else {
            DWORD v = 1, sz = sizeof(v);
            RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                         L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &sz);
            scuro = (v == 0);
        }

        // Read genuine Windows 11 AccentPalette (8 x RGBA entries: index 1 = Light2 for Dark mode, index 4 = Dark1 for Light mode)
        BYTE pal[32]{};
        DWORD palSz = sizeof(pal);
        if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent",
                         L"AccentPalette", RRF_RT_REG_BINARY, nullptr, pal, &palSz) == ERROR_SUCCESS && palSz >= 20) {
            const int idx = scuro ? 4 : 16;
            accent = D2D1::ColorF(pal[idx] / 255.0f, pal[idx + 1] / 255.0f, pal[idx + 2] / 255.0f, 1.0f);
        } else {
            accent = scuro ? D2D1::ColorF(0.298f, 0.761f, 1.0f, 1.0f) : D2D1::ColorF(0.0f, 0.404f, 0.753f, 1.0f);
        }
        float lum = 0.2126f * accent.r + 0.7152f * accent.g + 0.0722f * accent.b;
        accentTextOnFill = (lum > 0.55f) ? D2D1::ColorF(0.06f, 0.06f, 0.06f, 1.0f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f);
    }

    void applyDwmAttributes() {
        if (!hwnd) return;
        MARGINS mg{-1, -1, -1, -1};
        DwmExtendFrameIntoClientArea(hwnd, &mg);
        BOOL dark = scuro ? TRUE : FALSE;
        DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
        int corners = 2; // DWMWCP_ROUND
        DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &corners, sizeof(corners));
        int mica = 2; // DWMSBT_MAINWINDOW (Genuine Windows 11 Mica)
        hasMica = SUCCEEDED(DwmSetWindowAttribute(hwnd, 38 /* DWMWA_SYSTEMBACKDROP_TYPE */, &mica, sizeof(mica)));
    }

    static std::vector<std::string> parseZoneCsv(const std::wstring& csv) {
        static const char* allowed[] = {"weather", "search", "appname", "tray", "actioncenter", "datetime"};
        std::vector<std::string> out;
        std::string s;
        for (wchar_t ch : csv) {
            if (ch == L',') {
                if (!s.empty()) {
                    for (const char* a : allowed) {
                        if (s == a && std::find(out.begin(), out.end(), s) == out.end()) out.push_back(s);
                    }
                    s.clear();
                }
            } else if (ch > L' ' && ch < 127) {
                s.push_back((char)tolower((unsigned char)ch));
            }
        }
        if (!s.empty()) {
            for (const char* a : allowed) {
                if (s == a && std::find(out.begin(), out.end(), s) == out.end()) out.push_back(s);
            }
        }
        return out;
    }

    static std::wstring joinZoneCsv(const std::vector<std::string>& list) {
        std::wstring out;
        for (size_t i = 0; i < list.size(); i++) {
            if (i > 0) out.push_back(L',');
            for (char c : list[i]) out.push_back((wchar_t)c);
        }
        return out;
    }

    void loadAllState() {
        stAutostartMode = autostart::detectCurrentMode();
        stAutostartElevated = autostart::readElevatedPref();
        stLanguage = regStr(L"Language", L"Default");
        stTheme = regStr(L"Theme", L"System");
        loadAccentAndTheme();

        stShowTopPanel = regDword(L"ShowTopPanel", 1) != 0;
        stShowBatteryPct = regDword(L"ShowBatteryPercentage", 0) != 0;
        stPanelHeight = std::clamp((int)regDword(L"PanelHeight", 32), 28, 64);
        stUseCustomTray = regDword(L"UseCustomTrayMenu", 1) != 0;
        stUseCustomAC = regDword(L"UseCustomActionCenter", 1) != 0;
        if (focusedTextId != "lat") stLat = regStr(L"Latitude", L"");
        if (focusedTextId != "lon") stLon = regStr(L"Longitude", L"");

        stModLeft = parseZoneCsv(regStr(L"PanelLeftModules", L"weather"));
        stModCenter = parseZoneCsv(regStr(L"PanelCenterModules", L"search,appname"));
        stModRight = parseZoneCsv(regStr(L"PanelRightModules", L"tray,actioncenter,datetime"));
        dedupeZones();

        stShowDock = regDword(L"ShowDock", 1) != 0;
        stHideTaskbar = regDword(L"HideTaskbar", 0) != 0;
        stDockAutoHide = regDword(L"DockAutoHide", 1) != 0;
        stDockReserveSpace = regDword(L"DockReserveSpace", 0) != 0;
        stDockShowPreviews = regDword(L"DockShowPreviews", 1) != 0;
        stDockMultiMonitor = regDword(L"DockMultiMonitor", 1) != 0;
        stDockShowMedia = regDword(L"DockShowMediaPlayer", 1) != 0;
        stDockPosition = std::clamp((int)regDword(L"DockPosition", 0), 0, 3);
        stDockIconSize = std::clamp((int)regDword(L"DockIconSize", 42), 24, 72);
        stDockIconSpacing = std::clamp((int)regDword(L"DockIconSpacing", 6), 2, 24);
        stDockCorners = std::clamp((int)regDword(L"DockCorners", 0), 0, 2);
        stDockBlur = std::clamp((int)regDword(L"DockGlassBlur", 56), 0, 80);
        stDockOpacity = std::clamp((int)regDword(L"DockGlassOpacity", 62), 0, 90);
        stDockSaturation = std::clamp((int)regDword(L"DockGlassSaturation", 145), 0, 250);
        stDockEdgeLight = std::clamp((int)regDword(L"DockGlassEdgeLight", 15), 0, 100);

        stDockStartMenu = regDword(L"DockStartMenu", 1) != 0;
        stSearchEnabled = regDword(L"SearchEnabled", 1) != 0;
        stSearchMods = regDword(L"SearchShortcutModifiers", 1);
        stSearchVk = regDword(L"SearchShortcutKey", VK_SPACE);
        stSearchEdgeGlow = regDword(L"SearchEdgeGlow", 1) != 0;
        stAutoCheckUpdates = regDword(L"AutoCheckUpdates", 1) != 0;
        if (updCurrentVer.empty()) {
            updCurrentVer = updater::readFileVersion(updater::currentExePath());
            if (updCurrentVer.empty()) updCurrentVer = L"1.0.0";
        }

        syncToggleTarget("autostart_elev", stAutostartElevated, true);
        syncToggleTarget("auto_updates", stAutoCheckUpdates, true);
        syncToggleTarget("top_show", stShowTopPanel, true);
        syncToggleTarget("top_batt", stShowBatteryPct, true);
        syncToggleTarget("top_tray", stUseCustomTray, true);
        syncToggleTarget("top_ac", stUseCustomAC, true);
        syncToggleTarget("dock_show", stShowDock, true);
        syncToggleTarget("dock_hide_tb", stHideTaskbar, true);
        syncToggleTarget("dock_autohide", stDockAutoHide, true);
        syncToggleTarget("dock_reserve", stDockReserveSpace, true);
        syncToggleTarget("dock_previews", stDockShowPreviews, true);
        syncToggleTarget("dock_multimon", stDockMultiMonitor, true);
        syncToggleTarget("dock_media", stDockShowMedia, true);
        syncToggleTarget("start_dock", stDockStartMenu, true);
        syncToggleTarget("search_en", stSearchEnabled, true);
        syncToggleTarget("search_glow", stSearchEdgeGlow, true);
    }

    void syncToggleTarget(const std::string& id, bool on, bool snapIfMissing) {
        auto it = toggleAnim.find(id);
        float target = on ? 1.0f : 0.0f;
        if (it == toggleAnim.end()) {
            toggleAnim[id] = ToggleAnim{target, target, target, 0.0, false};
        } else if (snapIfMissing && !it->second.animating) {
            it->second.pos = target;
            it->second.from = target;
            it->second.to = target;
        }
    }

    void animateToggle(const std::string& id, bool on) {
        auto& st = toggleAnim[id];
        st.from = st.pos;
        st.to = on ? 1.0f : 0.0f;
        st.startT = qpcSec();
        st.animating = true;
    }

    void dedupeZones() {
        std::vector<std::string> seen;
        auto filter = [&](std::vector<std::string>& v) {
            std::vector<std::string> r;
            for (const auto& s : v) {
                if (std::find(seen.begin(), seen.end(), s) == seen.end()) {
                    seen.push_back(s);
                    r.push_back(s);
                }
            }
            v = std::move(r);
        };
        filter(stModLeft);
        filter(stModCenter);
        filter(stModRight);
    }

    void savePanelZones() {
        setRegStr(L"PanelLeftModules", joinZoneCsv(stModLeft));
        setRegStr(L"PanelCenterModules", joinZoneCsv(stModCenter));
        setRegStr(L"PanelRightModules", joinZoneCsv(stModRight));
        notifyChanged();
    }

    void notifyChanged() {
        if (onSettingsChanged) onSettingsChanged();
    }

    void releaseTextFormats() {
        auto rel = [](auto*& p) { if (p) { p->Release(); p = nullptr; } };
        rel(tfTitleBar); rel(tfPageTitle); rel(tfSection); rel(tfCardTitle);
        rel(tfCardDesc); rel(tfNav); rel(tfSmall); rel(tfSmallBold);
        rel(tfIcon); rel(tfIconSm); rel(tfHero);
        rel(roundStroke);
    }

    void rebuildTextFormats() {
        releaseTextFormats();
        IDWriteFactory* dw = fabbriche::testo();
        if (!dw) return;
        const wchar_t* uiFont = vetro::famiglia(dw);
        const wchar_t* iconFont = L"Segoe Fluent Icons";
        {
            IDWriteFontCollection* c = nullptr;
            dw->GetSystemFontCollection(&c, FALSE);
            UINT32 idx = 0; BOOL exists = FALSE;
            if (c) { c->FindFamilyName(iconFont, &idx, &exists); c->Release(); }
            if (!exists) iconFont = L"Segoe MDL2 Assets";
        }
        auto mk = [&](const wchar_t* fam, float sz, DWRITE_FONT_WEIGHT w, IDWriteTextFormat** out,
                      DWRITE_TEXT_ALIGNMENT ha = DWRITE_TEXT_ALIGNMENT_LEADING,
                      DWRITE_PARAGRAPH_ALIGNMENT va = DWRITE_PARAGRAPH_ALIGNMENT_CENTER) {
            if (SUCCEEDED(dw->CreateTextFormat(fam, nullptr, w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, sz, L"", out)) && *out) {
                (*out)->SetTextAlignment(ha);
                (*out)->SetParagraphAlignment(va);
                (*out)->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                (*out)->SetTrimming(&trim, nullptr);
            }
        };
        mk(uiFont, 12.5f, DWRITE_FONT_WEIGHT_NORMAL, &tfTitleBar);
        mk(uiFont, 26.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, &tfPageTitle);
        mk(uiFont, 14.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, &tfSection);
        mk(uiFont, 14.0f, DWRITE_FONT_WEIGHT_NORMAL, &tfCardTitle);
        mk(uiFont, 12.0f, DWRITE_FONT_WEIGHT_NORMAL, &tfCardDesc, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        if (tfCardDesc) tfCardDesc->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        mk(uiFont, 14.0f, DWRITE_FONT_WEIGHT_NORMAL, &tfNav);
        mk(uiFont, 12.5f, DWRITE_FONT_WEIGHT_NORMAL, &tfSmall);
        mk(uiFont, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, &tfSmallBold);
        mk(iconFont, 17.0f, DWRITE_FONT_WEIGHT_NORMAL, &tfIcon, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        mk(iconFont, 11.0f, DWRITE_FONT_WEIGHT_NORMAL, &tfIconSm, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        mk(uiFont, 20.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, &tfHero);
        if (auto* f2d = surf.factory()) {
            f2d->CreateStrokeStyle(
                D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND),
                nullptr, 0, &roundStroke);
        }
    }

    void rebuildIconBitmap() {
        if (appIconBmp) { appIconBmp->Release(); appIconBmp = nullptr; }
        if (!surf.dc || !iconBigOwned) return;
        IWICImagingFactory* wic = nullptr;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) || !wic) return;
        IWICBitmap* wb = nullptr;
        if (SUCCEEDED(wic->CreateBitmapFromHICON(iconBigOwned, &wb)) && wb) {
            IWICFormatConverter* conv = nullptr;
            if (SUCCEEDED(wic->CreateFormatConverter(&conv)) && conv) {
                if (SUCCEEDED(conv->Initialize(wb, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
                    surf.dc->CreateBitmapFromWicBitmap(conv, nullptr, &appIconBmp);
                }
                conv->Release();
            }
            wb->Release();
        }
        wic->Release();
    }

    std::wstring autostartModeLabel() const {
        switch (stAutostartMode) {
            case autostart::MODE_REGISTRY: return L(L"Standaard (Register)", L"Standard (Registry)");
            case autostart::MODE_TASK:     return L(L"Snel (Taakplanner)", L"Fast (Task Scheduler)");
            case autostart::MODE_SERVICE:  return L(L"Instant (Service)", L"Instant (Service)");
            default:                       return L(L"Uit", L"Off");
        }
    }

    std::wstring autostartModeDesc() const {
        switch (stAutostartMode) {
            case autostart::MODE_REGISTRY:
                return L(L"Standaard (Register) — geen admin nodig, Windows-opstartvertraging (~5–20s).",
                         L"Standard (Registry) — no admin needed, Windows startup delay (~5–20s).");
            case autostart::MODE_TASK:
                return L(L"Snel (Taakplanner) — start zonder opstartvertraging (~1–2s bij aanmelden).",
                         L"Fast (Task Scheduler) — launches with zero startup delay (~1–2s at logon).");
            case autostart::MODE_SERVICE:
                return L(L"Instant (Windows Service) — start direct met Windows (<0,5s, vereist eenmalig admin).",
                         L"Instant (Windows Service) — launches immediately with Windows (<0.5s, requires one-time admin).");
            default:
                return L(L"Uitgeschakeld — start Project Valley handmatig.",
                         L"Disabled — launch Project Valley manually.");
        }
    }

    std::wstring languageLabel() const {
        if (!_wcsicmp(stLanguage.c_str(), L"nl-NL")) return L"Nederlands";
        if (!_wcsicmp(stLanguage.c_str(), L"en-US")) return L"English";
        if (!_wcsicmp(stLanguage.c_str(), L"de-DE")) return L"Deutsch";
        if (!_wcsicmp(stLanguage.c_str(), L"fr-FR")) return L"Français";
        if (!_wcsicmp(stLanguage.c_str(), L"es-ES")) return L"Español";
        if (!_wcsicmp(stLanguage.c_str(), L"it-IT")) return L"Italiano";
        return L(L"Systeemstandaard", L"System default");
    }

    std::wstring themeLabel() const {
        if (!_wcsicmp(stTheme.c_str(), L"Light")) return L(L"Licht", L"Light");
        if (!_wcsicmp(stTheme.c_str(), L"Dark")) return L(L"Donker", L"Dark");
        return L(L"Systeem", L"System");
    }

    std::wstring dockPosLabel() const {
        switch (stDockPosition) {
            case 1: return L(L"Boven", L"Top");
            case 2: return L(L"Links", L"Left");
            case 3: return L(L"Rechts", L"Right");
            default: return L(L"Onder", L"Bottom");
        }
    }

    std::wstring dockCornerLabel() const {
        switch (stDockCorners) {
            case 1: return L(L"Licht afgerond", L"Slightly rounded");
            case 2: return L(L"Hoekig", L"Square");
            default: return L(L"Afgerond", L"Rounded");
        }
    }

    static std::wstring vkName(DWORD vk) {
        switch (vk) {
            case VK_SPACE: return L"Space";
            case VK_RETURN: return L"Enter";
            case VK_TAB: return L"Tab";
            case VK_BACK: return L"Backspace";
            case VK_ESCAPE: return L"Esc";
            case VK_OEM_3: return L"`";
            default: break;
        }
        if (vk >= 'A' && vk <= 'Z') return std::wstring(1, (wchar_t)vk);
        if (vk >= '0' && vk <= '9') return std::wstring(1, (wchar_t)vk);
        if (vk >= VK_F1 && vk <= VK_F12) return L"F" + std::to_wstring(vk - VK_F1 + 1);
        UINT sc = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
        wchar_t buf[32] = L"";
        if (sc && GetKeyNameTextW((LONG)(sc << 16), buf, 32) > 0) return buf;
        return L"Key";
    }

    std::wstring shortcutLabel() const {
        if (recordingShortcut) return L(L"Druk sneltoets…", L"Press shortcut…");
        std::wstring s;
        if (stSearchMods & 2) s += L"Ctrl + ";
        if (stSearchMods & 1) s += L"Alt + ";
        if (stSearchMods & 4) s += L"Shift + ";
        if (stSearchMods & 8) s += L"Win + ";
        s += vkName(stSearchVk);
        return s;
    }

    struct ModMeta { std::wstring name; wchar_t glyph; uint32_t rgb; };
    static ModMeta moduleMeta(const std::string& key) {
        if (key == "weather")      return {L(L"Weer", L"Weather"),               0xE753, 0x0284C7};
        if (key == "search")       return {L(L"Zoeken", L"Search"),              0xE721, 0x2563EB};
        if (key == "appname")      return {L(L"Actieve app", L"Active app"),     0xE737, 0x7C3AED};
        if (key == "tray")         return {L(L"Systeemvak", L"System tray"),     0xE70D, 0x4B5563};
        if (key == "actioncenter") return {L(L"Actiecentrum", L"Action center"), 0xE909, 0x059669};
        if (key == "datetime")     return {L(L"Datum & tijd", L"Date & time"),   0xE787, 0xD97706};
        return {L"Module", 0xE713, 0x4B5563};
    }

    float dipW() const { return W / std::max(1.0f, dpi); }
    float dipH() const { return H / std::max(1.0f, dpi); }
    float paneLeft() const { return SIDEBAR_W; }
    float paneTop() const { return TITLEBAR_H; }
    float contentTop() const { return TITLEBAR_H + HEADER_H; }

    float maxScroll() const {
        float viewH = std::max(1.0f, dipH() - contentTop());
        return std::max(0.0f, contentHeight - viewH);
    }

    void clampScroll() {
        float mx = maxScroll();
        scrollY = std::clamp(scrollY, 0.0f, mx);
        scrollTarget = std::clamp(scrollTarget, 0.0f, mx);
    }

    void rebuildLayout() {
        const float wDip = dipW();
        const float hDip = dipH();

        // Sidebar navigation items
        navItems.clear();
        const struct { Page p; wchar_t g; CustomIcon ci; std::wstring t; } defs[] = {
            {PAGE_GENERAL,      0xE713, ICON_NONE,         L(L"Algemeen", L"General")},
            {PAGE_TOP_PANEL,    0,      ICON_PANEL,        L(L"Bovenpaneel", L"Top panel")},
            {PAGE_DOCK,         0,      ICON_DOCK,         L"Dock"},
            {PAGE_START_MENU,   0,      ICON_START_MENU,   L(L"Startmenu", L"Start menu")},
            {PAGE_SEARCH,       0xE721, ICON_NONE,         L(L"Zoeken", L"Search")},
            {PAGE_DYNAMIC_DOCK, 0,      ICON_DYNAMIC_DOCK, L(L"Dynamisch Dock", L"Dynamic Dock")},
        };
        float ny = TITLEBAR_H + 8.0f;
        for (size_t i = 0; i < std::size(defs); i++) {
            const auto& d = defs[i];
            navItems.push_back({d.p, d.g, d.ci, d.t, D2D1::RectF(8.0f, ny, SIDEBAR_W - 8.0f, ny + 38.0f)});
            ny += (i == 0) ? 50.0f : 42.0f; // extra 8px gap after General for separator
        }
        float aboutY = std::max(ny + 12.0f, hDip - 52.0f);
        navItems.push_back({PAGE_ABOUT, 0xE946, ICON_NONE, L(L"Over", L"About"), D2D1::RectF(8.0f, aboutY, SIDEBAR_W - 8.0f, aboutY + 38.0f)});

        // Content area layout
        sections.clear();
        items.clear();
        modGroups.clear();
        modRows.clear();

        const float padX = 28.0f;
        const float availW = std::max(300.0f, wDip - SIDEBAR_W - padX * 2.0f);
        const float cardW = std::min(740.0f, availW);
        const float cardX = SIDEBAR_W + padX;
        float y = 6.0f; // relative to contentTop() - scrollY

        auto addSection = [&](const std::wstring& title, const std::string& resetId = "") {
            if (!sections.empty() || !items.empty()) y += 16.0f;
            SectionHeader sh;
            sh.y = y;
            sh.title = title;
            sh.hasReset = !resetId.empty();
            sh.resetId = resetId;
            if (sh.hasReset) {
                sh.resetRect = D2D1::RectF(cardX + cardW - 148.0f, y - 2.0f, cardX + cardW, y + 26.0f);
            }
            sections.push_back(sh);
            y += 30.0f;
        };

        auto addCard = [&](const std::string& id, CtrlKind kind, wchar_t glyph, const std::wstring& title,
                           const std::wstring& desc, float height = 64.0f, CustomIcon ci = ICON_NONE) -> HitItem& {
            HitItem it;
            it.id = id;
            it.kind = kind;
            it.glyph = glyph;
            it.customIcon = ci;
            it.label = title;
            it.desc = desc;
            it.rect = D2D1::RectF(cardX, y, cardX + cardW, y + height);
            float cy = y + height * 0.5f;
            if (kind == CTRL_TOGGLE) {
                it.ctrlRect = D2D1::RectF(cardX + cardW - 56.0f, cy - 10.0f, cardX + cardW - 16.0f, cy + 10.0f);
            } else if (kind == CTRL_COMBO) {
                it.ctrlRect = D2D1::RectF(cardX + cardW - 168.0f, cy - 16.0f, cardX + cardW - 16.0f, cy + 16.0f);
            } else if (kind == CTRL_SLIDER) {
                it.ctrlRect = D2D1::RectF(cardX + cardW - 196.0f, cy - 14.0f, cardX + cardW - 20.0f, cy + 14.0f);
            } else if (kind == CTRL_TEXTBOX) {
                it.ctrlRect = D2D1::RectF(cardX + cardW - 136.0f, cy - 16.0f, cardX + cardW - 16.0f, cy + 16.0f);
            } else if (kind == CTRL_BUTTON) {
                it.ctrlRect = D2D1::RectF(cardX + cardW - 156.0f, cy - 16.0f, cardX + cardW - 16.0f, cy + 16.0f);
            } else if (kind == CTRL_SHORTCUT) {
                it.ctrlRect = D2D1::RectF(cardX + cardW - 176.0f, cy - 16.0f, cardX + cardW - 16.0f, cy + 16.0f);
            }
            items.push_back(it);
            y += height + 5.0f;
            return items.back();
        };

        if (curPage == PAGE_GENERAL) {
            addSection(L(L"Systeem", L"System"));
            {
                auto& c = addCard("autostart_mode", CTRL_COMBO, 0xE7E8,
                    L(L"Opstarten met Windows", L"Start with Windows"),
                    autostartModeDesc());
                c.extra = autostartModeLabel();
            }
            if (stAutostartMode == autostart::MODE_TASK || stAutostartMode == autostart::MODE_SERVICE) {
                auto& c = addCard("autostart_elev", CTRL_TOGGLE, 0xE83D,
                    L(L"Starten met verhoogde rechten (Admin)", L"Launch with elevated privileges"),
                    L(L"Nodig om admin-vensters (zoals Taakbeheer) via het dock te beheren. Uit = slepen vanuit Verkenner blijft werken.",
                      L"Allows managing admin windows (like Task Manager) from the dock. Off = keeps Explorer drag-and-drop working."),
                    72.0f);
                c.boolVal = stAutostartElevated;
            }
            {
                auto& c = addCard("language", CTRL_COMBO, 0xE774,
                    L(L"Taal", L"Language"),
                    L(L"Taal van menu's, bovenpaneel en instellingen.", L"Language used across menus, top panel and settings."));
                c.extra = languageLabel();
            }
            {
                auto& c = addCard("theme", CTRL_COMBO, 0xE790,
                    L(L"Thema", L"Theme"),
                    L(L"Kies licht, donker of volg de Windows-instelling.", L"Choose light, dark, or follow your Windows theme."));
                c.extra = themeLabel();
            }

            addSection(L(L"Updates", L"Updates"));
            {
                auto& c = addCard("auto_updates", CTRL_TOGGLE, 0xE895,
                    L(L"Automatisch controleren op updates", L"Check for updates automatically"),
                    L(L"Controleert bij het opstarten via GitHub Releases of er een nieuwere versie beschikbaar is.",
                      L"Checks GitHub Releases at startup for a newer version."));
                c.boolVal = stAutoCheckUpdates;
            }
            {
                std::wstring title = L(L"Updates controleren", L"Check for updates");
                std::wstring desc = L(L"Huidige versie: ", L"Current version: ") + updCurrentVer;
                std::wstring btn = L(L"Nu controleren", L"Check now");
                bool primary = false;
                if (updState == UPD_CHECKING) {
                    desc = L(L"Controleren op GitHub Releases…", L"Checking GitHub Releases…");
                    btn = L(L"Controleren…", L"Checking…");
                } else if (updState == UPD_UP_TO_DATE) {
                    desc = updDetail.empty() ? (L(L"Je gebruikt de nieuwste versie (", L"You're up to date (") + updCurrentVer + L").") : updDetail;
                    btn = L(L"Opnieuw", L"Check again");
                } else if (updState == UPD_AVAILABLE) {
                    title = L(L"Update beschikbaar: v", L"Update available: v") + updVersion;
                    desc = updDetail.empty() ? L(L"Klaar om te downloaden en installeren.", L"Ready to download and install.") : updDetail;
                    btn = L(L"Downloaden", L"Download");
                    primary = true;
                } else if (updState == UPD_DOWNLOADING) {
                    title = L(L"Update downloaden…", L"Downloading update…");
                    desc = updDetail;
                    btn = std::to_wstring(updProgressPct) + L"%";
                    primary = true;
                } else if (updState == UPD_READY_RESTART) {
                    title = L(L"Update geïnstalleerd", L"Update installed");
                    desc = L(L"Project Valley wordt opnieuw opgestart…", L"Restarting Project Valley…");
                    btn = L(L"Herstarten…", L"Restarting…");
                    primary = true;
                } else if (updState == UPD_ERROR) {
                    desc = updDetail.empty() ? L(L"Kan nu niet controleren op updates.", L"Unable to check for updates right now.") : updDetail;
                    btn = updDownloadFailed ? L(L"Open GitHub", L"Open GitHub") : L(L"Opnieuw", L"Retry");
                }
                auto& c = addCard("update_action", CTRL_BUTTON, 0xE896, title, desc);
                c.extra = btn;
                c.primaryBtn = primary;
            }

            addSection(L(L"Snelle acties", L"Quick actions"));
            {
                auto& c = addCard("restart_app", CTRL_BUTTON, 0xE72C,
                    L(L"Project Valley herstarten", L"Restart Project Valley"),
                    L(L"Herstart de shell als de taakbalk of schaal is gewijzigd.", L"Restart the shell if taskbar or display scaling changed."));
                c.extra = L(L"Herstarten", L"Restart");
            }
            {
                auto& c = addCard("quit_app", CTRL_BUTTON, 0xE7E8,
                    L(L"Project Valley afsluiten", L"Quit Project Valley"),
                    L(L"Herstelt de Windows-taakbalk en sluit Project Valley volledig af.", L"Restores the Windows taskbar and exits Project Valley cleanly."));
                c.extra = L(L"Afsluiten", L"Quit");
            }
        } else if (curPage == PAGE_TOP_PANEL) {
            addSection(L(L"Uiterlijk", L"Appearance"));
            {
                auto& c = addCard("top_show", CTRL_TOGGLE, 0,
                    L(L"Bovenpaneel tonen", L"Show top panel"),
                    L(L"Toont de menubalk bovenaan het scherm.", L"Shows the status bar at the top of the screen."), 64.0f, ICON_PANEL);
                c.boolVal = stShowTopPanel;
            }
            {
                auto& c = addCard("top_batt", CTRL_TOGGLE, 0xE83F,
                    L(L"Batterijpercentage tonen", L"Show battery percentage"),
                    L(L"Toont het exacte batterijpercentage naast het icoon.", L"Displays exact battery percentage next to the icon."));
                c.boolVal = stShowBatteryPct;
            }
            {
                auto& c = addCard("top_height", CTRL_SLIDER, 0,
                    L(L"Paneelhoogte", L"Panel height"),
                    L(L"Hoogte van het bovenpaneel in pixels (28–64 px).", L"Height of the top panel in pixels (28–64 px)."), 64.0f, ICON_PANEL_HEIGHT);
                c.intVal = stPanelHeight; c.minVal = 28; c.maxVal = 64; c.unit = L" px";
            }

            addSection(L"Flyouts");
            {
                auto& c = addCard("top_tray", CTRL_TOGGLE, 0,
                    L(L"Aangepast systeemvak", L"Custom system tray"),
                    L(L"Gebruikt de Windows 11-systeemvakpop-up van Project Valley.", L"Uses Project Valley's native Windows 11 system tray flyout."), 64.0f, ICON_TRAY_FLYOUT);
                c.boolVal = stUseCustomTray;
            }
            {
                auto& c = addCard("top_ac", CTRL_TOGGLE, 0,
                    L(L"Aangepast actiecentrum", L"Custom action center"),
                    L(L"Gebruikt het Project Valley-actiecentrum (ook voor Win + A).", L"Uses Project Valley's action center (also overrides Win + A)."), 64.0f, ICON_ACTION_CENTER);
                c.boolVal = stUseCustomAC;
            }

            addSection(L(L"Weerlocatie", L"Weather location"));
            {
                auto& c = addCard("lat", CTRL_TEXTBOX, 0xE707,
                    L(L"Breedtegraad (Latitude)", L"Latitude"),
                    L(L"Laat leeg voor automatische locatie via IP-adres.", L"Leave empty for automatic IP-based location."));
                c.extra = stLat;
            }
            {
                auto& c = addCard("lon", CTRL_TEXTBOX, 0xE707,
                    L(L"Lengtegraad (Longitude)", L"Longitude"),
                    L(L"Laat leeg voor automatische locatie via IP-adres.", L"Leave empty for automatic IP-based location."));
                c.extra = stLon;
            }

            addSection(L(L"Paneelindeling", L"Panel layout"), "reset_panel");
            {
                const char* allKeys[] = {"weather", "search", "appname", "tray", "actioncenter", "datetime"};
                std::vector<std::string> hidden;
                for (const char* k : allKeys) {
                    if (std::find(stModLeft.begin(), stModLeft.end(), k) == stModLeft.end() &&
                        std::find(stModCenter.begin(), stModCenter.end(), k) == stModCenter.end() &&
                        std::find(stModRight.begin(), stModRight.end(), k) == stModRight.end()) {
                        hidden.emplace_back(k);
                    }
                }
                auto addModZone = [&](const std::vector<std::string>& list, const std::string& zoneTag, const std::wstring& zTitle) {
                    if (list.empty()) return;
                    modGroups.push_back({y + 4.0f, zTitle});
                    y += 24.0f;
                    for (size_t i = 0; i < list.size(); i++) {
                        ModMeta meta = moduleMeta(list[i]);
                        ModuleRow r;
                        r.rect = D2D1::RectF(cardX, y, cardX + cardW, y + 46.0f);
                        r.modKey = list[i];
                        r.name = meta.name;
                        r.glyph = meta.glyph;
                        r.badgeRgb = meta.rgb;
                        r.zone = zoneTag;
                        r.indexInZone = (int)i;
                        r.zoneCount = (int)list.size();
                        float ry = y + 7.0f;
                        r.comboRect = D2D1::RectF(cardX + cardW - 134.0f, ry, cardX + cardW - 14.0f, ry + 32.0f);
                        r.downRect = D2D1::RectF(r.comboRect.left - 36.0f, ry, r.comboRect.left - 6.0f, ry + 32.0f);
                        r.upRect = D2D1::RectF(r.downRect.left - 34.0f, ry, r.downRect.left - 4.0f, ry + 32.0f);
                        modRows.push_back(r);
                        y += 50.0f;
                    }
                };
                addModZone(stModLeft, "left", L(L"Links", L"Left"));
                addModZone(stModCenter, "center", L(L"Midden", L"Center"));
                addModZone(stModRight, "right", L(L"Rechts", L"Right"));
                addModZone(hidden, "hidden", L(L"Verborgen", L"Hidden"));
            }
        } else if (curPage == PAGE_DOCK) {
            addSection(L(L"Gedrag", L"Behavior"));
            {
                auto& c = addCard("dock_show", CTRL_TOGGLE, 0,
                    L(L"Dock tonen", L"Show dock"),
                    L(L"Schakelt het Project Valley-dock in of uit.", L"Enables or disables the Project Valley dock."), 64.0f, ICON_DOCK);
                c.boolVal = stShowDock;
            }
            {
                auto& c = addCard("dock_hide_tb", CTRL_TOGGLE, 0,
                    L(L"Windows-taakbalk verbergen", L"Hide Windows taskbar"),
                    L(L"Verbergt de standaard Windows-taakbalk zolang Project Valley actief is.", L"Hides the default Windows taskbar while Project Valley is running."), 64.0f, ICON_HIDE_TASKBAR);
                c.boolVal = stHideTaskbar;
            }
            {
                auto& c = addCard("dock_autohide", CTRL_TOGGLE, 0,
                    L(L"Automatisch verbergen", L"Auto-hide dock"),
                    L(L"Verbergt het dock automatisch wanneer vensters eronder liggen.", L"Automatically hides the dock when overlapped by windows."), 64.0f, ICON_AUTOHIDE);
                c.boolVal = stDockAutoHide;
            }
            {
                auto& c = addCard("dock_reserve", CTRL_TOGGLE, 0,
                    L(L"Ruimte reserveren", L"Reserve screen space"),
                    L(L"Houdt gemaximaliseerde vensters vrij van het dock (AppBar).", L"Keeps maximized windows clear of the dock (AppBar)."), 64.0f, ICON_RESERVE_SPACE);
                c.boolVal = stDockReserveSpace;
            }
            {
                auto& c = addCard("dock_previews", CTRL_TOGGLE, 0,
                    L(L"Venstervoorbeelden", L"Window previews"),
                    L(L"Toont live miniatuurvoorbeelden bij zweven over app-iconen.", L"Shows live window thumbnails when hovering dock icons."), 64.0f, ICON_PREVIEWS);
                c.boolVal = stDockShowPreviews;
            }
            {
                auto& c = addCard("dock_multimon", CTRL_TOGGLE, 0xE7F4,
                    L(L"Meerdere schermen", L"Multi-monitor dock"),
                    L(L"Verplaatst het dock naar het scherm waar je muis zich bevindt.", L"Follows your cursor across connected monitors."));
                c.boolVal = stDockMultiMonitor;
            }
            {
                auto& c = addCard("dock_media", CTRL_TOGGLE, 0xE8D6,
                    L(L"Mediaspeler in dock", L"Media player in dock"),
                    L(L"Toont albumhoes en afspeelbediening in het dock tijdens media.", L"Shows album art and playback controls in the dock."));
                c.boolVal = stDockShowMedia;
            }

            addSection(L(L"Indeling & vormgeving", L"Layout & shape"));
            {
                auto& c = addCard("dock_pos", CTRL_COMBO, 0,
                    L(L"Dock-positie", L"Dock position"),
                    L(L"Schermrand waarop het dock wordt weergegeven.", L"Screen edge where the dock is anchored."), 64.0f, ICON_DOCK_POSITION);
                c.extra = dockPosLabel();
            }
            {
                auto& c = addCard("dock_iconsize", CTRL_SLIDER, 0,
                    L(L"Icoongrootte", L"Icon size"),
                    L(L"Basisgrootte van app-iconen in het dock (24–72 px).", L"Base size of app icons in the dock (24–72 px)."), 64.0f, ICON_ICON_SIZE);
                c.intVal = stDockIconSize; c.minVal = 24; c.maxVal = 72; c.unit = L" px";
            }
            {
                auto& c = addCard("dock_spacing", CTRL_SLIDER, 0,
                    L(L"Icoonafstand", L"Icon spacing"),
                    L(L"Ruimte tussen iconen in het dock (2–24 px).", L"Spacing between icons in the dock (2–24 px)."), 64.0f, ICON_ICON_SPACING);
                c.intVal = stDockIconSpacing; c.minVal = 2; c.maxVal = 24; c.unit = L" px";
            }
            {
                auto& c = addCard("dock_corners", CTRL_COMBO, 0,
                    L(L"Hoekstijl", L"Corner style"),
                    L(L"Afronding van dock, menu's en flyouts.", L"Corner rounding for dock, menus and flyouts."), 64.0f, ICON_CORNERS);
                c.extra = dockCornerLabel();
            }

            addSection(L(L"Glas & materiaal", L"Glass & material"), "reset_glass");
            {
                auto& c = addCard("dock_blur", CTRL_SLIDER, 0,
                    L(L"Vervaging", L"Blur"),
                    L(L"Sterkte van de achtergrondvervaging (0–80).", L"Backdrop blur strength (0–80)."), 64.0f, ICON_BLUR);
                c.intVal = stDockBlur; c.minVal = 0; c.maxVal = 80;
            }
            {
                auto& c = addCard("dock_opacity", CTRL_SLIDER, 0,
                    L(L"Dekking", L"Opacity"),
                    L(L"Transparantie van het acryl-oppervlak (0–90%).", L"Tint opacity of the acrylic surface (0–90%)."), 64.0f, ICON_OPACITY);
                c.intVal = stDockOpacity; c.minVal = 0; c.maxVal = 90; c.unit = L"%";
            }
            {
                auto& c = addCard("dock_sat", CTRL_SLIDER, 0xE790,
                    L(L"Verzadiging", L"Saturation"),
                    L(L"Kleurverzadiging achter het dock (0–250%).", L"Color saturation behind the dock (0–250%)."));
                c.intVal = stDockSaturation; c.minVal = 0; c.maxVal = 250; c.unit = L"%";
            }
            {
                auto& c = addCard("dock_edge", CTRL_SLIDER, 0xE706,
                    L(L"Randlicht", L"Edge light"),
                    L(L"Subtiele randreflectie rondom het dock (0–100%).", L"Specular edge highlight around the dock (0–100%)."));
                c.intVal = stDockEdgeLight; c.minVal = 0; c.maxVal = 100; c.unit = L"%";
            }
        } else if (curPage == PAGE_START_MENU) {
            addSection(L"Launcher");
            {
                auto& c = addCard("start_dock", CTRL_TOGGLE, 0,
                    L(L"Startmenu in dock gebruiken", L"Use dock Start menu"),
                    L(L"Opent het Project Valley Startmenu via de Windows-toets en het starticoon.", L"Opens Project Valley's Start menu from the Win key and Start button."), 64.0f, ICON_START_MENU);
                c.boolVal = stDockStartMenu;
            }

            addSection(L(L"Sneltoetsen & tips", L"Shortcuts & tips"));
            addCard("info_win", CTRL_NONE, 0xE765,
                L(L"Windows-toets", L"Windows key"),
                L(L"Druk kort op de Windows-toets om het Startmenu direct boven het dock te openen.", L"Press the Windows key to open the Start menu directly above the dock."));
            addCard("info_winx", CTRL_NONE, 0xE712,
                L"Win + X",
                L(L"Opent het snelkoppelingsmenu (ook via rechtermuisklik op de startknop in het dock).", L"Opens the Quick Link menu (also via right-click on the Start button in the dock)."));
            addCard("info_wina", CTRL_NONE, 0,
                L"Win + A",
                L(L"Opent het Project Valley Actiecentrum wanneer dit is ingeschakeld bij Bovenpaneel.", L"Opens the Project Valley Action Center when enabled under Top panel."), 64.0f, ICON_ACTION_CENTER);
            addCard("info_rc", CTRL_NONE, 0xE962,
                L(L"Rechtermuisklik op apps", L"Right-click on apps"),
                L(L"Gebruik het contextmenu op dock-iconen om apps vast te maken, te verbergen of vensters te sluiten.", L"Use the context menu on dock icons to pin, hide, or close windows."));
        } else if (curPage == PAGE_SEARCH) {
            addSection(L(L"Snelzoeken", L"Quick search"));
            {
                auto& c = addCard("search_en", CTRL_TOGGLE, 0xE721,
                    L(L"Snelzoeken inschakelen", L"Enable quick search"),
                    L(L"Opent de zoekbalk om apps en bestanden direct te starten.", L"Opens the quick search bar to launch apps and files."));
                c.boolVal = stSearchEnabled;
            }
            {
                auto& c = addCard("search_shortcut", CTRL_SHORTCUT, 0xE765,
                    L(L"Sneltoets voor zoeken", L"Search shortcut"),
                    L(L"Klik en druk een combinatie met Alt, Ctrl, Shift of Win (standaard Alt + Space).", L"Click and press a key combination with Alt, Ctrl, Shift or Win (default Alt + Space)."));
                c.extra = shortcutLabel();
            }
            {
                auto& c = addCard("search_reset", CTRL_BUTTON, 0xE777,
                    L(L"Sneltoets herstellen", L"Reset shortcut"),
                    L(L"Zet de zoeksneltoets terug naar Alt + Space.", L"Resets the search shortcut back to Alt + Space."));
                c.extra = L(L"Alt + Space herstellen", L"Reset to Alt + Space");
            }
            {
                auto& c = addCard("search_glow", CTRL_TOGGLE, 0,
                    L(L"Randgloed", L"Edge glow"),
                    L(L"Toont een vloeiende kleurgloed langs de rand van het zoekvenster.", L"Displays a smooth animated glow around the search bar."), 64.0f, ICON_EDGE_GLOW);
                c.boolVal = stSearchEdgeGlow;
            }
        } else if (curPage == PAGE_DYNAMIC_DOCK) {
            addCard("dynamic_dock_hero", CTRL_NONE, 0,
                L(L"Dynamisch Dock", L"Dynamic Dock"),
                L(L"Het dock past zich binnenkort dynamisch aan actieve apps, media en live activiteiten aan.",
                  L"The dock will soon adapt dynamically to active apps, media, and live activities."),
                210.0f, ICON_DYNAMIC_DOCK);
        } else if (curPage == PAGE_ABOUT) {
            addSection(L"Project Valley");
            addCard("about_hero", CTRL_NONE, 0,
                L"Project Valley",
                L(L"Versie ", L"Version ") + updCurrentVer + L" — Native C++20 Desktop Shell (Direct3D 11 · Direct2D · DirectComposition · Windows 11 Mica)",
                84.0f);

            wchar_t exe[MAX_PATH] = L"";
            GetModuleFileNameW(nullptr, exe, MAX_PATH);
            addCard("about_exe", CTRL_NONE, 0xE756,
                L(L"Uitvoerbaar bestand", L"Executable"),
                exe, 68.0f);

            addSection(L(L"Updates", L"Updates"));
            {
                auto& c = addCard("auto_updates", CTRL_TOGGLE, 0xE895,
                    L(L"Automatisch controleren op updates", L"Check for updates automatically"),
                    L(L"Controleert bij het opstarten via GitHub Releases of er een nieuwere versie beschikbaar is.",
                      L"Checks GitHub Releases at startup for a newer version."));
                c.boolVal = stAutoCheckUpdates;
            }
            {
                std::wstring title = L(L"Updates controleren", L"Check for updates");
                std::wstring desc = L(L"Huidige versie: ", L"Current version: ") + updCurrentVer;
                std::wstring btn = L(L"Nu controleren", L"Check now");
                bool primary = false;
                if (updState == UPD_CHECKING) {
                    desc = L(L"Controleren op GitHub Releases…", L"Checking GitHub Releases…");
                    btn = L(L"Controleren…", L"Checking…");
                } else if (updState == UPD_UP_TO_DATE) {
                    desc = updDetail.empty() ? (L(L"Je gebruikt de nieuwste versie (", L"You're up to date (") + updCurrentVer + L").") : updDetail;
                    btn = L(L"Opnieuw", L"Check again");
                } else if (updState == UPD_AVAILABLE) {
                    title = L(L"Update beschikbaar: v", L"Update available: v") + updVersion;
                    desc = updDetail.empty() ? L(L"Klaar om te downloaden en installeren.", L"Ready to download and install.") : updDetail;
                    btn = L(L"Downloaden", L"Download");
                    primary = true;
                } else if (updState == UPD_DOWNLOADING) {
                    title = L(L"Update downloaden…", L"Downloading update…");
                    desc = updDetail;
                    btn = std::to_wstring(updProgressPct) + L"%";
                    primary = true;
                } else if (updState == UPD_READY_RESTART) {
                    title = L(L"Update geïnstalleerd", L"Update installed");
                    desc = L(L"Project Valley wordt opnieuw opgestart…", L"Restarting Project Valley…");
                    btn = L(L"Herstarten…", L"Restarting…");
                    primary = true;
                } else if (updState == UPD_ERROR) {
                    desc = updDetail.empty() ? L(L"Kan nu niet controleren op updates.", L"Unable to check for updates right now.") : updDetail;
                    btn = updDownloadFailed ? L(L"Open GitHub", L"Open GitHub") : L(L"Opnieuw", L"Retry");
                }
                auto& c = addCard("update_action", CTRL_BUTTON, 0xE896, title, desc);
                c.extra = btn;
                c.primaryBtn = primary;
            }

            addSection(L(L"Beheer", L"Actions"));
            {
                auto& c = addCard("restart_app", CTRL_BUTTON, 0xE72C,
                    L(L"Project Valley herstarten", L"Restart Project Valley"),
                    L(L"Start het dock en bovenpaneel opnieuw zonder instellingen te verliezen.", L"Restarts the dock and top panel cleanly."));
                c.extra = L(L"Herstarten", L"Restart");
            }
            {
                auto& c = addCard("quit_app", CTRL_BUTTON, 0xE7E8,
                    L(L"Project Valley afsluiten", L"Quit Project Valley"),
                    L(L"Sluit Project Valley af en herstelt de standaard Windows-taakbalk.", L"Exits Project Valley and restores the Windows taskbar."));
                c.extra = L(L"Afsluiten", L"Quit");
            }
        }

        contentHeight = y + 24.0f;
        clampScroll();
    }

    D2D1_COLOR_F cardBg(bool hovered, bool pressed = false) const {
        if (scuro) {
            if (pressed) return D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.042f);
            if (hovered) return D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.082f);
            return D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.055f);
        } else {
            if (pressed) return D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.55f);
            if (hovered) return D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.88f);
            return D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.72f);
        }
    }

    D2D1_COLOR_F ctrlBg(bool hovered, bool pressed = false) const {
        if (scuro) {
            if (pressed) return D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.045f);
            if (hovered) return D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.095f);
            return D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.065f);
        } else {
            if (pressed) return D2D1::ColorF(0.96f, 0.96f, 0.96f, 0.90f);
            if (hovered) return D2D1::ColorF(0.99f, 0.99f, 0.99f, 0.95f);
            return D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.82f);
        }
    }

    void drawCustomIcon(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* br, CustomIcon kind,
                        float cx, float cy, float size, D2D1_COLOR_F col) const {
        if (kind == ICON_NONE || !dc || !br) return;
        D2D1_MATRIX_3X2_F prev{};
        dc->GetTransform(&prev);
        const float sc = size / 24.0f;
        const float ox = cx - size * 0.5f;
        const float oy = cy - size * 0.5f;
        dc->SetTransform(D2D1::Matrix3x2F::Scale(sc, sc) * D2D1::Matrix3x2F::Translation(ox, oy) * prev);

        br->SetColor(col);
        const float sw = 1.6f;
        auto drawFrame = [&]() {
            dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(2.0f, 2.0f, 22.0f, 22.0f), 4.0f, 4.0f), br, sw, roundStroke);
        };
        auto fillPill = [&](float l, float t, float r, float b, float rad) {
            dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(l, t, r, b), rad, rad), br);
        };
        auto drawLine = [&](float x1, float y1, float x2, float y2, float w = 1.6f) {
            dc->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), br, w, roundStroke);
        };

        switch (kind) {
            case ICON_PANEL:
                drawFrame();
                fillPill(3.8f, 3.8f, 20.2f, 6.8f, 1.5f);
                break;
            case ICON_DOCK:
                drawFrame();
                fillPill(6.0f, 17.0f, 18.0f, 20.0f, 1.5f);
                break;
            case ICON_DYNAMIC_DOCK:
                drawFrame();
                fillPill(5.8f, 17.0f, 14.3f, 20.0f, 1.5f);
                fillPill(15.5f, 17.0f, 18.5f, 20.0f, 1.5f);
                break;
            case ICON_PANEL_HEIGHT:
                fillPill(3.0f, 3.0f, 21.0f, 6.5f, 1.5f);
                drawLine(12.0f, 9.2f, 12.0f, 20.5f);
                drawLine(9.0f, 12.0f, 12.0f, 9.2f);
                drawLine(15.0f, 12.0f, 12.0f, 9.2f);
                drawLine(9.0f, 17.7f, 12.0f, 20.5f);
                drawLine(15.0f, 17.7f, 12.0f, 20.5f);
                break;
            case ICON_TRAY_FLYOUT:
                dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(3.5f, 3.0f, 20.5f, 16.0f), 3.0f, 3.0f), br, sw, roundStroke);
                fillPill(7.2f, 5.8f, 10.2f, 8.8f, 1.0f);
                fillPill(13.8f, 5.8f, 16.8f, 8.8f, 1.0f);
                fillPill(7.2f, 10.6f, 10.2f, 13.6f, 1.0f);
                fillPill(13.8f, 10.6f, 16.8f, 13.6f, 1.0f);
                drawLine(9.2f, 20.8f, 12.0f, 18.2f);
                drawLine(14.8f, 20.8f, 12.0f, 18.2f);
                break;
            case ICON_ACTION_CENTER:
                dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(2.8f, 2.8f, 21.2f, 21.2f), 3.5f, 3.5f), br, sw, roundStroke);
                fillPill(5.5f, 5.8f, 11.0f, 9.8f, 1.4f);
                fillPill(13.0f, 5.8f, 18.5f, 9.8f, 1.4f);
                drawLine(5.8f, 13.8f, 18.2f, 13.8f, 1.5f);
                dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(14.5f, 13.8f), 1.8f, 1.8f), br);
                drawLine(5.8f, 17.8f, 18.2f, 17.8f, 1.5f);
                dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(9.5f, 17.8f), 1.8f, 1.8f), br);
                break;
            case ICON_HIDE_TASKBAR:
                drawFrame();
                drawLine(4.5f, 18.2f, 19.5f, 18.2f, 2.0f);
                drawLine(4.8f, 19.2f, 19.2f, 4.8f, 1.8f);
                break;
            case ICON_AUTOHIDE:
                fillPill(4.0f, 15.8f, 20.0f, 19.5f, 1.8f);
                drawLine(12.0f, 4.2f, 12.0f, 13.0f);
                drawLine(8.5f, 9.5f, 12.0f, 13.0f);
                drawLine(15.5f, 9.5f, 12.0f, 13.0f);
                break;
            case ICON_RESERVE_SPACE:
                dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(3.0f, 2.8f, 21.0f, 14.5f), 2.5f, 2.5f), br, sw, roundStroke);
                fillPill(5.2f, 17.5f, 18.8f, 20.5f, 1.5f);
                break;
            case ICON_PREVIEWS:
                dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(4.0f, 3.0f, 20.0f, 14.5f), 2.5f, 2.5f), br, sw, roundStroke);
                drawLine(6.2f, 6.0f, 14.0f, 6.0f, 1.4f);
                fillPill(6.0f, 17.5f, 18.0f, 20.5f, 1.5f);
                break;
            case ICON_DOCK_POSITION:
                drawFrame();
                fillPill(7.5f, 17.0f, 16.5f, 19.8f, 1.4f);
                fillPill(4.2f, 8.5f, 6.4f, 15.5f, 1.0f);
                fillPill(17.6f, 8.5f, 19.8f, 15.5f, 1.0f);
                break;
            case ICON_ICON_SIZE:
                dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(3.0f, 12.5f, 10.0f, 19.5f), 2.0f, 2.0f), br, sw, roundStroke);
                dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(11.0f, 3.5f, 21.0f, 13.5f), 2.5f, 2.5f), br, sw, roundStroke);
                drawLine(5.0f, 9.5f, 9.5f, 5.0f, 1.4f);
                drawLine(14.5f, 19.0f, 19.0f, 14.5f, 1.4f);
                break;
            case ICON_ICON_SPACING:
                dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(2.5f, 6.5f, 8.5f, 17.5f), 2.0f, 2.0f), br, sw, roundStroke);
                dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(15.5f, 6.5f, 21.5f, 17.5f), 2.0f, 2.0f), br, sw, roundStroke);
                drawLine(10.2f, 12.0f, 13.8f, 12.0f, 1.5f);
                break;
            case ICON_CORNERS:
                drawLine(4.5f, 19.5f, 4.5f, 10.5f, 1.8f);
                drawLine(10.5f, 4.5f, 19.5f, 4.5f, 1.8f);
                if (auto* f2d = surf.factory()) {
                    ID2D1PathGeometry* pg = nullptr;
                    if (SUCCEEDED(f2d->CreatePathGeometry(&pg)) && pg) {
                        ID2D1GeometrySink* sink = nullptr;
                        if (SUCCEEDED(pg->Open(&sink)) && sink) {
                            sink->BeginFigure(D2D1::Point2F(4.5f, 10.5f), D2D1_FIGURE_BEGIN_HOLLOW);
                            sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(10.5f, 4.5f), D2D1::SizeF(6.0f, 6.0f), 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                            sink->EndFigure(D2D1_FIGURE_END_OPEN);
                            sink->Close();
                            sink->Release();
                            dc->DrawGeometry(pg, br, 1.8f, roundStroke);
                        }
                        pg->Release();
                    }
                }
                dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(13.5f, 13.5f), 2.2f, 2.2f), br);
                break;
            case ICON_BLUR:
                dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(10.0f, 10.5f), 5.8f, 5.8f), br, sw);
                br->SetColor(D2D1::ColorF(col.r, col.g, col.b, col.a * 0.45f));
                dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(14.5f, 13.8f), 5.5f, 5.5f), br);
                br->SetColor(col);
                dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(14.5f, 13.8f), 5.5f, 5.5f), br, sw);
                break;
            case ICON_OPACITY:
                dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(3.0f, 3.0f, 21.0f, 21.0f), 3.8f, 3.8f), br, sw, roundStroke);
                dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(4.5f, 4.5f, 12.0f, 19.5f), 2.2f, 2.2f), br);
                br->SetColor(D2D1::ColorF(col.r, col.g, col.b, col.a * 0.28f));
                dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(12.0f, 4.5f, 19.5f, 19.5f), 2.2f, 2.2f), br);
                break;
            case ICON_START_MENU:
                fillPill(3.5f, 3.5f, 11.0f, 11.0f, 1.8f);
                fillPill(13.0f, 3.5f, 20.5f, 11.0f, 1.8f);
                fillPill(3.5f, 13.0f, 11.0f, 20.5f, 1.8f);
                fillPill(13.0f, 13.0f, 20.5f, 20.5f, 1.8f);
                break;
            case ICON_EDGE_GLOW:
                if (auto* f2d = surf.factory()) {
                    ID2D1PathGeometry* pg = nullptr;
                    if (SUCCEEDED(f2d->CreatePathGeometry(&pg)) && pg) {
                        ID2D1GeometrySink* sink = nullptr;
                        if (SUCCEEDED(pg->Open(&sink)) && sink) {
                            sink->BeginFigure(D2D1::Point2F(12.0f, 2.5f), D2D1_FIGURE_BEGIN_FILLED);
                            sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(12.6f, 11.4f), D2D1::Point2F(21.5f, 12.0f)));
                            sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(12.6f, 12.6f), D2D1::Point2F(12.0f, 21.5f)));
                            sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(11.4f, 12.6f), D2D1::Point2F(2.5f, 12.0f)));
                            sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(11.4f, 11.4f), D2D1::Point2F(12.0f, 2.5f)));
                            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                            sink->Close();
                            sink->Release();
                            dc->FillGeometry(pg, br);
                        }
                        pg->Release();
                    }
                }
                break;
            default:
                break;
        }
        dc->SetTransform(prev);
    }

    void redraw() {
        if (!hwnd || !surf.dc || !surf.brush) return;
        ID2D1DeviceContext* dc = surf.dc;
        auto* br = surf.brush;

        dc->BeginDraw();
        dc->SetTransform(D2D1::Matrix3x2F::Scale(dpi, dpi));
        if (hasMica) {
            dc->Clear(D2D1::ColorF(0, 0, 0, 0));
        } else {
            dc->Clear(scuro ? D2D1::ColorF(0.125f, 0.125f, 0.125f, 1.0f) : D2D1::ColorF(0.953f, 0.953f, 0.965f, 1.0f));
        }

        const float wDip = dipW();
        const float hDip = dipH();
        const D2D1_COLOR_F txtPri = scuro
            ? D2D1::ColorF(1.0f, 1.0f, 1.0f, isActive ? 0.95f : 0.65f)
            : D2D1::ColorF(0.08f, 0.08f, 0.08f, isActive ? 0.92f : 0.60f);
        const D2D1_COLOR_F txtBody = scuro ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.94f) : D2D1::ColorF(0.08f, 0.08f, 0.08f, 0.90f);
        const D2D1_COLOR_F txtSec = scuro ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.62f) : D2D1::ColorF(0.10f, 0.10f, 0.10f, 0.62f);
        const D2D1_COLOR_F borderCol = scuro ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.075f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.075f);
        const D2D1_COLOR_F ctrlBorder = scuro ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.11f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.12f);

        // 1. Titlebar app icon + "Project Valley"
        if (appIconBmp) {
            dc->DrawBitmap(appIconBmp, D2D1::RectF(16.0f, 11.0f, 34.0f, 29.0f));
        }
        if (tfTitleBar) {
            br->SetColor(txtPri);
            dc->DrawText(L"Project Valley", 14, tfTitleBar, D2D1::RectF(42.0f, 0.0f, SIDEBAR_W - 8.0f, TITLEBAR_H), br);
        }

        // 2. Native Win11 caption buttons (Min / Max / Close)
        const wchar_t capGlyphs[3] = {0xE921, IsZoomed(hwnd) ? (wchar_t)0xE923 : (wchar_t)0xE922, 0xE8BB};
        for (int i = 0; i < 3; i++) {
            float bx = wDip - (3 - i) * CAP_BTN_W;
            D2D1_RECT_F rc = D2D1::RectF(bx, 0.0f, bx + CAP_BTN_W, CAP_BTN_H);
            bool hov = (hoverCapIdx == i);
            bool prs = (pressCapIdx == i);
            if (i == 2 && (hov || prs)) {
                br->SetColor(prs ? D2D1::ColorF(0.70f, 0.16f, 0.12f, 0.90f) : D2D1::ColorF(0.769f, 0.169f, 0.110f, 1.0f));
                dc->FillRectangle(rc, br);
            } else if (hov || prs) {
                br->SetColor(scuro
                    ? D2D1::ColorF(1.0f, 1.0f, 1.0f, prs ? 0.05f : 0.08f)
                    : D2D1::ColorF(0.0f, 0.0f, 0.0f, prs ? 0.04f : 0.06f));
                dc->FillRectangle(rc, br);
            }
            if (tfIconSm) {
                if (i == 2 && (hov || prs)) br->SetColor(D2D1::ColorF(1, 1, 1, 1));
                else br->SetColor(txtPri);
                dc->DrawText(&capGlyphs[i], 1, tfIconSm, rc, br);
            }
        }

        // 3. Left NavigationView items
        for (size_t i = 0; i < navItems.size(); i++) {
            const auto& n = navItems[i];
            const bool sel = (n.page == curPage);
            const bool hov = ((int)i == hoverNavIdx);
            if (n.page == PAGE_TOP_PANEL || n.page == PAGE_ABOUT) {
                br->SetColor(borderCol);
                dc->DrawLine(D2D1::Point2F(16.0f, n.rect.top - 6.0f), D2D1::Point2F(SIDEBAR_W - 16.0f, n.rect.top - 6.0f), br, 1.0f);
            }
            if (sel || hov) {
                D2D1_COLOR_F bg = scuro
                    ? D2D1::ColorF(1.0f, 1.0f, 1.0f, sel ? (hov ? 0.085f : 0.065f) : 0.045f)
                    : D2D1::ColorF(0.0f, 0.0f, 0.0f, sel ? (hov ? 0.060f : 0.045f) : 0.032f);
                br->SetColor(bg);
                dc->FillRoundedRectangle(D2D1::RoundedRect(n.rect, 6.0f, 6.0f), br);
            }
            if (sel) {
                br->SetColor(accent);
                D2D1_RECT_F pill = D2D1::RectF(n.rect.left, n.rect.top + 10.0f, n.rect.left + 3.0f, n.rect.bottom - 10.0f);
                dc->FillRoundedRectangle(D2D1::RoundedRect(pill, 1.5f, 1.5f), br);
            }
            if (n.customIcon != ICON_NONE) {
                drawCustomIcon(dc, br, n.customIcon, n.rect.left + 23.0f, (n.rect.top + n.rect.bottom) * 0.5f, 18.0f, sel ? accent : txtBody);
            } else if (tfIcon && n.glyph) {
                br->SetColor(sel ? accent : txtBody);
                dc->DrawText(&n.glyph, 1, tfIcon, D2D1::RectF(n.rect.left + 10.0f, n.rect.top, n.rect.left + 36.0f, n.rect.bottom), br);
            }
            if (tfNav) {
                br->SetColor(txtBody);
                dc->DrawText(n.title.c_str(), (UINT32)n.title.size(), tfNav,
                             D2D1::RectF(n.rect.left + 44.0f, n.rect.top, n.rect.right - 8.0f, n.rect.bottom), br);
            }
        }

        // 4. Right Content Layer (LayerFillColorDefault with rounded top-left corner)
        D2D1_RECT_F paneRect = D2D1::RectF(SIDEBAR_W, TITLEBAR_H, wDip + 10.0f, hDip + 10.0f);
        D2D1_ROUNDED_RECT paneRR = D2D1::RoundedRect(paneRect, 8.0f, 8.0f);
        br->SetColor(scuro ? D2D1::ColorF(0.227f, 0.227f, 0.227f, 0.30f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.50f));
        dc->FillRoundedRectangle(paneRR, br);
        br->SetColor(borderCol);
        dc->DrawRoundedRectangle(paneRR, br, 1.0f);

        // Page Header
        std::wstring pageTitle;
        for (const auto& n : navItems) if (n.page == curPage) { pageTitle = n.title; break; }
        if (tfPageTitle) {
            br->SetColor(txtBody);
            dc->DrawText(pageTitle.c_str(), (UINT32)pageTitle.size(), tfPageTitle,
                         D2D1::RectF(SIDEBAR_W + 28.0f, TITLEBAR_H + 10.0f, wDip - 28.0f, TITLEBAR_H + HEADER_H), br);
        }

        // 5. Scrollable Content Viewport
        D2D1_RECT_F clipRect = D2D1::RectF(SIDEBAR_W + 1.0f, contentTop(), wDip, hDip);
        dc->PushAxisAlignedClip(clipRect, D2D1_ANTIALIAS_MODE_ALIASED);
        const float offY = contentTop() - scrollY;

        auto shiftRect = [offY](D2D1_RECT_F r) {
            r.top += offY; r.bottom += offY; return r;
        };

        // Section headers
        for (const auto& sh : sections) {
            float sy = sh.y + offY;
            if (sy + 30.0f < contentTop() || sy > hDip) continue;
            if (tfSection) {
                br->SetColor(txtBody);
                dc->DrawText(sh.title.c_str(), (UINT32)sh.title.size(), tfSection,
                             D2D1::RectF(SIDEBAR_W + 28.0f, sy, wDip - 200.0f, sy + 24.0f), br);
            }
            if (sh.hasReset) {
                D2D1_RECT_F rr = shiftRect(sh.resetRect);
                bool hov = (hoverId == sh.resetId);
                br->SetColor(ctrlBg(hov));
                dc->FillRoundedRectangle(D2D1::RoundedRect(rr, 4.0f, 4.0f), br);
                br->SetColor(ctrlBorder);
                dc->DrawRoundedRectangle(D2D1::RoundedRect(rr, 4.0f, 4.0f), br, 1.0f);
                if (tfSmall) {
                    br->SetColor(txtBody);
                    tfSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                    std::wstring rt = L(L"Standaard herstellen", L"Reset to default");
                    dc->DrawText(rt.c_str(), (UINT32)rt.size(), tfSmall, rr, br);
                    tfSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                }
            }
        }

        // SettingsCards
        for (const auto& it : items) {
            D2D1_RECT_F r = shiftRect(it.rect);
            if (r.bottom < contentTop() || r.top > hDip) continue;
            bool cardHov = (hoverId == it.id && (it.kind == CTRL_TOGGLE || it.kind == CTRL_SHORTCUT));
            br->SetColor(cardBg(cardHov));
            D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 6.0f, 6.0f);
            dc->FillRoundedRectangle(rr, br);
            br->SetColor(borderCol);
            dc->DrawRoundedRectangle(rr, br, 1.0f);

            float textLeft = r.left + 18.0f;
            if (it.id == "about_hero" && appIconBmp) {
                dc->DrawBitmap(appIconBmp, D2D1::RectF(r.left + 18.0f, r.top + 18.0f, r.left + 66.0f, r.top + 66.0f));
                textLeft = r.left + 82.0f;
                if (tfHero) {
                    br->SetColor(txtBody);
                    dc->DrawText(it.label.c_str(), (UINT32)it.label.size(), tfHero, D2D1::RectF(textLeft, r.top + 14.0f, r.right - 20.0f, r.top + 42.0f), br);
                }
                if (tfCardDesc) {
                    br->SetColor(txtSec);
                    dc->DrawText(it.desc.c_str(), (UINT32)it.desc.size(), tfCardDesc, D2D1::RectF(textLeft, r.top + 44.0f, r.right - 20.0f, r.bottom - 8.0f), br);
                }
                continue;
            }

            if (it.id == "dynamic_dock_hero") {
                float cx = (r.left + r.right) * 0.5f;
                drawCustomIcon(dc, br, ICON_DYNAMIC_DOCK, cx, r.top + 56.0f, 44.0f, txtSec);
                if (tfSection) {
                    br->SetColor(txtBody);
                    tfSection->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                    dc->DrawText(it.label.c_str(), (UINT32)it.label.size(), tfSection,
                                 D2D1::RectF(r.left + 24.0f, r.top + 96.0f, r.right - 24.0f, r.top + 124.0f), br);
                    tfSection->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                }
                if (tfCardDesc) {
                    br->SetColor(txtSec);
                    tfCardDesc->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                    dc->DrawText(it.desc.c_str(), (UINT32)it.desc.size(), tfCardDesc,
                                 D2D1::RectF(r.left + 40.0f, r.top + 130.0f, r.right - 40.0f, r.bottom - 16.0f), br);
                    tfCardDesc->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                }
                continue;
            }

            if (it.customIcon != ICON_NONE) {
                drawCustomIcon(dc, br, it.customIcon, r.left + 29.0f, (r.top + r.bottom) * 0.5f, 19.0f, txtBody);
                textLeft = r.left + 52.0f;
            } else if (it.glyph && tfIcon) {
                br->SetColor(txtBody);
                dc->DrawText(&it.glyph, 1, tfIcon, D2D1::RectF(r.left + 14.0f, r.top, r.left + 44.0f, r.bottom), br);
                textLeft = r.left + 52.0f;
            }

            D2D1_RECT_F cr = shiftRect(it.ctrlRect);
            float textRight = (it.kind != CTRL_NONE) ? (cr.left - 18.0f) : (r.right - 18.0f);
            if (it.kind == CTRL_TOGGLE) textRight -= 36.0f;
            if (it.kind == CTRL_SLIDER) textRight -= 54.0f;

            if (tfCardTitle) {
                br->SetColor(txtBody);
                dc->DrawText(it.label.c_str(), (UINT32)it.label.size(), tfCardTitle,
                             D2D1::RectF(textLeft, r.top + 10.0f, textRight, r.top + 32.0f), br);
            }
            if (tfCardDesc && !it.desc.empty()) {
                br->SetColor(txtSec);
                dc->DrawText(it.desc.c_str(), (UINT32)it.desc.size(), tfCardDesc,
                             D2D1::RectF(textLeft, r.top + 33.0f, textRight, r.bottom - 6.0f), br);
            }

            // Draw right-hand control
            if (it.kind == CTRL_TOGGLE) {
                float pos = it.boolVal ? 1.0f : 0.0f;
                auto ta = toggleAnim.find(it.id);
                if (ta != toggleAnim.end()) pos = ta->second.pos;
                if (tfSmall) {
                    br->SetColor(txtBody);
                    std::wstring st = it.boolVal ? L(L"Aan", L"On") : L(L"Uit", L"Off");
                    dc->DrawText(st.c_str(), (UINT32)st.size(), tfSmall, D2D1::RectF(cr.left - 34.0f, cr.top, cr.left - 8.0f, cr.bottom), br);
                }
                D2D1_ROUNDED_RECT tr = D2D1::RoundedRect(cr, 10.0f, 10.0f);
                if (pos > 0.5f) {
                    br->SetColor(accent);
                    dc->FillRoundedRectangle(tr, br);
                } else {
                    br->SetColor(scuro ? D2D1::ColorF(1, 1, 1, 0.05f) : D2D1::ColorF(0, 0, 0, 0.04f));
                    dc->FillRoundedRectangle(tr, br);
                    br->SetColor(scuro ? D2D1::ColorF(1, 1, 1, 0.55f) : D2D1::ColorF(0, 0, 0, 0.48f));
                    dc->DrawRoundedRectangle(tr, br, 1.0f);
                }
                float kx = cr.left + 10.0f + pos * 20.0f;
                float ky = (cr.top + cr.bottom) * 0.5f;
                float kr = (hoverId == it.id) ? 6.5f : 5.8f;
                if (pos > 0.5f) br->SetColor(accentTextOnFill);
                else br->SetColor(scuro ? D2D1::ColorF(1, 1, 1, 0.78f) : D2D1::ColorF(0, 0, 0, 0.62f));
                dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kx, ky), kr, kr), br);
            } else if (it.kind == CTRL_COMBO) {
                bool hov = (hoverId == it.id);
                br->SetColor(ctrlBg(hov));
                dc->FillRoundedRectangle(D2D1::RoundedRect(cr, 4.0f, 4.0f), br);
                br->SetColor(ctrlBorder);
                dc->DrawRoundedRectangle(D2D1::RoundedRect(cr, 4.0f, 4.0f), br, 1.0f);
                if (tfSmall) {
                    br->SetColor(txtBody);
                    dc->DrawText(it.extra.c_str(), (UINT32)it.extra.size(), tfSmall,
                                 D2D1::RectF(cr.left + 10.0f, cr.top, cr.right - 26.0f, cr.bottom), br);
                }
                if (tfIconSm) {
                    wchar_t chev = 0xE70D;
                    br->SetColor(txtSec);
                    dc->DrawText(&chev, 1, tfIconSm, D2D1::RectF(cr.right - 24.0f, cr.top, cr.right - 6.0f, cr.bottom), br);
                }
            } else if (it.kind == CTRL_SLIDER) {
                float frac = (it.maxVal > it.minVal) ? (float)(it.intVal - it.minVal) / (float)(it.maxVal - it.minVal) : 0.0f;
                frac = std::clamp(frac, 0.0f, 1.0f);
                float cy = (cr.top + cr.bottom) * 0.5f;
                D2D1_RECT_F track = D2D1::RectF(cr.left, cy - 2.0f, cr.right, cy + 2.0f);
                br->SetColor(scuro ? D2D1::ColorF(1, 1, 1, 0.35f) : D2D1::ColorF(0, 0, 0, 0.30f));
                dc->FillRoundedRectangle(D2D1::RoundedRect(track, 2.0f, 2.0f), br);
                float tx = cr.left + frac * (cr.right - cr.left);
                D2D1_RECT_F fillTrack = D2D1::RectF(cr.left, cy - 2.0f, tx, cy + 2.0f);
                br->SetColor(accent);
                dc->FillRoundedRectangle(D2D1::RoundedRect(fillTrack, 2.0f, 2.0f), br);

                bool hov = (hoverId == it.id || activeSliderId == it.id);
                br->SetColor(scuro ? D2D1::ColorF(0.28f, 0.28f, 0.28f, 1.0f) : D2D1::ColorF(1, 1, 1, 1));
                dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(tx, cy), 9.0f, 9.0f), br);
                br->SetColor(ctrlBorder);
                dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(tx, cy), 9.0f, 9.0f), br, 1.0f);
                br->SetColor(accent);
                dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(tx, cy), hov ? 5.6f : 4.5f, hov ? 5.6f : 4.5f), br);

                if (tfSmall) {
                    std::wstring valStr = std::to_wstring(it.intVal) + it.unit;
                    br->SetColor(txtSec);
                    tfSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                    dc->DrawText(valStr.c_str(), (UINT32)valStr.size(), tfSmall,
                                 D2D1::RectF(cr.left - 56.0f, cr.top, cr.left - 10.0f, cr.bottom), br);
                    tfSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                }
            } else if (it.kind == CTRL_TEXTBOX) {
                bool foc = (focusedTextId == it.id);
                bool hov = (hoverId == it.id);
                br->SetColor(foc ? (scuro ? D2D1::ColorF(0.12f, 0.12f, 0.12f, 0.85f) : D2D1::ColorF(1, 1, 1, 0.96f)) : ctrlBg(hov));
                dc->FillRoundedRectangle(D2D1::RoundedRect(cr, 4.0f, 4.0f), br);
                br->SetColor(ctrlBorder);
                dc->DrawRoundedRectangle(D2D1::RoundedRect(cr, 4.0f, 4.0f), br, 1.0f);
                br->SetColor(foc ? accent : (scuro ? D2D1::ColorF(1, 1, 1, 0.35f) : D2D1::ColorF(0, 0, 0, 0.35f)));
                dc->DrawLine(D2D1::Point2F(cr.left + 2.0f, cr.bottom - 1.0f), D2D1::Point2F(cr.right - 2.0f, cr.bottom - 1.0f), br, foc ? 2.0f : 1.0f);
                if (tfSmall) {
                    std::wstring disp = it.extra.empty() ? (foc ? L"" : L"Auto") : it.extra;
                    if (foc && caretVisible) disp += L"|";
                    br->SetColor(it.extra.empty() && !foc ? txtSec : txtBody);
                    dc->DrawText(disp.c_str(), (UINT32)disp.size(), tfSmall,
                                 D2D1::RectF(cr.left + 10.0f, cr.top, cr.right - 10.0f, cr.bottom), br);
                }
            } else if (it.kind == CTRL_BUTTON || it.kind == CTRL_SHORTCUT) {
                bool hov = (hoverId == it.id);
                bool rec = (it.kind == CTRL_SHORTCUT && recordingShortcut);
                bool useAccent = rec || it.primaryBtn;
                br->SetColor(useAccent ? accent : ctrlBg(hov));
                dc->FillRoundedRectangle(D2D1::RoundedRect(cr, 4.0f, 4.0f), br);
                br->SetColor(useAccent ? accent : ctrlBorder);
                dc->DrawRoundedRectangle(D2D1::RoundedRect(cr, 4.0f, 4.0f), br, 1.0f);
                if (tfSmall) {
                    br->SetColor(useAccent ? accentTextOnFill : txtBody);
                    tfSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                    dc->DrawText(it.extra.c_str(), (UINT32)it.extra.size(), tfSmall, cr, br);
                    tfSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                }
            }
        }

        // Panel Layout Module Groups & Rows
        for (const auto& mg : modGroups) {
            float gy = mg.y + offY;
            if (gy + 22.0f < contentTop() || gy > hDip) continue;
            if (tfSmallBold) {
                br->SetColor(txtSec);
                dc->DrawText(mg.title.c_str(), (UINT32)mg.title.size(), tfSmallBold,
                             D2D1::RectF(SIDEBAR_W + 30.0f, gy, wDip - 40.0f, gy + 20.0f), br);
            }
        }
        for (const auto& mr : modRows) {
            D2D1_RECT_F r = shiftRect(mr.rect);
            if (r.bottom < contentTop() || r.top > hDip) continue;
            br->SetColor(cardBg(false));
            dc->FillRoundedRectangle(D2D1::RoundedRect(r, 6.0f, 6.0f), br);
            br->SetColor(borderCol);
            dc->DrawRoundedRectangle(D2D1::RoundedRect(r, 6.0f, 6.0f), br, 1.0f);

            D2D1_RECT_F badge = D2D1::RectF(r.left + 12.0f, r.top + 9.0f, r.left + 40.0f, r.top + 37.0f);
            float brR = ((mr.badgeRgb >> 16) & 0xFF) / 255.0f;
            float brG = ((mr.badgeRgb >> 8) & 0xFF) / 255.0f;
            float brB = (mr.badgeRgb & 0xFF) / 255.0f;
            br->SetColor(D2D1::ColorF(brR, brG, brB, 1.0f));
            dc->FillRoundedRectangle(D2D1::RoundedRect(badge, 6.0f, 6.0f), br);
            if (tfIconSm) {
                br->SetColor(D2D1::ColorF(1, 1, 1, 1));
                dc->DrawText(&mr.glyph, 1, tfIconSm, badge, br);
            }
            if (tfCardTitle) {
                br->SetColor(txtBody);
                dc->DrawText(mr.name.c_str(), (UINT32)mr.name.size(), tfCardTitle,
                             D2D1::RectF(r.left + 50.0f, r.top, mr.upRect.left - 10.0f, r.bottom), br);
            }

            bool canReorder = (mr.zone != "hidden");
            auto drawArrowBtn = [&](const D2D1_RECT_F& arRaw, const std::string& aid, wchar_t gl, bool en) {
                D2D1_RECT_F ar = shiftRect(arRaw);
                bool hov = en && (hoverId == aid);
                br->SetColor(ctrlBg(hov));
                dc->FillRoundedRectangle(D2D1::RoundedRect(ar, 4.0f, 4.0f), br);
                br->SetColor(ctrlBorder);
                dc->DrawRoundedRectangle(D2D1::RoundedRect(ar, 4.0f, 4.0f), br, 1.0f);
                if (tfIconSm) {
                    br->SetColor(en ? txtBody : D2D1::ColorF(txtSec.r, txtSec.g, txtSec.b, 0.30f));
                    dc->DrawText(&gl, 1, tfIconSm, ar, br);
                }
            };
            drawArrowBtn(mr.upRect, "mod_up:" + mr.modKey, 0xE70E, canReorder && mr.indexInZone > 0);
            drawArrowBtn(mr.downRect, "mod_dn:" + mr.modKey, 0xE70D, canReorder && mr.indexInZone + 1 < mr.zoneCount);

            D2D1_RECT_F cr = shiftRect(mr.comboRect);
            bool chov = (hoverId == ("mod_zone:" + mr.modKey));
            br->SetColor(ctrlBg(chov));
            dc->FillRoundedRectangle(D2D1::RoundedRect(cr, 4.0f, 4.0f), br);
            br->SetColor(ctrlBorder);
            dc->DrawRoundedRectangle(D2D1::RoundedRect(cr, 4.0f, 4.0f), br, 1.0f);
            std::wstring zLbl = (mr.zone == "left") ? L(L"Links", L"Left")
                              : (mr.zone == "center") ? L(L"Midden", L"Center")
                              : (mr.zone == "right") ? L(L"Rechts", L"Right")
                              : L(L"Uit", L"Hidden");
            if (tfSmall) {
                br->SetColor(txtBody);
                dc->DrawText(zLbl.c_str(), (UINT32)zLbl.size(), tfSmall,
                             D2D1::RectF(cr.left + 10.0f, cr.top, cr.right - 24.0f, cr.bottom), br);
            }
            if (tfIconSm) {
                wchar_t chev = 0xE70D;
                br->SetColor(txtSec);
                dc->DrawText(&chev, 1, tfIconSm, D2D1::RectF(cr.right - 22.0f, cr.top, cr.right - 6.0f, cr.bottom), br);
            }
        }

        dc->PopAxisAlignedClip();

        // 6. Thin Windows 11 overlay scrollbar
        scrollThumbRect = {};
        float mx = maxScroll();
        if (mx > 0.5f) {
            float viewH = hDip - contentTop();
            float trackTop = contentTop() + 6.0f;
            float trackBot = hDip - 6.0f;
            float trackH = std::max(20.0f, trackBot - trackTop);
            float thumbH = std::max(28.0f, trackH * (viewH / contentHeight));
            float thumbY = trackTop + (trackH - thumbH) * (scrollY / mx);
            float thumbW = (draggingScrollbar || hoverId == "scrollbar") ? 6.0f : 3.0f;
            scrollThumbRect = D2D1::RectF(wDip - 10.0f, thumbY, wDip - 2.0f, thumbY + thumbH);
            D2D1_RECT_F visThumb = D2D1::RectF(wDip - 4.0f - thumbW, thumbY, wDip - 4.0f, thumbY + thumbH);
            br->SetColor(scuro ? D2D1::ColorF(1, 1, 1, 0.45f) : D2D1::ColorF(0, 0, 0, 0.40f));
            dc->FillRoundedRectangle(D2D1::RoundedRect(visThumb, thumbW * 0.5f, thumbW * 0.5f), br);
        }

        surf.endDraw();
    }

    static bool ptIn(const D2D1_RECT_F& r, float x, float y) {
        return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
    }

    int hitCaptionBtn(float x, float y) const {
        if (y < 0.0f || y > CAP_BTN_H) return -1;
        const float wDip = dipW();
        for (int i = 0; i < 3; i++) {
            float bx = wDip - (3 - i) * CAP_BTN_W;
            if (x >= bx && x < bx + CAP_BTN_W) return i;
        }
        return -1;
    }

    void updateSliderFromX(const HitItem& it, float x, bool forceNotify) {
        float frac = (x - it.ctrlRect.left) / std::max(1.0f, it.ctrlRect.right - it.ctrlRect.left);
        frac = std::clamp(frac, 0.0f, 1.0f);
        int val = it.minVal + (int)std::lround(frac * (it.maxVal - it.minVal));
        val = std::clamp(val, it.minVal, it.maxVal);

        bool changed = false;
        if (it.id == "top_height")       { changed = (stPanelHeight != val);     stPanelHeight = val;     setRegDword(L"PanelHeight", (DWORD)val); }
        else if (it.id == "dock_iconsize"){ changed = (stDockIconSize != val);    stDockIconSize = val;    setRegDword(L"DockIconSize", (DWORD)val); }
        else if (it.id == "dock_spacing") { changed = (stDockIconSpacing != val); stDockIconSpacing = val; setRegDword(L"DockIconSpacing", (DWORD)val); }
        else if (it.id == "dock_blur")    { changed = (stDockBlur != val);        stDockBlur = val;        setRegDword(L"DockGlassBlur", (DWORD)val); }
        else if (it.id == "dock_opacity") { changed = (stDockOpacity != val);     stDockOpacity = val;     setRegDword(L"DockGlassOpacity", (DWORD)val); }
        else if (it.id == "dock_sat")     { changed = (stDockSaturation != val);  stDockSaturation = val;  setRegDword(L"DockGlassSaturation", (DWORD)val); }
        else if (it.id == "dock_edge")    { changed = (stDockEdgeLight != val);   stDockEdgeLight = val;   setRegDword(L"DockGlassEdgeLight", (DWORD)val); }

        if (changed) {
            rebuildLayout();
            redraw();
        }
        ULONGLONG now = GetTickCount64();
        if (forceNotify || (changed && now - lastSliderNotifyMs >= 35)) {
            lastSliderNotifyMs = now;
            notifyChanged();
        }
    }

    void openComboMenu(const std::string& id, const D2D1_RECT_F& screenDipRect) {
        POINT pt{
            (LONG)std::lround(screenDipRect.left * dpi),
            (LONG)std::lround((screenDipRect.bottom + 4.0f) * dpi)
        };
        ClientToScreen(hwnd, &pt);

        std::vector<menu::Voce> voci;
        auto addOpt = [&](const std::wstring& txt, UINT uid, bool chk) {
            menu::Voce v = menu::voce(txt, uid);
            v.spuntata = chk;
            voci.push_back(v);
        };

        if (id == "autostart_mode") {
            addOpt(L(L"Uit", L"Off"),                                         1, stAutostartMode == autostart::MODE_OFF);
            addOpt(L(L"Standaard (Register)", L"Standard (Registry)"),         2, stAutostartMode == autostart::MODE_REGISTRY);
            addOpt(L(L"Snel (Taakplanner)", L"Fast (Task Scheduler)"),         3, stAutostartMode == autostart::MODE_TASK);
            addOpt(L(L"Instant (Service)", L"Instant (Service)"),              4, stAutostartMode == autostart::MODE_SERVICE);
            UINT c = menu::mostra(voci, pt, hwnd);
            if (c) {
                autostart::Mode target = (autostart::Mode)(c - 1);
                if (target != stAutostartMode) {
                    autostart::applyMode(target, stAutostartElevated, hwnd);
                    stAutostartMode = autostart::detectCurrentMode();
                    stAutostartElevated = autostart::readElevatedPref();
                    syncToggleTarget("autostart_elev", stAutostartElevated, true);
                    rebuildLayout();
                    redraw();
                }
            }
        } else if (id == "language") {
            addOpt(L(L"Systeemstandaard", L"System default"), 1, _wcsicmp(stLanguage.c_str(), L"Default") == 0);
            addOpt(L"Nederlands", 2, _wcsicmp(stLanguage.c_str(), L"nl-NL") == 0);
            addOpt(L"English",    3, _wcsicmp(stLanguage.c_str(), L"en-US") == 0);
            addOpt(L"Deutsch",    4, _wcsicmp(stLanguage.c_str(), L"de-DE") == 0);
            addOpt(L"Français",   5, _wcsicmp(stLanguage.c_str(), L"fr-FR") == 0);
            addOpt(L"Español",    6, _wcsicmp(stLanguage.c_str(), L"es-ES") == 0);
            addOpt(L"Italiano",   7, _wcsicmp(stLanguage.c_str(), L"it-IT") == 0);
            UINT c = menu::mostra(voci, pt, hwnd);
            if (c) {
                const wchar_t* vals[] = {L"Default", L"nl-NL", L"en-US", L"de-DE", L"fr-FR", L"es-ES", L"it-IT"};
                stLanguage = vals[c - 1];
                setRegStr(L"Language", stLanguage);
                notifyChanged();
                refreshAppearance();
            }
        } else if (id == "theme") {
            addOpt(L(L"Systeem", L"System"), 1, _wcsicmp(stTheme.c_str(), L"System") == 0);
            addOpt(L(L"Licht", L"Light"),    2, _wcsicmp(stTheme.c_str(), L"Light") == 0);
            addOpt(L(L"Donker", L"Dark"),    3, _wcsicmp(stTheme.c_str(), L"Dark") == 0);
            UINT c = menu::mostra(voci, pt, hwnd);
            if (c) {
                const wchar_t* vals[] = {L"System", L"Light", L"Dark"};
                stTheme = vals[c - 1];
                setRegStr(L"Theme", stTheme);
                notifyChanged();
                refreshAppearance();
            }
        } else if (id == "dock_pos") {
            addOpt(L(L"Onder", L"Bottom"), 1, stDockPosition == 0);
            addOpt(L(L"Boven", L"Top"),    2, stDockPosition == 1);
            addOpt(L(L"Links", L"Left"),   3, stDockPosition == 2);
            addOpt(L(L"Rechts", L"Right"), 4, stDockPosition == 3);
            UINT c = menu::mostra(voci, pt, hwnd);
            if (c) {
                stDockPosition = (int)(c - 1);
                setRegDword(L"DockPosition", (DWORD)stDockPosition);
                notifyChanged();
                rebuildLayout();
                redraw();
            }
        } else if (id == "dock_corners") {
            addOpt(L(L"Afgerond", L"Rounded"),              1, stDockCorners == 0);
            addOpt(L(L"Licht afgerond", L"Slightly rounded"), 2, stDockCorners == 1);
            addOpt(L(L"Hoekig", L"Square"),                 3, stDockCorners == 2);
            UINT c = menu::mostra(voci, pt, hwnd);
            if (c) {
                stDockCorners = (int)(c - 1);
                setRegDword(L"DockCorners", (DWORD)stDockCorners);
                notifyChanged();
                rebuildLayout();
                redraw();
            }
        } else if (id.rfind("mod_zone:", 0) == 0) {
            std::string modKey = id.substr(9);
            std::string curZone = "hidden";
            if (std::find(stModLeft.begin(), stModLeft.end(), modKey) != stModLeft.end()) curZone = "left";
            else if (std::find(stModCenter.begin(), stModCenter.end(), modKey) != stModCenter.end()) curZone = "center";
            else if (std::find(stModRight.begin(), stModRight.end(), modKey) != stModRight.end()) curZone = "right";

            addOpt(L(L"Links", L"Left"),    1, curZone == "left");
            addOpt(L(L"Midden", L"Center"), 2, curZone == "center");
            addOpt(L(L"Rechts", L"Right"),  3, curZone == "right");
            addOpt(L(L"Uit", L"Hidden"),    4, curZone == "hidden");
            UINT c = menu::mostra(voci, pt, hwnd);
            if (c) {
                const char* zones[] = {"left", "center", "right", "hidden"};
                std::string target = zones[c - 1];
                if (target != curZone) {
                    auto rm = [&](std::vector<std::string>& v) {
                        v.erase(std::remove(v.begin(), v.end(), modKey), v.end());
                    };
                    rm(stModLeft); rm(stModCenter); rm(stModRight);
                    if (target == "left") stModLeft.push_back(modKey);
                    else if (target == "center") stModCenter.push_back(modKey);
                    else if (target == "right") stModRight.push_back(modKey);
                    savePanelZones();
                    rebuildLayout();
                    redraw();
                }
            }
        }
    }

    void handleToggle(const std::string& id) {
        auto flip = [&](bool& b, const wchar_t* regName) {
            b = !b;
            setRegDword(regName, b ? 1 : 0);
            animateToggle(id, b);
        };
        if (id == "autostart_elev") {
            bool targetElev = !stAutostartElevated;
            if (autostart::applyMode(stAutostartMode, targetElev, hwnd)) {
                stAutostartElevated = targetElev;
                animateToggle(id, stAutostartElevated);
            }
            stAutostartMode = autostart::detectCurrentMode();
            stAutostartElevated = autostart::readElevatedPref();
            rebuildLayout();
            redraw();
            return;
        } else if (id == "auto_updates") {
            flip(stAutoCheckUpdates, L"AutoCheckUpdates");
        } else if (id == "top_show") {
            flip(stShowTopPanel, L"ShowTopPanel");
            if (stShowTopPanel) setRegDword(L"UseNativeTopPanel", 1);
        } else if (id == "top_batt")       flip(stShowBatteryPct, L"ShowBatteryPercentage");
        else if (id == "top_tray")         flip(stUseCustomTray, L"UseCustomTrayMenu");
        else if (id == "top_ac")           flip(stUseCustomAC, L"UseCustomActionCenter");
        else if (id == "dock_show")        flip(stShowDock, L"ShowDock");
        else if (id == "dock_hide_tb")     flip(stHideTaskbar, L"HideTaskbar");
        else if (id == "dock_autohide")    flip(stDockAutoHide, L"DockAutoHide");
        else if (id == "dock_reserve")     flip(stDockReserveSpace, L"DockReserveSpace");
        else if (id == "dock_previews")    flip(stDockShowPreviews, L"DockShowPreviews");
        else if (id == "dock_multimon")    flip(stDockMultiMonitor, L"DockMultiMonitor");
        else if (id == "dock_media")       flip(stDockShowMedia, L"DockShowMediaPlayer");
        else if (id == "start_dock")       flip(stDockStartMenu, L"DockStartMenu");
        else if (id == "search_en")        flip(stSearchEnabled, L"SearchEnabled");
        else if (id == "search_glow")      flip(stSearchEdgeGlow, L"SearchEdgeGlow");
        else return;

        notifyChanged();
        rebuildLayout();
        redraw();
    }

    void commitFocusedText() {
        if (focusedTextId == "lat") {
            setRegStr(L"Latitude", stLat);
            notifyChanged();
        } else if (focusedTextId == "lon") {
            setRegStr(L"Longitude", stLon);
            notifyChanged();
        }
        focusedTextId.clear();
        KillTimer(hwnd, TIMER_CARET);
    }

    void onLeftDown(float x, float y) {
        int cap = hitCaptionBtn(x, y);
        if (cap >= 0) {
            pressCapIdx = cap;
            SetCapture(hwnd);
            redraw();
            return;
        }

        // Sidebar navigation
        for (const auto& n : navItems) {
            if (ptIn(n.rect, x, y)) {
                if (focusedTextId.size()) commitFocusedText();
                if (recordingShortcut) {
                    recordingShortcut = false;
                    if (onRecordingChanged) onRecordingChanged(false);
                }
                if (curPage != n.page) {
                    curPage = n.page;
                    scrollY = scrollTarget = 0.0f;
                    rebuildLayout();
                    redraw();
                }
                return;
            }
        }

        // Scrollbar thumb drag
        if (scrollThumbRect.right > scrollThumbRect.left && ptIn(scrollThumbRect, x, y)) {
            draggingScrollbar = true;
            scrollbarDragOffset = y - scrollThumbRect.top;
            SetCapture(hwnd);
            redraw();
            return;
        }

        if (y < contentTop()) return;
        const float cy = y - contentTop() + scrollY;

        // Section reset buttons
        for (const auto& sh : sections) {
            if (sh.hasReset && ptIn(sh.resetRect, x, cy)) {
                if (sh.resetId == "reset_panel") {
                    stModLeft = {"weather"};
                    stModCenter = {"search", "appname"};
                    stModRight = {"tray", "actioncenter", "datetime"};
                    savePanelZones();
                    rebuildLayout();
                    redraw();
                } else if (sh.resetId == "reset_glass") {
                    stDockBlur = 56; stDockOpacity = 62; stDockSaturation = 145; stDockEdgeLight = 15;
                    setRegDword(L"DockGlassBlur", 56);
                    setRegDword(L"DockGlassOpacity", 62);
                    setRegDword(L"DockGlassSaturation", 145);
                    setRegDword(L"DockGlassEdgeLight", 15);
                    notifyChanged();
                    rebuildLayout();
                    redraw();
                }
                return;
            }
        }

        // Panel layout module rows
        for (const auto& mr : modRows) {
            if (!ptIn(mr.rect, x, cy)) continue;
            auto reorder = [&](int delta) {
                std::vector<std::string>* z = (mr.zone == "left") ? &stModLeft
                                            : (mr.zone == "center") ? &stModCenter
                                            : (mr.zone == "right") ? &stModRight : nullptr;
                if (!z) return;
                int idx = mr.indexInZone;
                int tgt = idx + delta;
                if (tgt < 0 || tgt >= (int)z->size()) return;
                std::swap((*z)[idx], (*z)[tgt]);
                savePanelZones();
                rebuildLayout();
                redraw();
            };
            if (ptIn(mr.upRect, x, cy)) { reorder(-1); return; }
            if (ptIn(mr.downRect, x, cy)) { reorder(+1); return; }
            if (ptIn(mr.comboRect, x, cy)) {
                D2D1_RECT_F sr = mr.comboRect;
                sr.top += contentTop() - scrollY;
                sr.bottom += contentTop() - scrollY;
                openComboMenu("mod_zone:" + mr.modKey, sr);
                return;
            }
            return;
        }

        // Standard cards & controls
        std::string prevFocus = focusedTextId;
        bool clickedText = false;
        for (const auto& it : items) {
            if (!ptIn(it.rect, x, cy)) continue;
            if (it.kind == CTRL_TOGGLE) {
                if (prevFocus.size()) commitFocusedText();
                handleToggle(it.id);
                return;
            }
            if (it.kind == CTRL_COMBO && ptIn(it.ctrlRect, x, cy)) {
                if (prevFocus.size()) commitFocusedText();
                D2D1_RECT_F sr = it.ctrlRect;
                sr.top += contentTop() - scrollY;
                sr.bottom += contentTop() - scrollY;
                openComboMenu(it.id, sr);
                return;
            }
            if (it.kind == CTRL_SLIDER && ptIn(D2D1::RectF(it.ctrlRect.left - 8.0f, it.ctrlRect.top - 4.0f, it.ctrlRect.right + 8.0f, it.ctrlRect.bottom + 4.0f), x, cy)) {
                if (prevFocus.size()) commitFocusedText();
                activeSliderId = it.id;
                SetCapture(hwnd);
                updateSliderFromX(it, x, false);
                return;
            }
            if (it.kind == CTRL_TEXTBOX && ptIn(it.ctrlRect, x, cy)) {
                if (prevFocus.size() && prevFocus != it.id) commitFocusedText();
                focusedTextId = it.id;
                caretVisible = true;
                SetTimer(hwnd, TIMER_CARET, 530, nullptr);
                clickedText = true;
                redraw();
                return;
            }
            if (it.kind == CTRL_BUTTON && ptIn(it.ctrlRect, x, cy)) {
                if (prevFocus.size()) commitFocusedText();
                if (it.id == "restart_app") {
                    if (onRestartApp) onRestartApp();
                } else if (it.id == "quit_app") {
                    if (onExitApp) onExitApp();
                } else if (it.id == "update_action") {
                    if (updState == UPD_AVAILABLE) {
                        if (onInstallUpdate) onInstallUpdate();
                    } else if (updState == UPD_ERROR && updDownloadFailed) {
                        if (onOpenReleasePage) onOpenReleasePage();
                    } else if (updState == UPD_IDLE || updState == UPD_UP_TO_DATE || updState == UPD_ERROR) {
                        if (onCheckUpdates) onCheckUpdates();
                    }
                } else if (it.id == "search_reset") {
                    stSearchMods = 1;
                    stSearchVk = VK_SPACE;
                    setRegDword(L"SearchShortcutModifiers", 1);
                    setRegDword(L"SearchShortcutKey", VK_SPACE);
                    notifyChanged();
                    rebuildLayout();
                    redraw();
                }
                return;
            }
            if (it.kind == CTRL_SHORTCUT) {
                if (prevFocus.size()) commitFocusedText();
                recordingShortcut = !recordingShortcut;
                if (onRecordingChanged) onRecordingChanged(recordingShortcut);
                rebuildLayout();
                redraw();
                return;
            }
        }
        if (!clickedText && prevFocus.size()) {
            commitFocusedText();
            rebuildLayout();
            redraw();
        }
    }

    void onLeftUp(float x, float y) {
        if (pressCapIdx >= 0) {
            int cap = pressCapIdx;
            pressCapIdx = -1;
            ReleaseCapture();
            if (hitCaptionBtn(x, y) == cap) {
                if (cap == 0) ShowWindow(hwnd, SW_MINIMIZE);
                else if (cap == 1) ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
                else if (cap == 2) PostMessageW(hwnd, WM_CLOSE, 0, 0);
            }
            redraw();
            return;
        }
        if (draggingScrollbar) {
            draggingScrollbar = false;
            ReleaseCapture();
            redraw();
            return;
        }
        if (!activeSliderId.empty()) {
            std::string sid = activeSliderId;
            activeSliderId.clear();
            ReleaseCapture();
            for (const auto& it : items) {
                if (it.id == sid) { updateSliderFromX(it, x, true); break; }
            }
            redraw();
        }
    }

    void onMouseMove(float x, float y) {
        if (draggingScrollbar) {
            float mx = maxScroll();
            if (mx > 0.0f) {
                float viewH = dipH() - contentTop();
                float trackTop = contentTop() + 6.0f;
                float trackBot = dipH() - 6.0f;
                float trackH = std::max(20.0f, trackBot - trackTop);
                float thumbH = std::max(28.0f, trackH * (viewH / contentHeight));
                float denom = std::max(1.0f, trackH - thumbH);
                float frac = std::clamp((y - scrollbarDragOffset - trackTop) / denom, 0.0f, 1.0f);
                scrollY = scrollTarget = frac * mx;
                redraw();
            }
            return;
        }
        if (!activeSliderId.empty()) {
            for (const auto& it : items) {
                if (it.id == activeSliderId) { updateSliderFromX(it, x, false); break; }
            }
            return;
        }

        int newCap = hitCaptionBtn(x, y);
        int newNav = -1;
        for (size_t i = 0; i < navItems.size(); i++) {
            if (ptIn(navItems[i].rect, x, y)) { newNav = (int)i; break; }
        }
        std::string newHover;
        if (scrollThumbRect.right > scrollThumbRect.left && ptIn(scrollThumbRect, x, y)) {
            newHover = "scrollbar";
        } else if (y >= contentTop()) {
            const float cy = y - contentTop() + scrollY;
            for (const auto& sh : sections) {
                if (sh.hasReset && ptIn(sh.resetRect, x, cy)) { newHover = sh.resetId; break; }
            }
            if (newHover.empty()) {
                for (const auto& mr : modRows) {
                    if (ptIn(mr.upRect, x, cy)) { newHover = "mod_up:" + mr.modKey; break; }
                    if (ptIn(mr.downRect, x, cy)) { newHover = "mod_dn:" + mr.modKey; break; }
                    if (ptIn(mr.comboRect, x, cy)) { newHover = "mod_zone:" + mr.modKey; break; }
                }
            }
            if (newHover.empty()) {
                for (const auto& it : items) {
                    if (it.kind == CTRL_NONE) continue;
                    if (it.kind == CTRL_TOGGLE || it.kind == CTRL_SHORTCUT) {
                        if (ptIn(it.rect, x, cy)) { newHover = it.id; break; }
                    } else if (ptIn(it.ctrlRect, x, cy)) {
                        newHover = it.id; break;
                    }
                }
            }
        }
        if (newCap != hoverCapIdx || newNav != hoverNavIdx || newHover != hoverId) {
            hoverCapIdx = newCap;
            hoverNavIdx = newNav;
            hoverId = newHover;
            redraw();
        }
    }

    static LRESULT CALLBACK wndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
        if (m == WM_NCCREATE) {
            SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams);
        }
        Window* self = (Window*)GetWindowLongPtrW(h, GWLP_USERDATA);

        switch (m) {
            case WM_NCCALCSIZE: {
                return 0;
            }
            case WM_NCHITTEST: {
                if (!self) break;
                POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                RECT wr{};
                GetWindowRect(h, &wr);
                if (!IsZoomed(h)) {
                    const int b = (int)std::lround(6.0f * self->dpi);
                    bool left = pt.x < wr.left + b;
                    bool right = pt.x >= wr.right - b;
                    bool top = pt.y < wr.top + b;
                    bool bot = pt.y >= wr.bottom - b;
                    if (top && left) return HTTOPLEFT;
                    if (top && right) return HTTOPRIGHT;
                    if (bot && left) return HTBOTTOMLEFT;
                    if (bot && right) return HTBOTTOMRIGHT;
                    if (top) return HTTOP;
                    if (bot) return HTBOTTOM;
                    if (left) return HTLEFT;
                    if (right) return HTRIGHT;
                }
                POINT cp = pt;
                ScreenToClient(h, &cp);
                float xDip = cp.x / self->dpi;
                float yDip = cp.y / self->dpi;
                if (yDip >= 0.0f && yDip < TITLEBAR_H) {
                    if (self->hitCaptionBtn(xDip, yDip) >= 0) return HTCLIENT;
                    return HTCAPTION;
                }
                return HTCLIENT;
            }
            case WM_GETMINMAXINFO: {
                if (!self) break;
                MINMAXINFO* mm = (MINMAXINFO*)l;
                mm->ptMinTrackSize.x = (LONG)std::lround(760.0f * self->dpi);
                mm->ptMinTrackSize.y = (LONG)std::lround(520.0f * self->dpi);
                HMONITOR mon = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
                MONITORINFO mi{};
                mi.cbSize = sizeof(mi);
                if (GetMonitorInfoW(mon, &mi)) {
                    mm->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
                    mm->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
                    mm->ptMaxSize.x = mi.rcWork.right - mi.rcWork.left;
                    mm->ptMaxSize.y = mi.rcWork.bottom - mi.rcWork.top;
                }
                return 0;
            }
            case WM_ERASEBKGND:
                return 1;
            case WM_PAINT:
                if (self) self->redraw();
                ValidateRect(h, nullptr);
                return 0;
            case WM_ACTIVATE:
                if (self) {
                    self->isActive = (LOWORD(w) != WA_INACTIVE);
                    self->redraw();
                    if (self->onWindowStateChanged) self->onWindowStateChanged();
                }
                break;
            case 0x0320: // WM_DWMCOLORIZATIONCOLORCHANGED
                if (self) {
                    self->loadAccentAndTheme();
                    self->redraw();
                }
                break;
            case WM_MOVE:
                if (self && self->onWindowStateChanged) self->onWindowStateChanged();
                return 0;
            case WM_SIZE:
                if (self && w != SIZE_MINIMIZED) {
                    int nw = std::max(1, (int)LOWORD(l));
                    int nh = std::max(1, (int)HIWORD(l));
                    self->W = nw;
                    self->H = nh;
                    self->surf.resize(nw, nh);
                    self->rebuildLayout();
                    self->redraw();
                }
                if (self && self->onWindowStateChanged) self->onWindowStateChanged();
                return 0;
            case WM_DPICHANGED:
                if (self) {
                    self->dpi = HIWORD(w) / 96.0f;
                    const RECT* nr = (const RECT*)l;
                    SetWindowPos(h, nullptr, nr->left, nr->top, nr->right - nr->left, nr->bottom - nr->top, SWP_NOZORDER | SWP_NOACTIVATE);
                    self->rebuildTextFormats();
                    self->rebuildLayout();
                    self->redraw();
                }
                return 0;
            case WM_SETTINGCHANGE:
                if (self) {
                    self->loadAccentAndTheme();
                    self->applyDwmAttributes();
                    self->redraw();
                }
                return 0;
            case WM_MOUSEMOVE:
                if (self) {
                    TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, h, 0};
                    TrackMouseEvent(&tme);
                    self->onMouseMove(GET_X_LPARAM(l) / self->dpi, GET_Y_LPARAM(l) / self->dpi);
                }
                return 0;
            case WM_MOUSELEAVE:
                if (self) {
                    self->hoverCapIdx = -1;
                    self->hoverNavIdx = -1;
                    self->hoverId.clear();
                    self->redraw();
                }
                return 0;
            case WM_LBUTTONDOWN:
                if (self) self->onLeftDown(GET_X_LPARAM(l) / self->dpi, GET_Y_LPARAM(l) / self->dpi);
                return 0;
            case WM_LBUTTONUP:
                if (self) self->onLeftUp(GET_X_LPARAM(l) / self->dpi, GET_Y_LPARAM(l) / self->dpi);
                return 0;
            case WM_MOUSEWHEEL:
                if (self && self->maxScroll() > 0.0f) {
                    float delta = GET_WHEEL_DELTA_WPARAM(w) / 120.0f * 68.0f;
                    self->scrollTarget = std::clamp(self->scrollTarget - delta, 0.0f, self->maxScroll());
                    self->stepAnimation(qpcSec());
                }
                return 0;
            case WM_TIMER:
                if (self && w == TIMER_CARET && !self->focusedTextId.empty()) {
                    self->caretVisible = !self->caretVisible;
                    self->redraw();
                }
                return 0;
            case WM_KEYDOWN:
            case WM_SYSKEYDOWN:
                if (self && self->recordingShortcut) {
                    DWORD vk = (DWORD)w;
                    if (vk == VK_ESCAPE) {
                        self->recordingShortcut = false;
                        if (self->onRecordingChanged) self->onRecordingChanged(false);
                        self->rebuildLayout();
                        self->redraw();
                        return 0;
                    }
                    if (vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU ||
                        vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
                        vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
                        vk == VK_LWIN || vk == VK_RWIN) {
                        return 0;
                    }
                    DWORD mods = 0;
                    if (GetKeyState(VK_MENU) & 0x8000) mods |= 1;
                    if (GetKeyState(VK_CONTROL) & 0x8000) mods |= 2;
                    if (GetKeyState(VK_SHIFT) & 0x8000) mods |= 4;
                    if ((GetKeyState(VK_LWIN) & 0x8000) || (GetKeyState(VK_RWIN) & 0x8000)) mods |= 8;
                    if (mods != 0) {
                        self->stSearchMods = mods;
                        self->stSearchVk = vk;
                        setRegDword(L"SearchShortcutModifiers", mods);
                        setRegDword(L"SearchShortcutKey", vk);
                        self->recordingShortcut = false;
                        if (self->onRecordingChanged) self->onRecordingChanged(false);
                        self->notifyChanged();
                        self->rebuildLayout();
                        self->redraw();
                    }
                    return 0;
                }
                if (self && !self->focusedTextId.empty()) {
                    std::wstring& buf = (self->focusedTextId == "lat") ? self->stLat : self->stLon;
                    if (w == VK_RETURN) {
                        self->commitFocusedText();
                        self->rebuildLayout();
                        self->redraw();
                        return 0;
                    } else if (w == VK_ESCAPE) {
                        self->focusedTextId.clear();
                        KillTimer(h, TIMER_CARET);
                        self->loadAllState();
                        self->rebuildLayout();
                        self->redraw();
                        return 0;
                    } else if (w == VK_BACK && !buf.empty()) {
                        buf.pop_back();
                        self->rebuildLayout();
                        self->redraw();
                        return 0;
                    }
                }
                break;
            case WM_CHAR:
                if (self && !self->focusedTextId.empty()) {
                    wchar_t ch = (wchar_t)w;
                    if ((ch >= L'0' && ch <= L'9') || ch == L'.' || ch == L'-' || ch == L',') {
                        std::wstring& buf = (self->focusedTextId == "lat") ? self->stLat : self->stLon;
                        if (buf.size() < 20) {
                            buf.push_back(ch == L',' ? L'.' : ch);
                            self->rebuildLayout();
                            self->redraw();
                        }
                    }
                    return 0;
                }
                break;
            case WM_CLOSE:
                if (self && !self->focusedTextId.empty()) self->commitFocusedText();
                DestroyWindow(h);
                return 0;
            case WM_NCDESTROY:
                if (self) {
                    KillTimer(h, TIMER_CARET);
                    if (self->recordingShortcut) {
                        self->recordingShortcut = false;
                        if (self->onRecordingChanged) self->onRecordingChanged(false);
                    }
                    if (self->appIconBmp) { self->appIconBmp->Release(); self->appIconBmp = nullptr; }
                    if (self->iconBigOwned) { DestroyIcon(self->iconBigOwned); self->iconBigOwned = nullptr; }
                    if (self->iconSmallOwned) { DestroyIcon(self->iconSmallOwned); self->iconSmallOwned = nullptr; }
                    self->releaseTextFormats();
                    self->surf.release();
                    self->hwnd = nullptr;
                    if (self->onWindowStateChanged) self->onWindowStateChanged();
                }
                break;
        }
        return DefWindowProcW(h, m, w, l);
    }
};

} // namespace settings
