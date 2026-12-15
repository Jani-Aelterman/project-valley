// Native C++20 WinUI 3 / Windows 11 Modular Top Panel for Project Valley.
// Uses DirectComposition + Direct2D premultiplied alpha + shared dockglass::Backdrop,
// authentic Segoe UI Variable typography & Segoe Fluent Icons, AppBar work-area reservation,
// and a 3-zone (Left / Center / Right) modular layout configurable live from Settings.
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
#include <shellapi.h>
#include <shlwapi.h>
#include <iphlpapi.h>
#include <wlanapi.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <winhttp.h>
#include <wincodec.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "fabbriche.h"
#include "testi.h"
#include "dcomp_surface.h"
#include "dock_glass.h"
#include "menu.h"

namespace topbar {

enum class Module {
    Weather = 0,
    Search = 1,
    AppName = 2,
    Tray = 3,
    ActionCenter = 4,
    DateTime = 5
};

class Panel {
public:
    std::function<void(int anchorX, int anchorY)> onToggleTray;
    std::function<void(int anchorX, int anchorY)> onToggleActionCenter;
    std::function<void()> onOpenSearch;
    std::function<void()> onOpenSettings;
    std::function<void()> onExitApp;
    std::function<void(int, int, int, int)> onSyncExternalBackdrop;

    ~Panel() { destroy(); }

    HWND handle() const { return hwnd; }
    bool isAnimating() const { return animIn; }
    int bottomEdge() const { return (visible && !fsHidden && hwnd) ? (barY + barH) : 0; }
    HWND bottomMostHandle() const {
        if (!visible || fsHidden || !hwnd) return nullptr;
        if (!hasExternalBackdrop() && backdrop.handle() && IsWindowVisible(backdrop.handle())) {
            return backdrop.handle();
        }
        return hwnd;
    }

    void stepAnimation(double nowSec) {
        if (!animIn || !hwnd || !visible || fsHidden) return;
        const double u = std::clamp((nowSec - animStartT) / 0.28, 0.0, 1.0);
        if (u >= 1.0) {
            animIn = false;
            surface.setOffset(0.0f, 0.0f);
            SetWindowPos(hwnd, HWND_TOPMOST, barX, barY, barW, barH, SWP_NOACTIVATE | SWP_NOREDRAW);
            placeBackdrop();
        } else {
            applySlideFrame(false, u);
        }
    }

    void init(HINSTANCE inst) {
        if (hwnd) return;
        hInst = inst;
        loadCachedWeather();
        registerClass();
        createWindow();
        reloadSettings();
        startWeatherThread();
    }

    void destroy() {
        stopWeatherThread();
        if (hwnd) {
            KillTimer(hwnd, TIMER_STATUS);
            KillTimer(hwnd, TIMER_WEATHER);
        }
        unregisterAppBar();
        clearIcons();
        releaseTextFormats();
        noise.release();
        surface.release();
        if (hasExternalBackdrop()) {
            onSyncExternalBackdrop(0, 0, 0, 0);
        }
        backdrop.destroy();
        if (hwnd) {
            DestroyWindow(hwnd);
            hwnd = nullptr;
        }
    }

    void reloadSettings() {
        const bool wantShow = (readRegDword(L"ShowTopPanel", 1) != 0) &&
                              (readRegDword(L"UseNativeTopPanel", 1) != 0);
        int hDip = (int)readRegDword(L"PanelHeight", 32);
        hDip = std::clamp(hDip, 28, 64);
        panelHeightDip = hDip;

        showBatteryPct = readRegDword(L"ShowBatteryPercentage", 0) != 0;
        useCustomTray = readRegDword(L"UseCustomTrayMenu", 1) != 0;
        useCustomAC = readRegDword(L"UseCustomActionCenter", 1) != 0;

        const std::wstring newLat = readRegString(L"Latitude", L"");
        const std::wstring newLon = readRegString(L"Longitude", L"");
        bool coordsChanged = false;
        {
            std::lock_guard<std::mutex> lk(weatherMtx);
            coordsChanged = (newLat != latSetting || newLon != lonSetting);
            latSetting = newLat;
            lonSetting = newLon;
        }

        parseModules(
            readRegString(L"PanelLeftModules", L"weather"),
            readRegString(L"PanelCenterModules", L"search,appname"),
            readRegString(L"PanelRightModules", L"tray,actioncenter,datetime")
        );

        if (!wantShow) {
            animIn = false;
            hide();
            return;
        }

        const bool wasVisible = visible;
        if (!hwnd) createWindow();
        visible = true;
        fsHidden = false;
        updatePositionAndAppBar(false, wasVisible);
        if (fgTitle.empty()) {
            onForegroundChanged(GetForegroundWindow());
            if (fgTitle.empty()) fgTitle = testi::t(L"Desktop", L"Desktop");
        }
        pollStatus(true);
        pollClock(true);
        if (coordsChanged) {
            triggerWeatherFetch();
        }
        redraw();
        if (!wasVisible) {
            animIn = true;
            animStartT = qpcNowSec();
            applySlideFrame(true, 0.06);
        } else if (!animIn) {
            placeBackdrop();
        }
    }

    void refreshGlass() {
        if (!visible || fsHidden || !hwnd) return;
        if (!animIn) placeBackdrop();
        redraw();
    }

    void setTrayOpen(bool open) {
        if (trayOpen == open) return;
        trayOpen = open;
        if (visible && !fsHidden) redraw();
    }

    void setActionCenterOpen(bool open) {
        if (acOpen == open) return;
        acOpen = open;
        if (visible && !fsHidden) redraw();
    }

    bool actionCenterAnchor(int& anchorX, int& anchorY) const {
        if (!visible || fsHidden || !hwnd) return false;
        anchorY = barY + barH + (int)std::lround(8.0f * dpi);
        for (const auto& h : hits) {
            if (h.mod == Module::ActionCenter) {
                anchorX = barX + (int)std::lround((h.rc.left + h.rc.right) * 0.5f);
                return true;
            }
        }
        anchorX = barX + barW - (int)std::lround(180.0f * dpi);
        return true;
    }

    void setFullscreenHidden(bool hideNow) {
        if (!visible || !hwnd) { fsHidden = false; return; }
        if (fsHidden == hideNow) return;
        fsHidden = hideNow;
        if (fsHidden) {
            animIn = false;
            surface.setOffset(0.0f, 0.0f);
            ShowWindow(hwnd, SW_HIDE);
            if (hasExternalBackdrop()) {
                onSyncExternalBackdrop(0, 0, 0, 0);
            } else {
                backdrop.hide();
            }
        } else {
            placeBackdrop();
            redraw();
        }
    }

    void onForegroundChanged(HWND fg) {
        if (!fg || fg == hwnd) return;
        wchar_t cls[96]{};
        GetClassNameW(fg, cls, 96);
        DWORD pid = 0;
        GetWindowThreadProcessId(fg, &pid);
        if (pid == GetCurrentProcessId() && wcscmp(cls, L"ProjectValley.SettingsWindow") != 0) return;

        if (!wcsncmp(cls, L"NextValley.", 11) || !wcscmp(cls, L"Shell_TrayWnd") ||
            !wcscmp(cls, L"NotifyIconOverflowWindow")) {
            return;
        }

        if (!wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW")) {
            fgTitle = testi::t(L"Desktop", L"Desktop");
            fgExe.clear();
            if (visible && !fsHidden) redraw();
            return;
        }

        wchar_t title[256]{};
        GetWindowTextW(fg, title, 256);

        std::wstring exePath;
        if (pid != 0) {
            HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (hp) {
                wchar_t path[MAX_PATH * 2]{};
                DWORD sz = MAX_PATH * 2;
                if (QueryFullProcessImageNameW(hp, 0, path, &sz)) {
                    exePath.assign(path, sz);
                }
                CloseHandle(hp);
            }
        }

        std::wstring newTitle = title;
        if (newTitle.empty() && !exePath.empty()) {
            const wchar_t* fn = PathFindFileNameW(exePath.c_str());
            if (fn) {
                newTitle = fn;
                const size_t dot = newTitle.rfind(L'.');
                if (dot != std::wstring::npos) newTitle.resize(dot);
            }
        }
        if (newTitle.empty()) return;

        if (newTitle != fgTitle || exePath != fgExe) {
            fgTitle = newTitle;
            fgExe = exePath;
            if (visible && !fsHidden) redraw();
        }
    }

private:
    static constexpr UINT WM_APP_AB = WM_APP + 42;
    static constexpr UINT WM_APP_WEATHER = WM_APP + 43;
    static constexpr UINT_PTR TIMER_STATUS = 101;
    static constexpr UINT_PTR TIMER_WEATHER = 102;

    struct HitRect {
        Module mod;
        D2D1_RECT_F rc{};
        bool valid = false;
    };

    HINSTANCE hInst = nullptr;
    HWND hwnd = nullptr;
    dcomp::Surface surface;
    dockglass::Backdrop backdrop;
    dockglass::NoiseBrush noise;
    IWICImagingFactory* wic = nullptr;
    ID2D1Bitmap* pvLogoBmp = nullptr;

    IDWriteTextFormat* fmtText = nullptr;
    IDWriteTextFormat* fmtAppText = nullptr;
    IDWriteTextFormat* fmtBold = nullptr;
    IDWriteTextFormat* fmtSmall = nullptr;
    IDWriteTextFormat* fmtIcon = nullptr;
    IDWriteTextFormat* fmtIconSm = nullptr;
    IDWriteInlineObject* ellipsis = nullptr;

    bool visible = false;
    bool fsHidden = false;
    bool animIn = false;
    double animStartT = 0.0;
    bool abRegistered = false;
    bool inAppBarUpdate = false;
    RECT lastAppBarRc{};
    int panelHeightDip = 32;
    int barX = 0, barY = 0, barW = 1920, barH = 32;
    float dpi = 1.0f;

    bool showBatteryPct = false;
    bool useCustomTray = true;
    bool useCustomAC = true;
    bool trayOpen = false;
    bool acOpen = false;
    std::wstring latSetting, lonSetting;

    std::vector<Module> leftMods{Module::Weather};
    std::vector<Module> centerMods{Module::Search, Module::AppName};
    std::vector<Module> rightMods{Module::Tray, Module::ActionCenter, Module::DateTime};
    std::vector<HitRect> hits;

    int hoverIdx = -1;
    int pressIdx = -1;
    bool trackingMouse = false;

    // Status state
    wchar_t netGlyph = L'\uE701';
    wchar_t volGlyph = L'\uE994';
    wchar_t batGlyph = 0;
    bool batPresent = false;
    bool batSaver = false;
    bool batLow = false;
    int batPct = 100;
    std::wstring timeStr, dateStr;

    // Foreground app state + icon cache
    std::wstring fgTitle, fgExe;
    std::unordered_map<std::wstring, ID2D1Bitmap*> appIcons;
    std::unordered_map<std::wstring, ID2D1Bitmap*> weatherIcons;

    // Weather state
    std::mutex weatherMtx;
    bool weatherHasData = false;
    bool weatherFetchedFresh = false;
    int weatherTemp = 0;
    int weatherCode = 0;
    std::thread weatherThread;
    std::atomic<bool> stopWeather{false};
    std::atomic<bool> fetchRequested{false};

    // ---- Registry helpers ----
    static DWORD readRegDword(const wchar_t* name, DWORD defVal) {
        DWORD val = defVal, sz = sizeof(val);
        if (RegGetValueW(HKEY_CURRENT_USER, L"SOFTWARE\\NextValleyDock", name,
                         RRF_RT_REG_DWORD, nullptr, &val, &sz) == ERROR_SUCCESS) {
            return val;
        }
        return defVal;
    }

    static std::wstring readRegString(const wchar_t* name, const wchar_t* defVal) {
        wchar_t buf[512]{};
        DWORD sz = sizeof(buf);
        if (RegGetValueW(HKEY_CURRENT_USER, L"SOFTWARE\\NextValleyDock", name,
                         RRF_RT_REG_SZ, nullptr, buf, &sz) == ERROR_SUCCESS) {
            return std::wstring(buf);
        }
        return defVal ? std::wstring(defVal) : std::wstring();
    }

    static void writeRegString(const wchar_t* name, const std::wstring& val) {
        RegSetKeyValueW(HKEY_CURRENT_USER, L"SOFTWARE\\NextValleyDock", name, REG_SZ,
                        val.c_str(), (DWORD)((val.size() + 1) * sizeof(wchar_t)));
    }

    static void writeRegDword(const wchar_t* name, DWORD val) {
        RegSetKeyValueW(HKEY_CURRENT_USER, L"SOFTWARE\\NextValleyDock", name, REG_DWORD, &val, sizeof(val));
    }

    void loadCachedWeather() {
        const DWORD sentinel = 0x7FFFFFFFu;
        const DWORD t = readRegDword(L"LastWeatherTemp", sentinel);
        const DWORD c = readRegDword(L"LastWeatherCode", sentinel);
        if (t != sentinel && c != sentinel) {
            std::lock_guard<std::mutex> lk(weatherMtx);
            weatherTemp = (int)(int32_t)t;
            weatherCode = (int)(int32_t)c;
            weatherHasData = true;
        }
    }

    static std::wstring toLowerW(std::wstring s) {
        for (auto& c : s) c = (wchar_t)towlower(c);
        return s;
    }

    static bool isDark() {
        const int modo = menu::temaModo();
        if (modo == 1) return false;
        if (modo == 2) return true;
        DWORD v = 1, n = sizeof(v);
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &n);
        return v == 0;
    }

    void parseModules(const std::wstring& lStr, const std::wstring& cStr, const std::wstring& rStr) {
        bool seen[6]{};
        auto parseZone = [&](const std::wstring& csv, std::vector<Module>& out) {
            out.clear();
            size_t i = 0;
            while (i <= csv.size()) {
                size_t comma = csv.find(L',', i);
                if (comma == std::wstring::npos) comma = csv.size();
                std::wstring tok = toLowerW(csv.substr(i, comma - i));
                while (!tok.empty() && tok.front() == L' ') tok.erase(tok.begin());
                while (!tok.empty() && tok.back() == L' ') tok.pop_back();
                Module m{};
                bool ok = true;
                if (tok == L"weather") m = Module::Weather;
                else if (tok == L"search") m = Module::Search;
                else if (tok == L"appname") m = Module::AppName;
                else if (tok == L"tray") m = Module::Tray;
                else if (tok == L"actioncenter") m = Module::ActionCenter;
                else if (tok == L"datetime") m = Module::DateTime;
                else ok = false;
                if (ok && !seen[(int)m]) {
                    seen[(int)m] = true;
                    out.push_back(m);
                }
                i = comma + 1;
            }
        };
        parseZone(lStr, leftMods);
        parseZone(cStr, centerMods);
        parseZone(rStr, rightMods);
    }

    // ---- Window & Surface ----
    void registerClass() {
        static bool registered = false;
        if (registered) return;
        WNDCLASSW wc{};
        wc.lpfnWndProc = wndProc;
        wc.hInstance = hInst;
        wc.lpszClassName = L"NextValley.WinUI3TopPanel";
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, 48, 48, LR_DEFAULTCOLOR);
        RegisterClassW(&wc);
        registered = true;
    }

    bool hasExternalBackdrop() const { return (bool)onSyncExternalBackdrop; }

    void placeBackdrop() {
        if (!visible || fsHidden || !hwnd) return;
        SetWindowPos(hwnd, HWND_TOPMOST, barX, barY, barW, barH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        if (hasExternalBackdrop()) {
            onSyncExternalBackdrop(barX, barY, barW, barH);
        } else {
            const bool dk = isDark();
            const auto tc = dockglass::taskbarTint(dk);
            backdrop.placeBehindCustom(hwnd, barX, barY, barW, barH, dpi,
                                       dockglass::TASKBAR_BLUR, dockglass::TASKBAR_SAT, 0.0f,
                                       tc.r, tc.g, tc.b, dockglass::taskbarLumOpacity(dk));
        }
    }

    void createWindow() {
        if (hwnd) return;
        hwnd = CreateWindowExW(
            WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
            L"NextValley.WinUI3TopPanel", L"NextValley Top Panel", WS_POPUP,
            0, 0, 800, 32, nullptr, nullptr, hInst, this);
        if (!hwnd) return;
        BOOL noTrans = TRUE;
        DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &noTrans, sizeof(noTrans));
        int noRound = 1; // DWMWCP_DONOTROUND
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &noRound, sizeof(noRound));
        SetTimer(hwnd, TIMER_STATUS, 1000, nullptr);
        SetTimer(hwnd, TIMER_WEATHER, 30 * 60 * 1000, nullptr);
    }

    void show() {
        if (!hwnd) return;
        visible = true;
        fsHidden = false;
        updatePositionAndAppBar();
        if (fgTitle.empty()) {
            onForegroundChanged(GetForegroundWindow());
            if (fgTitle.empty()) fgTitle = testi::t(L"Desktop", L"Desktop");
        }
        placeBackdrop();
    }

    static double qpcNowSec() {
        LARGE_INTEGER freq{}, now{};
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&now);
        return freq.QuadPart > 0 ? (double)now.QuadPart / (double)freq.QuadPart : 0.0;
    }

    void applySlideFrame(bool firstShow, double u) {
        if (!hwnd || !visible || fsHidden) return;
        const double eased = 1.0 - std::pow(1.0 - std::clamp(u, 0.0, 1.0), 3.5);
        int curY = barY - (int)std::lround((double)barH * (1.0 - eased));
        int visTop = barY;
        int visBot = curY + barH;
        int visH = visBot - visTop;
        if (visH < 2) {
            visH = std::min(barH, std::max(2, (int)std::lround(4.0f * dpi)));
            curY = visTop + visH - barH;
        }
        surface.setOffset(0.0f, (float)(curY - visTop));
        SetWindowPos(hwnd, HWND_TOPMOST, barX, visTop, barW, visH,
                     SWP_NOACTIVATE | SWP_NOREDRAW | (firstShow ? SWP_SHOWWINDOW : 0));
        if (hasExternalBackdrop()) {
            onSyncExternalBackdrop(barX, visTop, barW, visH);
        } else {
            const bool dk = isDark();
            const auto tc = dockglass::taskbarTint(dk);
            backdrop.placeBehindCustomClipped(hwnd, barX, curY, barW, barH, barY, barY + barH, dpi,
                                              dockglass::TASKBAR_BLUR, dockglass::TASKBAR_SAT, 0.0f,
                                              tc.r, tc.g, tc.b, dockglass::taskbarLumOpacity(dk));
        }
    }

    void hide() {
        animIn = false;
        surface.setOffset(0.0f, 0.0f);
        visible = false;
        fsHidden = false;
        unregisterAppBar();
        if (hwnd) ShowWindow(hwnd, SW_HIDE);
        if (hasExternalBackdrop()) {
            onSyncExternalBackdrop(0, 0, 0, 0);
        } else {
            backdrop.hide();
        }
    }

    void unregisterAppBar() {
        if (!abRegistered || !hwnd) return;
        APPBARDATA abd{};
        abd.cbSize = sizeof(abd);
        abd.hWnd = hwnd;
        SHAppBarMessage(ABM_REMOVE, &abd);
        RegDeleteKeyValueW(HKEY_CURRENT_USER, L"Software\\NextValleyDock\\FluidDock", L"TopPanelAppbar");
        abRegistered = false;
        lastAppBarRc = {};
    }

    void updatePositionAndAppBar(bool forceAppBar = false, bool showNow = true) {
        if (!hwnd || inAppBarUpdate) return;
        struct Guard { bool& b; ~Guard() { b = false; } };
        inAppBarUpdate = true;
        Guard guard{inAppBarUpdate};

        HMONITOR mon = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(mon, &mi);

        UINT dx = 96, dy = 96;
        typedef HRESULT (WINAPI *PFN_GetDpiForMonitor)(HMONITOR, int, UINT*, UINT*);
        static PFN_GetDpiForMonitor pGetDpi = (PFN_GetDpiForMonitor)GetProcAddress(
            GetModuleHandleW(L"shcore.dll"), "GetDpiForMonitor");
        if (pGetDpi) pGetDpi(mon, 0, &dx, &dy);
        const float newDpi = std::max(1.0f, dx / 96.0f);
        if (std::fabs(newDpi - dpi) > 0.01f) {
            dpi = newDpi;
            releaseTextFormats();
        }

        const int wantH = (int)std::ceil(panelHeightDip * dpi);
        const RECT& mr = mi.rcMonitor;
        const RECT desiredRc = {mr.left, mr.top, mr.right, mr.top + wantH};

        RECT finalRc = lastAppBarRc;
        if (!abRegistered || forceAppBar || !EqualRect(&desiredRc, &lastAppBarRc)) {
            if (!abRegistered) {
                APPBARDATA abd{};
                abd.cbSize = sizeof(abd);
                abd.hWnd = hwnd;
                abd.uCallbackMessage = WM_APP_AB;
                SHAppBarMessage(ABM_NEW, &abd);
                const DWORD hVal = (DWORD)(ULONG_PTR)hwnd;
                RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\NextValleyDock\\FluidDock", L"TopPanelAppbar", REG_DWORD, &hVal, sizeof(hVal));
                abRegistered = true;
            }

            APPBARDATA abd{};
            abd.cbSize = sizeof(abd);
            abd.hWnd = hwnd;
            abd.uEdge = ABE_TOP;
            abd.rc = desiredRc;
            SHAppBarMessage(ABM_QUERYPOS, &abd);
            abd.rc.bottom = abd.rc.top + wantH;
            if (!EqualRect(&abd.rc, &lastAppBarRc)) {
                SHAppBarMessage(ABM_SETPOS, &abd);
                lastAppBarRc = abd.rc;
            }
            finalRc = abd.rc;
        }

        const int nx = finalRc.left;
        const int ny = finalRc.top;
        const int nw = std::max(100, (int)(finalRc.right - finalRc.left));
        const int nh = std::max(20, (int)(finalRc.bottom - finalRc.top));

        const bool sizeChanged = (nw != barW || nh != barH);
        barX = nx; barY = ny; barW = nw; barH = nh;

        if (!surface.dc || sizeChanged) {
            clearIcons();
            if (surface.dc) {
                if (!surface.resize(barW, barH)) {
                    noise.release();
                    surface.create(hwnd, barW, barH);
                }
            } else {
                noise.release();
                surface.create(hwnd, barW, barH);
            }
        }

        if (showNow && visible && !fsHidden && !animIn) {
            placeBackdrop();
        }
    }

    // ---- Text Formats & Icons ----
    void ensureTextFormats() {
        auto* dw = fabbriche::testo();
        if (!dw) return;
        const float pxText = std::round(12.5f * dpi);
        const float pxSmall = std::round(11.5f * dpi);
        const float pxIcon = std::round(14.0f * dpi);
        const float pxIconSm = std::round(12.0f * dpi);
        if (!fmtText) {
            dw->CreateTextFormat(L"Segoe UI Variable Text", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, pxText, testi::locale(), &fmtText);
            if (fmtText) {
                fmtText->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                fmtText->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            }
        }
        if (!fmtAppText) {
            dw->CreateTextFormat(L"Segoe UI Variable Text", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, pxText, testi::locale(), &fmtAppText);
            if (fmtAppText) {
                fmtAppText->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                fmtAppText->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                if (!ellipsis) dw->CreateEllipsisTrimmingSign(fmtAppText, &ellipsis);
                if (ellipsis) {
                    DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                    fmtAppText->SetTrimming(&tr, ellipsis);
                }
            }
        }
        if (!fmtBold) {
            dw->CreateTextFormat(L"Segoe UI Variable Text", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, pxText, testi::locale(), &fmtBold);
            if (fmtBold) {
                fmtBold->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                fmtBold->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            }
        }
        if (!fmtSmall) {
            dw->CreateTextFormat(L"Segoe UI Variable Small", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, pxSmall, testi::locale(), &fmtSmall);
            if (fmtSmall) {
                fmtSmall->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                fmtSmall->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            }
        }
        if (!fmtIcon) {
            dw->CreateTextFormat(L"Segoe Fluent Icons", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, pxIcon, L"", &fmtIcon);
            if (fmtIcon) {
                fmtIcon->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                fmtIcon->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
        }
        if (!fmtIconSm) {
            dw->CreateTextFormat(L"Segoe Fluent Icons", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, pxIconSm, L"", &fmtIconSm);
            if (fmtIconSm) {
                fmtIconSm->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                fmtIconSm->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
        }
    }

    void releaseTextFormats() {
        if (ellipsis) { ellipsis->Release(); ellipsis = nullptr; }
        if (fmtText) { fmtText->Release(); fmtText = nullptr; }
        if (fmtAppText) { fmtAppText->Release(); fmtAppText = nullptr; }
        if (fmtBold) { fmtBold->Release(); fmtBold = nullptr; }
        if (fmtSmall) { fmtSmall->Release(); fmtSmall = nullptr; }
        if (fmtIcon) { fmtIcon->Release(); fmtIcon = nullptr; }
        if (fmtIconSm) { fmtIconSm->Release(); fmtIconSm = nullptr; }
    }

    void clearIcons() {
        if (pvLogoBmp) { pvLogoBmp->Release(); pvLogoBmp = nullptr; }
        for (auto& kv : appIcons) if (kv.second) kv.second->Release();
        appIcons.clear();
        for (auto& kv : weatherIcons) if (kv.second) kv.second->Release();
        weatherIcons.clear();
    }

    void ensureWic() {
        if (!wic) {
            CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                             IID_PPV_ARGS(&wic));
        }
    }

    ID2D1Bitmap* loadBitmapFromWicSource(IWICBitmapSource* src) {
        if (!src || !wic || !surface.dc) return nullptr;
        IWICFormatConverter* conv = nullptr;
        ID2D1Bitmap* bmp = nullptr;
        if (SUCCEEDED(wic->CreateFormatConverter(&conv)) && conv) {
            if (SUCCEEDED(conv->Initialize(src, GUID_WICPixelFormat32bppPBGRA,
                                           WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
                surface.dc->CreateBitmapFromWicBitmap(conv, nullptr, &bmp);
            }
            conv->Release();
        }
        return bmp;
    }

    ID2D1Bitmap* getPvLogo() {
        if (pvLogoBmp) return pvLogoBmp;
        if (!surface.dc) return nullptr;
        ensureWic();
        if (!wic) return nullptr;
        HICON hi = (HICON)LoadImageW(hInst ? hInst : GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, 64, 64, LR_DEFAULTCOLOR);
        if (!hi) return nullptr;
        IWICBitmap* wb = nullptr;
        if (SUCCEEDED(wic->CreateBitmapFromHICON(hi, &wb)) && wb) {
            pvLogoBmp = loadBitmapFromWicSource(wb);
            wb->Release();
        }
        DestroyIcon(hi);
        return pvLogoBmp;
    }

    ID2D1Bitmap* getAppIcon(const std::wstring& exe) {
        if (exe.empty() || !surface.dc) return nullptr;
        const std::wstring key = toLowerW(exe);
        auto it = appIcons.find(key);
        if (it != appIcons.end()) return it->second;
        if (appIcons.size() >= 48) {
            for (auto& kv : appIcons) if (kv.second) kv.second->Release();
            appIcons.clear();
        }
        ensureWic();
        ID2D1Bitmap* bmp = nullptr;
        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(exe.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_SMALLICON) && sfi.hIcon) {
            IWICBitmap* wb = nullptr;
            if (wic && SUCCEEDED(wic->CreateBitmapFromHICON(sfi.hIcon, &wb)) && wb) {
                bmp = loadBitmapFromWicSource(wb);
                wb->Release();
            }
            DestroyIcon(sfi.hIcon);
        }
        appIcons.emplace(key, bmp);
        return bmp;
    }

    ID2D1Bitmap* getWeatherIcon(const wchar_t* fileName) {
        if (!fileName || !*fileName || !surface.dc) return nullptr;
        auto it = weatherIcons.find(fileName);
        if (it != weatherIcons.end()) return it->second;
        ensureWic();
        ID2D1Bitmap* bmp = nullptr;
        if (wic) {
            wchar_t exeDir[MAX_PATH]{};
            GetModuleFileNameW(nullptr, exeDir, MAX_PATH);
            PathRemoveFileSpecW(exeDir);
            std::wstring candidates[2] = {
                std::wstring(exeDir) + L"\\..\\Assets\\WeatherIcons\\" + fileName,
                std::wstring(exeDir) + L"\\Assets\\WeatherIcons\\" + fileName
            };
            for (const auto& p : candidates) {
                if (GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
                IWICBitmapDecoder* dec = nullptr;
                if (SUCCEEDED(wic->CreateDecoderFromFilename(p.c_str(), nullptr, GENERIC_READ,
                                                             WICDecodeMetadataCacheOnLoad, &dec)) && dec) {
                    IWICBitmapFrameDecode* frame = nullptr;
                    if (SUCCEEDED(dec->GetFrame(0, &frame)) && frame) {
                        bmp = loadBitmapFromWicSource(frame);
                        frame->Release();
                    }
                    dec->Release();
                }
                if (bmp) break;
            }
        }
        weatherIcons.emplace(fileName, bmp);
        return bmp;
    }

    float measureText(IDWriteTextFormat* fmt, const std::wstring& s) {
        if (!fmt || s.empty()) return 0.0f;
        auto* dw = fabbriche::testo();
        if (!dw) return 0.0f;
        IDWriteTextLayout* tl = nullptr;
        float w = 0.0f;
        if (SUCCEEDED(dw->CreateTextLayout(s.c_str(), (UINT32)s.size(), fmt, 4000.0f, (float)barH, &tl)) && tl) {
            DWRITE_TEXT_METRICS tm{};
            if (SUCCEEDED(tl->GetMetrics(&tm))) w = tm.widthIncludingTrailingWhitespace;
            tl->Release();
        }
        return std::ceil(w);
    }

    // ---- Status & Clock Polling ----
    void pollStatus(bool forceRedraw = false) {
        bool changed = false;

        // Battery
        SYSTEM_POWER_STATUS sps{};
        if (GetSystemPowerStatus(&sps)) {
            const bool pres = (sps.BatteryFlag != 128);
            const int pct = sps.BatteryLifePercent <= 100 ? (int)sps.BatteryLifePercent : 100;
            const bool ac = (sps.ACLineStatus == 1);
            const bool saver = (sps.SystemStatusFlag == 1);
            const bool low = (!ac && pct <= 20);
            int idx = std::clamp((pct + 5) / 10, 0, 10);
            wchar_t bg = 0;
            if (pres) {
                if (ac) bg = (wchar_t)(0xEBB6 + idx);
                else if (saver) bg = (wchar_t)(0xEBAB + idx);
                else bg = (wchar_t)(0xEBA0 + idx);
            }
            if (pres != batPresent || pct != batPct || saver != batSaver || low != batLow || bg != batGlyph) {
                batPresent = pres; batPct = pct; batSaver = saver; batLow = low; batGlyph = bg;
                changed = true;
            }
        }

        // Network (WLAN + Ethernet)
        wchar_t ng = L'\uEB55';
        bool gotNet = false;
        HANDLE wlan = nullptr;
        DWORD neg = 0;
        if (WlanOpenHandle(2, nullptr, &neg, &wlan) == ERROR_SUCCESS && wlan) {
            PWLAN_INTERFACE_INFO_LIST list = nullptr;
            if (WlanEnumInterfaces(wlan, nullptr, &list) == ERROR_SUCCESS && list) {
                for (DWORD i = 0; i < list->dwNumberOfItems; i++) {
                    if (list->InterfaceInfo[i].isState == wlan_interface_state_connected) {
                        DWORD sz = 0;
                        PWLAN_CONNECTION_ATTRIBUTES attr = nullptr;
                        if (WlanQueryInterface(wlan, &list->InterfaceInfo[i].InterfaceGuid,
                                               wlan_intf_opcode_current_connection, nullptr,
                                               &sz, (PVOID*)&attr, nullptr) == ERROR_SUCCESS && attr) {
                            ULONG q = attr->wlanAssociationAttributes.wlanSignalQuality;
                            if (q < 25) ng = L'\uE872';
                            else if (q < 50) ng = L'\uE873';
                            else if (q < 75) ng = L'\uE874';
                            else ng = L'\uE701';
                            WlanFreeMemory(attr);
                            gotNet = true;
                            break;
                        }
                    }
                }
                WlanFreeMemory(list);
            }
            WlanCloseHandle(wlan, nullptr);
        }
        if (!gotNet) {
            ULONG buflen = 16384;
            std::vector<BYTE> buf(buflen);
            PIP_ADAPTER_ADDRESSES addrs = (PIP_ADAPTER_ADDRESSES)buf.data();
            if (GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_INCLUDE_GATEWAYS, nullptr, addrs, &buflen) == ERROR_BUFFER_OVERFLOW) {
                buf.resize(buflen);
                addrs = (PIP_ADAPTER_ADDRESSES)buf.data();
            }
            if (GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_INCLUDE_GATEWAYS, nullptr, addrs, &buflen) == NO_ERROR) {
                for (auto* a = addrs; a; a = a->Next) {
                    if (a->OperStatus == IfOperStatusUp && a->IfType == IF_TYPE_ETHERNET_CSMACD && a->FirstGatewayAddress) {
                        std::wstring desc = a->Description ? toLowerW(a->Description) : L"";
                        if (desc.find(L"virtual") == std::wstring::npos && desc.find(L"vethernet") == std::wstring::npos &&
                            desc.find(L"vmware") == std::wstring::npos && desc.find(L"wsl") == std::wstring::npos &&
                            desc.find(L"vpn") == std::wstring::npos) {
                            ng = L'\uE839';
                            gotNet = true;
                            break;
                        }
                    }
                }
            }
        }
        if (ng != netGlyph) { netGlyph = ng; changed = true; }

        // Volume
        wchar_t vg = L'\uE74F';
        IMMDeviceEnumerator* en = nullptr;
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                       __uuidof(IMMDeviceEnumerator), (void**)&en)) && en) {
            IMMDevice* dev = nullptr;
            if (SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eMultimedia, &dev)) && dev) {
                IAudioEndpointVolume* ep = nullptr;
                if (SUCCEEDED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, (void**)&ep)) && ep) {
                    BOOL mute = FALSE;
                    float vol = 0.0f;
                    ep->GetMute(&mute);
                    ep->GetMasterVolumeLevelScalar(&vol);
                    if (mute) vg = L'\uE74F';
                    else if (vol <= 0.01f) vg = L'\uE992';
                    else if (vol < 0.33f) vg = L'\uE993';
                    else if (vol < 0.66f) vg = L'\uE994';
                    else vg = L'\uE995';
                    ep->Release();
                }
                dev->Release();
            }
            en->Release();
        }
        if (vg != volGlyph) { volGlyph = vg; changed = true; }

        if ((changed || forceRedraw) && visible && !fsHidden) redraw();
    }

    void pollClock(bool forceRedraw = false) {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        wchar_t tbuf[32]{}, dbuf[64]{};
        GetTimeFormatEx(testi::locale(), TIME_NOSECONDS, &st, L"HH:mm", tbuf, 32);
        GetDateFormatEx(testi::locale(), 0, &st, L"ddd d MMMM", dbuf, 64, nullptr);
        if (timeStr != tbuf || dateStr != dbuf) {
            timeStr = tbuf;
            dateStr = dbuf;
            if (!forceRedraw && visible && !fsHidden) redraw();
        }
    }

    // ---- Weather HTTP Fetch ----
    void startWeatherThread() {
        stopWeather = false;
        fetchRequested = true;
        weatherThread = std::thread([this]() {
            int retries = 0;
            while (!stopWeather.load()) {
                if (fetchRequested.exchange(false)) {
                    if (fetchWeatherSync()) {
                        weatherFetchedFresh = true;
                        retries = 0;
                    } else {
                        retries++;
                    }
                }
                const int waitTicks = (!weatherFetchedFresh) ? ((retries < 6) ? 100 : 600) : 20;
                for (int i = 0; i < waitTicks && !stopWeather.load() && !fetchRequested.load(); i++) {
                    Sleep(100);
                }
                if (!stopWeather.load() && !weatherFetchedFresh) {
                    fetchRequested = true;
                }
            }
        });
    }

    void stopWeatherThread() {
        stopWeather = true;
        if (weatherThread.joinable()) weatherThread.join();
    }

    void triggerWeatherFetch() {
        fetchRequested = true;
    }

    static std::string httpGet(const wchar_t* host, const wchar_t* path) {
        std::string out;
        HINTERNET ses = WinHttpOpen(L"NextValleyDock/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!ses) {
            ses = WinHttpOpen(L"NextValleyDock/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY,
                              WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        }
        if (!ses) return out;
        WinHttpSetTimeouts(ses, 6000, 6000, 6000, 6000);
        HINTERNET con = WinHttpConnect(ses, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
        if (con) {
            HINTERNET req = WinHttpOpenRequest(con, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                                               WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
            if (req) {
                if (WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                    WinHttpReceiveResponse(req, nullptr)) {
                    DWORD avail = 0;
                    while (WinHttpQueryDataAvailable(req, &avail) && avail > 0) {
                        std::string chunk(avail, '\0');
                        DWORD read = 0;
                        if (WinHttpReadData(req, chunk.data(), avail, &read)) {
                            chunk.resize(read);
                            out += chunk;
                        } else break;
                    }
                }
                WinHttpCloseHandle(req);
            }
            WinHttpCloseHandle(con);
        }
        WinHttpCloseHandle(ses);
        return out;
    }

    static bool extractJsonString(const std::string& json, const char* key, std::string& val) {
        std::string pat = std::string("\"") + key + "\"";
        size_t p = json.find(pat);
        if (p == std::string::npos) return false;
        p = json.find(':', p + pat.size());
        if (p == std::string::npos) return false;
        p = json.find('"', p + 1);
        if (p == std::string::npos) return false;
        size_t q = json.find('"', p + 1);
        if (q == std::string::npos) return false;
        val = json.substr(p + 1, q - p - 1);
        return true;
    }

    static bool extractJsonDouble(const std::string& json, const char* key, double& val) {
        std::string pat = std::string("\"") + key + "\"";
        size_t p = json.find(pat);
        if (p == std::string::npos) return false;
        p = json.find(':', p + pat.size());
        if (p == std::string::npos) return false;
        p++;
        while (p < json.size() && (json[p] == ' ' || json[p] == '\t')) p++;
        char* endp = nullptr;
        val = std::strtod(json.c_str() + p, &endp);
        return endp != json.c_str() + p;
    }

    bool fetchWeatherSync() {
        std::wstring lat, lon;
        {
            std::lock_guard<std::mutex> lk(weatherMtx);
            lat = latSetting;
            lon = lonSetting;
        }
        if (lat.empty() || lon.empty()) {
            std::string geo = httpGet(L"get.geojs.io", L"/v1/ip/geo.json");
            std::string gLat, gLon;
            if (extractJsonString(geo, "latitude", gLat) && extractJsonString(geo, "longitude", gLon)) {
                lat.assign(gLat.begin(), gLat.end());
                lon.assign(gLon.begin(), gLon.end());
                writeRegString(L"Latitude", lat);
                writeRegString(L"Longitude", lon);
                std::lock_guard<std::mutex> lk(weatherMtx);
                latSetting = lat;
                lonSetting = lon;
            } else {
                lat = L"50.8503";
                lon = L"4.3517";
            }
        }
        for (auto& c : lat) if (c == L',') c = L'.';
        for (auto& c : lon) if (c == L',') c = L'.';

        std::wstring path = L"/v1/forecast?latitude=" + lat + L"&longitude=" + lon + L"&current_weather=true";
        std::string res = httpGet(L"api.open-meteo.com", path.c_str());
        size_t cw = res.find("\"current_weather\":{");
        if (cw == std::string::npos) cw = res.find("\"current_weather\"");
        if (cw == std::string::npos) return false;
        std::string sub = res.substr(cw);
        double temp = 0.0, code = 0.0;
        if (extractJsonDouble(sub, "temperature", temp) && extractJsonDouble(sub, "weathercode", code)) {
            const int it = (int)std::lround(temp);
            const int ic = (int)std::lround(code);
            {
                std::lock_guard<std::mutex> lk(weatherMtx);
                weatherHasData = true;
                weatherTemp = it;
                weatherCode = ic;
            }
            writeRegDword(L"LastWeatherTemp", (DWORD)(int32_t)it);
            writeRegDword(L"LastWeatherCode", (DWORD)(int32_t)ic);
            if (hwnd) PostMessageW(hwnd, WM_APP_WEATHER, 0, 0);
            return true;
        }
        return false;
    }

    struct WeatherInfo {
        const wchar_t* iconFile;
        wchar_t glyph;
        const wchar_t* desc;
    };

    WeatherInfo weatherInfo(int code) const {
        switch (code) {
            case 0: return {L"Sunny.png", L'\uE706', testi::t(L"Sereno", L"Sunny")};
            case 1: return {L"DayPartlyCloudy.png", L'\uE706', testi::t(L"Prevalentemente sereno", L"Mostly sunny")};
            case 2: return {L"DayPartlyCloudy.png", L'\uE753', testi::t(L"Parzialmente nuvoloso", L"Partly cloudy")};
            case 3: return {L"Cloudy.png", L'\uE753', testi::t(L"Coperto", L"Overcast")};
            case 45: case 48: return {L"Fog.png", L'\uE753', testi::t(L"Nebbia", L"Fog")};
            case 51: case 53: case 55: case 56: case 57: return {L"Rain.png", L'\uE753', testi::t(L"Pioviggine", L"Drizzle")};
            case 61: case 63: case 65: case 66: case 67: return {L"Rain.png", L'\uE753', testi::t(L"Pioggia", L"Rain")};
            case 71: case 73: case 75: case 77: return {L"LightSnow.png", L'\uE9C8', testi::t(L"Neve", L"Snow")};
            case 80: case 81: case 82: return {L"DayRainShowers.png", L'\uE753', testi::t(L"Rovesci", L"Showers")};
            case 85: case 86: return {L"DaySnowShowers.png", L'\uE9C8', testi::t(L"Rovesci di neve", L"Snow showers")};
            case 95: case 96: case 99: return {L"Thunderstorm.png", L'\uE945', testi::t(L"Temporale", L"Thunderstorm")};
            default: return {L"Sunny.png", L'\uE706', testi::t(L"Meteo", L"Weather")};
        }
    }

    // ---- Layout & Drawing ----
    float moduleWidth(Module m, float maxAppW) {
        switch (m) {
            case Module::Weather: {
                int t = 0, c = 0; bool has = false;
                {
                    std::lock_guard<std::mutex> lk(weatherMtx);
                    has = weatherHasData; t = weatherTemp; c = weatherCode;
                }
                const float iconW = 18.0f * dpi;
                if (!has) return 10.0f * dpi + iconW + 6.0f * dpi + measureText(fmtBold, L"--°C") + 10.0f * dpi;
                wchar_t tb[16]{};
                swprintf_s(tb, L"%d°C", t);
                const WeatherInfo wi = weatherInfo(c);
                return 8.0f * dpi + iconW + 6.0f * dpi + measureText(fmtBold, tb) + 6.0f * dpi + measureText(fmtSmall, wi.desc) + 8.0f * dpi;
            }
            case Module::Search: {
                const std::wstring s = testi::t(L"Cerca", L"Search");
                return 10.0f * dpi + 14.0f * dpi + 6.0f * dpi + measureText(fmtText, s) + 12.0f * dpi;
            }
            case Module::AppName: {
                const std::wstring label = fgTitle.empty() ? std::wstring(testi::t(L"Desktop", L"Desktop")) : fgTitle;
                const float raw = 8.0f * dpi + 16.0f * dpi + 6.0f * dpi + measureText(fmtText, label) + 10.0f * dpi;
                return std::min(raw, maxAppW);
            }
            case Module::Tray:
                return 28.0f * dpi;
            case Module::ActionCenter: {
                float w = 8.0f * dpi + 16.0f * dpi + 6.0f * dpi + 16.0f * dpi + 8.0f * dpi;
                if (batPresent) {
                    w += 6.0f * dpi + 18.0f * dpi;
                    if (showBatteryPct) {
                        wchar_t pb[16]{};
                        swprintf_s(pb, L"%d%%", batPct);
                        w += 4.0f * dpi + measureText(fmtSmall, pb);
                    }
                }
                return w;
            }
            case Module::DateTime: {
                if (barH >= (int)std::round(36.0f * dpi)) {
                    const float tw = std::max(measureText(fmtBold, timeStr), measureText(fmtSmall, dateStr));
                    return 8.0f * dpi + tw + 12.0f * dpi;
                }
                const float dw = measureText(fmtText, dateStr);
                const float tw = measureText(fmtBold, timeStr);
                return 8.0f * dpi + dw + 10.0f * dpi + tw + 12.0f * dpi;
            }
        }
        return 40.0f * dpi;
    }

    void layoutModules() {
        hits.clear();
        const float padX = 8.0f * dpi;
        const float gap = 6.0f * dpi;
        const float modTop = 3.0f * dpi;
        const float modBot = (float)barH - 3.0f * dpi;

        // First measure left & right without appname cap
        const float uncappedApp = 260.0f * dpi;
        auto sumZone = [&](const std::vector<Module>& z, float appCap) {
            float total = 0.0f;
            for (size_t i = 0; i < z.size(); i++) {
                if (i > 0) total += gap;
                total += moduleWidth(z[i], appCap);
            }
            return total;
        };

        float leftW = sumZone(leftMods, uncappedApp);
        float rightW = sumZone(rightMods, uncappedApp);

        // Compute dynamic max width for AppName so center never overlaps Left or Right
        const float sideMax = std::max(leftW, rightW);
        const float centerAvail = std::max(80.0f * dpi, (float)barW - 2.0f * (padX + sideMax + 12.0f * dpi));
        float fixedCenter = 0.0f;
        int centerAppCount = 0;
        for (size_t i = 0; i < centerMods.size(); i++) {
            if (i > 0) fixedCenter += gap;
            if (centerMods[i] == Module::AppName) centerAppCount++;
            else fixedCenter += moduleWidth(centerMods[i], uncappedApp);
        }
        float appMaxW = uncappedApp;
        if (centerAppCount > 0) {
            appMaxW = std::clamp(centerAvail - fixedCenter, 72.0f * dpi, 320.0f * dpi);
        }

        // Layout Left
        float lx = padX;
        for (Module m : leftMods) {
            const float w = moduleWidth(m, appMaxW);
            hits.push_back({m, {lx, modTop, lx + w, modBot}, true});
            lx += w + gap;
        }

        // Layout Right (right-to-left)
        float rx = (float)barW - padX;
        for (int i = (int)rightMods.size() - 1; i >= 0; i--) {
            const float w = moduleWidth(rightMods[i], appMaxW);
            hits.push_back({rightMods[i], {rx - w, modTop, rx, modBot}, true});
            rx -= (w + gap);
        }

        // Layout Center
        if (!centerMods.empty()) {
            const float cw = sumZone(centerMods, appMaxW);
            const float minCx = lx + 4.0f * dpi;
            const float maxCx = std::max(minCx, rx - 4.0f * dpi - cw);
            float cx = std::clamp(((float)barW - cw) * 0.5f, minCx, maxCx);
            for (Module m : centerMods) {
                const float w = moduleWidth(m, appMaxW);
                hits.push_back({m, {cx, modTop, cx + w, modBot}, true});
                cx += w + gap;
            }
        }
    }

    void redraw() {
        if (!visible || fsHidden || !surface.dc || !surface.brush) return;
        ensureTextFormats();
        layoutModules();

        auto* dc = surface.dc;
        auto* br = surface.brush;
        const bool dark = isDark();

        dc->BeginDraw();
        dc->Clear(D2D1::ColorF(0, 0, 0, 0));

        if (!hasExternalBackdrop()) {
            // Fallback Windows.UI.Composition Acrylic tint + grain when running without C# host
            D2D1_COLOR_F bg = dockglass::taskbarTint(dark);
            bg.a = dockglass::taskbarOpacity(dark);
            br->SetColor(bg);
            dc->FillRectangle(D2D1::RectF(0.0f, 0.0f, (float)barW, (float)barH), br);
            if (auto* nb = noise.get(dc, dark)) {
                dc->FillRectangle(D2D1::RectF(0.0f, 0.0f, (float)barW, (float)barH), nb);
            }
        }

        // Crisp 1px Fluent 2 bottom divider
        br->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.085f) : D2D1::ColorF(0, 0, 0, 0.08f));
        dc->FillRectangle(D2D1::RectF(0.0f, (float)barH - 1.0f, (float)barW, (float)barH), br);

        const D2D1_COLOR_F fgPrimary = dark ? D2D1::ColorF(1, 1, 1, 0.94f) : D2D1::ColorF(0.08f, 0.08f, 0.09f, 0.94f);
        const D2D1_COLOR_F fgSecondary = dark ? D2D1::ColorF(1, 1, 1, 0.65f) : D2D1::ColorF(0.15f, 0.15f, 0.17f, 0.65f);
        const D2D1_COLOR_F pillHover = dark ? D2D1::ColorF(1, 1, 1, 0.08f) : D2D1::ColorF(0, 0, 0, 0.055f);
        const D2D1_COLOR_F pillPress = dark ? D2D1::ColorF(1, 1, 1, 0.05f) : D2D1::ColorF(0, 0, 0, 0.035f);
        const D2D1_COLOR_F pillActive = dark ? D2D1::ColorF(1, 1, 1, 0.11f) : D2D1::ColorF(0, 0, 0, 0.08f);
        const float r = 5.0f * dpi;

        for (int i = 0; i < (int)hits.size(); i++) {
            const auto& h = hits[i];
            const bool hov = (i == hoverIdx);
            const bool prs = (i == pressIdx);
            const bool act = (h.mod == Module::Tray && trayOpen) || (h.mod == Module::ActionCenter && acOpen);

            if (h.mod == Module::Search) {
                D2D1_COLOR_F sb = dark ? D2D1::ColorF(1, 1, 1, 0.075f) : D2D1::ColorF(1, 1, 1, 0.64f);
                if (prs) sb = pillPress;
                else if (hov) sb = dark ? D2D1::ColorF(1, 1, 1, 0.12f) : D2D1::ColorF(1, 1, 1, 0.82f);
                const float pillR = (h.rc.bottom - h.rc.top) * 0.5f;
                br->SetColor(sb);
                dc->FillRoundedRectangle(D2D1::RoundedRect(h.rc, pillR, pillR), br);
                br->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.10f) : D2D1::ColorF(0, 0, 0, 0.09f));
                dc->DrawRoundedRectangle(D2D1::RoundedRect(h.rc, pillR, pillR), br, 1.0f);
            } else if (act || prs || hov) {
                br->SetColor(prs ? pillPress : (act ? pillActive : pillHover));
                dc->FillRoundedRectangle(D2D1::RoundedRect(h.rc, r, r), br);
            }

            switch (h.mod) {
                case Module::Weather: {
                    int t = 0, c = 0; bool has = false;
                    {
                        std::lock_guard<std::mutex> lk(weatherMtx);
                        has = weatherHasData; t = weatherTemp; c = weatherCode;
                    }
                    const WeatherInfo wi = weatherInfo(c);
                    float x = h.rc.left + 8.0f * dpi;
                    const float icoSz = 18.0f * dpi;
                    const float cy = (h.rc.top + h.rc.bottom) * 0.5f;
                    ID2D1Bitmap* wbmp = getWeatherIcon(wi.iconFile);
                    if (wbmp) {
                        dc->DrawBitmap(wbmp, D2D1::RectF(x, cy - icoSz * 0.5f, x + icoSz, cy + icoSz * 0.5f));
                    } else if (fmtIcon) {
                        wchar_t gs[2]{wi.glyph, 0};
                        br->SetColor(fgPrimary);
                        dc->DrawText(gs, 1, fmtIcon, D2D1::RectF(x, h.rc.top, x + icoSz, h.rc.bottom), br);
                    }
                    x += icoSz + 6.0f * dpi;
                    wchar_t tb[16]{};
                    if (has) swprintf_s(tb, L"%d°C", t);
                    else wcscpy_s(tb, L"--°C");
                    const float tw = measureText(fmtBold, tb);
                    if (fmtBold) {
                        br->SetColor(fgPrimary);
                        dc->DrawText(tb, (UINT32)wcslen(tb), fmtBold, D2D1::RectF(x, h.rc.top, x + tw + 4.0f, h.rc.bottom), br);
                    }
                    if (has && fmtSmall) {
                        x += tw + 6.0f * dpi;
                        br->SetColor(fgSecondary);
                        dc->DrawText(wi.desc, (UINT32)wcslen(wi.desc), fmtSmall,
                                     D2D1::RectF(x, h.rc.top, h.rc.right - 6.0f * dpi, h.rc.bottom), br);
                    }
                    break;
                }
                case Module::Search: {
                    const float x = h.rc.left + 10.0f * dpi;
                    if (fmtIconSm) {
                        br->SetColor(fgSecondary);
                        dc->DrawText(L"\uE721", 1, fmtIconSm, D2D1::RectF(x, h.rc.top, x + 14.0f * dpi, h.rc.bottom), br);
                    }
                    if (fmtText) {
                        const wchar_t* lbl = testi::t(L"Cerca", L"Search");
                        br->SetColor(fgSecondary);
                        dc->DrawText(lbl, (UINT32)wcslen(lbl), fmtText,
                                     D2D1::RectF(x + 14.0f * dpi + 6.0f * dpi, h.rc.top, h.rc.right - 8.0f * dpi, h.rc.bottom), br);
                    }
                    break;
                }
                case Module::AppName: {
                    float x = h.rc.left + 8.0f * dpi;
                    const float icoSz = 16.0f * dpi;
                    const float cy = (h.rc.top + h.rc.bottom) * 0.5f;
                    ID2D1Bitmap* abmp = getAppIcon(fgExe);
                    if (!abmp) abmp = getPvLogo();
                    if (abmp) {
                        dc->DrawBitmap(abmp, D2D1::RectF(x, cy - icoSz * 0.5f, x + icoSz, cy + icoSz * 0.5f));
                    } else if (fmtIconSm) {
                        br->SetColor(dockglass::accentColor(dark));
                        dc->DrawText(L"\uE737", 1, fmtIconSm, D2D1::RectF(x, h.rc.top, x + icoSz, h.rc.bottom), br);
                    }
                    x += icoSz + 6.0f * dpi;
                    if (fmtAppText) {
                        const std::wstring lbl = fgTitle.empty() ? std::wstring(testi::t(L"Desktop", L"Desktop")) : fgTitle;
                        br->SetColor(fgPrimary);
                        dc->DrawText(lbl.c_str(), (UINT32)lbl.size(), fmtAppText,
                                     D2D1::RectF(x, h.rc.top, h.rc.right - 8.0f * dpi, h.rc.bottom),
                                     br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    }
                    break;
                }
                case Module::Tray: {
                    if (fmtIconSm) {
                        br->SetColor(fgPrimary);
                        const wchar_t* ch = trayOpen ? L"\uE70E" : L"\uE70D";
                        dc->DrawText(ch, 1, fmtIconSm, h.rc, br);
                    }
                    break;
                }
                case Module::ActionCenter: {
                    float x = h.rc.left + 8.0f * dpi;
                    if (fmtIcon) {
                        br->SetColor(fgPrimary);
                        dc->DrawText(&netGlyph, 1, fmtIcon, D2D1::RectF(x, h.rc.top, x + 16.0f * dpi, h.rc.bottom), br);
                        x += 16.0f * dpi + 6.0f * dpi;
                        dc->DrawText(&volGlyph, 1, fmtIcon, D2D1::RectF(x, h.rc.top, x + 16.0f * dpi, h.rc.bottom), br);
                        x += 16.0f * dpi;
                    }
                    if (batPresent) {
                        x += 6.0f * dpi;
                        D2D1_COLOR_F bc = fgPrimary;
                        if (batSaver) bc = D2D1::ColorF(0xF5 / 255.0f, 0x9E / 255.0f, 0x0B / 255.0f, 1.0f);
                        else if (batLow) bc = D2D1::ColorF(0xE8 / 255.0f, 0x11 / 255.0f, 0x23 / 255.0f, 1.0f);
                        if (fmtIcon) {
                            br->SetColor(bc);
                            dc->DrawText(&batGlyph, 1, fmtIcon, D2D1::RectF(x, h.rc.top, x + 18.0f * dpi, h.rc.bottom), br);
                        }
                        x += 18.0f * dpi;
                        if (showBatteryPct && fmtSmall) {
                            wchar_t pb[16]{};
                            swprintf_s(pb, L"%d%%", batPct);
                            br->SetColor(fgPrimary);
                            dc->DrawText(pb, (UINT32)wcslen(pb), fmtSmall,
                                         D2D1::RectF(x + 4.0f * dpi, h.rc.top, h.rc.right - 6.0f * dpi, h.rc.bottom), br);
                        }
                    }
                    break;
                }
                case Module::DateTime: {
                    const float midY = (h.rc.top + h.rc.bottom) * 0.5f;
                    if (barH >= (int)std::round(36.0f * dpi) && fmtSmall && fmtBold) {
                        br->SetColor(fgPrimary);
                        dc->DrawText(timeStr.c_str(), (UINT32)timeStr.size(), fmtBold,
                                     D2D1::RectF(h.rc.left + 4.0f * dpi, h.rc.top + 1.0f * dpi, h.rc.right - 4.0f * dpi, midY + 1.0f * dpi), br);
                        dc->DrawText(dateStr.c_str(), (UINT32)dateStr.size(), fmtSmall,
                                     D2D1::RectF(h.rc.left + 4.0f * dpi, midY - 1.0f * dpi, h.rc.right - 4.0f * dpi, h.rc.bottom - 1.0f * dpi), br);
                    } else if (fmtText && fmtBold) {
                        const float dx = h.rc.left + 8.0f * dpi;
                        const float dw = measureText(fmtText, dateStr);
                        br->SetColor(fgPrimary);
                        dc->DrawText(dateStr.c_str(), (UINT32)dateStr.size(), fmtText,
                                     D2D1::RectF(dx, h.rc.top, dx + dw + 4.0f, h.rc.bottom), br);
                        dc->DrawText(timeStr.c_str(), (UINT32)timeStr.size(), fmtBold,
                                     D2D1::RectF(dx + dw + 10.0f * dpi, h.rc.top, h.rc.right - 4.0f * dpi, h.rc.bottom), br);
                    }
                    break;
                }
            }
        }

        const HRESULT hr = surface.endDraw();
        if (hr == D2DERR_RECREATE_TARGET) {
            clearIcons();
            noise.release();
            surface.create(hwnd, barW, barH);
        }
    }

    // ---- Input & Actions ----
    int hitTest(int x, int y) const {
        for (int i = 0; i < (int)hits.size(); i++) {
            const auto& r = hits[i].rc;
            if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom) return i;
        }
        return -1;
    }

    static void sendWinKey(WORD vk) {
        INPUT in[4]{};
        for (auto& i : in) i.type = INPUT_KEYBOARD;
        in[0].ki.wVk = VK_LWIN;
        in[1].ki.wVk = vk;
        in[2].ki.wVk = vk;
        in[2].ki.dwFlags = KEYEVENTF_KEYUP;
        in[3].ki.wVk = VK_LWIN;
        in[3].ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(4, in, sizeof(INPUT));
    }

    void triggerModule(const HitRect& h) {
        const int anchorX = barX + (int)std::lround((h.rc.left + h.rc.right) * 0.5f);
        const int anchorY = barY + barH + (int)std::lround(8.0f * dpi);
        switch (h.mod) {
            case Module::Weather:
                sendWinKey(0x57); // Win + W
                break;
            case Module::Search:
                if (onOpenSearch) onOpenSearch();
                break;
            case Module::AppName:
                break;
            case Module::Tray:
                if (useCustomTray && onToggleTray) onToggleTray(anchorX, anchorY);
                else sendWinKey(0x42); // Win + B
                break;
            case Module::ActionCenter:
                if (useCustomAC && onToggleActionCenter) onToggleActionCenter(anchorX, anchorY);
                else sendWinKey(0x41); // Win + A
                break;
            case Module::DateTime:
                sendWinKey(0x4E); // Win + N
                break;
        }
    }

    void showContextMenu(int screenX, int screenY) {
        std::vector<menu::Voce> items;
        menu::Voce v1{}; v1.id = 1; v1.glifo = L'\uE9D9'; v1.testo = testi::t(L"Gestione attività", L"Task Manager");
        menu::Voce v2{}; v2.id = 2; v2.glifo = L'\uE713'; v2.testo = testi::t(L"Impostazioni di Project Valley", L"Project Valley settings");
        menu::Voce sep{}; sep.separatore = true;
        menu::Voce v3{}; v3.id = 3; v3.glifo = L'\uE7E8'; v3.testo = testi::t(L"Esci da Project Valley", L"Quit Project Valley");
        items.push_back(v1);
        items.push_back(v2);
        items.push_back(sep);
        items.push_back(v3);

        const UINT cmd = menu::mostra(items, POINT{screenX, screenY}, hwnd, false);
        if (cmd == 1) {
            ShellExecuteW(nullptr, L"open", L"taskmgr.exe", nullptr, nullptr, SW_SHOWNORMAL);
        } else if (cmd == 2) {
            if (onOpenSettings) onOpenSettings();
        } else if (cmd == 3) {
            if (onExitApp) onExitApp();
        }
    }

    static LRESULT CALLBACK wndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
        Panel* self = nullptr;
        if (m == WM_NCCREATE) {
            auto* cs = (CREATESTRUCTW*)l;
            self = (Panel*)cs->lpCreateParams;
            SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)self);
            self->hwnd = h;
        } else {
            self = (Panel*)GetWindowLongPtrW(h, GWLP_USERDATA);
        }
        if (!self) return DefWindowProcW(h, m, w, l);

        switch (m) {
            case WM_APP_AB:
                if (w == ABN_POSCHANGED && self->visible) {
                    self->updatePositionAndAppBar(true);
                    self->redraw();
                }
                return 0;
            case WM_APP_WEATHER:
                if (self->visible && !self->fsHidden) self->redraw();
                return 0;
            case WM_TIMER:
                if (w == TIMER_STATUS) {
                    self->pollClock();
                    static int tickCount = 0;
                    if (++tickCount % 3 == 0) self->pollStatus();
                } else if (w == TIMER_WEATHER) {
                    self->triggerWeatherFetch();
                }
                return 0;
            case WM_DISPLAYCHANGE:
            case WM_DPICHANGED:
                if (self->visible) {
                    self->updatePositionAndAppBar(true);
                    self->redraw();
                }
                return 0;
            case WM_SETTINGCHANGE:
                if (self->visible) {
                    self->pollClock(true);
                    self->redraw();
                }
                return 0;
            case WM_MOUSEMOVE: {
                if (!self->trackingMouse) {
                    TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, h, 0};
                    TrackMouseEvent(&tme);
                    self->trackingMouse = true;
                }
                const int nh = self->hitTest(GET_X_LPARAM(l), GET_Y_LPARAM(l));
                if (nh != self->hoverIdx) {
                    self->hoverIdx = nh;
                    self->redraw();
                }
                return 0;
            }
            case WM_MOUSELEAVE:
                self->trackingMouse = false;
                if (self->hoverIdx != -1 || self->pressIdx != -1) {
                    self->hoverIdx = -1;
                    self->pressIdx = -1;
                    self->redraw();
                }
                return 0;
            case WM_LBUTTONDOWN: {
                const int nh = self->hitTest(GET_X_LPARAM(l), GET_Y_LPARAM(l));
                if (nh != self->pressIdx) {
                    self->pressIdx = nh;
                    self->redraw();
                }
                return 0;
            }
            case WM_LBUTTONUP: {
                const int upIdx = self->hitTest(GET_X_LPARAM(l), GET_Y_LPARAM(l));
                const int was = self->pressIdx;
                self->pressIdx = -1;
                self->redraw();
                if (upIdx >= 0 && upIdx == was) {
                    self->triggerModule(self->hits[upIdx]);
                }
                return 0;
            }
            case WM_RBUTTONUP: {
                POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                ClientToScreen(h, &pt);
                self->showContextMenu(pt.x, pt.y);
                return 0;
            }
            case WM_MOUSEACTIVATE:
                return MA_NOACTIVATE;
        }
        return DefWindowProcW(h, m, w, l);
    }
};

} // namespace topbar
