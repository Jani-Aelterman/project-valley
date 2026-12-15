// NextValleyFluidDock - Native C++ Direct3D11/Direct2D/DirectComposition Dock host
// Based on FluidWin's dock engine (MIT License, Copyright (c) 2026 Clooudy),
// integrated into Project Valley (NextValleyDock).

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _USE_MATH_DEFINES
#include <winsock2.h>
#include <ws2ipdef.h>
#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#include "ritmo.h"
#include "taskbar.h"
#include "autostart.h"
#include "updater.h"
#include "dock.h"
#include "menu.h"
#include "ricerca.h"
#include "systray.h"
#include "actioncenter.h"
#include "topbar.h"
#include "settings.h"

namespace {

static const wchar_t* const REG_ROOT = L"SOFTWARE\\NextValleyDock";
static const wchar_t* const MUTEX_NAME = L"Local\\NextValleyFluidDock_Instance";
static const wchar_t* const HOST_CLASS = L"NextValley.FluidDockHost";

static dock::Motore gDock;
static ricerca::Ricerca gSearch;
static systray::Flyout gTray;
static actioncenter::Flyout gActionCenter;
static topbar::Panel gTopPanel;
static settings::Window gSettings;
static HINSTANCE gInst = nullptr;
static bool gShowDock = true;
static bool gDockOk = false;
static HWND gHostWnd = nullptr;
static HWND gParentHwnd = nullptr;
static HWND gTopBgHwnd = nullptr;
static HWND gDockBgHwnd = nullptr;
static HANDLE gParentProc = nullptr;
static HANDLE gCleanExitEvent = nullptr;
static double gFreq = 1.0;

static UINT WM_TASKBAR_CREATED = 0;
static UINT WM_NVD_RELOAD_SETTINGS = 0;
static UINT WM_NVD_QUIT = 0;
static UINT WM_NVD_OPEN_SETTINGS = 0;
static UINT WM_NVD_EXIT_APP = 0;
static UINT WM_NVD_POSITION_CHANGED = 0;
static UINT WM_NVD_TOGGLE_TRAY = 0;
static UINT WM_NVD_TRAY_CLOSED = 0;
static UINT WM_NVD_TOGGLE_ACTION_CENTER = 0;
static UINT WM_NVD_ACTION_CENTER_CLOSED = 0;
static UINT WM_NVD_SYNC_TOP_BACKDROP = 0;
static UINT WM_NVD_SYNC_DOCK_BACKDROP = 0;
static UINT WM_NVD_RAISE_OVERLAYS = 0;
static const UINT WM_NVD_OPEN_LAUNCHER = WM_APP + 5;

static void postBackdropSync(UINT msg, int x, int y, int w, int h) {
    if (!gParentHwnd || !IsWindow(gParentHwnd) || !msg) return;
    WPARAM wp = (WPARAM)(((uint64_t)(uint32_t)(int32_t)x << 32) | (uint32_t)(int32_t)y);
    LPARAM lp = (LPARAM)(((uint64_t)(uint32_t)(int32_t)w << 32) | (uint32_t)(int32_t)h);
    PostMessageW(gParentHwnd, msg, wp, lp);
}
static const UINT WM_NVD_OPEN_SEARCH = WM_APP + 8;
static const UINT WM_NVD_HOTKEY_ACTION_CENTER = WM_APP + 9;
static const UINT WM_NVD_HOTKEY_WINX = WM_APP + 10;
static const UINT WM_NVD_UPDATE_EVENT = WM_APP + 11;

static std::wstring gStartupExePath;
static std::wstring gCurrentVersion;
static bool gUpdateDryRun = false;
static updater::ToastWindow gUpdateToast;
static std::mutex gUpdateMutex;
static updater::ReleaseInfo gLatestRelease;
static std::wstring gUpdateError;
static std::atomic<bool> gUpdateBusy{false};
static HANDLE gUpdateThread = nullptr;

static std::wstring updLoc(const wchar_t* nl, const wchar_t* en) {
    return (testi::attuale() == testi::NEDERLANDS) ? nl : en;
}

static bool spawnUpdateWorker(LPTHREAD_START_ROUTINE fn, LPVOID param = nullptr) {
    if (gUpdateThread) {
        CloseHandle(gUpdateThread);
        gUpdateThread = nullptr;
    }
    gUpdateThread = CreateThread(nullptr, 0, fn, param, 0, nullptr);
    return gUpdateThread != nullptr;
}

static void startUpdateCheck(bool userInitiated) {
    if (gUpdateBusy.exchange(true)) {
        if (userInitiated) {
            gSettings.setUpdateStatus(settings::Window::UPD_CHECKING,
                                      updLoc(L"Controle is al bezig…", L"Update check already in progress…"));
        }
        return;
    }
    if (userInitiated) {
        gSettings.setUpdateStatus(settings::Window::UPD_CHECKING,
                                  updLoc(L"Controleren op GitHub Releases…", L"Checking GitHub Releases…"));
    }
    auto* worker = +[](LPVOID param) -> DWORD {
        const bool manual = (param != nullptr);
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        updater::ReleaseInfo rel;
        int httpStatus = 0;
        if (updater::checkLatestRelease(rel, &httpStatus)) {
            if (updater::isNewerVersion(rel.version, gCurrentVersion)) {
                {
                    std::lock_guard<std::mutex> lock(gUpdateMutex);
                    gLatestRelease = std::move(rel);
                }
                PostMessageW(gHostWnd, WM_NVD_UPDATE_EVENT, 1, manual ? 1 : 0);
            } else {
                PostMessageW(gHostWnd, WM_NVD_UPDATE_EVENT, 2, manual ? 1 : 0);
            }
        } else {
            {
                std::lock_guard<std::mutex> lock(gUpdateMutex);
                if (httpStatus == 404) {
                    gUpdateError = updLoc(L"Nog geen releases gepubliceerd op GitHub.",
                                          L"No releases published on GitHub yet.");
                } else {
                    gUpdateError = updLoc(L"Kan GitHub niet bereiken.",
                                          L"Could not reach GitHub Releases.");
                }
            }
            PostMessageW(gHostWnd, WM_NVD_UPDATE_EVENT, 3, manual ? 1 : 0);
        }
        gUpdateBusy.store(false);
        CoUninitialize();
        return 0;
    };
    if (!spawnUpdateWorker(worker, userInitiated ? (LPVOID)1 : nullptr)) {
        gUpdateBusy.store(false);
        if (userInitiated) {
            gSettings.setUpdateStatus(settings::Window::UPD_ERROR,
                                      updLoc(L"Kan updatecontrole niet starten.", L"Failed to start update check."));
        }
    }
}

static void startUpdateDownload() {
    if (gUpdateBusy.exchange(true)) {
        const std::wstring msg = updLoc(L"Er is al een update-actie bezig.", L"An update operation is already running.");
        gUpdateToast.setError(msg);
        gSettings.setUpdateStatus(settings::Window::UPD_ERROR, msg);
        return;
    }
    gSettings.setUpdateStatus(settings::Window::UPD_DOWNLOADING,
                              updLoc(L"Downloaden… 0%", L"Downloading… 0%"), L"", 0);
    auto* worker = +[](LPVOID) -> DWORD {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        updater::ReleaseInfo rel;
        {
            std::lock_guard<std::mutex> lock(gUpdateMutex);
            rel = gLatestRelease;
        }
        std::wstring err;
        int lastStep = -1;
        const bool ok = updater::installRelease(rel, gStartupExePath, err, [&](double x) {
            const int pctMilli = (int)std::lround(std::clamp(x, 0.0, 1.0) * 1000.0);
            if (pctMilli / 10 != lastStep / 10) {
                lastStep = pctMilli;
                if (gHostWnd) PostMessageW(gHostWnd, WM_NVD_UPDATE_EVENT, 4, pctMilli);
            }
        }, gUpdateDryRun);
        if (!ok) {
            std::lock_guard<std::mutex> lock(gUpdateMutex);
            gUpdateError = err;
        }
        if (gHostWnd) PostMessageW(gHostWnd, WM_NVD_UPDATE_EVENT, ok ? 5 : 6, 0);
        gUpdateBusy.store(false);
        CoUninitialize();
        return 0;
    };
    if (!spawnUpdateWorker(worker)) {
        gUpdateBusy.store(false);
        const std::wstring msg = updLoc(L"Kan download niet starten.", L"Failed to start download.");
        gUpdateToast.setError(msg);
        gSettings.setUpdateStatus(settings::Window::UPD_ERROR, msg, L"", 0, true);
    }
}

static void openSettingsWindow() {
    gSettings.open(gInst);
}

// FluidWin low-level keyboard hook for:
// 1) Win-key -> Dock Start Menu replacement (when DockStartMenu is ON)
// 2) Customizable Search shortcut (default Alt + Space, when SearchEnabled is ON)
// 3) Win + A -> Valley Action Center replacement (when UseCustomActionCenter is ON)
// Dedicated time-critical thread + UI heartbeat + 15s auto-rehook + FluidWin 0xE8 mask key
// so Alt+Space never triggers the window system menu and Win shortcuts never trigger OEM Start.
static std::atomic<bool> gUseDockStartMenu{true};
static std::atomic<bool> gSearchEnabled{true};
static std::atomic<bool> gSearchEdgeGlow{true};
static std::atomic<DWORD> gSearchMods{1};          // MOD_ALT=1, MOD_CONTROL=2, MOD_SHIFT=4, MOD_WIN=8
static std::atomic<DWORD> gSearchVk{VK_SPACE};     // default Space
static std::atomic<bool> gUseCustomActionCenter{true};
static std::atomic<bool> gRecordingShortcut{false};
static std::atomic<ULONGLONG> gHeartbeat{0};
static HHOOK gKeyHook = nullptr;
static HANDLE gKeyThread = nullptr;
static DWORD gKeyThreadId = 0;
static bool gWinDown = false;
static bool gWinWithOther = false;
static bool gWinMask = false;
static bool gAltMask = false;
static DWORD gCapturedVk = 0;

static bool uiAlive() {
    return GetTickCount64() - gHeartbeat.load(std::memory_order_relaxed) < 1000;
}

static LRESULT CALLBACK onLowLevelKey(int code, WPARAM w, LPARAM l) {
    if (code == HC_ACTION && !gRecordingShortcut.load(std::memory_order_relaxed)) {
        const KBDLLHOOKSTRUCT* k = (const KBDLLHOOKSTRUCT*)l;
        if (!(k->flags & LLKHF_INJECTED)) {
            const bool isWin = k->vkCode == VK_LWIN || k->vkCode == VK_RWIN;
            const bool isAlt = k->vkCode == VK_LMENU || k->vkCode == VK_RMENU || k->vkCode == VK_MENU;
            const bool isCtrl = k->vkCode == VK_LCONTROL || k->vkCode == VK_RCONTROL || k->vkCode == VK_CONTROL;
            const bool isShift = k->vkCode == VK_LSHIFT || k->vkCode == VK_RSHIFT || k->vkCode == VK_SHIFT;
            const bool isDown = (w == WM_KEYDOWN || w == WM_SYSKEYDOWN);
            const bool alive = uiAlive();

            // Swallow key-up of an intercepted shortcut trigger key
            if (gCapturedVk && k->vkCode == gCapturedVk) {
                if (!isDown) gCapturedVk = 0;
                return 1;
            }

            // Mask Alt release after swallowing an Alt-based shortcut (e.g. Alt+Space) so the active app's menu bar isn't focused
            if (gAltMask && !isDown && isAlt) {
                gAltMask = false;
                INPUT in[3]{};
                for (auto& i : in) i.type = INPUT_KEYBOARD;
                in[0].ki.wVk = 0xE8;
                in[1].ki.wVk = 0xE8;
                in[1].ki.dwFlags = KEYEVENTF_KEYUP;
                in[2].ki.wVk = (WORD)k->vkCode;
                in[2].ki.dwFlags = KEYEVENTF_KEYUP | (k->vkCode == VK_RMENU ? KEYEVENTF_EXTENDEDKEY : 0);
                SendInput(3, in, sizeof(INPUT));
                return 1;
            }

            // Check customizable Search shortcut (default Alt + Space) and Win + A (Valley Action Center)
            if (isDown && !isWin && !isAlt && !isCtrl && !isShift && alive && gHostWnd) {
                DWORD curMods = 0;
                if ((k->flags & LLKHF_ALTDOWN) || (GetAsyncKeyState(VK_MENU) & 0x8000)) curMods |= 1;
                if (GetAsyncKeyState(VK_CONTROL) & 0x8000) curMods |= 2;
                if (GetAsyncKeyState(VK_SHIFT) & 0x8000) curMods |= 4;
                if (gWinDown || (GetAsyncKeyState(VK_LWIN) & 0x8000) || (GetAsyncKeyState(VK_RWIN) & 0x8000)) curMods |= 8;

                if (gSearchEnabled.load(std::memory_order_relaxed)) {
                    const DWORD wantVk = gSearchVk.load(std::memory_order_relaxed);
                    const DWORD wantMods = gSearchMods.load(std::memory_order_relaxed);
                    if (wantVk && wantMods && k->vkCode == wantVk && curMods == wantMods) {
                        gCapturedVk = wantVk;
                        if (wantMods & 1) gAltMask = true;
                        if (wantMods & 8) { gWinWithOther = true; gWinMask = true; }
                        PostMessageW(gHostWnd, WM_NVD_OPEN_SEARCH, 0, 0);
                        return 1;
                    }
                }

                // Pure Win + A -> toggle Next Valley Action Center when UseCustomActionCenter is enabled
                if (k->vkCode == 'A' && curMods == 8 && gUseCustomActionCenter.load(std::memory_order_relaxed)) {
                    gCapturedVk = 'A';
                    gWinWithOther = true;
                    gWinMask = true;
                    PostMessageW(gHostWnd, WM_NVD_HOTKEY_ACTION_CENTER, 0, 0);
                    return 1;
                }

                // Pure Win + X -> open Windows 11 Quick Link menu above dock Start button
                if (k->vkCode == 'X' && curMods == 8 && gUseDockStartMenu.load(std::memory_order_relaxed) && gDockOk) {
                    gCapturedVk = 'X';
                    gWinWithOther = true;
                    gWinMask = true;
                    PostMessageW(gHostWnd, WM_NVD_HOTKEY_WINX, 0, 0);
                    return 1;
                }
            }

            // Track Win key for both Win-based Search shortcuts (masking) and standalone Win -> Dock Start Menu
            if (isWin && isDown) {
                if (!gWinDown) {
                    gWinDown = true;
                    gWinWithOther = false;
                    gWinMask = false;
                }
            } else if (isWin) {
                const bool solo = gWinDown && !gWinWithOther;
                gWinDown = false;
                if (gWinMask) {
                    gWinMask = false;
                    INPUT in[3]{};
                    for (auto& i : in) i.type = INPUT_KEYBOARD;
                    in[0].ki.wVk = 0xE8;
                    in[1].ki.wVk = 0xE8;
                    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
                    in[2].ki.wVk = (WORD)k->vkCode;
                    in[2].ki.dwFlags = KEYEVENTF_KEYUP | KEYEVENTF_EXTENDEDKEY;
                    SendInput(3, in, sizeof(INPUT));
                    return 1;
                }
                if (solo && gUseDockStartMenu.load(std::memory_order_relaxed) && gDockOk && gHostWnd && alive) {
                    INPUT in[3]{};
                    for (auto& i : in) i.type = INPUT_KEYBOARD;
                    in[0].ki.wVk = 0xE8;
                    in[1].ki.wVk = 0xE8;
                    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
                    in[2].ki.wVk = (WORD)k->vkCode;
                    in[2].ki.dwFlags = KEYEVENTF_KEYUP | KEYEVENTF_EXTENDEDKEY;
                    SendInput(3, in, sizeof(INPUT));
                    PostMessageW(gHostWnd, WM_NVD_OPEN_LAUNCHER, 0, 0);
                    return 1;
                }
            } else if (gWinDown) {
                gWinWithOther = true;
            }
        }
    }
    return CallNextHookEx(nullptr, code, w, l);
}

static DWORD WINAPI keyboardHookThread(LPVOID) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    gKeyHook = SetWindowsHookExW(WH_KEYBOARD_LL, onLowLevelKey, GetModuleHandleW(nullptr), 0);
    const UINT_PTR rehookTimer = SetTimer(nullptr, 0, 15000, nullptr);
    MSG m{};
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (m.message == WM_TIMER && m.wParam == rehookTimer && !gWinDown && !gAltMask && !gWinMask && !gCapturedVk) {
            if (gKeyHook) UnhookWindowsHookEx(gKeyHook);
            gKeyHook = SetWindowsHookExW(WH_KEYBOARD_LL, onLowLevelKey, GetModuleHandleW(nullptr), 0);
        }
    }
    if (rehookTimer) KillTimer(nullptr, rehookTimer);
    if (gKeyHook) { UnhookWindowsHookEx(gKeyHook); gKeyHook = nullptr; }
    return 0;
}

static double nowSeconds() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / gFreq;
}

static DWORD readRegDword(const wchar_t* name, DWORD defVal) {
    DWORD val = defVal;
    DWORD sz = sizeof(val);
    if (RegGetValueW(HKEY_CURRENT_USER, REG_ROOT, name, RRF_RT_REG_DWORD, nullptr, &val, &sz) == ERROR_SUCCESS) {
        return val;
    }
    return defVal;
}

static void writeRegDword(const wchar_t* name, DWORD val) {
    RegSetKeyValueW(HKEY_CURRENT_USER, REG_ROOT, name, REG_DWORD, &val, sizeof(val));
}

static std::wstring readRegString(const wchar_t* name, const wchar_t* defVal) {
    wchar_t buf[256] = L"";
    DWORD sz = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, REG_ROOT, name, RRF_RT_REG_SZ, nullptr, buf, &sz) == ERROR_SUCCESS) {
        return std::wstring(buf);
    }
    return defVal ? std::wstring(defVal) : std::wstring();
}

static bool isAppWindow(HWND h) {
    if (!h || !IsWindowVisible(h)) return false;
    LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
    if (ex & WS_EX_TOOLWINDOW) return false;
    if (GetWindow(h, GW_OWNER) && !(ex & WS_EX_APPWINDOW)) return false;
    LONG_PTR st = GetWindowLongPtrW(h, GWL_STYLE);
    return (st & WS_CAPTION) != 0;
}

static const char* gFullscreenReason = "";

static bool isFullscreenActive() {
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (pid == GetCurrentProcessId()) return false;
    wchar_t cls[64] = L"";
    GetClassNameW(fg, cls, 64);
    if (!wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW") || !wcscmp(cls, L"Shell_TrayWnd")) return false;

    RECT r{};
    GetWindowRect(fg, &r);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT& m = mi.rcMonitor;
    const bool coversAll = r.left <= m.left && r.top <= m.top && r.right >= m.right && r.bottom >= m.bottom;
    const bool zoomedApp = IsZoomed(fg) && isAppWindow(fg);

    QUERY_USER_NOTIFICATION_STATE s{};
    if (SUCCEEDED(SHQueryUserNotificationState(&s))) {
        if (s == QUNS_RUNNING_D3D_FULL_SCREEN) { gFullscreenReason = "d3d"; return true; }
        if (s == QUNS_PRESENTATION_MODE) { gFullscreenReason = "presentation"; return true; }
        if (s == QUNS_BUSY && coversAll && !zoomedApp) { gFullscreenReason = "busy"; return true; }
    }
    if (isAppWindow(fg) || !coversAll) return false;
    gFullscreenReason = "borderless";
    return true;
}

static bool isFullscreenOnPrimary() {
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (pid == GetCurrentProcessId()) return false;
    wchar_t cls[64] = L"";
    GetClassNameW(fg, cls, 64);
    if (!wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW") || !wcscmp(cls, L"Shell_TrayWnd")) return false;

    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST), &mi)) return false;
    if (!(mi.dwFlags & MONITORINFOF_PRIMARY)) return false;

    RECT r{};
    GetWindowRect(fg, &r);
    const RECT& m = mi.rcMonitor;
    const bool coversAll = r.left <= m.left && r.top <= m.top && r.right >= m.right && r.bottom >= m.bottom;
    const bool zoomedApp = IsZoomed(fg) && isAppWindow(fg);

    QUERY_USER_NOTIFICATION_STATE s{};
    if (SUCCEEDED(SHQueryUserNotificationState(&s))) {
        if (s == QUNS_RUNNING_D3D_FULL_SCREEN) return true;
        if (s == QUNS_PRESENTATION_MODE) return true;
        if (s == QUNS_BUSY && coversAll && !zoomedApp) return true;
    }
    return !isAppWindow(fg) && coversAll;
}

static std::wstring toLowerW(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

static const std::unordered_set<std::wstring>& knownGames() {
    static std::unordered_set<std::wstring> list;
    static ULONGLONG lastRead = 0;
    if (lastRead && GetTickCount64() - lastRead < 60000) return list;
    lastRead = GetTickCount64();
    list.clear();
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"System\\GameConfigStore\\Children", 0, KEY_READ, &key) == ERROR_SUCCESS) {
        for (DWORD i = 0; i < 2000; i++) {
            wchar_t name[128];
            DWORD ln = 128;
            if (RegEnumKeyExW(key, i, name, &ln, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
            wchar_t path[MAX_PATH * 2] = L"";
            DWORD sz = sizeof(path) - sizeof(wchar_t);
            if (RegGetValueW(key, name, L"MatchedExeFullPath", RRF_RT_REG_SZ, nullptr, path, &sz) == ERROR_SUCCESS) {
                const wchar_t* slash = wcsrchr(path, L'\\');
                list.insert(toLowerW(slash ? slash + 1 : path));
            }
        }
        RegCloseKey(key);
    }
    return list;
}

static std::wstring processExeName(DWORD pid) {
    static DWORD lastPid = 0;
    static std::wstring lastName;
    if (pid == lastPid) return lastName;
    lastPid = pid;
    lastName.clear();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return lastName;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (pe.th32ProcessID == pid) {
            lastName = toLowerW(pe.szExeFile);
            break;
        }
    }
    CloseHandle(snap);
    return lastName;
}

static bool isFullscreenGame() {
    if (!strcmp(gFullscreenReason, "d3d")) return true;
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    if (!pid) return false;
    const std::wstring name = processExeName(pid);
    return !name.empty() && knownGames().count(name) > 0;
}

static void applyLanguageSetting() {
    const std::wstring lang = readRegString(L"Language", L"Default");
    int target = testi::predefinita();
    if (!_wcsicmp(lang.c_str(), L"nl-NL")) target = testi::NEDERLANDS;
    else if (!_wcsicmp(lang.c_str(), L"en-US")) target = testi::INGLESE;
    else if (!_wcsicmp(lang.c_str(), L"it-IT")) target = testi::ITALIANO;
    else if (!_wcsicmp(lang.c_str(), L"de-DE")) target = testi::TEDESCO;
    else if (!_wcsicmp(lang.c_str(), L"fr-FR")) target = testi::FRANCESE;
    else if (!_wcsicmp(lang.c_str(), L"es-ES")) target = testi::SPAGNOLO;

    if (testi::lingua().load() != target) {
        testi::lingua().store(target);
        if (gDockOk) gDock.linguaCambiata();
    }
}

static void applySettings(bool initial = false) {
    applyLanguageSetting();

    const int pos = (int)readRegDword(L"DockPosition", 0);
    const bool autoHide = readRegDword(L"DockAutoHide", 1) != 0;
    const bool reserveSpace = readRegDword(L"DockReserveSpace", 0) != 0;
    const int iconSize = (int)readRegDword(L"DockIconSize", 42);
    const int iconSpacing = (int)readRegDword(L"DockIconSpacing", 6);
    const bool showPreviews = readRegDword(L"DockShowPreviews", 1) != 0;
    const bool showMediaPlayer = readRegDword(L"DockShowMediaPlayer", 1) != 0;
    const int blur = (int)readRegDword(L"DockGlassBlur", 56);
    const int opacity = (int)readRegDword(L"DockGlassOpacity", 62);
    const int saturation = (int)readRegDword(L"DockGlassSaturation", 145);
    const int edgeLight = (int)readRegDword(L"DockGlassEdgeLight", 15);
    dockglass::params() = {blur, opacity, saturation, edgeLight};
    const int corners = (int)readRegDword(L"DockCorners", 0);
    const bool multiMon = readRegDword(L"DockMultiMonitor", 1) != 0;
    const bool useDockStartMenu = readRegDword(L"DockStartMenu", 1) != 0;
    gUseDockStartMenu.store(useDockStartMenu, std::memory_order_relaxed);
    gSearchEnabled.store(readRegDword(L"SearchEnabled", 1) != 0, std::memory_order_relaxed);
    gSearchEdgeGlow.store(readRegDword(L"SearchEdgeGlow", 1) != 0, std::memory_order_relaxed);
    gSearchMods.store(readRegDword(L"SearchShortcutModifiers", 1), std::memory_order_relaxed);
    gSearchVk.store(readRegDword(L"SearchShortcutKey", VK_SPACE), std::memory_order_relaxed);
    gUseCustomActionCenter.store(readRegDword(L"UseCustomActionCenter", 1) != 0, std::memory_order_relaxed);

    const bool wantDock = readRegDword(L"ShowDock", 1) != 0;
    const bool wantHideTaskbar = readRegDword(L"HideTaskbar", 0) != 0;
    const bool shouldHideTaskbar = wantDock && wantHideTaskbar;
    if (shouldHideTaskbar && !taskbar::isHidden()) {
        taskbar::hide();
    } else if (!shouldHideTaskbar && taskbar::isHidden()) {
        taskbar::show();
    }

    const std::wstring theme = readRegString(L"Theme", L"System");
    int themeMode = 0;
    if (!_wcsicmp(theme.c_str(), L"Light")) themeMode = 1;
    else if (!_wcsicmp(theme.c_str(), L"Dark")) themeMode = 2;
    menu::temaModo() = themeMode;
    vetro::temaModo() = themeMode;

    if (raggio::stile() != corners) {
        raggio::stile() = corners;
        if (!initial) {
            raggio::riapplica();
            if (gDockOk) gDock.impostaAngoli();
        }
    }

    if (initial) {
        gDock.altriSchermi = multiMon;
        gDock.usaLauncherDock = useDockStartMenu;
        gDock.mostraMediaNelDock = showMediaPlayer;
        gDock.impostaLato(pos);
        gDock.impostaLatoIcone(iconSize);
        gDock.impostaDistanzaIcone(iconSpacing);
        gDock.impostaTema(themeMode);
        return;
    }

    if (!initial) {
        const bool wantDock = readRegDword(L"ShowDock", 1) != 0;
        if (wantDock != gShowDock) {
            gSettings.destroy();
            gTopPanel.destroy();
            PostQuitMessage(2);
            return;
        }
    }

    if (gDockOk) {
        gDock.impostaOraNelDock(false);
        gDock.impostaLauncherDock(useDockStartMenu);
        gDock.impostaMediaNelDock(showMediaPlayer);
        gDock.impostaLato(pos);
        gDock.impostaAutoNascondi(autoHide);
        gDock.impostaSpazio(reserveSpace);
        gDock.impostaAltriSchermi(multiMon);
        gDock.impostaAnteprime(showPreviews);
        gDock.impostaLatoIcone(iconSize);
        gDock.impostaDistanzaIcone(iconSpacing);
        gDock.impostaMateriale(blur, opacity, saturation, edgeLight);
        gDock.impostaTema(themeMode);
    }
    gTray.refreshGlass();
    gActionCenter.refreshGlass();
    if (gTopPanel.handle()) gTopPanel.reloadSettings();
    gSettings.refreshAppearance();
}

static bool needsFrame() {
    return (gDockOk && gDock.serveFotogramma()) || gTopPanel.isAnimating() || gActionCenter.isAnimating() || gTray.isAnimating() || gSettings.isAnimating();
}

static HMONITOR monitorDelRitmo() {
    if (gDockOk && gDock.serveFotogramma() && gDock.monitorAttuale()) return gDock.monitorAttuale();
    if (gTopPanel.isAnimating()) return MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    POINT p{};
    GetCursorPos(&p);
    return MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
}

static void renderFrame() {
    gHeartbeat.store(GetTickCount64(), std::memory_order_relaxed);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    const HMONITOR mr = monitorDelRitmo();
    double perLento = 0;
    const bool lento = mr && ritmo::piuLento(mr, &perLento) && ritmo::aspettaVBlank(mr);
    const double t = nowSeconds();
    bool waited = lento;
    if (gDockOk && gDock.serveFotogramma()) {
        gDock.disegna(t, !waited);
        waited = true;
    }
    if (gTopPanel.isAnimating()) {
        gTopPanel.stepAnimation(t);
    }
    if (gActionCenter.isAnimating()) {
        gActionCenter.stepAnimation(t);
    }
    if (gTray.isAnimating()) {
        gTray.stepAnimation(t);
    }
    if (gSettings.isAnimating()) {
        gSettings.stepAnimation(t);
    }
    if (!waited) DwmFlush();
    if (!needsFrame()) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
    if (gDockOk && gDock.perso) {
        // GPU device lost: exit cleanly so NextValleyDock can restart us
        PostQuitMessage(2);
    }
}

static void CALLBACK onWinEvent(HWINEVENTHOOK, DWORD ev, HWND h, LONG idObj, LONG idChild, DWORD, DWORD) {
    if (idObj != OBJID_WINDOW || idChild != CHILDID_SELF || !h) return;
    if (h == gTopBgHwnd || h == gDockBgHwnd) return;
    if (ev == EVENT_SYSTEM_FOREGROUND) {
        gTopPanel.onForegroundChanged(h);
    }
    if (!gDockOk) return;
    switch (ev) {
        case EVENT_SYSTEM_FOREGROUND:
        case EVENT_OBJECT_SHOW:
            if (GetAncestor(h, GA_ROOT) == h) {
                gDock.segnaCambiamento();
                gDock.controllaFinestre();
            }
            break;
        case EVENT_OBJECT_DESTROY:
        case EVENT_OBJECT_HIDE:
        case EVENT_OBJECT_CLOAKED:
        case EVENT_OBJECT_UNCLOAKED:
            if (GetAncestor(h, GA_ROOT) == h) {
                gDock.segnaCambiamento();
            }
            break;
        case EVENT_OBJECT_LOCATIONCHANGE:
            if (h == GetForegroundWindow()) {
                gDock.controllaFinestre();
            }
            break;
    }
}

static LRESULT CALLBACK hostWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NVD_RELOAD_SETTINGS && WM_NVD_RELOAD_SETTINGS) {
        applySettings(false);
        return 0;
    }
    if (m == WM_NVD_RAISE_OVERLAYS && WM_NVD_RAISE_OVERLAYS) {
        if (gTopPanel.handle() && IsWindowVisible(gTopPanel.handle())) {
            SetWindowPos(gTopPanel.handle(), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        if (gDockOk) gDock.portaIconeInCima();
        return 0;
    }
    if (m == WM_NVD_TOGGLE_TRAY && WM_NVD_TOGGLE_TRAY) {
        if (gActionCenter.isOpen()) {
            gActionCenter.close();
            gTopPanel.setActionCenterOpen(false);
        }
        gTray.toggle((int)(intptr_t)w, (int)(intptr_t)l);
        gTopPanel.setTrayOpen(gTray.isOpen());
        return 0;
    }
    if (m == WM_NVD_TOGGLE_ACTION_CENTER && WM_NVD_TOGGLE_ACTION_CENTER) {
        if (gTray.isOpen()) {
            gTray.close();
            gTopPanel.setTrayOpen(false);
        }
        gActionCenter.toggle((int)(intptr_t)w, (int)(intptr_t)l);
        gTopPanel.setActionCenterOpen(gActionCenter.isOpen());
        return 0;
    }
    if (m == WM_NVD_OPEN_SETTINGS && WM_NVD_OPEN_SETTINGS) {
        openSettingsWindow();
        return 0;
    }
    if (m == WM_NVD_QUIT && WM_NVD_QUIT) {
        gSettings.destroy();
        gTray.close(true);
        gActionCenter.close(true);
        gTopPanel.destroy();
        if (gSearch.aperta()) gSearch.chiudi(false);
        PostQuitMessage(0);
        return 0;
    }
    if (m == WM_TASKBAR_CREATED && WM_TASKBAR_CREATED) {
        if (taskbar::isHidden()) taskbar::enforceHidden();
        if (gDockOk) gDock.explorerRiavviato();
        return 0;
    }
    if (m == WM_NVD_OPEN_LAUNCHER) {
        if (gSearch.aperta()) gSearch.chiudi(false);
        if (gDockOk && gUseDockStartMenu.load(std::memory_order_relaxed)) {
            gDock.apriLauncher();
        }
        return 0;
    }
    if (m == WM_NVD_OPEN_SEARCH) {
        if (gSearchEnabled.load(std::memory_order_relaxed)) {
            gSearch.apri();
        }
        return 0;
    }
    if (m == WM_NVD_HOTKEY_ACTION_CENTER) {
        if (!gUseCustomActionCenter.load(std::memory_order_relaxed)) return 0;
        if (gSearch.aperta()) gSearch.chiudi(false);
        if (gTray.isOpen()) {
            gTray.close();
            gTopPanel.setTrayOpen(false);
        }
        int ax = 0, ay = 0;
        if (!gTopPanel.actionCenterAnchor(ax, ay)) {
            HMONITOR mon = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            GetMonitorInfoW(mon, &mi);
            float dpi = 1.0f;
            if (HMODULE sh = GetModuleHandleW(L"shcore.dll") ? GetModuleHandleW(L"shcore.dll") : LoadLibraryW(L"shcore.dll")) {
                typedef HRESULT(WINAPI* Fn)(HMONITOR, int, UINT*, UINT*);
                if (auto fn = (Fn)GetProcAddress(sh, "GetDpiForMonitor")) {
                    UINT dx = 96, dy = 96;
                    if (SUCCEEDED(fn(mon, 0, &dx, &dy))) dpi = dx / 96.0f;
                }
            }
            ax = mi.rcWork.right - (int)std::lround(180.0f * dpi);
            ay = mi.rcWork.top + (int)std::lround(8.0f * dpi);
        }
        gActionCenter.toggle(ax, ay);
        gTopPanel.setActionCenterOpen(gActionCenter.isOpen());
        return 0;
    }
    if (m == WM_NVD_HOTKEY_WINX) {
        if (gSearch.aperta()) gSearch.chiudi(false);
        if (gTray.isOpen()) {
            gTray.close();
            gTopPanel.setTrayOpen(false);
        }
        if (gActionCenter.isOpen()) {
            gActionCenter.close();
            gTopPanel.setActionCenterOpen(false);
        }
        if (gDockOk) gDock.apriMenuWinX();
        return 0;
    }
    if (m == WM_NVD_UPDATE_EVENT) {
        if (w == 1) {
            updater::ReleaseInfo rel;
            {
                std::lock_guard<std::mutex> lock(gUpdateMutex);
                rel = gLatestRelease;
            }
            gUpdateToast.showAvailable(rel, gCurrentVersion);
            gSettings.setUpdateStatus(settings::Window::UPD_AVAILABLE,
                                      updLoc(L"Nieuwe versie beschikbaar: v", L"New version available: v") + rel.version,
                                      rel.version, 0, false);
        } else if (w == 2) {
            if (l != 0) {
                gSettings.setUpdateStatus(settings::Window::UPD_UP_TO_DATE,
                                          updLoc(L"Je gebruikt de nieuwste versie (", L"You're up to date (") + gCurrentVersion + L").");
            }
        } else if (w == 3) {
            if (l != 0) {
                std::wstring err;
                {
                    std::lock_guard<std::mutex> lock(gUpdateMutex);
                    err = gUpdateError;
                }
                gSettings.setUpdateStatus(settings::Window::UPD_ERROR, err, L"", 0, false);
            }
        } else if (w == 4) {
            const double frac = (double)l / 1000.0;
            const int pct = (int)std::lround(frac * 100.0);
            gUpdateToast.setProgress(frac);
            gSettings.setUpdateStatus(settings::Window::UPD_DOWNLOADING,
                                      updLoc(L"Downloaden… ", L"Downloading… ") + std::to_wstring(pct) + L"%",
                                      L"", pct, false);
        } else if (w == 5) {
            gUpdateToast.setDone();
            gSettings.setUpdateStatus(settings::Window::UPD_READY_RESTART,
                                      updLoc(L"Geïnstalleerd. Herstarten…", L"Installed. Restarting…"),
                                      L"", 100, false);
            SetTimer(h, 4, 900, nullptr);
        } else if (w == 6) {
            std::wstring err;
            {
                std::lock_guard<std::mutex> lock(gUpdateMutex);
                err = gUpdateError;
            }
            gUpdateToast.setError(err);
            gSettings.setUpdateStatus(settings::Window::UPD_ERROR, err, L"", 0, true);
        }
        return 0;
    }
    if (m == WM_TIMER && w == 3) {
        KillTimer(h, 3);
        if (readRegDword(L"AutoCheckUpdates", 1) != 0) {
            startUpdateCheck(false);
        }
        return 0;
    }
    if (m == WM_TIMER && w == 4) {
        KillTimer(h, 4);
        gUpdateToast.hideAnimated();
        SetTimer(h, 5, 260, nullptr);
        return 0;
    }
    if (m == WM_TIMER && w == 5) {
        KillTimer(h, 5);
        if (!gUpdateDryRun) {
            gSettings.destroy();
            gTopPanel.destroy();
            PostQuitMessage(2);
        }
        return 0;
    }
    if (m == WM_TIMER && w == 2) {
        gHeartbeat.store(GetTickCount64(), std::memory_order_relaxed);
        return 0;
    }
    if (m == WM_TIMER && w == 1) {
        if (gParentProc && WaitForSingleObject(gParentProc, 0) != WAIT_TIMEOUT) {
            PostQuitMessage(0);
            return 0;
        }
        taskbar::enforceHidden();
        const bool fs = isFullscreenActive();
        gTopPanel.setFullscreenHidden(isFullscreenOnPrimary());
        if (gDockOk) {
            const int tipo = fs ? (isFullscreenGame() ? 2 : 1) : 0;
            gDock.schermoIntero(tipo);
            gDock.controllaFinestre();
            gDock.timer();
            if (gDock.scalaCambiata()) {
                gTopPanel.destroy();
                PostQuitMessage(2); // DPI changed: parent will restart dock
                return 0;
            }
        }
        return 0;
    }
    if (m == WM_DISPLAYCHANGE) {
        ritmo::rileggi();
        return 0;
    }
    if (m == WM_CLOSE || m == WM_ENDSESSION) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    {
        int argc = 0;
        wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        DWORD guardianPid = 0;
        bool runService = false;
        bool runSetAutostart = false;
        int asMode = 0, asElev = 0;
        for (int i = 1; argv && i < argc; i++) {
            if (!wcscmp(argv[i], L"--guardian") && i + 1 < argc) {
                guardianPid = wcstoul(argv[++i], nullptr, 10);
                break;
            } else if (!wcscmp(argv[i], L"--service")) {
                runService = true;
                break;
            } else if (!wcscmp(argv[i], L"--set-autostart") && i + 2 < argc) {
                runSetAutostart = true;
                asMode = _wtoi(argv[++i]);
                asElev = _wtoi(argv[++i]);
                break;
            }
        }
        if (argv) LocalFree(argv);
        if (guardianPid != 0) {
            return taskbar::runGuardian(guardianPid, []() {
                updater::recoverInterruptedSwap(updater::currentExePath());
            });
        }
        if (runService) {
            return autostart::runServiceMain();
        }
        if (runSetAutostart) {
            return autostart::runElevatedCli(asMode, asElev);
        }
    }

    gInst = inst;
    gStartupExePath = updater::currentExePath();
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    OleInitialize(nullptr);

    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    gFreq = (double)f.QuadPart;
    ritmo::rileggi();

    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    DWORD parentPid = 0;
    bool trayOnly = false;
    bool actionCenterOnly = false;
    bool autostartWait = false;
    bool restarted = false;
    bool openSettingsOnStart = false;
    std::wstring fakeVersion;
    int trayX = 0, trayY = 0;
    for (int i = 1; argv && i < argc; i++) {
        if (!wcscmp(argv[i], L"--parent-pid") && i + 1 < argc) {
            parentPid = wcstoul(argv[++i], nullptr, 10);
        } else if (!wcscmp(argv[i], L"--parent-hwnd") && i + 1 < argc) {
            gParentHwnd = (HWND)(ULONG_PTR)wcstoull(argv[++i], nullptr, 10);
        } else if (!wcscmp(argv[i], L"--top-bg-hwnd") && i + 1 < argc) {
            gTopBgHwnd = (HWND)(ULONG_PTR)wcstoull(argv[++i], nullptr, 10);
        } else if (!wcscmp(argv[i], L"--dock-bg-hwnd") && i + 1 < argc) {
            gDockBgHwnd = (HWND)(ULONG_PTR)wcstoull(argv[++i], nullptr, 10);
        } else if (!wcscmp(argv[i], L"--tray-only") && i + 2 < argc) {
            trayOnly = true;
            trayX = _wtoi(argv[++i]);
            trayY = _wtoi(argv[++i]);
        } else if (!wcscmp(argv[i], L"--action-center-only") && i + 2 < argc) {
            actionCenterOnly = true;
            trayX = _wtoi(argv[++i]);
            trayY = _wtoi(argv[++i]);
        } else if (!wcscmp(argv[i], L"--autostart")) {
            autostartWait = true;
        } else if (!wcscmp(argv[i], L"--restarted")) {
            restarted = true;
        } else if (!wcscmp(argv[i], L"--open-settings")) {
            openSettingsOnStart = true;
        } else if (!wcscmp(argv[i], L"--fake-version") && i + 1 < argc) {
            fakeVersion = argv[++i];
        } else if (!wcscmp(argv[i], L"--dry-run-update")) {
            gUpdateDryRun = true;
        }
    }
    if (argv) LocalFree(argv);

    if (autostartWait && !trayOnly && !actionCenterOnly) {
        for (int i = 0; i < 50; i++) {
            if (FindWindowW(L"Shell_TrayWnd", nullptr)) break;
            Sleep(100);
        }
    }

    WM_TASKBAR_CREATED = RegisterWindowMessageW(L"TaskbarCreated");
    WM_NVD_RELOAD_SETTINGS = RegisterWindowMessageW(L"NextValley.FluidDock.ReloadSettings");
    WM_NVD_QUIT = RegisterWindowMessageW(L"NextValley.FluidDock.Quit");
    WM_NVD_OPEN_SETTINGS = RegisterWindowMessageW(L"NextValley.FluidDock.OpenSettings");
    WM_NVD_EXIT_APP = RegisterWindowMessageW(L"NextValley.FluidDock.ExitApp");
    WM_NVD_POSITION_CHANGED = RegisterWindowMessageW(L"NextValley.FluidDock.PositionChanged");
    WM_NVD_TOGGLE_TRAY = RegisterWindowMessageW(L"NextValley.FluidDock.ToggleTray");
    WM_NVD_TRAY_CLOSED = RegisterWindowMessageW(L"NextValley.FluidDock.TrayClosed");
    WM_NVD_TOGGLE_ACTION_CENTER = RegisterWindowMessageW(L"NextValley.FluidDock.ToggleActionCenter");
    WM_NVD_ACTION_CENTER_CLOSED = RegisterWindowMessageW(L"NextValley.FluidDock.ActionCenterClosed");
    WM_NVD_SYNC_TOP_BACKDROP = RegisterWindowMessageW(L"NextValley.FluidDock.SyncTopBackdrop");
    WM_NVD_SYNC_DOCK_BACKDROP = RegisterWindowMessageW(L"NextValley.FluidDock.SyncDockBackdrop");
    WM_NVD_RAISE_OVERLAYS = RegisterWindowMessageW(L"NextValley.FluidDock.RaiseOverlays");

    gTray.onClosed = []() {
        gTopPanel.setTrayOpen(false);
        if (gParentHwnd && IsWindow(gParentHwnd) && WM_NVD_TRAY_CLOSED) {
            PostMessageW(gParentHwnd, WM_NVD_TRAY_CLOSED, 0, 0);
        }
    };
    gTray.onHidden = [trayOnly]() {
        if (trayOnly) {
            PostQuitMessage(0);
        }
    };

    gActionCenter.onClosed = []() {
        gTopPanel.setActionCenterOpen(false);
        if (gParentHwnd && IsWindow(gParentHwnd) && WM_NVD_ACTION_CENTER_CLOSED) {
            PostMessageW(gParentHwnd, WM_NVD_ACTION_CENTER_CLOSED, 0, 0);
        }
    };
    gActionCenter.onHidden = [actionCenterOnly]() {
        if (actionCenterOnly) {
            PostQuitMessage(0);
        }
    };
    gActionCenter.onOpenSettings = []() { openSettingsWindow(); };
    auto queryTopPanel = [](HWND& outBehind, int& outPanelBottom) -> bool {
        outBehind = gTopPanel.bottomMostHandle();
        outPanelBottom = gTopPanel.bottomEdge();
        return outBehind != nullptr && outPanelBottom > 0;
    };
    gActionCenter.topPanelLayer = queryTopPanel;
    gTray.topPanelLayer = queryTopPanel;

    if (trayOnly || actionCenterOnly) {
        applySettings(true);
        if (trayOnly) gTray.show(trayX, trayY);
        else gActionCenter.show(trayX, trayY);
        MSG msg{};
        bool runningStandalone = true;
        while (runningStandalone) {
            const bool anim = (trayOnly && gTray.isAnimating()) || (actionCenterOnly && gActionCenter.isAnimating());
            if (!anim) {
                if (GetMessageW(&msg, nullptr, 0, 0) <= 0) break;
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            } else {
                while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                    if (msg.message == WM_QUIT) { runningStandalone = false; break; }
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
                if (runningStandalone) {
                    const double t = nowSeconds();
                    bool stepped = false;
                    if (trayOnly && gTray.isAnimating()) { gTray.stepAnimation(t); stepped = true; }
                    if (actionCenterOnly && gActionCenter.isAnimating()) { gActionCenter.stepAnimation(t); stepped = true; }
                    if (stepped) DwmFlush();
                }
            }
        }
        OleUninitialize();
        return 0;
    }

    if (parentPid != 0) {
        gParentProc = OpenProcess(SYNCHRONIZE, FALSE, parentPid);
    }

    HANDLE mutex = nullptr;
    for (int attempt = 0; attempt < (restarted ? 15 : 1); attempt++) {
        mutex = CreateMutexW(nullptr, TRUE, MUTEX_NAME);
        if (mutex && GetLastError() != ERROR_ALREADY_EXISTS) break;
        if (mutex) { CloseHandle(mutex); mutex = nullptr; }
        if (restarted) Sleep(100);
    }
    if (!mutex) {
        if (openSettingsOnStart) {
            if (HWND existing = FindWindowW(HOST_CLASS, nullptr)) {
                PostMessageW(existing, WM_NVD_OPEN_SETTINGS, 0, 0);
            }
        }
        if (gParentProc) CloseHandle(gParentProc);
        OleUninitialize();
        return 0;
    }

    SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);

    // Clean up any leftover AppBars or previous update artifacts and start crash-recovery guardian
    dock::togliAppbarRimasta();
    taskbar::cleanupLeftoverTopPanelAppbar();
    updater::cleanupArtifacts(gStartupExePath);
    gCurrentVersion = !fakeVersion.empty() ? fakeVersion : updater::readFileVersion(gStartupExePath);
    if (gCurrentVersion.empty()) gCurrentVersion = L"1.0.0";
    gCleanExitEvent = taskbar::createCleanExitEvent();
    taskbar::startGuardian();

    WNDCLASSW wc{};
    wc.lpfnWndProc = hostWndProc;
    wc.hInstance = inst;
    wc.hIcon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, 256, 256, LR_DEFAULTCOLOR);
    wc.lpszClassName = HOST_CLASS;
    RegisterClassW(&wc);
    gHostWnd = CreateWindowExW(0, HOST_CLASS, L"Project Valley", 0, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);

    gShowDock = readRegDword(L"ShowDock", 1) != 0;

    if (gShowDock) {
        // Clean up any leftover AppBar from a previous crash
        dock::togliAppbarRimasta();

        // Configure dock before initialization:
        // Project Valley's TaskbarManager handles Windows taskbar visibility, not FluidDock.
        gDock.extVetro = gDockBgHwnd;
        if (gDockBgHwnd) {
            gDock.onSyncExtVetro = [](int x, int y, int w, int h) {
                postBackdropSync(WM_NVD_SYNC_DOCK_BACKDROP, x, y, w, h);
            };
        }
        gDock.barraSalvata = false;
        gDock.salvaLato = [](int lato) {
            writeRegDword(L"DockPosition", (DWORD)lato);
            if (gParentHwnd && IsWindow(gParentHwnd) && WM_NVD_POSITION_CHANGED) {
                PostMessageW(gParentHwnd, WM_NVD_POSITION_CHANGED, (WPARAM)lato, 0);
            }
        };
        gDock.impostazioni = [](const RECT*) { openSettingsWindow(); };
        gDock.apriRicerca = []() {
            if (gSearchEnabled.load(std::memory_order_relaxed)) gSearch.apri();
        };
        gDock.esci = []() {
            if (gParentHwnd && IsWindow(gParentHwnd) && WM_NVD_EXIT_APP) {
                PostMessageW(gParentHwnd, WM_NVD_EXIT_APP, 0, 0);
            } else {
                PostQuitMessage(0);
            }
        };

        applySettings(true);

        gDockOk = gDock.inizializza(inst);
        if (!gDockOk) {
            gDock.chiudi();
            ReleaseMutex(mutex);
            CloseHandle(mutex);
            if (gParentProc) CloseHandle(gParentProc);
            OleUninitialize();
            return 1;
        }

        applySettings(false);
        gDock.controllaFinestre(true);
    } else {
        applySettings(true);
        applySettings(false);
    }

    gTopPanel.onToggleTray = [](int ax, int ay) {
        if (gActionCenter.isOpen()) {
            gActionCenter.close();
            gTopPanel.setActionCenterOpen(false);
        }
        gTray.toggle(ax, ay);
        gTopPanel.setTrayOpen(gTray.isOpen());
    };
    gTopPanel.onToggleActionCenter = [](int ax, int ay) {
        if (gTray.isOpen()) {
            gTray.close();
            gTopPanel.setTrayOpen(false);
        }
        gActionCenter.toggle(ax, ay);
        gTopPanel.setActionCenterOpen(gActionCenter.isOpen());
    };
    gTopPanel.onOpenSearch = []() {
        if (gSearchEnabled.load(std::memory_order_relaxed)) {
            gSearch.apri();
        }
    };
    gTopPanel.onOpenSettings = []() { openSettingsWindow(); };
    gTopPanel.onExitApp = []() {
        if (gParentHwnd && IsWindow(gParentHwnd) && WM_NVD_EXIT_APP) {
            PostMessageW(gParentHwnd, WM_NVD_EXIT_APP, 0, 0);
        } else {
            PostQuitMessage(0);
        }
    };
    if (gTopBgHwnd) {
        gTopPanel.onSyncExternalBackdrop = [](int x, int y, int w, int h) {
            postBackdropSync(WM_NVD_SYNC_TOP_BACKDROP, x, y, w, h);
        };
    }
    gTopPanel.init(inst);

    gSettings.onSettingsChanged = []() { applySettings(false); };
    gSettings.onRecordingChanged = [](bool r) { gRecordingShortcut.store(r, std::memory_order_relaxed); };
    gSettings.onWindowStateChanged = []() {
        if (gDockOk) {
            gDock.segnaCambiamento();
            gDock.controllaFinestre(true);
        }
        if (gSettings.isOpen() && GetForegroundWindow() == gSettings.handle()) {
            gTopPanel.onForegroundChanged(gSettings.handle());
        }
    };
    gSettings.onRestartApp = []() {
        gSettings.destroy();
        gTopPanel.destroy();
        PostQuitMessage(2);
    };
    gSettings.onExitApp = []() {
        if (gParentHwnd && IsWindow(gParentHwnd) && WM_NVD_EXIT_APP) {
            PostMessageW(gParentHwnd, WM_NVD_EXIT_APP, 0, 0);
        } else {
            PostQuitMessage(0);
        }
    };
    gSettings.onCheckUpdates = []() { startUpdateCheck(true); };
    gSettings.onInstallUpdate = []() { startUpdateDownload(); };
    gSettings.onOpenReleasePage = []() {
        std::wstring url = updater::GITHUB_RELEASES_FALLBACK;
        {
            std::lock_guard<std::mutex> lock(gUpdateMutex);
            if (!gLatestRelease.pageUrl.empty()) url = gLatestRelease.pageUrl;
        }
        ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    };
    gUpdateToast.onDownload = []() { startUpdateDownload(); };
    if (openSettingsOnStart) {
        openSettingsWindow();
    }

    SetTimer(gHostWnd, 1, 500, nullptr);
    gHeartbeat.store(GetTickCount64(), std::memory_order_relaxed);
    SetTimer(gHostWnd, 2, 250, nullptr);
    SetTimer(gHostWnd, 3, 15000, nullptr);
    gKeyThread = CreateThread(nullptr, 0, keyboardHookThread, nullptr, 0, &gKeyThreadId);

    const DWORD fl = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
    HWINEVENTHOOK hooks[] = {
        SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, onWinEvent, 0, 0, fl),
        SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_HIDE, nullptr, onWinEvent, 0, 0, fl),
        SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr, onWinEvent, 0, 0, fl),
        SetWinEventHook(EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED, nullptr, onWinEvent, 0, 0, fl),
    };

    menu::animazioniInCorso = needsFrame;
    menu::passoAnimazioni = renderFrame;
    menu::fasciaDock = [](HMONITOR m) { return gDockOk ? gDock.fasciaSu(m) : RECT{}; };

    gSearch.elencoApp = []() { return gDockOk ? gDock.elencoApp() : std::vector<std::pair<std::wstring, std::wstring>>{}; };
    gSearch.apriImpostazioni = []() { openSettingsWindow(); };
    gSearch.conOnda = []() { return gSearchEdgeGlow.load(std::memory_order_relaxed); };

    MSG msg{};
    bool running = true;
    while (running) {
        if (!needsFrame()) {
            if (GetMessageW(&msg, nullptr, 0, 0) <= 0) break;
            gHeartbeat.store(GetTickCount64(), std::memory_order_relaxed);
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        const double startEvents = nowSeconds();
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            gHeartbeat.store(GetTickCount64(), std::memory_order_relaxed);
            if (msg.message == WM_QUIT) { running = false; break; }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (needsFrame() && nowSeconds() - startEvents > 0.003) break;
        }
        if (running && needsFrame()) renderFrame();
    }

    updater::stop();
    if (gUpdateThread) {
        WaitForSingleObject(gUpdateThread, 5000);
        CloseHandle(gUpdateThread);
        gUpdateThread = nullptr;
    }
    if (gKeyThread) {
        if (gKeyThreadId) PostThreadMessageW(gKeyThreadId, WM_QUIT, 0, 0);
        WaitForSingleObject(gKeyThread, 1000);
        CloseHandle(gKeyThread);
        gKeyThread = nullptr;
        gKeyThreadId = 0;
    }
    for (auto h : hooks) if (h) UnhookWinEvent(h);
    if (gHostWnd) {
        KillTimer(gHostWnd, 1);
        KillTimer(gHostWnd, 2);
        KillTimer(gHostWnd, 3);
        KillTimer(gHostWnd, 4);
        KillTimer(gHostWnd, 5);
        DestroyWindow(gHostWnd);
    }

    gUpdateToast.destroy();
    gSettings.destroy();
    gTopPanel.destroy();

    if (gDockOk) {
        gDock.chiudi();
        gDock.fermaWidget(2500);
    }
    if (taskbar::isHidden()) {
        taskbar::show();
    }
    if (gCleanExitEvent) {
        SetEvent(gCleanExitEvent);
        CloseHandle(gCleanExitEvent);
        gCleanExitEvent = nullptr;
    }

    const int exitCode = (int)msg.wParam;
    const bool standaloneRestart = (exitCode == 2 && !gParentProc);

    if (gParentProc) CloseHandle(gParentProc);
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    OleUninitialize();

    if (standaloneRestart) {
        const std::wstring exe = !gStartupExePath.empty() ? gStartupExePath : updater::currentExePath();
        if (!exe.empty()) {
            std::wstring cmd = L"\"" + exe + L"\" --restarted";
            STARTUPINFOW si{};
            si.cb = sizeof(si);
            PROCESS_INFORMATION pi{};
            if (CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
            }
        }
    }
    return exitCode;
}
