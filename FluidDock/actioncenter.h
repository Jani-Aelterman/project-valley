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
#include <wincodec.h>
#include <d2d1.h>
#include <dwrite.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>
#include "fabbriche.h"
#include "dcomp_surface.h"
#include "dock_glass.h"
#include "sistema.h"
#include "monitors.h"
#include "wifi.h"
#include "mixer.h"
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
    static FnGet fnEff = []() -> FnGet {
        HMODULE m = GetModuleHandleW(L"powrprof.dll");
        if (!m) m = LoadLibraryW(L"powrprof.dll");
        return m ? (FnGet)GetProcAddress(m, "PowerGetEffectiveOverlayScheme") : nullptr;
    }();
    static FnGet fnAct = []() -> FnGet {
        HMODULE m = GetModuleHandleW(L"powrprof.dll");
        if (!m) m = LoadLibraryW(L"powrprof.dll");
        return m ? (FnGet)GetProcAddress(m, "PowerGetActualOverlayScheme") : nullptr;
    }();
    GUID g{};
    if ((fnEff && fnEff(&g) == ERROR_SUCCESS) || (fnAct && fnAct(&g) == ERROR_SUCCESS)) {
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

// ---- Windows 11 Night Light (Blue Light Reduction CloudStore) ----
static constexpr const wchar_t* NIGHTLIGHT_REG_PATH =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\CloudStore\\Store\\DefaultAccount\\Current\\"
    L"default$windows.data.bluelightreduction.bluelightreductionstate\\windows.data.bluelightreduction.bluelightreductionstate";

static bool readNightLight() {
    BYTE buf[128]{};
    DWORD sz = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, NIGHTLIGHT_REG_PATH, L"Data", RRF_RT_REG_BINARY, nullptr, buf, &sz) != ERROR_SUCCESS)
        return false;
    return sz >= 25 && buf[18] >= 0x12 && buf[23] == 0x10 && buf[24] == 0x00;
}

static bool setNightLight(bool enable) {
    DWORD sz = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, NIGHTLIGHT_REG_PATH, L"Data", RRF_RT_REG_BINARY, nullptr, nullptr, &sz) != ERROR_SUCCESS || sz < 25 || sz > 1024)
        return false;
    std::vector<BYTE> data(sz);
    if (RegGetValueW(HKEY_CURRENT_USER, NIGHTLIGHT_REG_PATH, L"Data", RRF_RT_REG_BINARY, nullptr, data.data(), &sz) != ERROR_SUCCESS)
        return false;

    const bool currentlyOn = (data[18] >= 0x12 && data[23] == 0x10 && data[24] == 0x00);
    if (currentlyOn == enable) return true;

    for (int i = 10; i < 15 && i < (int)data.size(); ++i) {
        if (data[i] != 0xFF) { data[i]++; break; }
    }
    if (enable) {
        data.insert(data.begin() + 23, {0x10, 0x00});
        data[18] = (BYTE)(data[18] + 2);
    } else {
        data.erase(data.begin() + 23, data.begin() + 25);
        data[18] = (BYTE)(data[18] - 2);
    }
    return RegSetKeyValueW(HKEY_CURRENT_USER, NIGHTLIGHT_REG_PATH, L"Data", REG_BINARY, data.data(), (DWORD)data.size()) == ERROR_SUCCESS;
}

class Flyout {
public:
    std::function<void()> onClosed;
    std::function<void()> onHidden;
    std::function<void()> onOpenSettings;
    std::function<bool(HWND& outBehind, int& outPanelBottom)> topPanelLayer;

    ~Flyout() {
        close(true);
        wl.ferma(400);
        wipePassword();
        clearResources();
        backdrop.destroy();
        if (hwnd) DestroyWindow(hwnd);
    }

    bool isOpen() const { return open; }
    bool isAnimating() const { return animState != ANIM_NONE; }

    void toggle(int anchorX, int anchorY) {
        if (open || animState == ANIM_OPENING) { close(false); return; }
        show(anchorX, anchorY);
    }

    void close(bool immediate = false) {
        if (!open) {
            if (immediate && animState != ANIM_NONE) finishCloseCleanup();
            return;
        }
        open = false;
        inMenu = false;
        dragging = DRAG_NONE;
        draggingAppIdx = -1;
        if (hwnd) {
            KillTimer(hwnd, TIMER_SYNC);
            if (GetCapture() == hwnd) ReleaseCapture();
        }
        if (immediate) {
            finishCloseCleanup();
            if (onClosed) onClosed();
            return;
        }
        animState = ANIM_CLOSING;
        animStartProgress = std::max(animProgress, 0.05);
        animStartT = qpcNowSec();
        if (onClosed) onClosed();
    }

    void stepAnimation(double nowSec) {
        if (animState == ANIM_NONE || !hwnd) return;
        if (animState == ANIM_OPENING) {
            const double u = std::clamp((nowSec - animStartT) / 0.24, 0.0, 1.0);
            const double eased = 1.0 - std::pow(1.0 - u, 3.5);
            animProgress = animStartProgress + (1.0 - animStartProgress) * eased;
            if (u >= 1.0) {
                animState = ANIM_NONE;
                animProgress = 1.0;
                currentOffY = 0;
                surf.setOffset(0.0f, 0.0f);
                SetWindowPos(hwnd, insertAfterHwnd(), winX, winY, W, H, SWP_NOACTIVATE | SWP_NOREDRAW);
                backdrop.placeBehind(hwnd, winX, winY, W, H, dpi);
            } else {
                applyAnimFrame(false);
            }
        } else if (animState == ANIM_CLOSING) {
            const double u = std::clamp((nowSec - animStartT) / 0.16, 0.0, 1.0);
            const double eased = std::pow(u, 2.2);
            animProgress = animStartProgress * (1.0 - eased);
            if (u >= 1.0) {
                finishCloseCleanup();
            } else {
                applyAnimFrame(false);
            }
        }
    }

    void show(int anchorX, int anchorY) {
        ensureWindow(anchorX, anchorY);
        if (!hwnd || !rt) return;

        const bool wasClosing = (animState == ANIM_CLOSING);
        const double prevProg = wasClosing ? animProgress : 0.0;

        dark = isDark();
        accent = dockglass::accentColor(dark);

        HMONITOR mon = MonitorFromPoint({anchorX, anchorY}, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{}; mi.cbSize = sizeof(mi);
        GetMonitorInfoW(mon, &mi);
        lastAnchorX = anchorX;
        lastAnchorY = anchorY;
        lastWorkArea = mi.rcWork;
        loadPrefs();

        sys.avvia();
        sys.schermo(mi.rcMonitor);
        sys.rileggi();

        monMgr.start();
        displays = monMgr.snapshot();
        updateActiveDisplay(mon);
        monMgr.requestRefresh(isDutch(), hwnd, WM_MONITORS_UPDATED);

        page = PAGE_MAIN;
        selectedSsid.clear();
        wipePassword();
        wifiScrollY = 0.0f;
        wl.avvia();
        wl.setNotify(hwnd, WM_WIFI_UPDATED);
        wl.leggiSubito();
        wlNetworks = wl.reti(wlState, wlOutcome, wlOutcomeSsid, wlScanning);

        syncFastStates();
        animState = ANIM_OPENING;
        layoutAndPosition(anchorX, anchorY, mi.rcWork);

        slideFromTop = (winY - (int)mi.rcWork.top) <= ((int)mi.rcWork.bottom - (winY + H));
        int panelBot = 0;
        if (topPanelLayer) {
            HWND behind = nullptr;
            topPanelLayer(behind, panelBot);
        }
        if (slideFromTop && panelBot > 0) {
            if (winY < panelBot) winY = panelBot;
            clipTop = std::min(winY, std::max(panelBot, (int)mi.rcWork.top));
        } else {
            clipTop = std::min((int)mi.rcWork.top, winY);
        }
        clipBot = std::max((int)mi.rcWork.bottom, winY + H);

        hoverHit = HIT_NONE;
        pressedHit = HIT_NONE;
        dragging = DRAG_NONE;
        open = true;

        animStartProgress = prevProg;
        animProgress = std::max(prevProg, 0.06);
        animStartT = qpcNowSec();

        draw();
        applyAnimFrame(true);
        SetForegroundWindow(hwnd);
        if (GetForegroundWindow() != hwnd) {
            HWND fg = GetForegroundWindow();
            const DWORD a = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
            const DWORD b = GetCurrentThreadId();
            if (a && a != b && !IsHungAppWindow(fg) && AttachThreadInput(b, a, TRUE)) {
                SetForegroundWindow(hwnd);
                SetFocus(hwnd);
                AttachThreadInput(b, a, FALSE);
            }
        }
        {
            const HWND ia = insertAfterHwnd();
            if (ia != HWND_TOPMOST) {
                SetWindowPos(hwnd, ia, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                if (backdrop.handle() && IsWindowVisible(backdrop.handle())) {
                    SetWindowPos(backdrop.handle(), hwnd, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                }
            }
        }

        SetTimer(hwnd, TIMER_SYNC, 250, nullptr);
    }

    void refreshGlass() {
        if ((!open && animState == ANIM_NONE) || !hwnd) return;
        dark = isDark();
        accent = dockglass::accentColor(dark);
        if (animState != ANIM_NONE) {
            applyAnimFrame(false);
        } else {
            backdrop.placeBehind(hwnd, winX, winY, W, H, dpi);
        }
        draw();
    }

private:
    static constexpr const wchar_t* CLS = L"NextValley.WinUI3ActionCenter";
    static constexpr UINT_PTR TIMER_SYNC = 1;
    static constexpr UINT WM_MONITORS_UPDATED = WM_APP + 10;
    static constexpr UINT WM_WIFI_UPDATED = WM_APP + 11;

    enum Page { PAGE_MAIN = 0, PAGE_WIFI = 1, PAGE_AUDIO = 2 };

    enum Hit {
        HIT_NONE = 0,
        HIT_WIFI,
        HIT_WIFI_ARROW,
        HIT_BT,
        HIT_DARK_MODE,
        HIT_BATT_SAVER,
        HIT_POWER_MODE,
        HIT_NIGHT_LIGHT,
        HIT_BRIGHT_SLIDER,
        HIT_BRIGHT_TOGGLE,
        HIT_BRIGHT_LINK,
        HIT_MON_SLIDER,
        HIT_VOL_MUTE,
        HIT_VOL_SLIDER,
        HIT_AUDIO_DEVICES,
        HIT_SETTINGS,
        // Wi-Fi sub-page hits
        HIT_WIFI_BACK,
        HIT_WIFI_REFRESH,
        HIT_WIFI_SWITCH,
        HIT_WIFI_NET,
        HIT_WIFI_CONNECT,
        HIT_WIFI_DISCONNECT,
        HIT_WIFI_FORGET,
        HIT_WIFI_CANCEL,
        HIT_WIFI_PASSBOX,
        HIT_WIFI_PASSEYE,
        HIT_WIFI_AUTOCHK,
        HIT_WIFI_PRIVACY,
        HIT_WIFI_OPEN_SETTINGS,
        HIT_WIFI_MORE_SETTINGS,
        // Audio sub-page hits
        HIT_AUDIO_BACK,
        HIT_AUDIO_DEV,
        HIT_AUDIO_APP_MUTE,
        HIT_AUDIO_APP_SLIDER,
        HIT_AUDIO_MORE_SETTINGS
    };
    enum Drag { DRAG_NONE = 0, DRAG_BRIGHT, DRAG_VOL, DRAG_APP_VOL };

    HWND hwnd = nullptr;
    dockglass::Backdrop backdrop;
    dcomp::Surface surf;
    ID2D1DeviceContext* rt = nullptr;
    ID2D1SolidColorBrush* brush = nullptr;
    IDWriteFactory* fdw = nullptr;
    IDWriteTextFormat *fmtTile = nullptr, *fmtTileSmall = nullptr, *fmtSub = nullptr, *fmtLabel = nullptr;
    IDWriteTextFormat *fmtBatt = nullptr, *fmtIcon = nullptr, *fmtIconLg = nullptr, *fmtChev = nullptr;
    std::unordered_map<std::wstring, ID2D1Bitmap*> appIconCache;

    sistema::Sistema sys;
    monitors::Manager monMgr;
    wifi::Wifi wl;
    mixer::Mixer audioMixer;

    float dpi = 1.0f;
    int winX = 0, winY = 0;
    int W = 360, H = 322;
    int lastAnchorX = 0, lastAnchorY = 0;
    RECT lastWorkArea{};
    bool dark = true;
    D2D1_COLOR_F accent = D2D1::ColorF(0.298f, 0.761f, 1.0f, 1.0f);
    enum AnimState { ANIM_NONE = 0, ANIM_OPENING = 1, ANIM_CLOSING = 2 };
    AnimState animState = ANIM_NONE;
    double animStartT = 0.0, animStartProgress = 0.0, animProgress = 0.0;
    bool slideFromTop = true;
    int clipTop = 0, clipBot = 0, currentOffY = 0;

    HWND insertAfterHwnd() const {
        if (topPanelLayer) {
            HWND behind = nullptr;
            int panelBot = 0;
            if (topPanelLayer(behind, panelBot) && behind && behind != hwnd && IsWindow(behind)) {
                return behind;
            }
        }
        return HWND_TOPMOST;
    }

    static double qpcNowSec() {
        LARGE_INTEGER freq{}, now{};
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&now);
        return freq.QuadPart > 0 ? (double)now.QuadPart / (double)freq.QuadPart : 0.0;
    }

    void finishCloseCleanup() {
        page = PAGE_MAIN;
        selectedSsid.clear();
        wipePassword();
        animState = ANIM_NONE;
        animProgress = 0.0;
        currentOffY = 0;
        surf.setOffset(0.0f, 0.0f);
        if (hwnd) ShowWindow(hwnd, SW_HIDE);
        backdrop.hide();
        if (onHidden) onHidden();
    }

    void applyAnimFrame(bool firstShow) {
        if (!hwnd) return;
        const int startY = slideFromTop ? (clipTop - H) : clipBot;
        int curY = (int)std::lround(startY + (winY - startY) * animProgress);
        int visTop = std::max(clipTop, curY);
        int visBot = std::min(clipBot, curY + H);
        int visH = visBot - visTop;
        if (visH < 2) {
            if (firstShow) {
                visH = std::min(H, std::max(16, (int)std::lround(24.0f * dpi)));
                visTop = slideFromTop ? clipTop : (clipBot - visH);
                curY = slideFromTop ? (visTop - H + visH) : visTop;
            } else {
                ShowWindow(hwnd, SW_HIDE);
                backdrop.hide();
                return;
            }
        }
        currentOffY = curY - visTop;
        surf.setOffset(0.0f, (float)currentOffY);
        SetWindowPos(hwnd, insertAfterHwnd(), winX, visTop, W, visH,
                     SWP_NOACTIVATE | SWP_NOREDRAW | (firstShow ? SWP_SHOWWINDOW : 0));
        backdrop.placeBehindClipped(hwnd, winX, curY, W, H, clipTop, clipBot, dpi);
    }

    bool open = false;
    bool inMenu = false;
    Page page = PAGE_MAIN;

    // Live Wi-Fi panel state
    std::vector<wifi::Rete> wlNetworks;
    int wlState = wifi::S_AVVIO, wlOutcome = wifi::E_NIENTE;
    std::string wlOutcomeSsid;
    bool wlScanning = false;
    std::string selectedSsid;
    std::wstring wifiPassword;
    bool wifiShowPass = false;
    bool wifiAutoConnect = true;
    float wifiScrollY = 0.0f, wifiMaxScroll = 0.0f;
    int caretTick = 0;
    int hoverNetIdx = -1, pressedNetIdx = -1;
    struct WifiCardRect { D2D1_RECT_F card{}, btn1{}, btn2{}, passBox{}, passEye{}, autoChk{}; };
    std::vector<WifiCardRect> wifiCards;
    D2D1_RECT_F rWifiToggle{}, rWifiArrow{};
    D2D1_RECT_F rWifiBack{}, rWifiTitle{}, rWifiRefresh{}, rWifiSwitch{}, rWifiListClip{}, rWifiActionBtn{}, rWifiMoreSettings{};
    float wifiDiv1Y = 0, wifiDiv2Y = 0;

    // Live Audio Output & App Volume Mixer state
    std::vector<sistema::Sistema::Uscita> audioDevs;
    struct AppRowRef { size_t uIdx; int aIdx; std::wstring name, exe; bool isSystem; int volPct; bool muted; };
    std::vector<AppRowRef> audioApps;
    std::vector<D2D1_RECT_F> audioDevRects;
    struct AppRowRect { D2D1_RECT_F row{}, muteBtn{}, track{}, hit{}; };
    std::vector<AppRowRect> audioAppRects;
    D2D1_RECT_F rAudioBack{}, rAudioTitle{}, rAudioListClip{}, rAudioMoreSettings{};
    float audioDiv1Y = 0, audioDiv2Y = 0, audioScrollY = 0.0f, audioMaxScroll = 0.0f;
    float audioSec1Y = 0, audioSec2Y = 0, audioSubDivY = 0;
    int draggingAppIdx = -1, hoverAudioIdx = -1, pressedAudioIdx = -1;
    ULONGLONG lastAudioRefreshMs = 0;
    D2D1_RECT_F rWifiLabel{}, rBtLabel{}, rSaverLabel{}, rPowerLabel{};

    void wipePassword() {
        if (!wifiPassword.empty()) {
            SecureZeroMemory(wifiPassword.data(), wifiPassword.size() * sizeof(wchar_t));
            wifiPassword.clear();
        }
        wifiShowPass = false;
    }

    // Live hardware state
    bool wifiOn = false;
    bool btOn = false;
    bool darkModeSys = true;
    bool nightLightOn = false;
    bool battSaverOn = false;
    PowerMode powerMode = PM_BALANCED;
    int brightness = 70;
    bool brightExpanded = false;
    bool brightLinked = false;
    bool prefsLoaded = false;
    std::vector<monitors::Display> displays;
    int activeDisplayIdx = 0;
    int draggingMonIdx = -1;
    int hoverMonIdx = -1;
    int pressedMonIdx = -1;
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
    ULONGLONG lastUserDarkMs = 0;
    ULONGLONG lastUserNightMs = 0;
    ULONGLONG lastUserPowerMs = 0;

    // Layout rects
    D2D1_RECT_F rWifi{}, rBt{}, rDark{}, rSaver{}, rPower{}, rNight{};
    D2D1_RECT_F rDarkLabel{}, rNightLabel{};
    D2D1_RECT_F rBrightIcon{}, rBrightTrack{}, rBrightHit{}, rBrightToggle{}, rBrightLink{}, rBrightHdr{};
    std::vector<D2D1_RECT_F> monLabelRects, monPctRects, monTracks, monHits;
    D2D1_RECT_F rVolMute{}, rVolTrack{}, rVolHit{}, rAudioBtn{};
    D2D1_RECT_F rFooter{}, rSettingsBtn{};
    float div1Y = 0, div2Y = 0;

    Hit hoverHit = HIT_NONE;
    Hit pressedHit = HIT_NONE;
    Drag dragging = DRAG_NONE;

    void loadPrefs() {
        if (prefsLoaded) return;
        prefsLoaded = true;
        DWORD v = 0, sz = sizeof(v);
        if (RegGetValueW(HKEY_CURRENT_USER, L"SOFTWARE\\NextValleyDock", L"ActionCenterBrightExpanded", RRF_RT_REG_DWORD, nullptr, &v, &sz) == ERROR_SUCCESS)
            brightExpanded = (v != 0);
        sz = sizeof(v);
        if (RegGetValueW(HKEY_CURRENT_USER, L"SOFTWARE\\NextValleyDock", L"ActionCenterBrightLinked", RRF_RT_REG_DWORD, nullptr, &v, &sz) == ERROR_SUCCESS)
            brightLinked = (v != 0);
    }

    static void savePref(const wchar_t* name, bool val) {
        DWORD v = val ? 1 : 0;
        RegSetKeyValueW(HKEY_CURRENT_USER, L"SOFTWARE\\NextValleyDock", name, REG_DWORD, &v, sizeof(v));
    }

    void updateActiveDisplay(HMONITOR targetMon) {
        activeDisplayIdx = 0;
        if (displays.empty()) return;
        for (size_t i = 0; i < displays.size(); ++i) {
            if (displays[i].hmon == targetMon) {
                activeDisplayIdx = (int)i;
                brightness = displays[i].brightness;
                return;
            }
        }
        brightness = displays[0].brightness;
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
        for (auto& kv : appIconCache) {
            if (kv.second) kv.second->Release();
        }
        appIconCache.clear();
        for (IUnknown* o : std::initializer_list<IUnknown*>{fmtTile, fmtTileSmall, fmtSub, fmtLabel, fmtBatt, fmtIcon, fmtIconLg, fmtChev})
            if (o) o->Release();
        surf.release();
        brush = nullptr; rt = nullptr;
        fmtTile = fmtTileSmall = fmtSub = fmtLabel = fmtBatt = fmtIcon = fmtIconLg = fmtChev = nullptr;
    }

    ID2D1Bitmap* getAppIcon(const std::wstring& exe) {
        if (exe.empty() || !rt) return nullptr;
        auto it = appIconCache.find(exe);
        if (it != appIconCache.end()) return it->second;

        ID2D1Bitmap* bmp = nullptr;
        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(exe.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_SMALLICON) && sfi.hIcon) {
            IWICImagingFactory* wic = nullptr;
            if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) && wic) {
                IWICBitmap* wbmp = nullptr;
                if (SUCCEEDED(wic->CreateBitmapFromHICON(sfi.hIcon, &wbmp)) && wbmp) {
                    IWICFormatConverter* conv = nullptr;
                    if (SUCCEEDED(wic->CreateFormatConverter(&conv)) && conv) {
                        if (SUCCEEDED(conv->Initialize(wbmp, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
                            rt->CreateBitmapFromWicBitmap(conv, nullptr, &bmp);
                        }
                        conv->Release();
                    }
                    wbmp->Release();
                }
                wic->Release();
            }
            DestroyIcon(sfi.hIcon);
        }
        appIconCache[exe] = bmp;
        return bmp;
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

        const wchar_t* uiTextFont = pickFont({L"Segoe UI Variable Text", L"Segoe UI"}, L"Segoe UI");
        const wchar_t* uiSmallFont = pickFont({L"Segoe UI Variable Small", L"Segoe UI Variable Text", L"Segoe UI"}, L"Segoe UI");
        const wchar_t* iconFont = pickFont({L"Segoe Fluent Icons", L"Segoe MDL2 Assets"}, L"Segoe MDL2 Assets");

        fdw->CreateTextFormat(uiTextFont, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 14.0f * dpi, L"en-us", &fmtTile);
        fdw->CreateTextFormat(uiTextFont, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.0f * dpi, L"en-us", &fmtTileSmall);
        fdw->CreateTextFormat(uiSmallFont, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.0f * dpi, L"en-us", &fmtSub);
        fdw->CreateTextFormat(uiSmallFont, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.0f * dpi, L"en-us", &fmtLabel);
        fdw->CreateTextFormat(uiTextFont, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.0f * dpi, L"en-us", &fmtBatt);
        fdw->CreateTextFormat(iconFont, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 16.0f * dpi, L"en-us", &fmtIcon);
        fdw->CreateTextFormat(iconFont, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 16.0f * dpi, L"en-us", &fmtIconLg);
        fdw->CreateTextFormat(iconFont, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.0f * dpi, L"en-us", &fmtChev);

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
        setupLeft(fmtLabel);
        if (fmtLabel) fmtLabel->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        setupCenter(fmtIcon); setupCenter(fmtIconLg); setupCenter(fmtChev);
    }

    void syncFastStates() {
        const ULONGLONG now = GetTickCount64();

        if (dragging != DRAG_VOL && now - lastUserVolMs > 400) {
            auto a = readAudioState();
            if (a.ok) { volume = a.volume; muted = a.muted; }
        }
        if (dragging != DRAG_BRIGHT && now - lastUserBrightMs > 700) {
            if (!displays.empty() && activeDisplayIdx >= 0 && activeDisplayIdx < (int)displays.size()) {
                brightness = displays[activeDisplayIdx].brightness;
            }
        }
        if (now - lastUserWifiMs > 1200) {
            const int w = sys.wifi.load();
            if (w >= 0) wifiOn = (w == 1);
        }
        if (now - lastUserBtMs > 1200) {
            const int b = sys.bluetooth.load();
            if (b >= 0) btOn = (b == 1);
        }
        if (now - lastUserDarkMs > 1200) {
            darkModeSys = sistema::Sistema::temaScuro();
        }
        if (now - lastUserNightMs > 1200) {
            nightLightOn = readNightLight();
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
        if (now - lastUserPowerMs > 1000) {
            powerMode = readPowerMode();
        }
    }

    static wchar_t wifiSignalGlyph(int sig) {
        if (sig > 75) return L'\uE701';
        if (sig > 50) return L'\uE874';
        if (sig > 25) return L'\uE873';
        return L'\uE872';
    }

    const wifi::Rete* connectedWifi() const {
        for (const auto& n : wlNetworks) {
            if (n.connessa) return &n;
        }
        return nullptr;
    }

    bool isPasswordBoxVisible() const {
        if (page != PAGE_WIFI || !wifiOn || selectedSsid.empty()) return false;
        for (const auto& n : wlNetworks) {
            if (n.ssid == selectedSsid) {
                return n.protetta && !n.profilo && !n.enterprise && !n.connessa;
            }
        }
        return false;
    }

    void layoutWifiCards() {
        const float d = dpi;
        const float pad = 12.0f * d;
        const float cardW = (float)W - pad * 2 - (wifiMaxScroll > 0.5f ? 8.0f * d : 0.0f);
        wifiCards.assign(wlNetworks.size(), WifiCardRect{});

        float cy = rWifiListClip.top - wifiScrollY + 4.0f * d;
        for (size_t i = 0; i < wlNetworks.size(); ++i) {
            const auto& n = wlNetworks[i];
            const bool sel = (n.ssid == selectedSsid);
            const bool needPass = sel && n.protetta && !n.profilo && !n.enterprise && !n.connessa;
            float h = 48.0f * d;
            if (sel) {
                if (needPass) h += 108.0f * d;
                else h += 42.0f * d;
            }

            WifiCardRect cr;
            cr.card = {pad, cy, pad + cardW, cy + h};
            if (sel) {
                const float inL = cr.card.left + 12.0f * d;
                const float inR = cr.card.right - 12.0f * d;
                float ay = cy + 48.0f * d;
                if (needPass) {
                    const float boxH = 30.0f * d;
                    cr.passBox = {inL, ay, inR, ay + boxH};
                    cr.passEye = {inR - 30.0f * d, ay, inR, ay + boxH};
                    ay += boxH + 6.0f * d;
                    cr.autoChk = {inL, ay, inR, ay + 24.0f * d};
                    ay += 24.0f * d + 8.0f * d;
                    const float btnW = (inR - inL - 8.0f * d) * 0.5f;
                    cr.btn1 = {inL, ay, inL + btnW, ay + 30.0f * d};
                    cr.btn2 = {inL + btnW + 8.0f * d, ay, inR, ay + 30.0f * d};
                } else if (n.connessa || !n.profilo) {
                    // Disconnect / Connect (open) / Open Settings
                    cr.btn1 = {inR - 136.0f * d, ay + 2.0f * d, inR, ay + 32.0f * d};
                } else {
                    // Saved disconnected: Forget + Connect
                    const float btnW = 104.0f * d;
                    cr.btn2 = {inR - btnW * 2 - 8.0f * d, ay + 2.0f * d, inR - btnW - 8.0f * d, ay + 32.0f * d};
                    cr.btn1 = {inR - btnW, ay + 2.0f * d, inR, ay + 32.0f * d};
                }
            }
            wifiCards[i] = cr;
            cy += h + 4.0f * d;
        }
    }

    void refreshAudioPageData() {
        audioDevs = sistema::Sistema::uscite();
        audioMixer.leggi();
        audioApps.clear();
        for (size_t ui = 0; ui < audioMixer.uscite.size(); ++ui) {
            const auto& u = audioMixer.uscite[ui];
            for (int ai = 0; ai < (int)u.app.size(); ++ai) {
                const auto& a = u.app[ai];
                if (!u.predefinita && a.sistema) continue;
                AppRowRef r;
                r.uIdx = ui;
                r.aIdx = ai;
                r.name = a.nome;
                r.exe = a.exe;
                r.isSystem = a.sistema;
                r.volPct = std::clamp((int)std::lround(a.volume * 100.0f), 0, 100);
                r.muted = a.muto;
                audioApps.push_back(std::move(r));
            }
        }
        lastAudioRefreshMs = GetTickCount64();
    }

    void layoutAudioItems() {
        const float d = dpi;
        const float pad = 12.0f * d;
        const float rowW = (float)W - pad * 2 - (audioMaxScroll > 0.5f ? 8.0f * d : 0.0f);
        float y = rAudioListClip.top - audioScrollY + 6.0f * d;

        audioSec1Y = y;
        y += 24.0f * d;

        audioDevRects.resize(audioDevs.size());
        for (size_t i = 0; i < audioDevs.size(); ++i) {
            audioDevRects[i] = {pad, y, pad + rowW, y + 38.0f * d};
            y += 40.0f * d;
        }

        y += 6.0f * d;
        audioSubDivY = std::round(y) + 0.5f;
        y += 8.0f * d;

        audioSec2Y = y;
        y += 24.0f * d;

        audioAppRects.resize(audioApps.size());
        for (size_t j = 0; j < audioApps.size(); ++j) {
            AppRowRect ar;
            ar.row = {pad, y, pad + rowW, y + 54.0f * d};
            const float slY = y + 26.0f * d;
            const float slH = 26.0f * d;
            ar.muteBtn = {pad + 8.0f * d, slY + (slH - 26.0f * d) * 0.5f, pad + 34.0f * d, slY + (slH + 26.0f * d) * 0.5f};
            const float trL = pad + 44.0f * d;
            const float trR = pad + rowW - 14.0f * d;
            const float cy = slY + slH * 0.5f;
            ar.track = {trL, cy - 2.0f * d, trR, cy + 2.0f * d};
            ar.hit = {trL - 8.0f * d, slY, trR + 8.0f * d, slY + slH};
            audioAppRects[j] = ar;
            y += 58.0f * d;
        }
    }

    void layoutAndPosition(int anchorX, int anchorY, const RECT& wa) {
        const float d = dpi;
        const float pad = 20.0f * d;
        const float colGap = 12.0f * d;
        const float tileH = 48.0f * d;
        const float labelH = 20.0f * d;
        const float sliderRowH = 40.0f * d;
        const float footerH = 48.0f * d;

        W = (int)std::lround(360.0f * d);
        const float innerW = W - pad * 2;
        const float tileW = (innerW - colGap * 2) / 3.0f;

        if (page == PAGE_AUDIO) {
            const float hdrH = 44.0f * d;
            rAudioBack = {8.0f * d, 6.0f * d, 40.0f * d, 38.0f * d};
            rAudioTitle = {46.0f * d, 0.0f, (float)W - pad, hdrH};
            audioDiv1Y = std::round(hdrH) + 0.5f;

            float contentH = 6.0f * d + 24.0f * d + (float)audioDevs.size() * 40.0f * d + 14.0f * d + 24.0f * d;
            if (audioApps.empty()) contentH += 44.0f * d;
            else contentH += (float)audioApps.size() * 58.0f * d;
            contentH += 6.0f * d;

            const float footerBarH = 40.0f * d;
            const int margin = (int)std::lround(12.0f * d);
            const float maxListH = std::max(140.0f * d, std::min(340.0f * d, (float)(wa.bottom - wa.top - margin * 2) - hdrH - footerBarH - 4.0f * d));
            const float listH = std::clamp(contentH, 120.0f * d, maxListH);

            rAudioListClip = {0.0f, hdrH + 1.0f, (float)W, hdrH + 1.0f + listH};
            audioMaxScroll = std::max(0.0f, contentH - listH);
            audioScrollY = std::clamp(audioScrollY, 0.0f, audioMaxScroll);

            audioDiv2Y = std::round(rAudioListClip.bottom + 1.0f) + 0.5f;
            rAudioMoreSettings = {pad, audioDiv2Y + 4.0f * d, W - pad, audioDiv2Y + footerBarH - 4.0f * d};
            H = (int)std::ceil(audioDiv2Y + footerBarH);

            layoutAudioItems();

            int x = anchorX - W / 2;
            x = std::clamp(x, (int)wa.left + margin, std::max((int)wa.left + margin, (int)wa.right - W - margin));
            int wy = anchorY;
            if (wy + H > wa.bottom - margin) {
                wy = std::max((int)wa.top + margin, (int)wa.bottom - H - margin);
            }
            winX = x;
            winY = wy;
            if (animState == ANIM_NONE) SetWindowPos(hwnd, insertAfterHwnd(), x, wy, W, H, SWP_NOACTIVATE);
            surf.resize(W, H);
            return;
        }

        if (page == PAGE_WIFI) {
            const float hdrH = 44.0f * d;
            rWifiBack = {8.0f * d, 6.0f * d, 40.0f * d, 38.0f * d};
            rWifiSwitch = {W - pad - 40.0f * d, (hdrH - 20.0f * d) * 0.5f, W - pad, (hdrH + 20.0f * d) * 0.5f};
            rWifiRefresh = {rWifiSwitch.left - 36.0f * d, 7.0f * d, rWifiSwitch.left - 6.0f * d, 37.0f * d};
            rWifiTitle = {46.0f * d, 0.0f, rWifiRefresh.left - 6.0f * d, hdrH};
            wifiDiv1Y = std::round(hdrH) + 0.5f;

            // Compute total content height for Wi-Fi networks
            float contentH = 0.0f;
            if (!wifiOn || wlState == wifi::S_PERMESSO || wlState == wifi::S_NESSUNA || wlNetworks.empty()) {
                contentH = (wlState == wifi::S_PERMESSO && wifiOn) ? 156.0f * d : 112.0f * d;
            } else {
                contentH = 8.0f * d;
                for (const auto& n : wlNetworks) {
                    const bool sel = (n.ssid == selectedSsid);
                    const bool needPass = sel && n.protetta && !n.profilo && !n.enterprise && !n.connessa;
                    float h = 48.0f * d;
                    if (sel) h += needPass ? 108.0f * d : 42.0f * d;
                    contentH += h + 4.0f * d;
                }
            }

            const float footerBarH = 40.0f * d;
            const int margin = (int)std::lround(12.0f * d);
            const float maxListH = std::max(140.0f * d, std::min(340.0f * d, (float)(wa.bottom - wa.top - margin * 2) - hdrH - footerBarH - 4.0f * d));
            const float listH = std::clamp(contentH, 112.0f * d, maxListH);

            rWifiListClip = {0.0f, hdrH + 1.0f, (float)W, hdrH + 1.0f + listH};
            wifiMaxScroll = std::max(0.0f, contentH - listH);
            wifiScrollY = std::clamp(wifiScrollY, 0.0f, wifiMaxScroll);

            rWifiActionBtn = {(W - 210.0f * d) * 0.5f, rWifiListClip.top + 96.0f * d, (W + 210.0f * d) * 0.5f, rWifiListClip.top + 128.0f * d};

            wifiDiv2Y = std::round(rWifiListClip.bottom + 1.0f) + 0.5f;
            rWifiMoreSettings = {pad, wifiDiv2Y + 4.0f * d, W - pad, wifiDiv2Y + footerBarH - 4.0f * d};
            H = (int)std::ceil(wifiDiv2Y + footerBarH);

            layoutWifiCards();

            int x = anchorX - W / 2;
            x = std::clamp(x, (int)wa.left + margin, std::max((int)wa.left + margin, (int)wa.right - W - margin));
            int wy = anchorY;
            if (wy + H > wa.bottom - margin) {
                wy = std::max((int)wa.top + margin, (int)wa.bottom - H - margin);
            }
            winX = x;
            winY = wy;
            if (animState == ANIM_NONE) SetWindowPos(hwnd, insertAfterHwnd(), x, wy, W, H, SWP_NOACTIVATE);
            surf.resize(W, H);
            return;
        }

        float y = pad;
        const float c0 = pad;
        const float c1 = pad + tileW + colGap;
        const float c2 = pad + (tileW + colGap) * 2.0f;

        rWifi       = {c0, y, c0 + tileW, y + tileH};
        rWifiToggle = {rWifi.left, rWifi.top, (rWifi.left + rWifi.right) * 0.5f, rWifi.bottom};
        rWifiArrow  = {rWifiToggle.right, rWifi.top, rWifi.right, rWifi.bottom};
        rWifiLabel  = {rWifi.left - 2.0f * d, rWifi.bottom + 4.0f * d, rWifi.right + 2.0f * d, rWifi.bottom + 4.0f * d + labelH};

        rBt         = {c1, y, c1 + tileW, y + tileH};
        rBtLabel    = {rBt.left - 2.0f * d, rBt.bottom + 4.0f * d, rBt.right + 2.0f * d, rBt.bottom + 4.0f * d + labelH};

        rDark       = {c2, y, c2 + tileW, y + tileH};
        rDarkLabel  = {rDark.left - 2.0f * d, rDark.bottom + 4.0f * d, rDark.right + 2.0f * d, rDark.bottom + 4.0f * d + labelH};
        y += tileH + 4.0f * d + labelH + 12.0f * d;

        rSaver      = {c0, y, c0 + tileW, y + tileH};
        rSaverLabel = {rSaver.left - 2.0f * d, rSaver.bottom + 4.0f * d, rSaver.right + 2.0f * d, rSaver.bottom + 4.0f * d + labelH};

        rPower      = {c1, y, c1 + tileW, y + tileH};
        rPowerLabel = {rPower.left - 2.0f * d, rPower.bottom + 4.0f * d, rPower.right + 2.0f * d, rPower.bottom + 4.0f * d + labelH};

        rNight      = {c2, y, c2 + tileW, y + tileH};
        rNightLabel = {rNight.left - 2.0f * d, rNight.bottom + 4.0f * d, rNight.right + 2.0f * d, rNight.bottom + 4.0f * d + labelH};
        y += tileH + 4.0f * d + labelH + 14.0f * d;

        div1Y = std::round(y) + 0.5f;
        y += 12.0f * d;

        // Brightness section
        const float trackL = pad + 38.0f * d;
        const float audioBtnW = 44.0f * d;
        const float rightBtnSize = 30.0f * d;
        const float symSliderR = W - pad - audioBtnW - 10.0f * d;
        const bool multiMon = displays.size() >= 2;

        monLabelRects.clear();
        monPctRects.clear();
        monTracks.clear();
        monHits.clear();
        rBrightToggle = {};
        rBrightLink = {};
        rBrightHdr = {};

        if (multiMon && brightExpanded) {
            const float hdrH = 28.0f * d;
            rBrightIcon = {pad, y, pad + 32.0f * d, y + hdrH};
            rBrightToggle = {W - pad - rightBtnSize, y + (hdrH - rightBtnSize) * 0.5f, W - pad, y + (hdrH + rightBtnSize) * 0.5f};
            const float linkW = 78.0f * d;
            const float linkH = 24.0f * d;
            rBrightLink = {rBrightToggle.left - 6.0f * d - linkW, y + (hdrH - linkH) * 0.5f, rBrightToggle.left - 6.0f * d, y + (hdrH + linkH) * 0.5f};
            rBrightHdr = {pad + 36.0f * d, y, rBrightLink.left - 6.0f * d, y + hdrH};
            y += hdrH + 4.0f * d;

            rBrightTrack = {};
            rBrightHit = {};

            for (size_t i = 0; i < displays.size(); ++i) {
                const float lblH = 20.0f * d;
                const float slH = 24.0f * d;
                monLabelRects.push_back({pad + 2.0f * d, y, W - pad - 44.0f * d, y + lblH});
                monPctRects.push_back({W - pad - 42.0f * d, y, W - pad, y + lblH});
                y += lblH;

                const float mCy = y + slH * 0.5f;
                const float mTrL = pad + 10.0f * d;
                const float mTrR = W - pad - 8.0f * d;
                monTracks.push_back({mTrL, mCy - 2.0f * d, mTrR, mCy + 2.0f * d});
                monHits.push_back({mTrL - 8.0f * d, y, mTrR + 8.0f * d, y + slH});
                y += slH + 4.0f * d;
            }
            y += 4.0f * d;
        } else {
            rBrightIcon = {pad, y, pad + 32.0f * d, y + sliderRowH};
            float brightR = W - pad - 4.0f * d;
            if (multiMon) {
                rBrightToggle = {W - pad - rightBtnSize, y + (sliderRowH - rightBtnSize) * 0.5f, W - pad, y + (sliderRowH + rightBtnSize) * 0.5f};
                brightR = symSliderR;
            }
            const float bCy = y + sliderRowH * 0.5f;
            rBrightTrack = {trackL, bCy - 2.0f * d, brightR, bCy + 2.0f * d};
            rBrightHit   = {trackL - 8.0f * d, y, brightR + 8.0f * d, y + sliderRowH};
            y += sliderRowH + 8.0f * d;
        }

        // Volume row
        rVolMute = {pad, y + (sliderRowH - 32.0f * d) * 0.5f, pad + 32.0f * d, y + (sliderRowH + 32.0f * d) * 0.5f};
        rAudioBtn = {W - pad - audioBtnW, y + (sliderRowH - 32.0f * d) * 0.5f, W - pad, y + (sliderRowH + 32.0f * d) * 0.5f};
        const float volR = symSliderR;
        const float vCy = y + sliderRowH * 0.5f;
        rVolTrack = {trackL, vCy - 2.0f * d, volR, vCy + 2.0f * d};
        rVolHit   = {trackL - 8.0f * d, y, volR + 8.0f * d, y + sliderRowH};
        y += sliderRowH + 12.0f * d;

        div2Y = std::round(y) + 0.5f;

        // Footer row (48px Windows 11 standard)
        rFooter = {pad, div2Y, W - pad, div2Y + footerH};
        rSettingsBtn = {W - pad - 34.0f * d, div2Y + (footerH - 34.0f * d) * 0.5f, W - pad, div2Y + (footerH + 34.0f * d) * 0.5f};
        y = div2Y + footerH;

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
        if (animState == ANIM_NONE) SetWindowPos(hwnd, insertAfterHwnd(), x, wy, W, H, SWP_NOACTIVATE);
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
        brush->SetColor(dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.42f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.34f));
        rt->FillRoundedRectangle({track, trRad, trRad}, brush);

        // Filled accent portion
        if (thumbX > track.left + 0.5f) {
            brush->SetColor(accent);
            rt->FillRoundedRectangle({{track.left, track.top, thumbX, track.bottom}, trRad, trRad}, brush);
        }

        // WinUI 3 Fluent 2 circular thumb: flat #454545 shell + crisp accent inner dot
        const float outerR = 10.0f * d;
        const bool hov = (hoverHit == hitId);
        const float innerR = isDragging ? 4.5f * d : (hov ? 7.0f * d : 6.0f * d);

        // Outer thumb shell
        brush->SetColor(dark ? D2D1::ColorF(0x45 / 255.0f, 0x45 / 255.0f, 0x45 / 255.0f, 1.0f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f));
        rt->FillEllipse({{thumbX, cy}, outerR, outerR}, brush);

        // Crisp 1px thumb border
        brush->SetColor(dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.09f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.12f));
        rt->DrawEllipse({{thumbX, cy}, outerR, outerR}, brush, 1.0f);

        // Inner accent dot
        brush->SetColor(accent);
        rt->FillEllipse({{thumbX, cy}, innerR, innerR}, brush);
    }

    void drawBattery(float left, float cy) {
        const float d = dpi;
        D2D1_COLOR_F primaryInk = dark ? D2D1::ColorF(1, 1, 1, 0.94f) : D2D1::ColorF(0, 0, 0, 0.90f);
        if (!battCharging && battPct <= 20) primaryInk = D2D1::ColorF(1.0f, 0.42f, 0.42f, 1.0f);

        const int step = std::clamp((battPct + 5) / 10, 0, 10);
        const wchar_t battGlyph = battCharging ? (wchar_t)(0xEBAB + step)
                                : (battSaverOn ? (wchar_t)(0xEBB6 + step)
                                               : (wchar_t)(0xEBA0 + step));
        brush->SetColor(primaryInk);
        if (fmtIcon) {
            const wchar_t bg[2] = {battGlyph, 0};
            rt->DrawText(bg, 1, fmtIcon, {left, cy - 10.0f * d, left + 20.0f * d, cy + 10.0f * d}, brush);
        }

        const std::wstring pct = std::to_wstring(battPct) + L"%";
        brush->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.94f) : D2D1::ColorF(0, 0, 0, 0.90f));
        if (fmtBatt) {
            rt->DrawText(pct.c_str(), (UINT32)pct.size(), fmtBatt, {left + 26.0f * d, cy - 10.0f * d, left + 84.0f * d, cy + 10.0f * d}, brush);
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

    void drawFooterTint(float topY) {
        const float rad = dockglass::cornerRadius(dpi);
        const D2D1_COLOR_F col = dark ? D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.22f)
                                      : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.035f);
        rt->PushAxisAlignedClip({0.5f, topY, (float)W - 0.5f, (float)H - 0.5f}, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        brush->SetColor(col);
        if (rad > 0.5f) {
            rt->FillRoundedRectangle({{0.5f, topY - rad, (float)W - 0.5f, (float)H - 0.5f}, rad, rad}, brush);
        } else {
            rt->FillRectangle({0.5f, topY, (float)W - 0.5f, (float)H - 0.5f}, brush);
        }
        rt->PopAxisAlignedClip();
    }

    void drawWin11Tile(const D2D1_RECT_F& r, const D2D1_RECT_F& rLabel, Hit id, bool active,
                       wchar_t glyph, const wchar_t* label, bool hasChevron = false) {
        const float d = dpi;
        const float rad = 4.0f * d;
        const bool hov = (hoverHit == id);
        const bool prs = (pressedHit == id);

        D2D1_COLOR_F bg, stroke, fg;
        if (active) {
            float k = prs ? 0.84f : (hov ? 0.92f : 1.0f);
            bg = D2D1::ColorF(accent.r * k, accent.g * k, accent.b * k, 1.0f);
            stroke = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.08f);
            fg = onAccentInk(accent);
        } else {
            if (dark) {
                bg = D2D1::ColorF(1.0f, 1.0f, 1.0f, prs ? 0.040f : (hov ? 0.095f : 0.062f));
                stroke = D2D1::ColorF(1.0f, 1.0f, 1.0f, hov ? 0.12f : 0.075f);
                fg = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.95f);
            } else {
                bg = D2D1::ColorF(1.0f, 1.0f, 1.0f, prs ? 0.45f : (hov ? 0.82f : 0.66f));
                stroke = D2D1::ColorF(0.0f, 0.0f, 0.0f, hov ? 0.10f : 0.07f);
                fg = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.90f);
            }
        }

        brush->SetColor(bg);
        rt->FillRoundedRectangle({r, rad, rad}, brush);
        brush->SetColor(stroke);
        rt->DrawRoundedRectangle({{r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f}, rad, rad}, brush, 1.0f);

        brush->SetColor(fg);
        const wchar_t gs[2] = {glyph, 0};
        if (hasChevron) {
            const float cx = (r.left + r.right) * 0.5f;
            if (fmtIcon) rt->DrawText(gs, 1, fmtIcon, {cx - 22.0f * d, r.top, cx, r.bottom}, brush);
            if (fmtChev) {
                const wchar_t ch[2] = {L'\uE76C', 0};
                rt->DrawText(ch, 1, fmtChev, {cx + 2.0f * d, r.top, cx + 20.0f * d, r.bottom}, brush);
            }
        } else {
            if (fmtIcon) rt->DrawText(gs, 1, fmtIcon, r, brush);
        }

        brush->SetColor(dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.92f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.88f));
        if (fmtLabel && label) {
            rt->DrawText(label, (UINT32)wcslen(label), fmtLabel, rLabel, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    }

    void drawSplitWifiTile() {
        const float d = dpi;
        const float rad = 4.0f * d;
        const bool hovL = (hoverHit == HIT_WIFI);
        const bool prsL = (pressedHit == HIT_WIFI);
        const bool hovR = (hoverHit == HIT_WIFI_ARROW);
        const bool prsR = (pressedHit == HIT_WIFI_ARROW);

        D2D1_COLOR_F bg, stroke, fg, divCol;
        if (wifiOn) {
            bg = accent;
            stroke = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.08f);
            fg = onAccentInk(accent);
            divCol = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.16f);
        } else {
            if (dark) {
                bg = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.062f);
                stroke = D2D1::ColorF(1.0f, 1.0f, 1.0f, (hovL || hovR) ? 0.12f : 0.075f);
                fg = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.95f);
                divCol = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f);
            } else {
                bg = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.66f);
                stroke = D2D1::ColorF(0.0f, 0.0f, 0.0f, (hovL || hovR) ? 0.10f : 0.07f);
                fg = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.90f);
                divCol = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.10f);
            }
        }

        brush->SetColor(bg);
        rt->FillRoundedRectangle({rWifi, rad, rad}, brush);

        if (hovL || prsL || hovR || prsR) {
            rt->PushAxisAlignedClip(rWifi, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            auto overlayColor = [&](bool prs) {
                if (wifiOn) return D2D1::ColorF(0.0f, 0.0f, 0.0f, prs ? 0.16f : 0.08f);
                return dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, prs ? 0.02f : 0.045f)
                            : D2D1::ColorF(1.0f, 1.0f, 1.0f, prs ? 0.25f : 0.45f);
            };
            if (hovL || prsL) {
                brush->SetColor(overlayColor(prsL));
                rt->FillRoundedRectangle({rWifiToggle, rad, rad}, brush);
            }
            if (hovR || prsR) {
                brush->SetColor(overlayColor(prsR));
                rt->FillRoundedRectangle({rWifiArrow, rad, rad}, brush);
            }
            rt->PopAxisAlignedClip();
        }

        // Full-height subtle 50/50 split divider (Windows 11 style)
        brush->SetColor(divCol);
        const float divX = std::round(rWifiToggle.right) + 0.5f;
        rt->DrawLine({divX, rWifi.top + 1.0f}, {divX, rWifi.bottom - 1.0f}, brush, 1.0f);

        // Outer border
        brush->SetColor(stroke);
        rt->DrawRoundedRectangle({{rWifi.left + 0.5f, rWifi.top + 0.5f, rWifi.right - 0.5f, rWifi.bottom - 0.5f}, rad, rad}, brush, 1.0f);

        const wifi::Rete* conn = wifiOn ? connectedWifi() : nullptr;
        const wchar_t glyph = conn ? wifiSignalGlyph(conn->segnale) : L'\uE701';
        const wchar_t gs[2] = {glyph, 0};
        brush->SetColor(fg);
        if (fmtIcon) rt->DrawText(gs, 1, fmtIcon, rWifiToggle, brush);

        if (fmtChev) {
            const wchar_t ch[2] = {L'\uE76C', 0};
            rt->DrawText(ch, 1, fmtChev, rWifiArrow, brush);
        }

        // Centered label underneath tile (connected SSID or "Wi-Fi")
        brush->SetColor(dark ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.92f) : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.88f));
        if (fmtLabel) {
            if (conn && !conn->nome.empty()) {
                rt->DrawText(conn->nome.c_str(), (UINT32)conn->nome.size(), fmtLabel, rWifiLabel, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            } else {
                rt->DrawText(L"Wi-Fi", 5, fmtLabel, rWifiLabel, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        }
    }

    void drawAudioMixerButton(D2D1_COLOR_F col) {
        const float d = dpi;
        if (hoverHit == HIT_AUDIO_DEVICES || pressedHit == HIT_AUDIO_DEVICES) {
            const float a = (pressedHit == HIT_AUDIO_DEVICES) ? (dark ? 0.045f : 0.030f) : (dark ? 0.080f : 0.055f);
            brush->SetColor(dark ? D2D1::ColorF(1, 1, 1, a) : D2D1::ColorF(0, 0, 0, a));
            rt->FillRoundedRectangle({rAudioBtn, 4.0f * d, 4.0f * d}, brush);
        }

        brush->SetColor(col);
        if (fmtIcon) {
            const wchar_t mx[2] = {L'\uE9E9', 0};
            rt->DrawText(mx, 1, fmtIcon, {rAudioBtn.left + 4.0f * d, rAudioBtn.top, rAudioBtn.left + 24.0f * d, rAudioBtn.bottom}, brush);
        }
        if (fmtChev) {
            const wchar_t ch[2] = {L'\uE76C', 0};
            rt->DrawText(ch, 1, fmtChev, {rAudioBtn.left + 24.0f * d, rAudioBtn.top, rAudioBtn.right - 2.0f * d, rAudioBtn.bottom}, brush);
        }
    }

    void drawAudioPage() {
        const float d = dpi;
        const D2D1_COLOR_F inkPri = dark ? D2D1::ColorF(1, 1, 1, 0.95f) : D2D1::ColorF(0, 0, 0, 0.90f);
        const D2D1_COLOR_F inkSec = dark ? D2D1::ColorF(1, 1, 1, 0.66f) : D2D1::ColorF(0, 0, 0, 0.62f);
        const D2D1_COLOR_F divider = dark ? D2D1::ColorF(1, 1, 1, 0.085f) : D2D1::ColorF(0, 0, 0, 0.080f);

        // Header
        drawIconButton(rAudioBack, HIT_AUDIO_BACK, L'\uE72B', fmtIcon, inkPri);
        brush->SetColor(inkPri);
        const wchar_t* title = tr(L"Geluidsuitvoer", L"Sound output");
        if (fmtTile) rt->DrawText(title, (UINT32)wcslen(title), fmtTile, rAudioTitle, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);

        brush->SetColor(divider);
        rt->DrawLine({0.0f, audioDiv1Y}, {(float)W, audioDiv1Y}, brush, 1.0f);

        rt->PushAxisAlignedClip(rAudioListClip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        // Section 1: Output Devices
        brush->SetColor(inkSec);
        const wchar_t* sec1 = tr(L"Uitvoerapparaat", L"Output device");
        if (fmtSub) rt->DrawText(sec1, (UINT32)wcslen(sec1), fmtSub, {16.0f * d, audioSec1Y, (float)W - 16.0f * d, audioSec1Y + 22.0f * d}, brush);

        for (size_t i = 0; i < audioDevs.size() && i < audioDevRects.size(); ++i) {
            const auto& dev = audioDevs[i];
            const auto& r = audioDevRects[i];
            if (r.bottom < rAudioListClip.top || r.top > rAudioListClip.bottom) continue;

            const bool hov = (hoverHit == HIT_AUDIO_DEV && hoverAudioIdx == (int)i);
            const bool prs = (pressedHit == HIT_AUDIO_DEV && pressedAudioIdx == (int)i);
            if (dev.predefinita || hov || prs) {
                const float a = prs ? 0.04f : (hov ? 0.085f : 0.055f);
                brush->SetColor(dark ? D2D1::ColorF(1, 1, 1, a) : D2D1::ColorF(1, 1, 1, dev.predefinita ? 0.68f : 0.80f));
                rt->FillRoundedRectangle({r, 5.0f * d, 5.0f * d}, brush);
            }
            if (dev.predefinita) {
                brush->SetColor(accent);
                rt->FillRoundedRectangle({{r.left + 2.0f * d, r.top + 10.0f * d, r.left + 5.0f * d, r.bottom - 10.0f * d}, 1.5f * d, 1.5f * d}, brush);
            }

            brush->SetColor(dev.predefinita ? accent : inkSec);
            if (fmtIcon) {
                const wchar_t spk[2] = {L'\uE7F5', 0};
                rt->DrawText(spk, 1, fmtIcon, {r.left + 12.0f * d, r.top, r.left + 34.0f * d, r.bottom}, brush);
            }
            brush->SetColor(inkPri);
            if (fmtTileSmall) {
                rt->DrawText(dev.nome.c_str(), (UINT32)dev.nome.size(), fmtTileSmall,
                             {r.left + 40.0f * d, r.top, r.right - 28.0f * d, r.bottom}, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
            if (dev.predefinita && fmtChev) {
                brush->SetColor(accent);
                const wchar_t chk[2] = {L'\uE73E', 0};
                rt->DrawText(chk, 1, fmtChev, {r.right - 24.0f * d, r.top, r.right - 6.0f * d, r.bottom}, brush);
            }
        }

        // Section divider
        brush->SetColor(divider);
        rt->DrawLine({16.0f * d, audioSubDivY}, {(float)W - 16.0f * d, audioSubDivY}, brush, 1.0f);

        // Section 2: App Volume Mixer
        brush->SetColor(inkSec);
        const wchar_t* sec2 = tr(L"Volumemixer", L"Volume mixer");
        if (fmtSub) rt->DrawText(sec2, (UINT32)wcslen(sec2), fmtSub, {16.0f * d, audioSec2Y, (float)W - 16.0f * d, audioSec2Y + 22.0f * d}, brush);

        if (audioApps.empty()) {
            brush->SetColor(inkSec);
            const wchar_t* emptyMsg = tr(L"Er spelen momenteel geen apps audio af", L"No apps are currently playing audio");
            if (fmtSub) {
                fmtSub->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                rt->DrawText(emptyMsg, (UINT32)wcslen(emptyMsg), fmtSub, {16.0f * d, audioSec2Y + 26.0f * d, (float)W - 16.0f * d, audioSec2Y + 62.0f * d}, brush);
                fmtSub->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            }
        } else {
            for (size_t j = 0; j < audioApps.size() && j < audioAppRects.size(); ++j) {
                const auto& app = audioApps[j];
                const auto& ar = audioAppRects[j];
                if (ar.row.bottom < rAudioListClip.top || ar.row.top > rAudioListClip.bottom) continue;

                // Subtle card container
                brush->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.040f) : D2D1::ColorF(1, 1, 1, 0.52f));
                rt->FillRoundedRectangle({ar.row, 5.0f * d, 5.0f * d}, brush);

                // App icon + name + percentage
                const float iconS = 16.0f * d;
                const float iconX = ar.row.left + 10.0f * d;
                const float iconY = ar.row.top + 5.0f * d;
                if (ID2D1Bitmap* bmp = app.isSystem ? nullptr : getAppIcon(app.exe)) {
                    rt->DrawBitmap(bmp, {iconX, iconY, iconX + iconS, iconY + iconS}, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                } else if (fmtChev) {
                    brush->SetColor(inkSec);
                    const wchar_t gl[2] = {app.isSystem ? L'\uE770' : L'\uE7F5', 0};
                    rt->DrawText(gl, 1, fmtChev, {iconX, iconY, iconX + iconS, iconY + iconS}, brush);
                }

                brush->SetColor(inkPri);
                if (fmtSub) {
                    rt->DrawText(app.name.c_str(), (UINT32)app.name.size(), fmtSub,
                                 {iconX + iconS + 8.0f * d, ar.row.top + 3.0f * d, ar.row.right - 44.0f * d, ar.row.top + 23.0f * d},
                                 brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    const std::wstring pct = std::to_wstring(app.volPct) + L"%";
                    brush->SetColor(inkSec);
                    fmtSub->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                    rt->DrawText(pct.c_str(), (UINT32)pct.size(), fmtSub,
                                 {ar.row.right - 42.0f * d, ar.row.top + 3.0f * d, ar.row.right - 10.0f * d, ar.row.top + 23.0f * d}, brush);
                    fmtSub->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                }

                // Mute button
                const bool mHov = (hoverHit == HIT_AUDIO_APP_MUTE && hoverAudioIdx == (int)j);
                const bool mPrs = (pressedHit == HIT_AUDIO_APP_MUTE && pressedAudioIdx == (int)j);
                if (mHov || mPrs) {
                    brush->SetColor(dark ? D2D1::ColorF(1, 1, 1, mPrs ? 0.04f : 0.08f) : D2D1::ColorF(0, 0, 0, mPrs ? 0.03f : 0.055f));
                    rt->FillRoundedRectangle({ar.muteBtn, 4.0f * d, 4.0f * d}, brush);
                }
                wchar_t spkG = L'\uE995';
                if (app.muted) spkG = L'\uE74F';
                else if (app.volPct == 0) spkG = L'\uE992';
                else if (app.volPct <= 33) spkG = L'\uE993';
                else if (app.volPct <= 66) spkG = L'\uE994';
                brush->SetColor(app.muted ? inkSec : inkPri);
                if (fmtIcon) {
                    const wchar_t sg[2] = {spkG, 0};
                    rt->DrawText(sg, 1, fmtIcon, ar.muteBtn, brush);
                }

                // App slider
                const bool isDragThis = (dragging == DRAG_APP_VOL && draggingAppIdx == (int)j);
                const bool prevHover = (hoverHit == HIT_AUDIO_APP_SLIDER && hoverAudioIdx == (int)j);
                const Hit savedHover = hoverHit;
                hoverHit = prevHover ? HIT_AUDIO_APP_SLIDER : HIT_NONE;
                drawSlider(ar.track, app.muted ? 0 : app.volPct, HIT_AUDIO_APP_SLIDER, isDragThis);
                hoverHit = savedHover;
            }
        }

        if (audioMaxScroll > 0.5f) {
            const float viewH = rAudioListClip.bottom - rAudioListClip.top;
            const float totalH = viewH + audioMaxScroll;
            const float thumbH = std::max(24.0f * d, viewH * (viewH / totalH));
            const float thumbY = rAudioListClip.top + (viewH - thumbH) * (audioScrollY / audioMaxScroll);
            brush->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.28f) : D2D1::ColorF(0, 0, 0, 0.24f));
            rt->FillRoundedRectangle({{(float)W - 6.0f * d, thumbY, (float)W - 2.5f * d, thumbY + thumbH}, 1.75f * d, 1.75f * d}, brush);
        }

        rt->PopAxisAlignedClip();

        // Tinted footer strip
        drawFooterTint(audioDiv2Y);
        brush->SetColor(divider);
        rt->DrawLine({0.0f, audioDiv2Y}, {(float)W, audioDiv2Y}, brush, 1.0f);
        if (hoverHit == HIT_AUDIO_MORE_SETTINGS) {
            brush->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.06f) : D2D1::ColorF(0, 0, 0, 0.045f));
            rt->FillRoundedRectangle({rAudioMoreSettings, 5.0f * d, 5.0f * d}, brush);
        }
        brush->SetColor(inkPri);
        const wchar_t* moreLbl = tr(L"Meer volume-instellingen", L"More volume settings");
        if (fmtSub) {
            rt->DrawText(moreLbl, (UINT32)wcslen(moreLbl), fmtSub, {rAudioMoreSettings.left + 6.0f * d, rAudioMoreSettings.top, rAudioMoreSettings.right - 24.0f * d, rAudioMoreSettings.bottom}, brush);
        }
        if (fmtChev) {
            brush->SetColor(inkSec);
            const wchar_t ch[2] = {L'\uE76C', 0};
            rt->DrawText(ch, 1, fmtChev, {rAudioMoreSettings.right - 22.0f * d, rAudioMoreSettings.top, rAudioMoreSettings.right - 4.0f * d, rAudioMoreSettings.bottom}, brush);
        }
    }

    void drawPillButton(const D2D1_RECT_F& r, Hit id, int netIdx, const wchar_t* text, bool isAccent, bool enabled = true) {
        const float d = dpi;
        const float rad = 4.0f * d;
        const bool hov = enabled && (hoverHit == id) && (netIdx < 0 || hoverNetIdx == netIdx);
        const bool prs = enabled && (pressedHit == id) && (netIdx < 0 || pressedNetIdx == netIdx);

        D2D1_COLOR_F bg, stroke, fg;
        if (!enabled) {
            bg = dark ? D2D1::ColorF(1, 1, 1, 0.04f) : D2D1::ColorF(0, 0, 0, 0.04f);
            stroke = dark ? D2D1::ColorF(1, 1, 1, 0.06f) : D2D1::ColorF(0, 0, 0, 0.06f);
            fg = dark ? D2D1::ColorF(1, 1, 1, 0.36f) : D2D1::ColorF(0, 0, 0, 0.36f);
        } else if (isAccent) {
            float k = prs ? 0.84f : (hov ? 0.92f : 1.0f);
            bg = D2D1::ColorF(accent.r * k, accent.g * k, accent.b * k, 1.0f);
            stroke = D2D1::ColorF(1, 1, 1, 0.14f);
            fg = onAccentInk(accent);
        } else {
            bg = dark ? D2D1::ColorF(1, 1, 1, prs ? 0.045f : (hov ? 0.105f : 0.070f))
                      : D2D1::ColorF(1, 1, 1, prs ? 0.55f : (hov ? 0.88f : 0.72f));
            stroke = dark ? D2D1::ColorF(1, 1, 1, 0.10f) : D2D1::ColorF(0, 0, 0, 0.09f);
            fg = dark ? D2D1::ColorF(1, 1, 1, 0.94f) : D2D1::ColorF(0, 0, 0, 0.90f);
        }

        brush->SetColor(bg);
        rt->FillRoundedRectangle({r, rad, rad}, brush);
        brush->SetColor(stroke);
        rt->DrawRoundedRectangle({{r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f}, rad, rad}, brush, 1.0f);
        brush->SetColor(fg);
        if (fmtTileSmall) {
            fmtTileSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            rt->DrawText(text, (UINT32)wcslen(text), fmtTileSmall, r, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            fmtTileSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }
    }

    void drawWifiPage() {
        const float d = dpi;
        const D2D1_COLOR_F inkPri = dark ? D2D1::ColorF(1, 1, 1, 0.95f) : D2D1::ColorF(0, 0, 0, 0.90f);
        const D2D1_COLOR_F inkSec = dark ? D2D1::ColorF(1, 1, 1, 0.66f) : D2D1::ColorF(0, 0, 0, 0.62f);
        const D2D1_COLOR_F divider = dark ? D2D1::ColorF(1, 1, 1, 0.085f) : D2D1::ColorF(0, 0, 0, 0.080f);

        // Header
        drawIconButton(rWifiBack, HIT_WIFI_BACK, L'\uE72B', fmtIcon, inkPri);
        brush->SetColor(inkPri);
        if (fmtTile) rt->DrawText(L"Wi-Fi", 5, fmtTile, rWifiTitle, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        drawIconButton(rWifiRefresh, HIT_WIFI_REFRESH, L'\uE72C', fmtIcon, wlScanning ? accent : inkSec);

        // WinUI 3 ToggleSwitch
        {
            const float swRad = 10.0f * d;
            const bool swHov = (hoverHit == HIT_WIFI_SWITCH);
            if (wifiOn) {
                float k = swHov ? 0.92f : 1.0f;
                brush->SetColor(D2D1::ColorF(accent.r * k, accent.g * k, accent.b * k, 1.0f));
                rt->FillRoundedRectangle({rWifiSwitch, swRad, swRad}, brush);
                brush->SetColor(onAccentInk(accent));
                const float kx = rWifiSwitch.right - 10.0f * d;
                const float ky = (rWifiSwitch.top + rWifiSwitch.bottom) * 0.5f;
                rt->FillEllipse({{kx, ky}, 6.0f * d, 6.0f * d}, brush);
            } else {
                brush->SetColor(dark ? D2D1::ColorF(1, 1, 1, swHov ? 0.08f : 0.04f) : D2D1::ColorF(0, 0, 0, swHov ? 0.07f : 0.03f));
                rt->FillRoundedRectangle({rWifiSwitch, swRad, swRad}, brush);
                brush->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.48f) : D2D1::ColorF(0, 0, 0, 0.48f));
                rt->DrawRoundedRectangle({{rWifiSwitch.left + 0.5f, rWifiSwitch.top + 0.5f, rWifiSwitch.right - 0.5f, rWifiSwitch.bottom - 0.5f}, swRad, swRad}, brush, 1.0f);
                const float kx = rWifiSwitch.left + 10.0f * d;
                const float ky = (rWifiSwitch.top + rWifiSwitch.bottom) * 0.5f;
                rt->FillEllipse({{kx, ky}, 6.0f * d, 6.0f * d}, brush);
            }
        }

        brush->SetColor(divider);
        rt->DrawLine({12.0f * d, wifiDiv1Y}, {(float)W - 12.0f * d, wifiDiv1Y}, brush, 1.0f);

        // Scrollable list area
        rt->PushAxisAlignedClip(rWifiListClip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        if (!wifiOn) {
            brush->SetColor(inkSec);
            if (fmtIconLg) {
                const wchar_t offGl[2] = {L'\uE871', 0};
                rt->DrawText(offGl, 1, fmtIconLg, {0, rWifiListClip.top + 22.0f * d, (float)W, rWifiListClip.top + 52.0f * d}, brush);
            }
            const wchar_t* msg = tr(L"Wi-Fi is uitgeschakeld", L"Wi-Fi is turned off");
            if (fmtTileSmall) {
                fmtTileSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                rt->DrawText(msg, (UINT32)wcslen(msg), fmtTileSmall, {16.0f * d, rWifiListClip.top + 56.0f * d, (float)W - 16.0f * d, rWifiListClip.top + 82.0f * d}, brush);
                fmtTileSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            }
        } else if (wlState == wifi::S_PERMESSO) {
            const wchar_t* msg = tr(L"Schakel locatietoegang in voor desktop-apps in Windows-instellingen om netwerken te zien.",
                                    L"Allow location access for desktop apps in Windows Settings to see Wi-Fi networks.");
            brush->SetColor(inkSec);
            if (fmtSub) {
                fmtSub->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
                fmtSub->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                rt->DrawText(msg, (UINT32)wcslen(msg), fmtSub, {20.0f * d, rWifiListClip.top + 16.0f * d, (float)W - 20.0f * d, rWifiListClip.top + 86.0f * d}, brush);
                fmtSub->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                fmtSub->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            }
            drawPillButton(rWifiActionBtn, HIT_WIFI_PRIVACY, -1, tr(L"Locatie-instellingen openen", L"Open location settings"), true);
        } else if (wlState == wifi::S_NESSUNA) {
            brush->SetColor(inkSec);
            const wchar_t* msg = tr(L"Geen Wi-Fi-adapter gevonden", L"No Wi-Fi adapter found");
            if (fmtTileSmall) {
                fmtTileSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                rt->DrawText(msg, (UINT32)wcslen(msg), fmtTileSmall, rWifiListClip, brush);
                fmtTileSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            }
        } else if (wlNetworks.empty()) {
            brush->SetColor(inkSec);
            const wchar_t* msg = (wlScanning || wlState == wifi::S_AVVIO)
                ? tr(L"Zoeken naar netwerken…", L"Scanning for networks…")
                : tr(L"Geen netwerken gevonden", L"No networks found");
            if (fmtTileSmall) {
                fmtTileSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                rt->DrawText(msg, (UINT32)wcslen(msg), fmtTileSmall, rWifiListClip, brush);
                fmtTileSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            }
        } else {
            for (size_t i = 0; i < wlNetworks.size() && i < wifiCards.size(); ++i) {
                const auto& n = wlNetworks[i];
                const auto& cr = wifiCards[i];
                if (cr.card.bottom < rWifiListClip.top || cr.card.top > rWifiListClip.bottom) continue;

                const bool sel = (n.ssid == selectedSsid);
                const bool hov = (hoverHit == HIT_WIFI_NET && hoverNetIdx == (int)i);
                const bool prs = (pressedHit == HIT_WIFI_NET && pressedNetIdx == (int)i);

                D2D1_COLOR_F cBg = D2D1::ColorF(0, 0, 0, 0);
                if (sel || n.connessa) {
                    cBg = dark ? D2D1::ColorF(1, 1, 1, hov ? 0.085f : 0.060f) : D2D1::ColorF(1, 1, 1, hov ? 0.78f : 0.58f);
                } else if (hov || prs) {
                    cBg = dark ? D2D1::ColorF(1, 1, 1, prs ? 0.035f : 0.065f) : D2D1::ColorF(1, 1, 1, prs ? 0.45f : 0.68f);
                }
                if (cBg.a > 0.0f) {
                    brush->SetColor(cBg);
                    rt->FillRoundedRectangle({cr.card, 6.0f * d, 6.0f * d}, brush);
                }
                if (n.connessa) {
                    brush->SetColor(accent);
                    rt->FillRoundedRectangle({{cr.card.left + 2.0f * d, cr.card.top + 12.0f * d, cr.card.left + 5.0f * d, cr.card.top + 36.0f * d}, 1.5f * d, 1.5f * d}, brush);
                }

                // Signal glyph + lock
                brush->SetColor(n.connessa ? accent : inkPri);
                const wchar_t sigGl[2] = {wifiSignalGlyph(n.segnale), 0};
                if (fmtIcon) rt->DrawText(sigGl, 1, fmtIcon, {cr.card.left + 12.0f * d, cr.card.top, cr.card.left + 36.0f * d, cr.card.top + 48.0f * d}, brush);
                if (n.protetta && fmtChev) {
                    brush->SetColor(inkSec);
                    const wchar_t lk[2] = {L'\uE72E', 0};
                    rt->DrawText(lk, 1, fmtChev, {cr.card.left + 28.0f * d, cr.card.top + 22.0f * d, cr.card.left + 40.0f * d, cr.card.top + 38.0f * d}, brush);
                }

                // SSID + status line
                const float tL = cr.card.left + 44.0f * d;
                const float tR = cr.card.right - 12.0f * d;
                brush->SetColor(inkPri);
                if (fmtTileSmall) rt->DrawText(n.nome.c_str(), (UINT32)n.nome.size(), fmtTileSmall, {tL, cr.card.top + 7.0f * d, tR, cr.card.top + 25.0f * d}, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);

                const wchar_t* statusTxt = nullptr;
                D2D1_COLOR_F statusCol = inkSec;
                if (wlOutcome == wifi::E_IN_CORSO && wlOutcomeSsid == n.ssid) {
                    statusTxt = tr(L"Verbinden…", L"Connecting…");
                    statusCol = accent;
                } else if (wlOutcome == wifi::E_FALLITO && wlOutcomeSsid == n.ssid) {
                    statusTxt = tr(L"Kan geen verbinding maken", L"Can't connect");
                    statusCol = D2D1::ColorF(1.0f, 0.45f, 0.45f, 0.95f);
                } else if (n.connessa) {
                    statusTxt = n.protetta ? tr(L"Verbonden, beveiligd", L"Connected, secured") : tr(L"Verbonden, open", L"Connected, open");
                } else if (n.profilo) {
                    statusTxt = n.protetta ? tr(L"Beveiligd • Opgeslagen", L"Secured • Saved") : tr(L"Open • Opgeslagen", L"Open • Saved");
                } else {
                    statusTxt = n.protetta ? tr(L"Beveiligd", L"Secured") : tr(L"Open", L"Open");
                }
                brush->SetColor(statusCol);
                if (fmtSub && statusTxt) {
                    rt->DrawText(statusTxt, (UINT32)wcslen(statusTxt), fmtSub, {tL, cr.card.top + 24.0f * d, tR, cr.card.top + 42.0f * d}, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }

                // Expanded actions
                if (sel) {
                    const bool needPass = n.protetta && !n.profilo && !n.enterprise && !n.connessa;
                    if (needPass) {
                        // WinUI 3 Password Box
                        brush->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.08f) : D2D1::ColorF(1, 1, 1, 0.85f));
                        rt->FillRoundedRectangle({cr.passBox, 4.0f * d, 4.0f * d}, brush);
                        brush->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.14f) : D2D1::ColorF(0, 0, 0, 0.12f));
                        rt->DrawRoundedRectangle({{cr.passBox.left + 0.5f, cr.passBox.top + 0.5f, cr.passBox.right - 0.5f, cr.passBox.bottom - 0.5f}, 4.0f * d, 4.0f * d}, brush, 1.0f);
                        brush->SetColor(accent);
                        rt->DrawLine({cr.passBox.left + 2.0f * d, cr.passBox.bottom - 1.0f}, {cr.passBox.right - 2.0f * d, cr.passBox.bottom - 1.0f}, brush, 2.0f * d);

                        std::wstring shown;
                        if (wifiPassword.empty()) {
                            shown = tr(L"Netwerkbeveiligingssleutel invoeren", L"Enter network security key");
                            brush->SetColor(inkSec);
                        } else {
                            shown = wifiShowPass ? wifiPassword : std::wstring(wifiPassword.size(), L'\u2022');
                            brush->SetColor(inkPri);
                        }
                        const D2D1_RECT_F txtR = {cr.passBox.left + 8.0f * d, cr.passBox.top, cr.passEye.left - 4.0f * d, cr.passBox.bottom};
                        if (fmtSub) {
                            rt->DrawText(shown.c_str(), (UINT32)shown.size(), fmtSub, txtR, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                            if ((caretTick % 2) == 0) {
                                float caretX = txtR.left;
                                if (!wifiPassword.empty()) {
                                    IDWriteTextLayout* tl = nullptr;
                                    if (SUCCEEDED(fdw->CreateTextLayout(shown.c_str(), (UINT32)shown.size(), fmtSub, txtR.right - txtR.left, 30.0f * d, &tl)) && tl) {
                                        DWRITE_TEXT_METRICS tm{};
                                        tl->GetMetrics(&tm);
                                        caretX = std::min(txtR.right - 2.0f * d, txtR.left + tm.widthIncludingTrailingWhitespace + 1.0f * d);
                                        tl->Release();
                                    }
                                }
                                brush->SetColor(inkPri);
                                rt->DrawLine({caretX, cr.passBox.top + 6.0f * d}, {caretX, cr.passBox.bottom - 6.0f * d}, brush, 1.3f * d);
                            }
                        }
                        drawIconButton(cr.passEye, HIT_WIFI_PASSEYE, L'\uE7B3', fmtChev, wifiShowPass ? accent : inkSec);

                        // Auto-connect checkbox
                        const D2D1_RECT_F chkBox = {cr.autoChk.left, cr.autoChk.top + 4.0f * d, cr.autoChk.left + 16.0f * d, cr.autoChk.top + 20.0f * d};
                        if (wifiAutoConnect) {
                            brush->SetColor(accent);
                            rt->FillRoundedRectangle({chkBox, 3.0f * d, 3.0f * d}, brush);
                            brush->SetColor(onAccentInk(accent));
                            if (fmtChev) {
                                const wchar_t chk[2] = {L'\uE73E', 0};
                                rt->DrawText(chk, 1, fmtChev, chkBox, brush);
                            }
                        } else {
                            brush->SetColor(inkSec);
                            rt->DrawRoundedRectangle({{chkBox.left + 0.5f, chkBox.top + 0.5f, chkBox.right - 0.5f, chkBox.bottom - 0.5f}, 3.0f * d, 3.0f * d}, brush, 1.2f * d);
                        }
                        brush->SetColor(inkPri);
                        const wchar_t* autoLbl = tr(L"Automatisch verbinden", L"Connect automatically");
                        if (fmtSub) rt->DrawText(autoLbl, (UINT32)wcslen(autoLbl), fmtSub, {chkBox.right + 8.0f * d, cr.autoChk.top, cr.autoChk.right, cr.autoChk.bottom}, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);

                        drawPillButton(cr.btn1, HIT_WIFI_CONNECT, (int)i, tr(L"Verbinden", L"Connect"), true, !wifiPassword.empty());
                        drawPillButton(cr.btn2, HIT_WIFI_CANCEL, (int)i, tr(L"Annuleren", L"Cancel"), false);
                    } else if (n.connessa) {
                        drawPillButton(cr.btn1, HIT_WIFI_DISCONNECT, (int)i, tr(L"Verbinding verbreken", L"Disconnect"), false);
                    } else if (n.enterprise && !n.profilo) {
                        drawPillButton(cr.btn1, HIT_WIFI_OPEN_SETTINGS, (int)i, tr(L"Via Instellingen", L"Open Settings"), true);
                    } else if (n.profilo) {
                        drawPillButton(cr.btn2, HIT_WIFI_FORGET, (int)i, tr(L"Vergeten", L"Forget"), false);
                        drawPillButton(cr.btn1, HIT_WIFI_CONNECT, (int)i, tr(L"Verbinden", L"Connect"), true);
                    } else {
                        drawPillButton(cr.btn1, HIT_WIFI_CONNECT, (int)i, tr(L"Verbinden", L"Connect"), true);
                    }
                }
            }

            // Thin Fluent 2 scrollbar thumb
            if (wifiMaxScroll > 0.5f) {
                const float viewH = rWifiListClip.bottom - rWifiListClip.top;
                const float totalH = viewH + wifiMaxScroll;
                const float thumbH = std::max(24.0f * d, viewH * (viewH / totalH));
                const float thumbY = rWifiListClip.top + (viewH - thumbH) * (wifiScrollY / wifiMaxScroll);
                brush->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.28f) : D2D1::ColorF(0, 0, 0, 0.24f));
                rt->FillRoundedRectangle({{(float)W - 6.0f * d, thumbY, (float)W - 2.5f * d, thumbY + thumbH}, 1.75f * d, 1.75f * d}, brush);
            }
        }
        rt->PopAxisAlignedClip();

        // Tinted footer strip + edge-to-edge divider
        drawFooterTint(wifiDiv2Y);
        brush->SetColor(divider);
        rt->DrawLine({0.0f, wifiDiv2Y}, {(float)W, wifiDiv2Y}, brush, 1.0f);
        if (hoverHit == HIT_WIFI_MORE_SETTINGS) {
            brush->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.06f) : D2D1::ColorF(0, 0, 0, 0.045f));
            rt->FillRoundedRectangle({rWifiMoreSettings, 5.0f * d, 5.0f * d}, brush);
        }
        brush->SetColor(inkPri);
        const wchar_t* moreLbl = tr(L"Meer Wi-Fi-instellingen", L"More Wi-Fi settings");
        if (fmtSub) {
            rt->DrawText(moreLbl, (UINT32)wcslen(moreLbl), fmtSub, {rWifiMoreSettings.left + 6.0f * d, rWifiMoreSettings.top, rWifiMoreSettings.right - 24.0f * d, rWifiMoreSettings.bottom}, brush);
        }
        if (fmtChev) {
            brush->SetColor(inkSec);
            const wchar_t ch[2] = {L'\uE76C', 0};
            rt->DrawText(ch, 1, fmtChev, {rWifiMoreSettings.right - 22.0f * d, rWifiMoreSettings.top, rWifiMoreSettings.right - 4.0f * d, rWifiMoreSettings.bottom}, brush);
        }
    }

    void draw() {
        if (!rt || !brush) return;
        rt->BeginDraw();
        rt->Clear(D2D1::ColorF(0, 0, 0, 0));

        // Exact same dock glass surface tint and crisp uniform 1px Fluent 2 rounded border
        dockglass::drawSurface(rt, brush, W, H, dpi, dark);

        if (page == PAGE_AUDIO) {
            drawAudioPage();
            if (surf.endDraw() == (HRESULT)D2DERR_RECREATE_TARGET) {
                clearResources();
            }
            ValidateRect(hwnd, nullptr);
            return;
        }

        if (page == PAGE_WIFI) {
            drawWifiPage();
            if (surf.endDraw() == (HRESULT)D2DERR_RECREATE_TARGET) {
                clearResources();
            }
            ValidateRect(hwnd, nullptr);
            return;
        }

        const D2D1_COLOR_F inkSec = dark ? D2D1::ColorF(1, 1, 1, 0.72f) : D2D1::ColorF(0, 0, 0, 0.65f);
        const D2D1_COLOR_F inkGlyph = dark ? D2D1::ColorF(1, 1, 1, 0.88f) : D2D1::ColorF(0, 0, 0, 0.85f);
        const D2D1_COLOR_F divider = dark ? D2D1::ColorF(1, 1, 1, 0.085f) : D2D1::ColorF(0, 0, 0, 0.080f);

        // 3x2 Windows 11 Quick Toggles (icon inside tile, label centered below)
        drawSplitWifiTile();
        drawWin11Tile(rBt,    rBtLabel,    HIT_BT,          btOn,         L'\uE702', L"Bluetooth");
        drawWin11Tile(rDark,  rDarkLabel,  HIT_DARK_MODE,   darkModeSys,  L'\uE708', tr(L"Donkere modus", L"Dark mode"));
        drawWin11Tile(rSaver, rSaverLabel, HIT_BATT_SAVER,  battSaverOn,  L'\uE8BE', tr(L"Batterijbesparing", L"Battery saver"));
        drawWin11Tile(rPower, rPowerLabel, HIT_POWER_MODE,  false,        powerModeGlyph(powerMode), powerModeLabel(powerMode), true);
        drawWin11Tile(rNight, rNightLabel, HIT_NIGHT_LIGHT, nightLightOn, L'\uF0CE', tr(L"Nachtlamp", L"Night light"));

        // Edge-to-edge Divider 1
        brush->SetColor(divider);
        rt->DrawLine({0.0f, div1Y}, {(float)W, div1Y}, brush, 1.0f);

        // Brightness section
        const D2D1_COLOR_F inkPri = dark ? D2D1::ColorF(1, 1, 1, 0.94f) : D2D1::ColorF(0, 0, 0, 0.90f);
        const bool multiMon = displays.size() >= 2;
        brush->SetColor(inkGlyph);
        if (fmtIconLg) {
            const wchar_t sun[2] = {L'\uE706', 0};
            rt->DrawText(sun, 1, fmtIconLg, rBrightIcon, brush);
        }

        if (multiMon && brightExpanded) {
            const wchar_t* hdrTxt = tr(L"Helderheid", L"Brightness");
            brush->SetColor(inkPri);
            if (fmtTileSmall) {
                rt->DrawText(hdrTxt, (UINT32)wcslen(hdrTxt), fmtTileSmall, rBrightHdr, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }

            // Link / Koppel pill button
            const float d = dpi;
            const bool linkHov = (hoverHit == HIT_BRIGHT_LINK);
            const bool linkPrs = (pressedHit == HIT_BRIGHT_LINK);
            D2D1_COLOR_F lBg, lStroke, lFg;
            if (brightLinked) {
                float k = linkPrs ? 0.84f : (linkHov ? 0.92f : 1.0f);
                lBg = D2D1::ColorF(accent.r * k, accent.g * k, accent.b * k, 1.0f);
                lStroke = D2D1::ColorF(1, 1, 1, 0.14f);
                lFg = onAccentInk(accent);
            } else {
                lBg = dark ? D2D1::ColorF(1, 1, 1, linkPrs ? 0.045f : (linkHov ? 0.095f : 0.062f))
                           : D2D1::ColorF(0, 0, 0, linkPrs ? 0.035f : (linkHov ? 0.075f : 0.045f));
                lStroke = dark ? D2D1::ColorF(1, 1, 1, 0.10f) : D2D1::ColorF(0, 0, 0, 0.08f);
                lFg = inkPri;
            }
            brush->SetColor(lBg);
            rt->FillRoundedRectangle({rBrightLink, 12.0f * d, 12.0f * d}, brush);
            brush->SetColor(lStroke);
            rt->DrawRoundedRectangle({{rBrightLink.left + 0.5f, rBrightLink.top + 0.5f, rBrightLink.right - 0.5f, rBrightLink.bottom - 0.5f}, 12.0f * d, 12.0f * d}, brush, 1.0f);
            brush->SetColor(lFg);
            if (fmtChev) {
                const wchar_t lnk[2] = {L'\uE71B', 0};
                rt->DrawText(lnk, 1, fmtChev, {rBrightLink.left + 6.0f * d, rBrightLink.top, rBrightLink.left + 22.0f * d, rBrightLink.bottom}, brush);
            }
            const wchar_t* linkLbl = tr(L"Koppel", L"Link");
            if (fmtSub) {
                rt->DrawText(linkLbl, (UINT32)wcslen(linkLbl), fmtSub, {rBrightLink.left + 23.0f * d, rBrightLink.top, rBrightLink.right - 6.0f * d, rBrightLink.bottom}, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }

            // Collapse chevron
            drawIconButton(rBrightToggle, HIT_BRIGHT_TOGGLE, L'\uE70E', fmtChev, inkSec);

            // Individual monitor sliders
            for (size_t i = 0; i < displays.size() && i < monTracks.size(); ++i) {
                const auto& disp = displays[i];
                const D2D1_RECT_F& lr = monLabelRects[i];
                brush->SetColor(inkSec);
                if (fmtChev) {
                    const wchar_t devGlyph[2] = {disp.isInternal ? L'\uE770' : L'\uE7F4', 0};
                    rt->DrawText(devGlyph, 1, fmtChev, {lr.left, lr.top, lr.left + 18.0f * d, lr.bottom}, brush);
                }
                brush->SetColor(inkPri);
                if (fmtSub) {
                    rt->DrawText(disp.friendlyName.c_str(), (UINT32)disp.friendlyName.size(), fmtSub,
                                 {lr.left + 20.0f * d, lr.top, lr.right, lr.bottom}, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
                const std::wstring pctStr = std::to_wstring(disp.brightness) + L"%";
                brush->SetColor(inkSec);
                if (fmtSub) {
                    fmtSub->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                    rt->DrawText(pctStr.c_str(), (UINT32)pctStr.size(), fmtSub, monPctRects[i], brush);
                    fmtSub->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                }
                const bool isDragThis = (dragging == DRAG_BRIGHT && draggingMonIdx == (int)i);
                const bool prevHover = (hoverHit == HIT_MON_SLIDER && hoverMonIdx == (int)i);
                const Hit savedHover = hoverHit;
                if (prevHover) hoverHit = HIT_MON_SLIDER;
                else if (hoverHit == HIT_MON_SLIDER) hoverHit = HIT_NONE;
                drawSlider(monTracks[i], disp.brightness, HIT_MON_SLIDER, isDragThis);
                hoverHit = savedHover;
            }
        } else {
            drawSlider(rBrightTrack, brightness, HIT_BRIGHT_SLIDER, dragging == DRAG_BRIGHT);
            if (multiMon) {
                drawIconButton(rBrightToggle, HIT_BRIGHT_TOGGLE, L'\uE70D', fmtChev, inkSec);
            }
        }

        // Volume row
        wchar_t spkGlyph = L'\uE995';
        if (muted) spkGlyph = L'\uE74F';
        else if (volume == 0) spkGlyph = L'\uE992';
        else if (volume <= 33) spkGlyph = L'\uE993';
        else if (volume <= 66) spkGlyph = L'\uE994';
        drawIconButton(rVolMute, HIT_VOL_MUTE, spkGlyph, fmtIconLg, inkGlyph);
        drawSlider(rVolTrack, volume, HIT_VOL_SLIDER, dragging == DRAG_VOL);
        drawAudioMixerButton(inkGlyph);

        // Tinted footer strip + edge-to-edge Divider 2
        drawFooterTint(div2Y);
        brush->SetColor(divider);
        rt->DrawLine({0.0f, div2Y}, {(float)W, div2Y}, brush, 1.0f);

        // Footer: Battery & Settings button
        if (hasBattery) {
            drawBattery(rFooter.left + 2.0f * dpi, (rFooter.top + rFooter.bottom) * 0.5f);
        }
        drawIconButton(rSettingsBtn, HIT_SETTINGS, L'\uE713', fmtIcon, inkGlyph);

        if (surf.endDraw() == (HRESULT)D2DERR_RECREATE_TARGET) {
            clearResources();
        }
        ValidateRect(hwnd, nullptr);
    }

    static bool inRect(const D2D1_RECT_F& r, float x, float y) {
        return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
    }

    Hit hitTest(float x, float y, int* outIdx = nullptr) const {
        if (outIdx) *outIdx = -1;
        if (page == PAGE_AUDIO) {
            if (inRect(rAudioBack, x, y)) return HIT_AUDIO_BACK;
            if (inRect(rAudioMoreSettings, x, y)) return HIT_AUDIO_MORE_SETTINGS;
            if (inRect(rAudioListClip, x, y)) {
                for (size_t i = 0; i < audioDevRects.size(); ++i) {
                    if (inRect(audioDevRects[i], x, y)) {
                        if (outIdx) *outIdx = (int)i;
                        return HIT_AUDIO_DEV;
                    }
                }
                for (size_t j = 0; j < audioAppRects.size(); ++j) {
                    const auto& ar = audioAppRects[j];
                    if (inRect(ar.muteBtn, x, y)) {
                        if (outIdx) *outIdx = (int)j;
                        return HIT_AUDIO_APP_MUTE;
                    }
                    if (inRect(ar.hit, x, y)) {
                        if (outIdx) *outIdx = (int)j;
                        return HIT_AUDIO_APP_SLIDER;
                    }
                }
            }
            return HIT_NONE;
        }
        if (page == PAGE_WIFI) {
            if (inRect(rWifiBack, x, y)) return HIT_WIFI_BACK;
            if (inRect(rWifiRefresh, x, y)) return HIT_WIFI_REFRESH;
            if (inRect(rWifiSwitch, x, y)) return HIT_WIFI_SWITCH;
            if (inRect(rWifiMoreSettings, x, y)) return HIT_WIFI_MORE_SETTINGS;
            if (inRect(rWifiListClip, x, y)) {
                if (wifiOn && wlState == wifi::S_PERMESSO && inRect(rWifiActionBtn, x, y)) return HIT_WIFI_PRIVACY;
                for (size_t i = 0; i < wifiCards.size(); ++i) {
                    const auto& cr = wifiCards[i];
                    if (!inRect(cr.card, x, y)) continue;
                    if (outIdx) *outIdx = (int)i;
                    if (inRect(cr.passEye, x, y)) return HIT_WIFI_PASSEYE;
                    if (inRect(cr.passBox, x, y)) return HIT_WIFI_PASSBOX;
                    if (inRect(cr.autoChk, x, y)) return HIT_WIFI_AUTOCHK;
                    if (inRect(cr.btn1, x, y)) {
                        const auto& n = wlNetworks[i];
                        if (n.connessa) return HIT_WIFI_DISCONNECT;
                        if (n.enterprise && !n.profilo) return HIT_WIFI_OPEN_SETTINGS;
                        return HIT_WIFI_CONNECT;
                    }
                    if (inRect(cr.btn2, x, y)) {
                        const auto& n = wlNetworks[i];
                        if (n.protetta && !n.profilo && !n.enterprise && !n.connessa) return HIT_WIFI_CANCEL;
                        return HIT_WIFI_FORGET;
                    }
                    return HIT_WIFI_NET;
                }
            }
            return HIT_NONE;
        }
        if (inRect(rWifiArrow, x, y)) return HIT_WIFI_ARROW;
        if (inRect(rWifiToggle, x, y)) return HIT_WIFI;
        if (inRect(rBt, x, y)) return HIT_BT;
        if (inRect(rDark, x, y)) return HIT_DARK_MODE;
        if (inRect(rSaver, x, y)) return HIT_BATT_SAVER;
        if (inRect(rPower, x, y)) return HIT_POWER_MODE;
        if (inRect(rNight, x, y)) return HIT_NIGHT_LIGHT;
        if (displays.size() >= 2 && inRect(rBrightToggle, x, y)) return HIT_BRIGHT_TOGGLE;
        if (displays.size() >= 2 && brightExpanded) {
            if (inRect(rBrightLink, x, y)) return HIT_BRIGHT_LINK;
            for (size_t i = 0; i < monHits.size(); ++i) {
                if (inRect(monHits[i], x, y)) {
                    if (outIdx) *outIdx = (int)i;
                    return HIT_MON_SLIDER;
                }
            }
        } else {
            if (inRect(rBrightHit, x, y)) return HIT_BRIGHT_SLIDER;
        }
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

    void setDisplayBrightnessValue(int idx, int v) {
        v = std::clamp(v, 0, 100);
        lastUserBrightMs = GetTickCount64();
        if (displays.empty()) {
            brightness = v;
            sys.impostaLuminosita(v);
            return;
        }
        if (brightLinked) {
            brightness = v;
            for (auto& d : displays) d.brightness = v;
            monMgr.setAllBrightness(v);
        } else if (idx >= 0 && idx < (int)displays.size()) {
            displays[idx].brightness = v;
            if (idx == activeDisplayIdx) brightness = v;
            monMgr.setBrightness(displays[idx].deviceName, v);
        }
    }

    void applyBrightnessDrag(float x) {
        if (draggingMonIdx >= 0 && draggingMonIdx < (int)monTracks.size()) {
            const int v = sliderValueFromX(monTracks[draggingMonIdx], x);
            if (v != displays[draggingMonIdx].brightness) {
                setDisplayBrightnessValue(draggingMonIdx, v);
                draw();
            }
            return;
        }
        const int v = sliderValueFromX(rBrightTrack, x);
        if (v != brightness) {
            setDisplayBrightnessValue(activeDisplayIdx, v);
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

    void applyAppVolumeDrag(int idx, float x) {
        if (idx < 0 || idx >= (int)audioApps.size() || idx >= (int)audioAppRects.size()) return;
        const int v = sliderValueFromX(audioAppRects[idx].track, x);
        auto& app = audioApps[idx];
        if (v != app.volPct || (v > 0 && app.muted)) {
            app.volPct = v;
            if (v > 0) app.muted = false;
            audioMixer.volume(app.uIdx, app.aIdx, v / 100.0f);
            draw();
        }
    }

    void openAudioPage() {
        page = PAGE_AUDIO;
        audioScrollY = 0.0f;
        hoverHit = HIT_NONE;
        pressedHit = HIT_NONE;
        hoverAudioIdx = -1;
        pressedAudioIdx = -1;
        draggingAppIdx = -1;
        refreshAudioPageData();
        layoutAndPosition(lastAnchorX, lastAnchorY, lastWorkArea);
        backdrop.placeBehind(hwnd, winX, winY, W, H, dpi);
        draw();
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
            lastUserPowerMs = GetTickCount64();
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

    void openWifiPage() {
        page = PAGE_WIFI;
        selectedSsid.clear();
        wipePassword();
        wifiScrollY = 0.0f;
        hoverHit = HIT_NONE;
        pressedHit = HIT_NONE;
        hoverNetIdx = -1;
        pressedNetIdx = -1;
        wl.avvia();
        wl.setNotify(hwnd, WM_WIFI_UPDATED);
        wlNetworks = wl.reti(wlState, wlOutcome, wlOutcomeSsid, wlScanning);
        if (wifiOn) wl.cerca();
        layoutAndPosition(lastAnchorX, lastAnchorY, lastWorkArea);
        backdrop.placeBehind(hwnd, winX, winY, W, H, dpi);
        draw();
    }

    void submitWifiPassword(const wifi::Rete& n) {
        if (wifiPassword.empty()) return;
        std::wstring pw = std::move(wifiPassword);
        wipePassword();
        selectedSsid.clear();
        wl.collegaConPassword(n.ssid, pw, wifiAutoConnect);
        if (!pw.empty()) SecureZeroMemory(pw.data(), pw.size() * sizeof(wchar_t));
        layoutAndPosition(lastAnchorX, lastAnchorY, lastWorkArea);
        backdrop.placeBehind(hwnd, winX, winY, W, H, dpi);
        draw();
    }

    void handleClick(Hit h, int idx = -1) {
        switch (h) {
            case HIT_WIFI:
                wifiOn = !wifiOn;
                lastUserWifiMs = GetTickCount64();
                sys.impostaRadio(1, wifiOn);
                if (wifiOn) wl.cerca();
                draw();
                break;
            case HIT_WIFI_ARROW:
                openWifiPage();
                break;
            case HIT_WIFI_BACK:
                page = PAGE_MAIN;
                selectedSsid.clear();
                wipePassword();
                hoverHit = HIT_NONE;
                pressedHit = HIT_NONE;
                hoverNetIdx = -1;
                pressedNetIdx = -1;
                layoutAndPosition(lastAnchorX, lastAnchorY, lastWorkArea);
                backdrop.placeBehind(hwnd, winX, winY, W, H, dpi);
                draw();
                break;
            case HIT_WIFI_REFRESH:
                if (wifiOn) { wl.cerca(); draw(); }
                break;
            case HIT_WIFI_SWITCH:
                wifiOn = !wifiOn;
                lastUserWifiMs = GetTickCount64();
                sys.impostaRadio(1, wifiOn);
                selectedSsid.clear();
                wipePassword();
                if (wifiOn) wl.cerca();
                layoutAndPosition(lastAnchorX, lastAnchorY, lastWorkArea);
                backdrop.placeBehind(hwnd, winX, winY, W, H, dpi);
                draw();
                break;
            case HIT_WIFI_NET:
                if (idx >= 0 && idx < (int)wlNetworks.size()) {
                    const std::string& sid = wlNetworks[idx].ssid;
                    if (selectedSsid == sid) {
                        selectedSsid.clear();
                        wipePassword();
                    } else {
                        selectedSsid = sid;
                        wipePassword();
                        wifiAutoConnect = true;
                        caretTick = 0;
                    }
                    layoutAndPosition(lastAnchorX, lastAnchorY, lastWorkArea);
                    backdrop.placeBehind(hwnd, winX, winY, W, H, dpi);
                    draw();
                }
                break;
            case HIT_WIFI_CONNECT:
                if (idx >= 0 && idx < (int)wlNetworks.size()) {
                    const auto n = wlNetworks[idx];
                    if (n.protetta && !n.profilo && !n.enterprise) {
                        submitWifiPassword(n);
                    } else if (n.profilo || n.aperta) {
                        selectedSsid.clear();
                        wipePassword();
                        wl.collega(n.ssid, n.profilo);
                        layoutAndPosition(lastAnchorX, lastAnchorY, lastWorkArea);
                        backdrop.placeBehind(hwnd, winX, winY, W, H, dpi);
                        draw();
                    }
                }
                break;
            case HIT_WIFI_DISCONNECT:
                selectedSsid.clear();
                wipePassword();
                wl.scollega();
                layoutAndPosition(lastAnchorX, lastAnchorY, lastWorkArea);
                backdrop.placeBehind(hwnd, winX, winY, W, H, dpi);
                draw();
                break;
            case HIT_WIFI_FORGET:
                if (idx >= 0 && idx < (int)wlNetworks.size() && wlNetworks[idx].profilo) {
                    const std::wstring pn = wlNetworks[idx].nomeProfilo;
                    selectedSsid.clear();
                    wipePassword();
                    wl.dimentica(pn);
                    layoutAndPosition(lastAnchorX, lastAnchorY, lastWorkArea);
                    backdrop.placeBehind(hwnd, winX, winY, W, H, dpi);
                    draw();
                }
                break;
            case HIT_WIFI_CANCEL:
                selectedSsid.clear();
                wipePassword();
                layoutAndPosition(lastAnchorX, lastAnchorY, lastWorkArea);
                backdrop.placeBehind(hwnd, winX, winY, W, H, dpi);
                draw();
                break;
            case HIT_WIFI_PASSEYE:
                wifiShowPass = !wifiShowPass;
                draw();
                break;
            case HIT_WIFI_AUTOCHK:
                wifiAutoConnect = !wifiAutoConnect;
                draw();
                break;
            case HIT_WIFI_PRIVACY:
                close();
                ShellExecuteW(nullptr, L"open", L"ms-settings:privacy-location", nullptr, nullptr, SW_SHOWNORMAL);
                break;
            case HIT_WIFI_OPEN_SETTINGS:
            case HIT_WIFI_MORE_SETTINGS:
                close();
                ShellExecuteW(nullptr, L"open", L"ms-settings:network-wifi", nullptr, nullptr, SW_SHOWNORMAL);
                break;
            case HIT_BT:
                btOn = !btOn;
                lastUserBtMs = GetTickCount64();
                sys.impostaRadio(3, btOn);
                draw();
                break;
            case HIT_DARK_MODE:
                darkModeSys = !darkModeSys;
                lastUserDarkMs = GetTickCount64();
                sistema::Sistema::impostaTema(darkModeSys);
                dark = isDark();
                accent = dockglass::accentColor(dark);
                backdrop.placeBehind(hwnd, winX, winY, W, H, dpi);
                draw();
                break;
            case HIT_NIGHT_LIGHT:
                nightLightOn = !nightLightOn;
                lastUserNightMs = GetTickCount64();
                setNightLight(nightLightOn);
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
                openAudioPage();
                break;
            case HIT_AUDIO_BACK:
                page = PAGE_MAIN;
                hoverHit = HIT_NONE;
                pressedHit = HIT_NONE;
                hoverAudioIdx = -1;
                pressedAudioIdx = -1;
                draggingAppIdx = -1;
                layoutAndPosition(lastAnchorX, lastAnchorY, lastWorkArea);
                backdrop.placeBehind(hwnd, winX, winY, W, H, dpi);
                draw();
                break;
            case HIT_AUDIO_DEV:
                if (idx >= 0 && idx < (int)audioDevs.size()) {
                    sistema::Sistema::impostaUscita(audioDevs[idx].id);
                    auto a = readAudioState();
                    if (a.ok) { volume = a.volume; muted = a.muted; }
                    refreshAudioPageData();
                    layoutAndPosition(lastAnchorX, lastAnchorY, lastWorkArea);
                    backdrop.placeBehind(hwnd, winX, winY, W, H, dpi);
                    draw();
                }
                break;
            case HIT_AUDIO_APP_MUTE:
                if (idx >= 0 && idx < (int)audioApps.size()) {
                    audioMixer.muto(audioApps[idx].uIdx, audioApps[idx].aIdx);
                    audioApps[idx].muted = !audioApps[idx].muted;
                    draw();
                }
                break;
            case HIT_AUDIO_MORE_SETTINGS:
                close();
                ShellExecuteW(nullptr, L"open", L"ms-settings:apps-volume", nullptr, nullptr, SW_SHOWNORMAL);
                break;
            case HIT_BRIGHT_TOGGLE:
                brightExpanded = !brightExpanded;
                savePref(L"ActionCenterBrightExpanded", brightExpanded);
                layoutAndPosition(lastAnchorX, lastAnchorY, lastWorkArea);
                backdrop.placeBehind(hwnd, winX, winY, W, H, dpi);
                draw();
                break;
            case HIT_BRIGHT_LINK:
                brightLinked = !brightLinked;
                savePref(L"ActionCenterBrightLinked", brightLinked);
                draw();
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
            case WM_MONITORS_UPDATED: {
                auto fresh = self->monMgr.snapshot();
                const ULONGLONG now = GetTickCount64();
                if (self->dragging == DRAG_BRIGHT || (now - self->lastUserBrightMs) <= 800) {
                    // Keep user's active drag values for matching devices
                    for (auto& fd : fresh) {
                        for (const auto& od : self->displays) {
                            if (od.deviceName == fd.deviceName) {
                                fd.brightness = od.brightness;
                                break;
                            }
                        }
                    }
                }
                self->displays = std::move(fresh);
                HMONITOR mon = MonitorFromPoint({self->lastAnchorX, self->lastAnchorY}, MONITOR_DEFAULTTONEAREST);
                self->updateActiveDisplay(mon);
                if (self->open) {
                    self->layoutAndPosition(self->lastAnchorX, self->lastAnchorY, self->lastWorkArea);
                    if (self->animState != ANIM_NONE) self->applyAnimFrame(false);
                    else self->backdrop.placeBehind(h, self->winX, self->winY, self->W, self->H, self->dpi);
                    self->draw();
                }
                return 0;
            }
            case WM_WIFI_UPDATED: {
                self->wlNetworks = self->wl.reti(self->wlState, self->wlOutcome, self->wlOutcomeSsid, self->wlScanning);
                if (self->open) {
                    if (self->page == PAGE_WIFI) {
                        self->layoutAndPosition(self->lastAnchorX, self->lastAnchorY, self->lastWorkArea);
                        if (self->animState != ANIM_NONE) self->applyAnimFrame(false);
                        else self->backdrop.placeBehind(h, self->winX, self->winY, self->W, self->H, self->dpi);
                    }
                    self->draw();
                }
                return 0;
            }
            case WM_TIMER:
                if (w == TIMER_SYNC && self->open) {
                    self->caretTick++;
                    self->syncFastStates();
                    if (self->page == PAGE_AUDIO && self->dragging == DRAG_NONE &&
                        GetTickCount64() - self->lastAudioRefreshMs > 1000) {
                        self->refreshAudioPageData();
                        self->layoutAndPosition(self->lastAnchorX, self->lastAnchorY, self->lastWorkArea);
                        self->backdrop.placeBehind(h, self->winX, self->winY, self->W, self->H, self->dpi);
                    }
                    self->draw();
                }
                return 0;
            case WM_MOUSEMOVE: {
                if (self->animState == ANIM_CLOSING) return 0;
                const float x = (float)GET_X_LPARAM(l);
                const float y = (float)GET_Y_LPARAM(l) - (float)self->currentOffY;
                if (self->dragging == DRAG_BRIGHT) {
                    self->applyBrightnessDrag(x);
                    return 0;
                }
                if (self->dragging == DRAG_VOL) {
                    self->applyVolumeDrag(x);
                    return 0;
                }
                if (self->dragging == DRAG_APP_VOL) {
                    self->applyAppVolumeDrag(self->draggingAppIdx, x);
                    return 0;
                }
                TRACKMOUSEEVENT tm{sizeof(tm), TME_LEAVE, h, 0};
                TrackMouseEvent(&tm);
                int mIdx = -1;
                const Hit nh = self->hitTest(x, y, &mIdx);
                if (nh != self->hoverHit || mIdx != self->hoverMonIdx || mIdx != self->hoverNetIdx || mIdx != self->hoverAudioIdx) {
                    self->hoverHit = nh;
                    self->hoverMonIdx = mIdx;
                    self->hoverNetIdx = mIdx;
                    self->hoverAudioIdx = mIdx;
                    self->draw();
                }
                return 0;
            }
            case WM_MOUSELEAVE:
                if (self->dragging == DRAG_NONE && (self->hoverHit != HIT_NONE || self->pressedHit != HIT_NONE)) {
                    self->hoverHit = HIT_NONE;
                    self->pressedHit = HIT_NONE;
                    self->hoverMonIdx = -1;
                    self->pressedMonIdx = -1;
                    self->hoverNetIdx = -1;
                    self->pressedNetIdx = -1;
                    self->hoverAudioIdx = -1;
                    self->pressedAudioIdx = -1;
                    self->draw();
                }
                return 0;
            case WM_LBUTTONDOWN: {
                if (self->animState == ANIM_CLOSING) return 0;
                const float x = (float)GET_X_LPARAM(l);
                const float y = (float)GET_Y_LPARAM(l) - (float)self->currentOffY;
                int mIdx = -1;
                const Hit hh = self->hitTest(x, y, &mIdx);
                self->pressedHit = hh;
                self->pressedMonIdx = mIdx;
                self->pressedNetIdx = mIdx;
                self->pressedAudioIdx = mIdx;
                if (hh == HIT_BRIGHT_SLIDER || hh == HIT_MON_SLIDER) {
                    self->dragging = DRAG_BRIGHT;
                    self->draggingMonIdx = (hh == HIT_MON_SLIDER) ? mIdx : -1;
                    SetCapture(h);
                    self->applyBrightnessDrag(x);
                } else if (hh == HIT_VOL_SLIDER) {
                    self->dragging = DRAG_VOL;
                    self->draggingMonIdx = -1;
                    SetCapture(h);
                    self->applyVolumeDrag(x);
                } else if (hh == HIT_AUDIO_APP_SLIDER) {
                    self->dragging = DRAG_APP_VOL;
                    self->draggingAppIdx = mIdx;
                    SetCapture(h);
                    self->applyAppVolumeDrag(mIdx, x);
                } else {
                    self->draw();
                }
                return 0;
            }
            case WM_LBUTTONUP: {
                if (self->animState == ANIM_CLOSING) return 0;
                const float x = (float)GET_X_LPARAM(l);
                const float y = (float)GET_Y_LPARAM(l) - (float)self->currentOffY;
                int mIdx = -1;
                if (self->dragging != DRAG_NONE) {
                    self->dragging = DRAG_NONE;
                    self->draggingMonIdx = -1;
                    self->draggingAppIdx = -1;
                    if (GetCapture() == h) ReleaseCapture();
                    self->pressedHit = HIT_NONE;
                    self->pressedMonIdx = -1;
                    self->pressedNetIdx = -1;
                    self->pressedAudioIdx = -1;
                    self->hoverHit = self->hitTest(x, y, &mIdx);
                    self->hoverMonIdx = mIdx;
                    self->hoverNetIdx = mIdx;
                    self->hoverAudioIdx = mIdx;
                    self->draw();
                    return 0;
                }
                const Hit up = self->hitTest(x, y, &mIdx);
                const Hit down = self->pressedHit;
                const int downNet = self->pressedNetIdx;
                const int downAud = self->pressedAudioIdx;
                self->pressedHit = HIT_NONE;
                self->pressedMonIdx = -1;
                self->pressedNetIdx = -1;
                self->pressedAudioIdx = -1;
                const bool sameItem = (up != HIT_WIFI_NET || mIdx == downNet) && (up != HIT_AUDIO_DEV && up != HIT_AUDIO_APP_MUTE || mIdx == downAud);
                if (up != HIT_NONE && up == down && sameItem) {
                    self->handleClick(up, mIdx);
                } else {
                    self->draw();
                }
                return 0;
            }
            case WM_RBUTTONUP: {
                if (self->animState == ANIM_CLOSING) return 0;
                const float x = (float)GET_X_LPARAM(l);
                const float y = (float)GET_Y_LPARAM(l) - (float)self->currentOffY;
                const Hit hh = self->hitTest(x, y);
                if (hh == HIT_WIFI || hh == HIT_WIFI_ARROW) {
                    self->close();
                    ShellExecuteW(nullptr, L"open", L"ms-settings:network-wifi", nullptr, nullptr, SW_SHOWNORMAL);
                } else if (hh == HIT_BT) {
                    self->close();
                    ShellExecuteW(nullptr, L"open", L"ms-settings:bluetooth", nullptr, nullptr, SW_SHOWNORMAL);
                } else if (hh == HIT_DARK_MODE) {
                    self->close();
                    ShellExecuteW(nullptr, L"open", L"ms-settings:colors", nullptr, nullptr, SW_SHOWNORMAL);
                } else if (hh == HIT_NIGHT_LIGHT) {
                    self->close();
                    ShellExecuteW(nullptr, L"open", L"ms-settings:nightlight", nullptr, nullptr, SW_SHOWNORMAL);
                }
                return 0;
            }
            case WM_MOUSEWHEEL: {
                if (self->animState == ANIM_CLOSING) return 0;
                POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                ScreenToClient(h, &pt);
                pt.y -= self->currentOffY;
                if (self->page == PAGE_AUDIO) {
                    int aIdx = -1;
                    const Hit hh = self->hitTest((float)pt.x, (float)pt.y, &aIdx);
                    if (hh == HIT_AUDIO_APP_SLIDER && aIdx >= 0 && aIdx < (int)self->audioApps.size()) {
                        const int step = (GET_WHEEL_DELTA_WPARAM(w) > 0) ? 5 : -5;
                        auto& app = self->audioApps[aIdx];
                        app.volPct = std::clamp(app.volPct + step, 0, 100);
                        if (app.volPct > 0) app.muted = false;
                        self->audioMixer.volume(app.uIdx, app.aIdx, app.volPct / 100.0f);
                        self->draw();
                        return 0;
                    }
                    if (self->audioMaxScroll > 0.5f) {
                        const float delta = (float)GET_WHEEL_DELTA_WPARAM(w) / 120.0f;
                        self->audioScrollY = std::clamp(self->audioScrollY - delta * 36.0f * self->dpi, 0.0f, self->audioMaxScroll);
                        self->layoutAudioItems();
                        self->draw();
                    }
                    return 0;
                }
                if (self->page == PAGE_WIFI) {
                    if (self->wifiMaxScroll > 0.5f) {
                        const float delta = (float)GET_WHEEL_DELTA_WPARAM(w) / 120.0f;
                        self->wifiScrollY = std::clamp(self->wifiScrollY - delta * 36.0f * self->dpi, 0.0f, self->wifiMaxScroll);
                        self->layoutWifiCards();
                        self->draw();
                    }
                    return 0;
                }
                const int step = (GET_WHEEL_DELTA_WPARAM(w) > 0) ? 5 : -5;
                int mIdx = -1;
                const Hit hh = self->hitTest((float)pt.x, (float)pt.y, &mIdx);
                if (hh == HIT_MON_SLIDER && mIdx >= 0 && mIdx < (int)self->displays.size()) {
                    self->setDisplayBrightnessValue(mIdx, self->displays[mIdx].brightness + step);
                    self->draw();
                } else if (hh == HIT_BRIGHT_SLIDER) {
                    self->setDisplayBrightnessValue(self->activeDisplayIdx, self->brightness + step);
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
            case WM_CHAR:
                if (self->animState == ANIM_CLOSING) return 0;
                if (self->isPasswordBoxVisible()) {
                    const wchar_t ch = (wchar_t)w;
                    if (ch == 0x08) { // Backspace
                        if (!self->wifiPassword.empty()) {
                            self->wifiPassword.pop_back();
                            self->caretTick = 0;
                            self->draw();
                        }
                    } else if (ch == 0x0D) { // Enter
                        for (const auto& n : self->wlNetworks) {
                            if (n.ssid == self->selectedSsid) {
                                self->submitWifiPassword(n);
                                break;
                            }
                        }
                    } else if (ch == 0x16) { // Ctrl+V paste
                        if (OpenClipboard(h)) {
                            HANDLE hd = GetClipboardData(CF_UNICODETEXT);
                            if (hd) {
                                if (const wchar_t* s = (const wchar_t*)GlobalLock(hd)) {
                                    for (; *s && self->wifiPassword.size() < 63; ++s) {
                                        if (*s >= 0x20 && *s != L'\r' && *s != L'\n') self->wifiPassword.push_back(*s);
                                    }
                                    GlobalUnlock(hd);
                                    self->caretTick = 0;
                                    self->draw();
                                }
                            }
                            CloseClipboard();
                        }
                    } else if (ch >= 0x20 && self->wifiPassword.size() < 63) {
                        self->wifiPassword.push_back(ch);
                        self->caretTick = 0;
                        self->draw();
                    }
                    return 0;
                }
                break;
            case WM_KEYDOWN:
                if (self->animState == ANIM_CLOSING) return 0;
                if (w == VK_ESCAPE) {
                    if (self->page == PAGE_WIFI && !self->selectedSsid.empty()) {
                        self->selectedSsid.clear();
                        self->wipePassword();
                        self->layoutAndPosition(self->lastAnchorX, self->lastAnchorY, self->lastWorkArea);
                        self->backdrop.placeBehind(h, self->winX, self->winY, self->W, self->H, self->dpi);
                        self->draw();
                    } else if (self->page == PAGE_WIFI) {
                        self->handleClick(HIT_WIFI_BACK);
                    } else if (self->page == PAGE_AUDIO) {
                        self->handleClick(HIT_AUDIO_BACK);
                    } else {
                        self->close();
                    }
                    return 0;
                }
                break;
            case WM_WINDOWPOSCHANGING: {
                auto* wp = (WINDOWPOS*)l;
                if (wp && !(wp->flags & SWP_NOZORDER)) {
                    const HWND ia = self->insertAfterHwnd();
                    if (ia != HWND_TOPMOST) wp->hwndInsertAfter = ia;
                }
                break;
            }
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
