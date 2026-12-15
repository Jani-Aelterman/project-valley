// Native Windows taskbar visibility management & crash-recovery guardian watchdog.
// Replaces C# TaskbarManager.cs and ensures taskbar + AppBar work area are always restored
// even if NextValleyFluidDock terminates unexpectedly.
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <string>

namespace taskbar {

inline constexpr const wchar_t* STATE_KEY = L"Software\\NextValleyDock\\FluidDock";

namespace detail {

inline bool& shouldBeHiddenRef() { static bool v = false; return v; }
inline bool& stateSavedRef() { static bool v = false; return v; }
inline bool& savedAutoHideRef() { static bool v = false; return v; }

inline DWORD readDword(const wchar_t* name, DWORD defVal = 0) {
    DWORD val = defVal, cb = sizeof(val);
    if (RegGetValueW(HKEY_CURRENT_USER, STATE_KEY, name, RRF_RT_REG_DWORD, nullptr, &val, &cb) == ERROR_SUCCESS) {
        return val;
    }
    return defVal;
}

inline void writeDword(const wchar_t* name, DWORD val) {
    RegSetKeyValueW(HKEY_CURRENT_USER, STATE_KEY, name, REG_DWORD, &val, sizeof(val));
}

inline void deleteVal(const wchar_t* name) {
    RegDeleteKeyValueW(HKEY_CURRENT_USER, STATE_KEY, name);
}

inline void setSecondaryTaskbarsVisible(bool visible) {
    HWND sec = nullptr;
    while ((sec = FindWindowExW(nullptr, sec, L"Shell_SecondaryTrayWnd", nullptr)) != nullptr) {
        if (visible) {
            ShowWindow(sec, SW_SHOW);
            SetWindowPos(sec, nullptr, 0, 0, 0, 0, SWP_SHOWWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER);
        } else {
            ShowWindow(sec, SW_HIDE);
            SetWindowPos(sec, HWND_BOTTOM, 0, 0, 0, 0, SWP_HIDEWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    }
}

inline void setStartButtonVisible(bool visible) {
    HWND btn = FindWindowW(L"Button", L"Start");
    if (!btn) btn = FindWindowW(L"CommonWindow", nullptr);
    if (btn) ShowWindow(btn, visible ? SW_SHOW : SW_HIDE);
}

inline void updateWorkArea(bool showTaskbar) {
    HMONITOR mon = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    RECT rc{};
    if (!showTaskbar) {
        if (GetMonitorInfoW(mon, &mi)) {
            rc = mi.rcMonitor;
            // Preserve any top AppBar (e.g. Next Valley Top Panel) reserved work area
            if (mi.rcWork.top > mi.rcMonitor.top && mi.rcWork.top < mi.rcMonitor.top + 200) {
                rc.top = mi.rcWork.top;
            }
        } else {
            rc = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        }
    } else {
        if (!GetMonitorInfoW(mon, &mi)) return;
        rc = mi.rcWork;
    }

    if (rc.right > rc.left) {
        SystemParametersInfoW(SPI_SETWORKAREA, 0, &rc, SPIF_UPDATEINIFILE);
        SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, (WPARAM)SPI_SETWORKAREA, (LPARAM)L"WorkArea",
                            SMTO_ABORTIFHUNG, 300, nullptr);
    }
}

inline void cleanupDockAppbar() {
    DWORD h = 0, n = sizeof(h);
    if (RegGetValueW(HKEY_CURRENT_USER, STATE_KEY, L"Appbar", RRF_RT_REG_DWORD, nullptr, &h, &n) == ERROR_SUCCESS) {
        APPBARDATA ab{};
        ab.cbSize = sizeof(ab);
        ab.hWnd = (HWND)(ULONG_PTR)h;
        wchar_t c[64] = L"";
        if (!IsWindow(ab.hWnd) || (GetClassNameW(ab.hWnd, c, 64) && !wcscmp(c, L"FluidWin.DockIcone"))) {
            SHAppBarMessage(ABM_REMOVE, &ab);
        }
        deleteVal(L"Appbar");
    }
}

} // namespace detail

inline void cleanupLeftoverTopPanelAppbar() {
    DWORD h = 0, n = sizeof(h);
    if (RegGetValueW(HKEY_CURRENT_USER, STATE_KEY, L"TopPanelAppbar", RRF_RT_REG_DWORD, nullptr, &h, &n) == ERROR_SUCCESS) {
        APPBARDATA ab{};
        ab.cbSize = sizeof(ab);
        ab.hWnd = (HWND)(ULONG_PTR)h;
        wchar_t c[64] = L"";
        if (!IsWindow(ab.hWnd) || (GetClassNameW(ab.hWnd, c, 64) && !wcscmp(c, L"NextValley.TopPanel"))) {
            SHAppBarMessage(ABM_REMOVE, &ab);
        }
        detail::deleteVal(L"TopPanelAppbar");
    }
}

inline void hide() {
    detail::shouldBeHiddenRef() = true;
    HWND tb = FindWindowW(L"Shell_TrayWnd", nullptr);

    if (!detail::stateSavedRef()) {
        bool wasAutoHide = false;
        if (tb) {
            APPBARDATA abd{};
            abd.cbSize = sizeof(abd);
            abd.hWnd = tb;
            const UINT_PTR st = SHAppBarMessage(ABM_GETSTATE, &abd);
            wasAutoHide = (st & ABS_AUTOHIDE) != 0;
        }
        detail::savedAutoHideRef() = wasAutoHide;
        detail::writeDword(L"TaskbarWasAutoHide", wasAutoHide ? 1u : 0u);
        detail::writeDword(L"TaskbarHiddenByUs", 1u);
        detail::stateSavedRef() = true;
    }

    if (tb) {
        APPBARDATA abd{};
        abd.cbSize = sizeof(abd);
        abd.hWnd = tb;
        abd.lParam = ABS_AUTOHIDE;
        SHAppBarMessage(ABM_SETSTATE, &abd);

        SetWindowPos(tb, HWND_BOTTOM, 0, 0, 0, 0, SWP_HIDEWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        ShowWindow(tb, SW_HIDE);
    }

    detail::setStartButtonVisible(false);
    detail::setSecondaryTaskbarsVisible(false);
    detail::updateWorkArea(false);
}

inline void enforceHidden() {
    if (!detail::shouldBeHiddenRef()) return;
    HWND tb = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (tb && IsWindowVisible(tb)) {
        SetWindowPos(tb, HWND_BOTTOM, 0, 0, 0, 0, SWP_HIDEWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        ShowWindow(tb, SW_HIDE);
    }
    detail::setSecondaryTaskbarsVisible(false);
}

inline void show() {
    detail::shouldBeHiddenRef() = false;
    const bool wasAutoHide = detail::stateSavedRef()
        ? detail::savedAutoHideRef()
        : (detail::readDword(L"TaskbarWasAutoHide", 0) != 0);
    detail::deleteVal(L"TaskbarHiddenByUs");

    HWND tb = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (tb) {
        APPBARDATA abd{};
        abd.cbSize = sizeof(abd);
        abd.hWnd = tb;
        abd.lParam = wasAutoHide ? ABS_AUTOHIDE : ABS_ALWAYSONTOP;
        SHAppBarMessage(ABM_SETSTATE, &abd);

        ShowWindow(tb, SW_SHOW);
        SetWindowPos(tb, nullptr, 0, 0, 0, 0, SWP_SHOWWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER);
    }

    detail::setStartButtonVisible(true);
    detail::setSecondaryTaskbarsVisible(true);
    detail::updateWorkArea(true);
    detail::stateSavedRef() = false;
}

inline bool isHidden() {
    return detail::shouldBeHiddenRef();
}

inline std::wstring cleanExitEventName(DWORD pid) {
    return L"Local\\NextValley_CleanExit_" + std::to_wstring(pid);
}

inline HANDLE createCleanExitEvent() {
    return CreateEventW(nullptr, TRUE, FALSE, cleanExitEventName(GetCurrentProcessId()).c_str());
}

inline void startGuardian() {
    wchar_t exe[MAX_PATH] = L"";
    const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (!n || n >= MAX_PATH) return;

    std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --guardian " + std::to_wstring(GetCurrentProcessId());
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW | CREATE_BREAKAWAY_FROM_JOB, nullptr, nullptr, &si, &pi)) {
        if (!CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE,
                            CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            return;
        }
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

inline int runGuardian(DWORD parentPid, void (*onUnexpectedExit)() = nullptr) {
    HANDLE hParent = OpenProcess(SYNCHRONIZE, FALSE, parentPid);
    HANDLE hClean = OpenEventW(SYNCHRONIZE, FALSE, cleanExitEventName(parentPid).c_str());

    if (hParent) {
        if (hClean) {
            HANDLE hs[2] = {hParent, hClean};
            const DWORD r = WaitForMultipleObjects(2, hs, FALSE, INFINITE);
            if (r == WAIT_OBJECT_0 + 1 || WaitForSingleObject(hClean, 0) == WAIT_OBJECT_0) {
                CloseHandle(hClean);
                CloseHandle(hParent);
                return 0;
            }
        } else {
            WaitForSingleObject(hParent, INFINITE);
        }
        CloseHandle(hParent);
    }
    if (hClean) {
        if (WaitForSingleObject(hClean, 0) == WAIT_OBJECT_0) {
            CloseHandle(hClean);
            return 0;
        }
        CloseHandle(hClean);
    }

    if (onUnexpectedExit) {
        onUnexpectedExit();
    }

    // Parent exited unexpectedly: restore AppBars and Windows taskbar
    detail::cleanupDockAppbar();
    cleanupLeftoverTopPanelAppbar();
    if (detail::readDword(L"TaskbarHiddenByUs", 0) != 0) {
        show();
    }
    return 0;
}

} // namespace taskbar
