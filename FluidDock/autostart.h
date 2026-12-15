// Multi-mode instant autostart & Session 0 Windows Service launcher for Project Valley.
// Supports 4 modes:
//   0 = Off
//   1 = Standard (HKCU\Software\Microsoft\Windows\CurrentVersion\Run)
//   2 = Fast (Windows Task Scheduler LogonTrigger, zero startup delay, optional HighestAvailable)
//   3 = Instant (Windows Service in Session 0 via WTSQueryUserToken + CreateProcessAsUserW)
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <wtsapi32.h>
#include <userenv.h>
#include <sddl.h>
#include <cstdio>
#include <string>
#include <vector>

namespace autostart {

inline constexpr const wchar_t* REG_ROOT        = L"SOFTWARE\\NextValleyDock";
inline constexpr const wchar_t* RUN_KEY         = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
inline constexpr const wchar_t* RUN_VALUE       = L"ProjectValley";
inline constexpr const wchar_t* LEGACY_RUN_VAL  = L"NextValleyDock";
inline constexpr const wchar_t* TASK_NAME       = L"ProjectValleyAutostart";
inline constexpr const wchar_t* SERVICE_NAME    = L"ProjectValleyAutostart";
inline constexpr const wchar_t* SERVICE_DISPLAY = L"Project Valley Instant Autostart";
inline constexpr const wchar_t* SERVICE_DESC    = L"Launches Project Valley Desktop Shell immediately on user logon.";

enum Mode {
    MODE_OFF      = 0,
    MODE_REGISTRY = 1,
    MODE_TASK     = 2,
    MODE_SERVICE  = 3
};

inline std::wstring currentExePath() {
    wchar_t buf[MAX_PATH] = L"";
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return (n > 0 && n < MAX_PATH) ? std::wstring(buf, n) : std::wstring();
}

inline std::wstring dirOfPath(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? std::wstring() : path.substr(0, pos);
}

inline bool isProcessElevated() {
    HANDLE tok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return false;
    TOKEN_ELEVATION elev{};
    DWORD sz = sizeof(elev);
    bool ok = GetTokenInformation(tok, TokenElevation, &elev, sizeof(elev), &sz) && elev.TokenIsElevated != 0;
    CloseHandle(tok);
    return ok;
}

inline bool runHiddenCmd(const std::wstring& cmdLine, DWORD* outExit = nullptr) {
    std::wstring cmd = cmdLine;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    CloseHandle(pi.hThread);
    WaitForSingleObject(pi.hProcess, 8000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    if (outExit) *outExit = code;
    return code == 0;
}

inline bool isServiceInstalled() {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return false;
    SC_HANDLE svc = OpenServiceW(scm, SERVICE_NAME, SERVICE_QUERY_STATUS);
    bool exists = (svc != nullptr);
    if (svc) CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return exists;
}

inline bool isTaskInstalled() {
    HKEY k = nullptr;
    std::wstring treeKey = std::wstring(L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Schedule\\TaskCache\\Tree\\") + TASK_NAME;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, treeKey.c_str(), 0, KEY_READ | KEY_WOW64_64KEY, &k) == ERROR_SUCCESS) {
        RegCloseKey(k);
        return true;
    }
    DWORD exitCode = 1;
    return runHiddenCmd(std::wstring(L"schtasks.exe /Query /TN \"") + TASK_NAME + L"\"", &exitCode) && exitCode == 0;
}

inline bool isRegistryRunInstalled() {
    wchar_t buf[512] = L"";
    DWORD sz = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, RUN_KEY, RUN_VALUE, RRF_RT_REG_SZ, nullptr, buf, &sz) == ERROR_SUCCESS) return true;
    sz = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, RUN_KEY, LEGACY_RUN_VAL, RRF_RT_REG_SZ, nullptr, buf, &sz) == ERROR_SUCCESS) return true;
    return false;
}

inline Mode detectCurrentMode() {
    if (isServiceInstalled()) return MODE_SERVICE;
    if (isTaskInstalled()) return MODE_TASK;
    if (isRegistryRunInstalled()) return MODE_REGISTRY;
    return MODE_OFF;
}

inline bool readElevatedPref() {
    DWORD v = 0, sz = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, REG_ROOT, L"AutostartElevated", RRF_RT_REG_DWORD, nullptr, &v, &sz) == ERROR_SUCCESS) {
        return v != 0;
    }
    return false;
}

inline void writePrefs(Mode m, bool elevated) {
    DWORD dm = (DWORD)m;
    DWORD de = elevated ? 1u : 0u;
    RegSetKeyValueW(HKEY_CURRENT_USER, REG_ROOT, L"AutostartMode", REG_DWORD, &dm, sizeof(dm));
    RegSetKeyValueW(HKEY_CURRENT_USER, REG_ROOT, L"AutostartElevated", REG_DWORD, &de, sizeof(de));
}

inline void removeRegistryRun() {
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_SET_VALUE, &k) == ERROR_SUCCESS) {
        RegDeleteValueW(k, RUN_VALUE);
        RegDeleteValueW(k, LEGACY_RUN_VAL);
        RegCloseKey(k);
    }
}

inline bool installRegistryRun(const std::wstring& exe) {
    if (exe.empty()) return false;
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return false;
    RegDeleteValueW(k, LEGACY_RUN_VAL);
    std::wstring val = L"\"" + exe + L"\" --autostart";
    LONG rc = RegSetValueExW(k, RUN_VALUE, 0, REG_SZ, (const BYTE*)val.c_str(), (DWORD)((val.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(k);
    return rc == ERROR_SUCCESS;
}

inline std::wstring xmlEscape(const std::wstring& in) {
    std::wstring out;
    out.reserve(in.size() + 16);
    for (wchar_t c : in) {
        switch (c) {
            case L'&':  out += L"&amp;"; break;
            case L'<':  out += L"&lt;"; break;
            case L'>':  out += L"&gt;"; break;
            case L'"':  out += L"&quot;"; break;
            case L'\'': out += L"&apos;"; break;
            default:    out.push_back(c); break;
        }
    }
    return out;
}

inline std::wstring currentDomainUser() {
    HANDLE tok = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
        DWORD needed = 0;
        GetTokenInformation(tok, TokenUser, nullptr, 0, &needed);
        if (needed > 0) {
            std::vector<BYTE> buf(needed);
            if (GetTokenInformation(tok, TokenUser, buf.data(), needed, &needed)) {
                auto* tu = reinterpret_cast<TOKEN_USER*>(buf.data());
                wchar_t name[256] = L"", dom[256] = L"";
                DWORD nLen = 256, dLen = 256;
                SID_NAME_USE use{};
                if (LookupAccountSidW(nullptr, tu->User.Sid, name, &nLen, dom, &dLen, &use)) {
                    CloseHandle(tok);
                    return dom[0] ? (std::wstring(dom) + L"\\" + name) : std::wstring(name);
                }
            }
        }
        CloseHandle(tok);
    }
    wchar_t user[256] = L"", dom[256] = L"";
    GetEnvironmentVariableW(L"USERNAME", user, 256);
    GetEnvironmentVariableW(L"USERDOMAIN", dom, 256);
    if (dom[0] && user[0]) return std::wstring(dom) + L"\\" + user;
    return user;
}

inline bool removeTask() {
    DWORD exitCode = 1;
    runHiddenCmd(std::wstring(L"schtasks.exe /Delete /TN \"") + TASK_NAME + L"\" /F", &exitCode);
    return true;
}

inline bool installTask(const std::wstring& exe, bool elevated) {
    if (exe.empty()) return false;
    std::wstring user = xmlEscape(currentDomainUser());
    std::wstring cmdEsc = xmlEscape(exe);
    std::wstring dirEsc = xmlEscape(dirOfPath(exe));
    const wchar_t* runLevel = elevated ? L"HighestAvailable" : L"LeastPrivilege";

    std::wstring xml =
        L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
        L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n"
        L"  <Triggers>\r\n"
        L"    <LogonTrigger>\r\n"
        L"      <Enabled>true</Enabled>\r\n"
        L"      <UserId>" + user + L"</UserId>\r\n"
        L"    </LogonTrigger>\r\n"
        L"  </Triggers>\r\n"
        L"  <Principals>\r\n"
        L"    <Principal id=\"Author\">\r\n"
        L"      <UserId>" + user + L"</UserId>\r\n"
        L"      <LogonType>InteractiveToken</LogonType>\r\n"
        L"      <RunLevel>" + std::wstring(runLevel) + L"</RunLevel>\r\n"
        L"    </Principal>\r\n"
        L"  </Principals>\r\n"
        L"  <Settings>\r\n"
        L"    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>\r\n"
        L"    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>\r\n"
        L"    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>\r\n"
        L"    <AllowHardTerminate>false</AllowHardTerminate>\r\n"
        L"    <StartWhenAvailable>true</StartWhenAvailable>\r\n"
        L"    <AllowStartOnDemand>true</AllowStartOnDemand>\r\n"
        L"    <Enabled>true</Enabled>\r\n"
        L"    <ExecutionTimeLimit>PT0S</ExecutionTimeLimit>\r\n"
        L"    <Priority>5</Priority>\r\n"
        L"  </Settings>\r\n"
        L"  <Actions Context=\"Author\">\r\n"
        L"    <Exec>\r\n"
        L"      <Command>" + cmdEsc + L"</Command>\r\n"
        L"      <Arguments>--autostart</Arguments>\r\n"
        L"      <WorkingDirectory>" + dirEsc + L"</WorkingDirectory>\r\n"
        L"    </Exec>\r\n"
        L"  </Actions>\r\n"
        L"</Task>\r\n";

    wchar_t tmp[MAX_PATH] = L"";
    GetTempPathW(MAX_PATH, tmp);
    std::wstring xmlPath = std::wstring(tmp) + L"pv_autostart_task.xml";
    FILE* f = nullptr;
    if (_wfopen_s(&f, xmlPath.c_str(), L"wb") != 0 || !f) return false;
    const wchar_t bom = 0xFEFF;
    fwrite(&bom, sizeof(wchar_t), 1, f);
    fwrite(xml.data(), sizeof(wchar_t), xml.size(), f);
    fclose(f);

    DWORD exitCode = 1;
    std::wstring cmd = std::wstring(L"schtasks.exe /Create /TN \"") + TASK_NAME + L"\" /XML \"" + xmlPath + L"\" /F";
    bool ok = runHiddenCmd(cmd, &exitCode) && exitCode == 0;
    DeleteFileW(xmlPath.c_str());
    return ok;
}

inline bool uninstallService() {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS);
    if (!scm) return false;
    SC_HANDLE svc = OpenServiceW(scm, SERVICE_NAME, SERVICE_STOP | DELETE | SERVICE_QUERY_STATUS);
    if (!svc) {
        DWORD err = GetLastError();
        CloseServiceHandle(scm);
        return err == ERROR_SERVICE_DOES_NOT_EXIST;
    }
    SERVICE_STATUS ss{};
    ControlService(svc, SERVICE_CONTROL_STOP, &ss);
    for (int i = 0; i < 25; i++) {
        if (QueryServiceStatus(svc, &ss) && ss.dwCurrentState == SERVICE_STOPPED) break;
        Sleep(100);
    }
    BOOL delOk = DeleteService(svc);
    DWORD err = GetLastError();
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return delOk || err == ERROR_SERVICE_MARKED_FOR_DELETE;
}

inline bool installService(const std::wstring& exe) {
    if (exe.empty()) return false;
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CREATE_SERVICE | SC_MANAGER_CONNECT);
    if (!scm) return false;
    std::wstring binPath = L"\"" + exe + L"\" --service";
    SC_HANDLE svc = CreateServiceW(
        scm, SERVICE_NAME, SERVICE_DISPLAY,
        SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS,
        SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
        binPath.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr);
    if (!svc && GetLastError() == ERROR_SERVICE_EXISTS) {
        svc = OpenServiceW(scm, SERVICE_NAME, SERVICE_CHANGE_CONFIG | SERVICE_START | SERVICE_QUERY_STATUS);
        if (svc) {
            ChangeServiceConfigW(svc, SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
                                 binPath.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr, SERVICE_DISPLAY);
        }
    }
    if (!svc) {
        CloseServiceHandle(scm);
        return false;
    }
    SERVICE_DESCRIPTIONW sd{};
    sd.lpDescription = const_cast<LPWSTR>(SERVICE_DESC);
    ChangeServiceConfig2W(svc, SERVICE_CONFIG_DESCRIPTION, &sd);
    StartServiceW(svc, 0, nullptr);
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return true;
}

inline bool applyModeDirect(Mode mode, bool elevated) {
    const std::wstring exe = currentExePath();
    removeRegistryRun();
    if (isTaskInstalled()) removeTask();
    if (isServiceInstalled()) {
        if (!uninstallService()) return false;
    }

    bool ok = true;
    switch (mode) {
        case MODE_OFF:
            ok = true;
            break;
        case MODE_REGISTRY:
            ok = installRegistryRun(exe);
            break;
        case MODE_TASK:
            ok = installTask(exe, elevated);
            break;
        case MODE_SERVICE:
            ok = installService(exe);
            break;
    }
    if (ok) writePrefs(mode, elevated);
    return ok;
}

inline bool applyMode(Mode mode, bool elevated, HWND ownerHwnd = nullptr) {
    const bool needsAdmin = (mode == MODE_SERVICE) || isServiceInstalled() || (mode == MODE_TASK && elevated);
    if (needsAdmin && !isProcessElevated()) {
        // Clean HKCU Run in the user's own session before elevating (elevated token may use a different HKCU)
        if (mode != MODE_REGISTRY) removeRegistryRun();

        const std::wstring exe = currentExePath();
        wchar_t params[64]{};
        swprintf_s(params, L"--set-autostart %d %d", (int)mode, elevated ? 1 : 0);
        SHELLEXECUTEINFOW sei{};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOCLOSEPROCESS;
        sei.hwnd = ownerHwnd;
        sei.lpVerb = L"runas";
        sei.lpFile = exe.c_str();
        sei.lpParameters = params;
        sei.nShow = SW_HIDE;
        if (!ShellExecuteExW(&sei)) return false;
        if (sei.hProcess) {
            WaitForSingleObject(sei.hProcess, 15000);
            DWORD code = 1;
            GetExitCodeProcess(sei.hProcess, &code);
            CloseHandle(sei.hProcess);
            if (code != 0) return false;
        }
        writePrefs(mode, elevated);
        return true;
    }
    return applyModeDirect(mode, elevated);
}

inline int runElevatedCli(int modeInt, int elevatedInt) {
    int m = (modeInt < 0) ? 0 : (modeInt > 3 ? 3 : modeInt);
    return applyModeDirect((Mode)m, elevatedInt != 0) ? 0 : 1;
}

// ---------- Session 0 Windows Service implementation ----------
namespace detail {

inline SERVICE_STATUS_HANDLE gSvcHandle = nullptr;
inline HANDLE gStopEvt = nullptr;
inline HANDLE gWakeEvt = nullptr;
inline DWORD  gPendingSession = 0xFFFFFFFFu;

inline bool isRunningInSession(DWORD sessionId) {
    PWTS_PROCESS_INFOW procs = nullptr;
    DWORD count = 0;
    if (!WTSEnumerateProcessesW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &procs, &count)) return false;
    bool found = false;
    for (DWORD i = 0; i < count; i++) {
        if (procs[i].SessionId == sessionId && procs[i].pProcessName &&
            !_wcsicmp(procs[i].pProcessName, L"ProjectValley.exe")) {
            found = true;
            break;
        }
    }
    WTSFreeMemory(procs);
    return found;
}

inline bool readElevatedForToken(HANDLE hTok) {
    DWORD needed = 0;
    GetTokenInformation(hTok, TokenUser, nullptr, 0, &needed);
    if (!needed) return false;
    std::vector<BYTE> buf(needed);
    if (!GetTokenInformation(hTok, TokenUser, buf.data(), needed, &needed)) return false;
    auto* tu = reinterpret_cast<TOKEN_USER*>(buf.data());
    LPWSTR sidStr = nullptr;
    if (!ConvertSidToStringSidW(tu->User.Sid, &sidStr) || !sidStr) return false;
    std::wstring sub = std::wstring(sidStr) + L"\\" + REG_ROOT;
    LocalFree(sidStr);
    DWORD v = 0, sz = sizeof(v);
    if (RegGetValueW(HKEY_USERS, sub.c_str(), L"AutostartElevated", RRF_RT_REG_DWORD, nullptr, &v, &sz) == ERROR_SUCCESS) {
        return v != 0;
    }
    return false;
}

inline void launchInSession(DWORD sessionId) {
    if (sessionId == 0xFFFFFFFFu || isRunningInSession(sessionId)) return;
    HANDLE hUserTok = nullptr;
    if (!WTSQueryUserToken(sessionId, &hUserTok) || !hUserTok) return;

    const bool wantElev = readElevatedForToken(hUserTok);
    HANDLE hChosen = hUserTok;
    HANDLE hLinked = nullptr;
    TOKEN_ELEVATION_TYPE et = TokenElevationTypeDefault;
    DWORD etSz = sizeof(et);
    if (GetTokenInformation(hUserTok, TokenElevationType, &et, sizeof(et), &etSz)) {
        if ((!wantElev && et == TokenElevationTypeFull) || (wantElev && et == TokenElevationTypeLimited)) {
            TOKEN_LINKED_TOKEN lt{};
            DWORD ltSz = sizeof(lt);
            if (GetTokenInformation(hUserTok, TokenLinkedToken, &lt, sizeof(lt), &ltSz) && lt.LinkedToken) {
                hLinked = lt.LinkedToken;
                hChosen = hLinked;
            }
        }
    }

    HANDLE hPrimary = nullptr;
    if (DuplicateTokenEx(hChosen, MAXIMUM_ALLOWED, nullptr, SecurityImpersonation, TokenPrimary, &hPrimary) && hPrimary) {
        LPVOID env = nullptr;
        CreateEnvironmentBlock(&env, hPrimary, FALSE);
        const std::wstring exe = currentExePath();
        const std::wstring dir = dirOfPath(exe);
        std::wstring cmd = L"\"" + exe + L"\" --autostart";

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.lpDesktop = const_cast<LPWSTR>(L"winsta0\\default");
        PROCESS_INFORMATION pi{};
        DWORD flags = CREATE_UNICODE_ENVIRONMENT | NORMAL_PRIORITY_CLASS;
        if (CreateProcessAsUserW(hPrimary, exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, flags, env,
                                 dir.empty() ? nullptr : dir.c_str(), &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        if (env) DestroyEnvironmentBlock(env);
        CloseHandle(hPrimary);
    }
    if (hLinked) CloseHandle(hLinked);
    CloseHandle(hUserTok);
}

inline void setSvcStatus(DWORD state, DWORD win32Exit = NO_ERROR) {
    if (!gSvcHandle) return;
    SERVICE_STATUS ss{};
    ss.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    ss.dwCurrentState = state;
    ss.dwWin32ExitCode = win32Exit;
    ss.dwControlsAccepted = (state == SERVICE_RUNNING)
        ? (SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN | SERVICE_ACCEPT_SESSIONCHANGE)
        : 0;
    SetServiceStatus(gSvcHandle, &ss);
}

inline DWORD WINAPI svcCtrlHandler(DWORD ctrl, DWORD evType, LPVOID evData, LPVOID) {
    switch (ctrl) {
        case SERVICE_CONTROL_STOP:
        case SERVICE_CONTROL_SHUTDOWN:
            setSvcStatus(SERVICE_STOP_PENDING);
            if (gStopEvt) SetEvent(gStopEvt);
            return NO_ERROR;
        case SERVICE_CONTROL_SESSIONCHANGE:
            if ((evType == WTS_SESSION_LOGON || evType == WTS_SESSION_UNLOCK) && evData) {
                gPendingSession = reinterpret_cast<WTSSESSION_NOTIFICATION*>(evData)->dwSessionId;
                if (gWakeEvt) SetEvent(gWakeEvt);
            }
            return NO_ERROR;
        default:
            return NO_ERROR;
    }
}

inline void WINAPI serviceMain(DWORD, LPWSTR*) {
    gSvcHandle = RegisterServiceCtrlHandlerExW(SERVICE_NAME, svcCtrlHandler, nullptr);
    if (!gSvcHandle) return;
    gStopEvt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    gWakeEvt = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    setSvcStatus(SERVICE_RUNNING);

    // If an interactive user session is already active at service start, launch immediately
    DWORD activeSid = WTSGetActiveConsoleSessionId();
    if (activeSid != 0xFFFFFFFFu && activeSid != 0) {
        launchInSession(activeSid);
    }

    HANDLE handles[2] = {gStopEvt, gWakeEvt};
    for (;;) {
        DWORD w = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
        if (w == WAIT_OBJECT_0) break;
        if (w == WAIT_OBJECT_0 + 1) {
            DWORD sid = gPendingSession;
            if (sid != 0xFFFFFFFFu && sid != 0) launchInSession(sid);
        } else {
            break;
        }
    }

    if (gStopEvt) { CloseHandle(gStopEvt); gStopEvt = nullptr; }
    if (gWakeEvt) { CloseHandle(gWakeEvt); gWakeEvt = nullptr; }
    setSvcStatus(SERVICE_STOPPED);
}

} // namespace detail

inline int runServiceMain() {
    SERVICE_TABLE_ENTRYW table[] = {
        {const_cast<LPWSTR>(SERVICE_NAME), detail::serviceMain},
        {nullptr, nullptr}
    };
    return StartServiceCtrlDispatcherW(table) ? 0 : 1;
}

} // namespace autostart
