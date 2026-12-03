// Native C++ WinUI 3 Action Center (Quick Settings) for Project Valley.
// Uses the exact same Dock glass backdrop (vetrodock::Sfondo + vetrodock::disegnaSuperficie)
// and DirectComposition premultiplied-alpha Direct2D surface for instant, lightweight performance.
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
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <powrprof.h>
#include <d2d1.h>
#include <dwrite.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <vector>
#include "fabbriche.h"
#include "dcomp_surface.h"
#include "dock_glass.h"
#include "sistema.h"
#include "testi.h"
#include "menu.h"

namespace actioncenter {

// ---- WASAPI Master Volume helpers ----
struct AudioState {
    int volume = 50;
    bool muted = false;
    bool ok = false;
};

static bool withEndpointVolume(std::function<void(IAudioEndpointVolume*)> fn) {
    IMMDeviceEnumerator* en = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                __uuidof(IMMDeviceEnumerator), (void**)&en)) || !en)
        return false;
    IMMDevice* dev = nullptr;
    bool ok = false;
    if (SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) && dev) {
        IAudioEndpointVolume* vol = nullptr;
        if (SUCCEEDED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, (void**)&vol)) && vol) {
            fn(vol);
            vol->Release();
            ok = true;
        }
        dev->Release();
    }
    en->Release();
    return ok;
}

static AudioState readAudioState() {
    AudioState st;
    withEndpointVolume([&](IAudioEndpointVolume* vol) {
        float level = 0.5f;
        BOOL muted = FALSE;
        if (SUCCEEDED(vol->GetMasterVolumeLevelScalar(&level))) {
            st.volume = std::clamp((int)std::lround(level * 100.0f), 0, 100);
            st.ok = true;
        }
        if (SUCCEEDED(vol->GetMute(&muted))) {
            st.muted = muted != FALSE;
        }
    });
    return st;
}

static void writeAudioVolume(int pct) {
    pct = std::clamp(pct, 0, 100);
    withEndpointVolume([&](IAudioEndpointVolume* vol) {
        vol->SetMasterVolumeLevelScalar(pct / 100.0f, nullptr);
        if (pct > 0) vol->SetMute(FALSE, nullptr);
    });
}

static void toggleAudioMute() {
    withEndpointVolume([&](IAudioEndpointVolume* vol) {
        BOOL muted = FALSE;
        if (SUCCEEDED(vol->GetMute(&muted))) {
            vol->SetMute(!muted, nullptr);
        }
    });
}

// ---- Windows 11 Power Mode (Overlay Schemes) ----
enum PowerMode { PM_EFFICIENCY = 0, PM_BALANCED = 1, PM_PERFORMANCE = 2 };

static const GUID GUID_PM_EFFICIENCY  = {0x961cc777, 0x2547, 0x4f9d, {0x81, 0x74, 0x7d, 0x86, 0x18, 0x1b, 0x8a, 0x7a}};
static const GUID GUID_PM_BALANCED    = {0x00000000, 0x0000, 0x0000, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}};
static const GUID GUID_PM_PERFORMANCE = {0xded574b5, 0x45a0, 0x4f42, {0x87, 0x37, 0x46, 0x34, 0x5c, 0x09, 0xc2, 0x38}};

static PowerMode readPowerMode() {
    using FnGet = DWORD(WINAPI*)(GUID*);
    static FnGet fn = []() -> FnGet {
        HMODULE m = GetModuleHandleW(L"powrprof.dll");
        if (!m) m = LoadLibraryW(L"powrprof.dll");
        return m ? (FnGet)GetProcAddress(m, "PowerGetEffectiveOverlayScheme") : nullptr;
    }();
    GUID g{};
    if (fn && fn(&g) == ERROR_SUCCESS) {
        if (IsEqualGUID(g, GUID_PM_EFFICIENCY)) return PM_EFFICIENCY;
        if (IsEqualGUID(g, GUID_PM_PERFORMANCE)) return PM_PERFORMANCE;
    }
    return PM_BALANCED;
}

static bool writePowerMode(PowerMode mode) {
    using FnSet = DWORD(WINAPI*)(const GUID*);
    static FnSet fn = []() -> FnSet {
        HMODULE m = GetModuleHandleW(L"powrprof.dll");
        if (!m) m = LoadLibraryW(L"powrprof.dll");
        return m ? (FnSet)GetProcAddress(m, "PowerSetActiveOverlayScheme") : nullptr;
    }();
    if (!fn) return false;
    const GUID* g = (mode == PM_EFFICIENCY) ? &GUID_PM_EFFICIENCY
                  : (mode == PM_PERFORMANCE) ? &GUID_PM_PERFORMANCE
                  : &GUID_PM_BALANCED;
    return fn(g) == ERROR_SUCCESS;
}

// ---- Battery Saver toggle (native WNF override + DC threshold fallback compatible with HardwareService.cs) ----
static bool setBatterySaver(bool enable) {
    // 1. Native Windows 11 Energy Saver WNF state command
    bool wnfOk = sistema::Sistema::cambiaRisparmioEnergia(enable);

    // 2. Also update DC threshold fallback (matching HardwareService.cs) so it works across all Windows 10/11 builds
    static const GUID SUB_ENERGY = {0xde830923, 0xa562, 0x41af, {0xa0, 0x86, 0xe3, 0xa2, 0xc6, 0xba, 0xd2, 0xda}};
    static const GUID ES_THRESH  = {0xe69653ca, 0xcf7f, 0x4f05, {0xaa, 0x73, 0xcb, 0x83, 0x3f, 0xa9, 0x0a, 0xd4}};
    static const wchar_t* const REG_ROOT = L"SOFTWARE\\NextValleyDock";
    static const wchar_t* const REG_KEY  = L"BatterySaverSavedDcThreshold";

    GUID* active = nullptr;
    if (PowerGetActiveScheme(nullptr, &active) == ERROR_SUCCESS && active) {
        if (enable) {
            DWORD saved = (DWORD)-1, sz = sizeof(saved);
            bool alreadySaved = (RegGetValueW(HKEY_CURRENT_USER, REG_ROOT, REG_KEY, RRF_RT_REG_DWORD, nullptr, &saved, &sz) == ERROR_SUCCESS && (int)saved >= 0);
            if (!alreadySaved) {
                DWORD cur = 20;
                if (PowerReadDCValueIndex(nullptr, active, &SUB_ENERGY, &ES_THRESH, &cur) == ERROR_SUCCESS) {
                    if (cur >= 100) cur = 20;
                    RegSetKeyValueW(HKEY_CURRENT_USER, REG_ROOT, REG_KEY, REG_DWORD, &cur, sizeof(cur));
                }
            }
            PowerWriteDCValueIndex(nullptr, active, &SUB_ENERGY, &ES_THRESH, 100);
            PowerSetActiveScheme(nullptr, active);
        } else {
            DWORD saved = (DWORD)-1, sz = sizeof(saved);
            DWORD restore = 20;
            bool hadSaved = (RegGetValueW(HKEY_CURRENT_USER, REG_ROOT, REG_KEY, RRF_RT_REG_DWORD, nullptr, &saved, &sz) == ERROR_SUCCESS && (int)saved >= 0 && saved < 100);
            if (hadSaved) {
                restore = saved;
                PowerWriteDCValueIndex(nullptr, active, &SUB_ENERGY, &ES_THRESH, restore);
                PowerSetActiveScheme(nullptr, active);
                DWORD neg = (DWORD)-1;
                RegSetKeyValueW(HKEY_CURRENT_USER, REG_ROOT, REG_KEY, REG_DWORD, &neg, sizeof(neg));
            } else {
                DWORD cur = 20;
                if (PowerReadDCValueIndex(nullptr, active, &SUB_ENERGY, &ES_THRESH, &cur) == ERROR_SUCCESS && cur >= 100) {
                    PowerWriteDCValueIndex(nullptr, active, &SUB_ENERGY, &ES_THRESH, 20);
                    PowerSetActiveScheme(nullptr, active);
                }
            }
        }
        LocalFree(active);
    }
    return wnfOk;
}

class Flyout {
public:
    std::function<void()> onClosed;
    std::function<void()> onOpenSettings;

    ~Flyout() {
        clearResources();
        backdrop.destroy();
        if (hwnd) DestroyWindow(hwnd);
    }

    bool isOpen() const { return open; }

    void toggle(int anchorX, int anchorY) {
        if (open) { close(); return; }
        show(anchorX, anchorY);
    }

    void close() {
        if (!open) return;
        open = false;
        inMenu = false;
        dragging = DRAG_NONE;
        if (hwnd) {
            KillTimer(hwnd, TIMER_SYNC);
            if (GetCapture() == hwnd) ReleaseCapture();
            ShowWindow(hwnd, SW_HIDE);
        }
        backdrop.hide();
        if (onClosed) onClosed();
    }

    void show(int anchorX, int anchorY) {
        ensureWindow(anchorX, anchorY);
        if (!hwnd || !rt) return;

        dark = isDark();
        accent = dockglass::accentColor(dark);

        HMONITOR mon = MonitorFromPoint({anchorX, anchorY}, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{}; mi.cbSize = sizeof(mi);
        GetMonitorInfoW(mon, &mi);
        sys.avvia();
        sys.schermo(mi.rcMonitor);
        sys.rileggi();

        syncFastStates();
        layoutAndPosition(anchorX, anchorY, mi.rcWork);

        hoverHit = HIT_NONE;
        pressedHit = HIT_NONE;
        dragging = DRAG_NONE;
        open = true;

        ShowWindow(hwnd, SW_SHOW);
        SetForegroundWindow(hwnd);
        backdrop.placeBehind(hwnd, winX, winY, W, H, dpi);
        draw();

        SetTimer(hwnd, TIMER_SYNC, 250, nullptr);
    }

    void refreshGlass() {
        if (!open || !hwnd) return;
        dark = isDark();
        accent = dockglass::accentColor(dark);
        backdrop.placeBehind(hwnd, winX, winY, W, H, dpi);
        draw();
    }

private:
    static constexpr const wchar_t* CLS = L"NextValley.WinUI3ActionCenter";
    static constexpr UINT_PTR TIMER_SYNC = 1;

    enum Hit {
        HIT_NONE = 0,
        HIT_WIFI,
        HIT_BT,
        HIT_BATT_SAVER,
        HIT_POWER_MODE,
        HIT_BRIGHT_SLIDER,
        HIT_VOL_MUTE,
        HIT_VOL_SLIDER,
        HIT_AUDIO_DEVICES,
        HIT_SETTINGS
    };
    enum Drag { DRAG_NONE = 0, DRAG_BRIGHT, DRAG_VOL };

    HWND hwnd = nullptr;
    dockglass::Backdrop backdrop;
    dcomp::Surface surf;
    ID2D1DeviceContext* rt = nullptr;
    ID2D1SolidColorBrush* brush = nullptr;
    IDWriteFactory* fdw = nullptr;
    IDWriteTextFormat *fmtTile = nullptr, *fmtTileSmall = nullptr, *fmtSub = nullptr;
    IDWriteTextFormat *fmtBatt = nullptr, *fmtIcon = nullptr, *fmtIconLg = nullptr, *fmtChev = nullptr;

    sistema::Sistema sys;

    float dpi = 1.0f;
    int winX = 0, winY = 0;
    int W = 360, H = 322;
    bool dark = true;
    D2D1_COLOR_F accent = D2D1::ColorF(0.298f, 0.761f, 1.0f, 1.0f);
    bool open = false;
    bool inMenu = false;

    // Live hardware state
    bool wifiOn = false;
    bool btOn = false;
    bool battSaverOn = false;
    PowerMode powerMode = PM_BALANCED;
    int brightness = 70;
    bool brightnessSupported = true;
    int volume = 50;
    bool muted = false;
    bool hasBattery = true;
    int battPct = 100;
    bool battCharging = false;

    ULONGLONG lastUserVolMs = 0;
    ULONGLONG lastUserBrightMs = 0;
    ULONGLONG lastUserSaverMs = 0;
    ULONGLONG lastUserWifiMs = 0;
    ULONGLONG lastUserBtMs = 0;

    // Layout rects
    D2D1_RECT_F rWifi{}, rBt{}, rSaver{}, rPower{};
    D2D1_RECT_F rBrightIcon{}, rBrightTrack{}, rBrightHit{};
    D2D1_RECT_F rVolMute{}, rVolTrack{}, rVolHit{}, rAudioBtn{};
    D2D1_RECT_F rFooter{}, rSettingsBtn{};
    float div1Y = 0, div2Y = 0;

    Hit hoverHit = HIT_NONE;
    Hit pressedHit = HIT_NONE;
    Drag dragging = DRAG_NONE;

    static bool isDark() {
        const int modo = menu::temaModo();
        if (modo == 1) return false;
        if (modo == 2) return true;
        DWORD v = 1, n = sizeof(v);
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &n);
        return v == 0;
    }

    static bool isDutch() {
        return testi::attuale() == testi::NEDERLANDS;
    }

    static const wchar_t* tr(const wchar_t* nl, const wchar_t* en) {
        return isDutch() ? nl : en;
    }

    static const wchar_t* powerModeLabel(PowerMode m) {
        switch (m) {
            case PM_EFFICIENCY:  return tr(L"Energie-efficiëntie", L"Best efficiency");
            case PM_PERFORMANCE: return tr(L"Beste prestaties", L"Best performance");
            default:             return tr(L"Gebalanceerd", L"Balanced");
        }
    }

    static wchar_t powerModeGlyph(PowerMode m) {
        switch (m) {
            case PM_EFFICIENCY:  return L'\uE8BE';
            case PM_PERFORMANCE: return L'\uEC4A';
            default:             return L'\uE7E3';
        }
    }

    void clearResources() {
        for (IUnknown* o : std::initializer_list<IUnknown*>{fmtTile, fmtTileSmall, fmtSub, fmtBatt, fmtIcon, fmtIconLg, fmtChev})
            if (o) o->Release();
        surf.release();
        brush = nullptr; rt = nullptr;
        fmtTile = fmtTileSmall = fmtSub = fmtBatt = fmtIcon = fmtIconLg = fmtChev = nullptr;
    }

    void ensureWindow(int anchorX, int anchorY) {
        HMONITOR mon = MonitorFromPoint({anchorX, anchorY}, MONITOR_DEFAULTTONEAREST);
        UINT dx = 96, dy = 96;
        if (HMODULE sh = GetModuleHandleW(L"shcore.dll") ? GetModuleHandleW(L"shcore.dll") : LoadLibraryW(L"shcore.dll")) {
            typedef HRESULT(WINAPI* Fn)(HMONITOR, int, UINT*, UINT*);
            if (auto fn = (Fn)GetProcAddress(sh, "GetDpiForMonitor")) {
                if (SUCCEEDED(fn(mon, 0, &dx, &dy))) dpi = dx / 96.0f;
            }
        }

        if (hwnd && rt) return;

        static bool registered = false;
        if (!registered) {
            WNDCLASSW wc{};
            wc.lpfnWndProc = wndProc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = CLS;
            wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
            RegisterClassW(&wc);
            registered = true;
        }

        hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP, CLS, L"Project Valley Action Center",
                               WS_POPUP, 0, 0, 360, 322, nullptr, nullptr, GetModuleHandleW(nullptr), this);
        if (!hwnd) return;
        BOOL noTrans = TRUE;
        DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &noTrans, sizeof(noTrans));
        int noRound = 1; // DWMWCP_DONOTROUND (dockglass renders exact dock rounded corners)
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &noRound, sizeof(noRound));
        backdrop.ensure();

        fdw = fabbriche::testo();
        if (!fdw || !surf.create(hwnd, 360, 322)) return;
        rt = surf.dc;
        brush = surf.brush;

        auto pickFont = [&](std::initializer_list<const wchar_t*> names, const wchar_t* fallback) {
            IDWriteFontCollection* col = nullptr;
            fdw->GetSystemFontCollection(&col, FALSE);
            const wchar_t* res = fallback;
            for (const wchar_t* n : names) {
                UINT32 idx = 0; BOOL exists = FALSE;
                if (col && SUCCEEDED(col->FindFamilyName(n, &idx, &exists)) && exists) { res = n; break; }
            }
            if (col) col->Release();
            return res;
        };

        const wchar_t* uiFont = pickFont({L"Segoe UI Variable Text", L"Segoe UI"}, L"Segoe UI");
        const wchar_t* iconFont = pickFont({L"Segoe Fluent Icons", L"Segoe MDL2 Assets"}, L"Segoe MDL2 Assets");

        fdw->CreateTextFormat(uiFont, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.5f * dpi, L"en-us", &fmtTile);
        fdw->CreateTextFormat(uiFont, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 11.5f * dpi, L"en-us", &fmtTileSmall);
        fdw->CreateTextFormat(uiFont, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 10.5f * dpi, L"en-us", &fmtSub);
        fdw->CreateTextFormat(uiFont, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.0f * dpi, L"en-us", &fmtBatt);
        fdw->CreateTextFormat(iconFont, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 16.0f * dpi, L"en-us", &fmtIcon);
        fdw->CreateTextFormat(iconFont, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 18.0f * dpi, L"en-us", &fmtIconLg);
        fdw->CreateTextFormat(iconFont, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 11.0f * dpi, L"en-us", &fmtChev);

        auto setupLeft = [&](IDWriteTextFormat* f) {
            if (!f) return;
            f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            IDWriteInlineObject* ell = nullptr;
            if (SUCCEEDED(fdw->CreateEllipsisTrimmingSign(f, &ell)) && ell) {
                DWRITE_TRIMMING trm{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                f->SetTrimming(&trm, ell);
                ell->Release();
            }
        };
        auto setupCenter = [](IDWriteTextFormat* f) {
            if (!f) return;
            f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        };
        setupLeft(fmtTile); setupLeft(fmtTileSmall); setupLeft(fmtSub); setupLeft(fmtBatt);
        setupCenter(fmtIcon); setupCenter(fmtIconLg); setupCenter(fmtChev);
    }

    void syncFastStates() {
        const ULONGLONG now = GetTickCount64();

        if (dragging != DRAG_VOL && now - lastUserVolMs > 400) {
            auto a = readAudioState();
            if (a.ok) { volume = a.volume; muted = a.muted; }
        }
        if (dragging != DRAG_BRIGHT && now - lastUserBrightMs > 700) {
            const int b = sys.luminosita.load();
            if (b >= 0) { brightness = b; brightnessSupported = true; }
        }
        if (now - lastUserWifiMs > 1200) {
            const int w = sys.wifi.load();
            if (w >= 0) wifiOn = (w == 1);
        }
        if (now - lastUserBtMs > 1200) {
            const int b = sys.bluetooth.load();
            if (b >= 0) btOn = (b == 1);
        }

        SYSTEM_POWER_STATUS sps{};
        if (GetSystemPowerStatus(&sps)) {
            hasBattery = (sps.BatteryFlag != 128);
            battPct = sps.BatteryLifePercent <= 100 ? (int)sps.BatteryLifePercent : 100;
            battCharging = (sps.ACLineStatus == 1);
            if (now - lastUserSaverMs > 2500) {
                battSaverOn = (sps.SystemStatusFlag == 1);
            }
        }
        powerMode = readPowerMode();
    }

    void layoutAndPosition(int anchorX, int anchorY, const RECT& wa) {
        const float d = dpi;
        const float pad = 16.0f * d;
        const float gap = 8.0f * d;
        const float tileH = 52.0f * d;
        const float sliderRowH = 38.0f * d;
        const float footerH = 32.0f * d;

        W = (int)std::lround(360.0f * d);
        const float innerW = W - pad * 2;
        const float tileW = (innerW - gap) * 0.5f;

        float y = pad;
        rWifi  = {pad, y, pad + tileW, y + tileH};
        rBt    = {pad + tileW + gap, y, pad + innerW, y + tileH};
        y += tileH + gap;

        rSaver = {pad, y, pad + tileW, y + tileH};
        rPower = {pad + tileW + gap, y, pad + innerW, y + tileH};
        y += tileH + 14.0f * d;

        div1Y = std::round(y) + 0.5f;
        y += 12.0f * d;

        // Brightness row
        rBrightIcon = {pad, y, pad + 32.0f * d, y + sliderRowH};
        const float trackL = pad + 42.0f * d;
        const float brightR = W - pad - 4.0f * d;
        const float bCy = y + sliderRowH * 0.5f;
        rBrightTrack = {trackL, bCy - 2.0f * d, brightR, bCy + 2.0f * d};
        rBrightHit   = {trackL - 8.0f * d, y, brightR + 8.0f * d, y + sliderRowH};
        y += sliderRowH + 8.0f * d;

        // Volume row
        rVolMute = {pad, y + (sliderRowH - 32.0f * d) * 0.5f, pad + 32.0f * d, y + (sliderRowH + 32.0f * d) * 0.5f};
        rAudioBtn = {W - pad - 30.0f * d, y + (sliderRowH - 30.0f * d) * 0.5f, W - pad, y + (sliderRowH + 30.0f * d) * 0.5f};
        const float volR = rAudioBtn.left - 12.0f * d;
        const float vCy = y + sliderRowH * 0.5f;
        rVolTrack = {trackL, vCy - 2.0f * d, volR, vCy + 2.0f * d};
        rVolHit   = {trackL - 8.0f * d, y, volR + 8.0f * d, y + sliderRowH};
        y += sliderRowH + 12.0f * d;

        div2Y = std::round(y) + 0.5f;
        y += 10.0f * d;

        // Footer row
        rFooter = {pad, y, W - pad, y + footerH};
        rSettingsBtn = {W - pad - 32.0f * d, y + 2.0f * d, W - pad, y + footerH - 2.0f * d};
        y += footerH + 12.0f * d;

        H = (int)std::ceil(y);

        const int margin = (int)std::lround(12.0f * d);
        int x = anchorX - W / 2;
        x = std::clamp(x, (int)wa.left + margin, std::max((int)wa.left + margin, (int)wa.right - W - margin));
        int wy = anchorY;
        if (wy + H > wa.bottom - margin) {
            wy = std::max((int)wa.top + margin, (int)wa.bottom - H - margin);
        }

        winX = x;
        winY = wy;
        SetWindowPos(hwnd, HWND_TOPMOST, x, wy, W, H, SWP_NOACTIVATE);
        surf.resize(W, H);
    }

    // Contrasting text color on top of accent fill (WinUI 3 TextOnAccentFillColorPrimary)
    static D2D1_COLOR_F onAccentInk(D2D1_COLOR_F ac) {
        const float lum = 0.2126f * ac.r + 0.7152f * ac.g + 0.0722f * ac.b;
        return lum > 0.52f ? D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.92f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f);
    }

    void drawTile(const D2D1_RECT_F& r, Hit id, bool active, wchar_t glyph, const wchar_t* title,
                  const wchar_t* sub = nullptr, bool hasChevron = false) {
        const float d = dpi;
        const float rad = 6.0f * d;
        const bool hov = (hoverHit == id);
        const bool prs = (pressedHit == id);

        D2D1_COLOR_F bg, stroke, fg, fgSub;
        if (active) {
            float k = prs ? 0.84f : (hov ? 0.92f : 1.0f);
            bg = D2D1::ColorF(accent.r * k, accent.g * k, accent.b * k, 1.0f);
            stroke = D2D1::ColorF(1.0f, 1.0f, 1.0f, dark ? 0.12f : 0.14f);
            fg = onAccentInk(accent);
            fgSub = {fg.r, fg.g, fg.b, fg.a * 0.75f};
        } else {
            if (dark) {
                bg = D2D1::ColorF(1.0f, 1.0f, 1.0f, prs ? 0.045f : (hov ? 0.095f : 0.062f));
                stroke = D2D1::ColorF(1.0f, 1.0f, 1.0f, hov ? 0.12f : 0.08f);
                fg = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f);
                fgSub = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.62f);
            } else {
                bg = D2D1::ColorF(1.0f, 1.0f, 1.0f, prs ? 0.45f : (hov ? 0.82f : 0.66f));
                stroke = D2D1::ColorF(0.0f, 0.0f, 0.0f, hov ? 0.10f : 0.07f);
                fg = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.90f);
                fgSub = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.60f);
            }
        }

        brush->SetColor(bg);
        rt->FillRoundedRectangle({r, rad, rad}, brush);
        brush->SetColor(stroke);
        rt->DrawRoundedRectangle({{r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f}, rad, rad}, brush, 1.0f);

        // Icon on left
        const float icLeft = r.left + 12.0f * d;
        const float icW = 22.0f * d;
        const wchar_t gs[2] = {glyph, 0};
        brush->SetColor(fg);
        if (fmtIcon) rt->DrawText(gs, 1, fmtIcon, {icLeft, r.top, icLeft + icW, r.bottom}, brush);

        const float textL = icLeft + icW + 8.0f * d;
        const float textR = r.right - (hasChevron ? 22.0f * d : 10.0f * d);
        if (sub) {
            if (fmtTileSmall) rt->DrawText(title, (UINT32)wcslen(title), fmtTileSmall, {textL, r.top + 8.0f * d, textR, r.top + 26.0f * d}, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            brush->SetColor(fgSub);
            if (fmtSub) rt->DrawText(sub, (UINT32)wcslen(sub), fmtSub, {textL, r.top + 25.0f * d, textR, r.bottom - 8.0f * d}, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        } else {
            IDWriteTextFormat* tf = (wcslen(title) > 12 && fmtTileSmall) ? fmtTileSmall : fmtTile;
            if (tf) rt->DrawText(title, (UINT32)wcslen(title), tf, {textL, r.top, textR, r.bottom}, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }

        if (hasChevron && fmtChev) {
            brush->SetColor(fgSub);
            const wchar_t ch[2] = {L'\uE76C', 0};
            rt->DrawText(ch, 1, fmtChev, {r.right - 20.0f * d, r.top, r.right - 6.0f * d, r.bottom}, brush);
        }
    }

    void drawSlider(const D2D1_RECT_F& track, int value, Hit hitId, bool isDragging) {
        const float d = dpi;
        const float frac = std::clamp(value / 100.0f, 0.0f, 1.0f);
        const float trRad = 2.0f * d;
        const float cy = (track.top + track.bottom) * 0.5f;
        const float thumbX = track.left + (track.right - track.left) * frac;

        // Background track (WinUI 3 ControlStrongFillColorDefault)
        brush->SetColor(dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.34f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.24f));
        rt->FillRoundedRectangle({track, trRad, trRad}, brush);

        // Filled accent portion
        if (thumbX > track.left + 0.5f) {
            brush->SetColor(accent);
            rt->FillRoundedRectangle({{track.left, track.top, thumbX, track.bottom}, trRad, trRad}, brush);
        }

        // WinUI 3 Fluent 2 circular thumb: outer ring + inner accent dot (scales cleanly on hover/drag)
        const float outerR = 9.5f * d;
        const bool hov = (hoverHit == hitId);
        const float innerR = isDragging ? 4.2f * d : (hov ? 6.2f * d : 5.0f * d);

        // Subtle shadow halo under thumb
        brush->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, dark ? 0.38f : 0.16f));
        rt->FillEllipse({{thumbX, cy + 0.8f * d}, outerR + 0.8f * d, outerR + 0.8f * d}, brush);

        // Outer thumb shell
        brush->SetColor(dark ? D2D1::ColorF(0.28f, 0.28f, 0.30f, 1.0f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f));
        rt->FillEllipse({{thumbX, cy}, outerR, outerR}, brush);

        // Crisp 1px thumb border
        brush->SetColor(dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.12f));
        rt->DrawEllipse({{thumbX, cy}, outerR, outerR}, brush, 1.0f);

        // Inner accent dot
        brush->SetColor(accent);
        rt->FillEllipse({{thumbX, cy}, innerR, innerR}, brush);
    }

    void drawBattery(float left, float cy) {
        const float d = dpi;
        const D2D1_COLOR_F primaryInk = dark ? D2D1::ColorF(1, 1, 1, 0.95f) : D2D1::ColorF(0, 0, 0, 0.90f);
        const float bw = 22.0f * d, bh = 12.0f * d;
        const D2D1_RECT_F body = {left, cy - bh * 0.5f, left + bw, cy + bh * 0.5f};

        // Battery outline
        brush->SetColor(primaryInk);
        rt->DrawRoundedRectangle({body, 2.5f * d, 2.5f * d}, brush, 1.4f * d);

        // Terminal nub
        rt->FillRoundedRectangle({{body.right + 0.8f * d, cy - 2.4f * d, body.right + 2.8f * d, cy + 2.4f * d}, 1.0f * d, 1.0f * d}, brush);

        // Fill level bar
        D2D1_COLOR_F fillCol = primaryInk;
        if (battSaverOn) fillCol = D2D1::ColorF(245.0f / 255.0f, 158.0f / 255.0f, 11.0f / 255.0f, 1.0f);
        else if (!battCharging && battPct <= 20) fillCol = D2D1::ColorF(232.0f / 255.0f, 17.0f / 255.0f, 35.0f / 255.0f, 1.0f);

        const float padIn = 2.4f * d;
        const float maxW = bw - padIn * 2;
        const float fw = std::max(2.0f * d, maxW * (battPct / 100.0f));
        brush->SetColor(fillCol);
        rt->FillRoundedRectangle({{body.left + padIn, body.top + padIn, body.left + padIn + fw, body.bottom - padIn}, 1.2f * d, 1.2f * d}, brush);

        // Charging plug icon with dark cutout halo so pins stay clearly visible outside battery body
        if (battCharging) {
            const float px = body.left + bw * 0.5f;
            const float py = body.top - 3.5f * d;
            const D2D1_COLOR_F halo = dockglass::surfaceTint(dark);
            auto drawPlug = [&](D2D1_COLOR_F col, float inflate) {
                brush->SetColor(col);
                // Two vertical pins
                const float pw = 1.6f * d + inflate * 2;
                const float ph = 3.2f * d + inflate * 2;
                rt->FillRectangle({px - 2.6f * d - inflate, py - inflate, px - 2.6f * d - inflate + pw, py - inflate + ph}, brush);
                rt->FillRectangle({px + 1.0f * d - inflate, py - inflate, px + 1.0f * d - inflate + pw, py - inflate + ph}, brush);
                // Plug head
                rt->FillRoundedRectangle({{px - 4.0f * d - inflate, py + 2.8f * d - inflate, px + 4.0f * d + inflate, py + 7.6f * d + inflate}, 2.0f * d, 2.0f * d}, brush);
                // Plug stem
                rt->FillRoundedRectangle({{px - 1.1f * d - inflate, py + 7.0f * d - inflate, px + 1.1f * d + inflate, py + 10.6f * d + inflate}, 1.0f * d, 1.0f * d}, brush);
            };
            drawPlug(halo, 1.1f * d);
            drawPlug(primaryInk, 0.0f);
        }

        // Percentage text
        const std::wstring pct = std::to_wstring(battPct) + L"%";
        brush->SetColor(primaryInk);
        if (fmtBatt) {
            rt->DrawText(pct.c_str(), (UINT32)pct.size(), fmtBatt, {body.right + 10.0f * d, cy - 12.0f * d, body.right + 72.0f * d, cy + 12.0f * d}, brush);
        }
    }

    void drawIconButton(const D2D1_RECT_F& r, Hit id, wchar_t glyph, IDWriteTextFormat* fmt, D2D1_COLOR_F col) {
        const float d = dpi;
        if (hoverHit == id || pressedHit == id) {
            const float a = (pressedHit == id) ? (dark ? 0.045f : 0.030f) : (dark ? 0.080f : 0.055f);
            brush->SetColor(dark ? D2D1::ColorF(1, 1, 1, a) : D2D1::ColorF(0, 0, 0, a));
            rt->FillRoundedRectangle({r, 5.0f * d, 5.0f * d}, brush);
        }
        brush->SetColor(col);
        const wchar_t gs[2] = {glyph, 0};
        if (fmt) rt->DrawText(gs, 1, fmt, r, brush);
    }

    void draw() {
        if (!rt || !brush) return;
        rt->BeginDraw();
        rt->Clear(D2D1::ColorF(0, 0, 0, 0));

        // Exact same dock glass surface tint and crisp uniform 1px Fluent 2 rounded border
        dockglass::drawSurface(rt, brush, W, H, dpi, dark);

        const D2D1_COLOR_F inkSec = dark ? D2D1::ColorF(1, 1, 1, 0.66f) : D2D1::ColorF(0, 0, 0, 0.62f);
        const D2D1_COLOR_F divider = dark ? D2D1::ColorF(1, 1, 1, 0.085f) : D2D1::ColorF(0, 0, 0, 0.080f);

        // 2x2 Quick Toggles
        drawTile(rWifi,  HIT_WIFI,       wifiOn,      L'\uE701', L"Wi-Fi");
        drawTile(rBt,    HIT_BT,         btOn,        L'\uE702', L"Bluetooth");
        drawTile(rSaver, HIT_BATT_SAVER, battSaverOn, L'\uE8BE', tr(L"Batterijbesparing", L"Battery saver"));
        drawTile(rPower, HIT_POWER_MODE, false,       powerModeGlyph(powerMode), tr(L"Energiemodus", L"Power mode"), powerModeLabel(powerMode), true);

        // Divider 1
        brush->SetColor(divider);
        rt->DrawLine({16.0f * dpi, div1Y}, {(float)W - 16.0f * dpi, div1Y}, brush, 1.0f);

        // Brightness row
        brush->SetColor(inkSec);
        if (fmtIconLg) {
            const wchar_t sun[2] = {L'\uE706', 0};
            rt->DrawText(sun, 1, fmtIconLg, rBrightIcon, brush);
        }
        drawSlider(rBrightTrack, brightness, HIT_BRIGHT_SLIDER, dragging == DRAG_BRIGHT);

        // Volume row
        wchar_t spkGlyph = L'\uE767';
        if (muted) spkGlyph = L'\uE74F';
        else if (volume == 0) spkGlyph = L'\uE992';
        else if (volume <= 33) spkGlyph = L'\uE993';
        else if (volume <= 66) spkGlyph = L'\uE994';
        drawIconButton(rVolMute, HIT_VOL_MUTE, spkGlyph, fmtIconLg, inkSec);
        drawSlider(rVolTrack, volume, HIT_VOL_SLIDER, dragging == DRAG_VOL);
        drawIconButton(rAudioBtn, HIT_AUDIO_DEVICES, L'\uE76C', fmtChev, inkSec);

        // Divider 2
        brush->SetColor(divider);
        rt->DrawLine({16.0f * dpi, div2Y}, {(float)W - 16.0f * dpi, div2Y}, brush, 1.0f);

        // Footer: Battery & Settings button
        if (hasBattery) {
            drawBattery(rFooter.left + 2.0f * dpi, (rFooter.top + rFooter.bottom) * 0.5f);
        }
        drawIconButton(rSettingsBtn, HIT_SETTINGS, L'\uE713', fmtIcon, inkSec);

        if (surf.endDraw() == (HRESULT)D2DERR_RECREATE_TARGET) {
            clearResources();
        }
        ValidateRect(hwnd, nullptr);
    }

    static bool inRect(const D2D1_RECT_F& r, float x, float y) {
        return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
    }

    Hit hitTest(float x, float y) const {
        if (inRect(rWifi, x, y)) return HIT_WIFI;
        if (inRect(rBt, x, y)) return HIT_BT;
        if (inRect(rSaver, x, y)) return HIT_BATT_SAVER;
        if (inRect(rPower, x, y)) return HIT_POWER_MODE;
        if (inRect(rBrightHit, x, y)) return HIT_BRIGHT_SLIDER;
        if (inRect(rVolMute, x, y)) return HIT_VOL_MUTE;
        if (inRect(rVolHit, x, y)) return HIT_VOL_SLIDER;
        if (inRect(rAudioBtn, x, y)) return HIT_AUDIO_DEVICES;
        if (inRect(rSettingsBtn, x, y)) return HIT_SETTINGS;
        return HIT_NONE;
    }

    int sliderValueFromX(const D2D1_RECT_F& track, float x) const {
        const float w = std::max(1.0f, track.right - track.left);
        return std::clamp((int)std::lround(((x - track.left) / w) * 100.0f), 0, 100);
    }

    void applyBrightnessDrag(float x) {
        const int v = sliderValueFromX(rBrightTrack, x);
        if (v != brightness) {
            brightness = v;
            lastUserBrightMs = GetTickCount64();
            sys.impostaLuminosita(v);
            draw();
        }
    }

    void applyVolumeDrag(float x) {
        const int v = sliderValueFromX(rVolTrack, x);
        if (v != volume || muted) {
            volume = v;
            if (v > 0) muted = false;
            lastUserVolMs = GetTickCount64();
            writeAudioVolume(v);
            draw();
        }
    }

    void openPowerModeMenu() {
        inMenu = true;
        std::vector<menu::Voce> items;
        items.push_back(menu::titolo(tr(L"Energiemodus", L"Power mode")));
        auto add = [&](PowerMode m, const wchar_t* nl, const wchar_t* en, wchar_t gl) {
            menu::Voce v = menu::voce(tr(nl, en), (UINT)(m + 1), gl);
            v.spuntata = (powerMode == m);
            items.push_back(std::move(v));
        };
        add(PM_EFFICIENCY,  L"Beste energie-efficiëntie", L"Best power efficiency", L'\uE8BE');
        add(PM_BALANCED,    L"Gebalanceerd",              L"Balanced",              L'\uE7E3');
        add(PM_PERFORMANCE, L"Beste prestaties",          L"Best performance",      L'\uEC4A');

        POINT pt{(LONG)rPower.left, (LONG)rPower.bottom + (LONG)(4 * dpi)};
        ClientToScreen(hwnd, &pt);
        const UINT cmd = menu::mostra(items, pt, hwnd, false);
        inMenu = false;

        if (cmd >= 1 && cmd <= 3) {
            powerMode = (PowerMode)(cmd - 1);
            writePowerMode(powerMode);
        }
        if (open && hwnd) {
            SetForegroundWindow(hwnd);
            backdrop.placeBehind(hwnd, winX, winY, W, H, dpi);
            draw();
        }
    }

    void openAudioDevicesMenu() {
        inMenu = true;
        const auto devs = sistema::Sistema::uscite();
        std::vector<menu::Voce> items;
        items.push_back(menu::titolo(tr(L"Geluidsuitvoer", L"Audio output")));
        if (devs.empty()) {
            menu::Voce e = menu::voce(tr(L"Geen apparaten gevonden", L"No devices found"), 0);
            e.disattivata = true;
            items.push_back(std::move(e));
        } else {
            for (size_t i = 0; i < devs.size(); i++) {
                menu::Voce v = menu::voce(devs[i].nome, (UINT)(i + 1));
                v.spuntata = devs[i].predefinita;
                items.push_back(std::move(v));
            }
        }

        POINT pt{(LONG)rAudioBtn.right, (LONG)rAudioBtn.bottom + (LONG)(4 * dpi)};
        ClientToScreen(hwnd, &pt);
        const UINT cmd = menu::mostra(items, pt, hwnd, false);
        inMenu = false;

        if (cmd >= 1 && cmd <= devs.size()) {
            sistema::Sistema::impostaUscita(devs[cmd - 1].id);
            auto a = readAudioState();
            if (a.ok) { volume = a.volume; muted = a.muted; }
        }
        if (open && hwnd) {
            SetForegroundWindow(hwnd);
            backdrop.placeBehind(hwnd, winX, winY, W, H, dpi);
            draw();
        }
    }

    void handleClick(Hit h) {
        switch (h) {
            case HIT_WIFI:
                wifiOn = !wifiOn;
                lastUserWifiMs = GetTickCount64();
                sys.impostaRadio(1, wifiOn);
                draw();
                break;
            case HIT_BT:
                btOn = !btOn;
                lastUserBtMs = GetTickCount64();
                sys.impostaRadio(3, btOn);
                draw();
                break;
            case HIT_BATT_SAVER:
                battSaverOn = !battSaverOn;
                lastUserSaverMs = GetTickCount64();
                setBatterySaver(battSaverOn);
                draw();
                break;
            case HIT_POWER_MODE:
                openPowerModeMenu();
                break;
            case HIT_VOL_MUTE:
                muted = !muted;
                lastUserVolMs = GetTickCount64();
                toggleAudioMute();
                draw();
                break;
            case HIT_AUDIO_DEVICES:
                openAudioDevicesMenu();
                break;
            case HIT_SETTINGS:
                close();
                if (onOpenSettings) onOpenSettings();
                else ShellExecuteW(nullptr, L"open", L"ms-settings:", nullptr, nullptr, SW_SHOWNORMAL);
                break;
            default:
                break;
        }
    }

    static LRESULT CALLBACK wndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
        if (m == WM_NCCREATE) {
            SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams);
        }
        Flyout* self = (Flyout*)GetWindowLongPtrW(h, GWLP_USERDATA);
        if (!self) return DefWindowProcW(h, m, w, l);

        switch (m) {
            case WM_NCCALCSIZE:
                if (w) return 0;
                break;
            case WM_NCHITTEST:
                return HTCLIENT;
            case WM_ERASEBKGND:
                return 1;
            case WM_PAINT:
                self->draw();
                return 0;
            case WM_TIMER:
                if (w == TIMER_SYNC && self->open) {
                    self->syncFastStates();
                    self->draw();
                }
                return 0;
            case WM_MOUSEMOVE: {
                const float x = (float)GET_X_LPARAM(l);
                const float y = (float)GET_Y_LPARAM(l);
                if (self->dragging == DRAG_BRIGHT) {
                    self->applyBrightnessDrag(x);
                    return 0;
                }
                if (self->dragging == DRAG_VOL) {
                    self->applyVolumeDrag(x);
                    return 0;
                }
                TRACKMOUSEEVENT tm{sizeof(tm), TME_LEAVE, h, 0};
                TrackMouseEvent(&tm);
                const Hit nh = self->hitTest(x, y);
                if (nh != self->hoverHit) {
                    self->hoverHit = nh;
                    self->draw();
                }
                return 0;
            }
            case WM_MOUSELEAVE:
                if (self->dragging == DRAG_NONE && (self->hoverHit != HIT_NONE || self->pressedHit != HIT_NONE)) {
                    self->hoverHit = HIT_NONE;
                    self->pressedHit = HIT_NONE;
                    self->draw();
                }
                return 0;
            case WM_LBUTTONDOWN: {
                const float x = (float)GET_X_LPARAM(l);
                const float y = (float)GET_Y_LPARAM(l);
                const Hit hh = self->hitTest(x, y);
                self->pressedHit = hh;
                if (hh == HIT_BRIGHT_SLIDER) {
                    self->dragging = DRAG_BRIGHT;
                    SetCapture(h);
                    self->applyBrightnessDrag(x);
                } else if (hh == HIT_VOL_SLIDER) {
                    self->dragging = DRAG_VOL;
                    SetCapture(h);
                    self->applyVolumeDrag(x);
                } else {
                    self->draw();
                }
                return 0;
            }
            case WM_LBUTTONUP: {
                const float x = (float)GET_X_LPARAM(l);
                const float y = (float)GET_Y_LPARAM(l);
                if (self->dragging != DRAG_NONE) {
                    self->dragging = DRAG_NONE;
                    if (GetCapture() == h) ReleaseCapture();
                    self->pressedHit = HIT_NONE;
                    self->hoverHit = self->hitTest(x, y);
                    self->draw();
                    return 0;
                }
                const Hit up = self->hitTest(x, y);
                const Hit down = self->pressedHit;
                self->pressedHit = HIT_NONE;
                if (up != HIT_NONE && up == down) {
                    self->handleClick(up);
                } else {
                    self->draw();
                }
                return 0;
            }
            case WM_RBUTTONUP: {
                const float x = (float)GET_X_LPARAM(l);
                const float y = (float)GET_Y_LPARAM(l);
                const Hit hh = self->hitTest(x, y);
                if (hh == HIT_WIFI) {
                    self->close();
                    ShellExecuteW(nullptr, L"open", L"ms-settings:network-wifi", nullptr, nullptr, SW_SHOWNORMAL);
                } else if (hh == HIT_BT) {
                    self->close();
                    ShellExecuteW(nullptr, L"open", L"ms-settings:bluetooth", nullptr, nullptr, SW_SHOWNORMAL);
                }
                return 0;
            }
            case WM_MOUSEWHEEL: {
                POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                ScreenToClient(h, &pt);
                const int step = (GET_WHEEL_DELTA_WPARAM(w) > 0) ? 5 : -5;
                const Hit hh = self->hitTest((float)pt.x, (float)pt.y);
                if (hh == HIT_BRIGHT_SLIDER) {
                    self->brightness = std::clamp(self->brightness + step, 0, 100);
                    self->lastUserBrightMs = GetTickCount64();
                    self->sys.impostaLuminosita(self->brightness);
                    self->draw();
                } else if (hh == HIT_VOL_SLIDER || hh == HIT_VOL_MUTE) {
                    self->volume = std::clamp(self->volume + step, 0, 100);
                    if (self->volume > 0) self->muted = false;
                    self->lastUserVolMs = GetTickCount64();
                    writeAudioVolume(self->volume);
                    self->draw();
                }
                return 0;
            }
            case WM_KEYDOWN:
                if (w == VK_ESCAPE) { self->close(); return 0; }
                break;
            case WM_ACTIVATE:
                if (LOWORD(w) == WA_INACTIVE && !self->inMenu && self->dragging == DRAG_NONE) {
                    self->close();
                }
                return 0;
            case WM_CLOSE:
                self->close();
                return 0;
        }
        return DefWindowProcW(h, m, w, l);
    }
};

} // namespace actioncenter
