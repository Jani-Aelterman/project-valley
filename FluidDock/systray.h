// Native C++ WinUI 3 System Tray Flyout for Project Valley.
// Uses Windows 11's HKCU\Control Panel\NotifyIconSettings + running process snapshot
// (same reliable, zero-injection technique as FluidWin) rendered with Direct2D +
// Windows 11 Transient Acrylic (DWMWA_SYSTEMBACKDROP_TYPE = 3).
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
#include <shlobj.h>
#include <shobjidl.h>
#include <tlhelp32.h>
#include <wincodec.h>
#include <appmodel.h>
#include <d2d1.h>
#include <dwrite.h>
#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "fabbriche.h"
#include "raggio.h"
#include "testi.h"
#include "dcomp_surface.h"
#include "dock_glass.h"
#include "menu.h"

namespace systray {

struct TrayApp {
    std::wstring name;
    std::wstring fullTooltip;
    std::wstring exe;      // lowercase full exe path
    std::wstring launch;   // exe, shell:AppsFolder\..., windowsdefender:, or empty
    std::wstring regSub;   // NotifyIconSettings subkey name (for IconSnapshot fallback)
    DWORD pid = 0;
    ID2D1Bitmap* icon = nullptr;
};

static std::wstring toLowerW(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

static std::wstring resolveKnownFolderPath(const std::wstring& p) {
    if (p.size() < 39 || p[0] != L'{') return p;
    const size_t end = p.find(L'}');
    if (end == std::wstring::npos) return p;
    GUID g{};
    if (FAILED(CLSIDFromString(p.substr(0, end + 1).c_str(), &g))) return p;
    PWSTR base = nullptr;
    std::wstring r = p;
    if (SUCCEEDED(SHGetKnownFolderPath(g, 0, nullptr, &base)) && base) {
        r = std::wstring(base) + p.substr(end + 1);
    }
    CoTaskMemFree(base);
    return r;
}

static std::wstring cleanNameFromTooltip(std::wstring t) {
    for (const wchar_t* sep : {L" - ", L"\n", L"\r"}) {
        const size_t p = t.find(sep);
        if (p != std::wstring::npos) t = t.substr(0, p);
    }
    for (;;) {
        while (!t.empty() && t.back() == L' ') t.pop_back();
        const size_t sp = t.rfind(L' ');
        if (sp == std::wstring::npos || t.find_first_of(L"0123456789", sp) == std::wstring::npos) break;
        t = t.substr(0, sp);
    }
    return t;
}

static std::wstring displayNameFromExe(const std::wstring& exe) {
    DWORD dummy = 0;
    DWORD sz = GetFileVersionInfoSizeW(exe.c_str(), &dummy);
    if (sz > 0 && sz < 1024 * 1024) {
        std::vector<BYTE> buf(sz);
        if (GetFileVersionInfoW(exe.c_str(), 0, sz, buf.data())) {
            struct LangCP { WORD lang, cp; };
            LangCP* tr = nullptr;
            UINT trLen = 0;
            if (VerQueryValueW(buf.data(), L"\\VarFileInfo\\Translation", (void**)&tr, &trLen) && tr && trLen >= sizeof(LangCP)) {
                wchar_t query[128];
                swprintf_s(query, L"\\StringFileInfo\\%04x%04x\\FileDescription", tr[0].lang, tr[0].cp);
                wchar_t* val = nullptr;
                UINT valLen = 0;
                if (VerQueryValueW(buf.data(), query, (void**)&val, &valLen) && val && *val) {
                    return std::wstring(val);
                }
                swprintf_s(query, L"\\StringFileInfo\\%04x%04x\\ProductName", tr[0].lang, tr[0].cp);
                if (VerQueryValueW(buf.data(), query, (void**)&val, &valLen) && val && *val) {
                    return std::wstring(val);
                }
            }
        }
    }
    const size_t sl = exe.find_last_of(L'\\');
    std::wstring base = (sl == std::wstring::npos) ? exe : exe.substr(sl + 1);
    const size_t dot = base.rfind(L'.');
    if (dot != std::wstring::npos) base = base.substr(0, dot);
    if (!base.empty()) base[0] = (wchar_t)towupper(base[0]);
    return base;
}

static std::wstring storeLaunchUri(const std::wstring& exeLower) {
    const size_t p = exeLower.find(L"\\windowsapps\\");
    if (p == std::wstring::npos) return L"";
    const size_t a = p + 13;
    const size_t b = exeLower.find(L'\\', a);
    if (b == std::wstring::npos) return L"";
    const std::wstring pkg = exeLower.substr(a, b - a);
    const size_t u = pkg.find(L'_'), e = pkg.rfind(L"__");
    if (u == std::wstring::npos || e == std::wstring::npos || u >= e) return L"";
    const std::wstring family = pkg.substr(0, u) + L"_" + pkg.substr(e + 2);

    UINT32 n = 0, len = 0;
    if (GetPackagesByPackageFamily(family.c_str(), &n, nullptr, &len, nullptr) != ERROR_INSUFFICIENT_BUFFER || !n) return L"";
    std::vector<PWSTR> names(n);
    std::vector<WCHAR> buf(len);
    if (GetPackagesByPackageFamily(family.c_str(), &n, names.data(), &len, buf.data()) != ERROR_SUCCESS) return L"";
    for (UINT32 i = 0; i < n; i++) {
        UINT32 pl = 0;
        if (GetPackagePathByFullName(names[i], &pl, nullptr) != ERROR_INSUFFICIENT_BUFFER || !pl) continue;
        std::vector<WCHAR> pb(pl);
        if (GetPackagePathByFullName(names[i], &pl, pb.data()) != ERROR_SUCCESS) continue;
        HANDLE f = CreateFileW((std::wstring(pb.data()) + L"\\AppxManifest.xml").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE) continue;
        const DWORD dim = GetFileSize(f, nullptr);
        std::string xml(dim == INVALID_FILE_SIZE || dim > 1024 * 1024 ? 0 : dim, '\0');
        DWORD rd = 0;
        if (!xml.empty()) ReadFile(f, &xml[0], (DWORD)xml.size(), &rd, nullptr);
        CloseHandle(f);
        xml.resize(rd);

        const std::wstring full = names[i];
        const size_t fu = full.find(L'_'), fe = full.rfind(L'_');
        if (fu == std::wstring::npos || fe == std::wstring::npos) continue;
        const std::wstring famExact = full.substr(0, fu) + full.substr(fe);
        for (size_t pos = xml.find("<Application "); pos != std::string::npos; pos = xml.find("<Application ", pos + 1)) {
            const size_t end = xml.find("</Application>", pos);
            const std::string blk = xml.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
            if (blk.find("AppListEntry=\"none\"") != std::string::npos) continue;
            const std::string tag = blk.substr(0, blk.find('>'));
            const size_t idPos = tag.find(" Id=\"");
            if (idPos == std::string::npos) continue;
            const size_t idEnd = tag.find('"', idPos + 5);
            if (idEnd == std::string::npos) continue;
            const std::string id = tag.substr(idPos + 5, idEnd - idPos - 5);
            return L"shell:AppsFolder\\" + famExact + L"!" + std::wstring(id.begin(), id.end());
        }
    }
    return L"";
}

static void openNativeWindowsTray() {
    INPUT in[4]{};
    in[0].type = in[1].type = in[2].type = in[3].type = INPUT_KEYBOARD;
    in[0].ki.wVk = VK_LWIN;
    in[1].ki.wVk = 'B';
    in[2].ki.wVk = 'B'; in[2].ki.dwFlags = KEYEVENTF_KEYUP;
    in[3].ki.wVk = VK_LWIN; in[3].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(4, in, sizeof(INPUT));
    Sleep(180);
    INPUT ret[2]{};
    ret[0].type = ret[1].type = INPUT_KEYBOARD;
    ret[0].ki.wVk = VK_RETURN;
    ret[1].ki.wVk = VK_RETURN; ret[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, ret, sizeof(INPUT));
}

static HWND findMainWindowForExe(const std::wstring& exeLower) {
    struct Ctx { const std::wstring* exe; HWND found; };
    Ctx ctx{&exeLower, nullptr};
    EnumWindows([](HWND h, LPARAM l) -> BOOL {
        auto* c = (Ctx*)l;
        if (!IsWindowVisible(h)) return TRUE;
        LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
        if (ex & WS_EX_TOOLWINDOW) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (!pid) return TRUE;
        HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!hp) return TRUE;
        wchar_t buf[MAX_PATH];
        DWORD n = MAX_PATH;
        bool match = QueryFullProcessImageNameW(hp, 0, buf, &n) && toLowerW(buf) == *c->exe;
        CloseHandle(hp);
        if (match) {
            c->found = h;
            return FALSE;
        }
        return TRUE;
    }, (LPARAM)&ctx);
    return ctx.found;
}

static void closeAppByExe(const std::wstring& exeLower) {
    // First try graceful WM_CLOSE on all top-level windows of this executable
    struct Ctx { const std::wstring* exe; int closed; };
    Ctx ctx{&exeLower, 0};
    EnumWindows([](HWND h, LPARAM l) -> BOOL {
        auto* c = (Ctx*)l;
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (!pid) return TRUE;
        HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!hp) return TRUE;
        wchar_t buf[MAX_PATH];
        DWORD n = MAX_PATH;
        bool match = QueryFullProcessImageNameW(hp, 0, buf, &n) && toLowerW(buf) == *c->exe;
        CloseHandle(hp);
        if (match) {
            PostMessageW(h, WM_CLOSE, 0, 0);
            c->closed++;
        }
        return TRUE;
    }, (LPARAM)&ctx);

    if (ctx.closed > 0) return;

    // Fallback for windowless tray-only apps: terminate matching process
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE, FALSE, pe.th32ProcessID);
            if (!hp) continue;
            wchar_t buf[MAX_PATH];
            DWORD n = MAX_PATH;
            if (QueryFullProcessImageNameW(hp, 0, buf, &n) && toLowerW(buf) == exeLower) {
                TerminateProcess(hp, 0);
            }
            CloseHandle(hp);
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
}

class Flyout {
public:
    std::function<void()> onClosed;
    std::function<void()> onHidden;
    std::function<bool(HWND& outBehind, int& outPanelBottom)> topPanelLayer;

    ~Flyout() {
        close(true);
        clearResources();
        backdrop.destroy();
        if (hwnd) DestroyWindow(hwnd);
    }

    bool isOpen() const { return open; }
    bool isAnimating() const { return animState != ANIM_NONE; }

    void toggle(int anchorX, int anchorY) {
        if (open || animState == ANIM_OPENING) {
            close(false);
            return;
        }
        show(anchorX, anchorY);
    }

    void close(bool immediate = false) {
        if (!open) {
            if (immediate && animState != ANIM_NONE) finishCloseCleanup();
            return;
        }
        open = false;
        inMenu = false;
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

        refreshApps();
        animState = ANIM_OPENING;
        layoutAndPosition(anchorX, anchorY);

        slideFromTop = (winY - (int)lastWorkArea.top) <= ((int)lastWorkArea.bottom - (winY + H));
        int panelBot = 0;
        if (topPanelLayer) {
            HWND behind = nullptr;
            topPanelLayer(behind, panelBot);
        }
        if (slideFromTop && panelBot > 0) {
            if (winY < panelBot) winY = panelBot;
            clipTop = std::min(winY, std::max(panelBot, (int)lastWorkArea.top));
        } else {
            clipTop = std::min((int)lastWorkArea.top, winY);
        }
        clipBot = std::max((int)lastWorkArea.bottom, winY + H);

        hoverIdx = -1;
        pressedIdx = -1;
        hoverFooter = false;
        pressedFooter = false;
        open = true;

        animStartProgress = prevProg;
        animProgress = std::max(prevProg, 0.06);
        animStartT = qpcNowSec();

        draw();
        applyAnimFrame(true);
        SetForegroundWindow(hwnd);
        {
            const HWND ia = insertAfterHwnd();
            if (ia != HWND_TOPMOST) {
                SetWindowPos(hwnd, ia, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                if (backdrop.handle() && IsWindowVisible(backdrop.handle())) {
                    SetWindowPos(backdrop.handle(), hwnd, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                }
            }
        }
    }

    void refreshGlass() {
        if ((!open && animState == ANIM_NONE) || !hwnd) return;
        dark = isDark();
        if (animState != ANIM_NONE) {
            applyAnimFrame(false);
        } else {
            backdrop.placeBehind(hwnd, winX, winY, W, H, dpi);
        }
        draw();
    }

private:
    static constexpr const wchar_t* CLS = L"NextValley.WinUI3TrayFlyout";
    static constexpr int COLS = 4;

    HWND hwnd = nullptr;
    dockglass::Backdrop backdrop;
    dcomp::Surface surf;
    ID2D1DeviceContext* rt = nullptr;
    ID2D1SolidColorBrush* brush = nullptr;
    IDWriteFactory* fdw = nullptr;
    IDWriteTextFormat *fmtTitle = nullptr, *fmtItem = nullptr, *fmtFooter = nullptr, *fmtIcon = nullptr, *fmtChevron = nullptr;
    IWICImagingFactory* wic = nullptr;

    std::vector<TrayApp> apps;
    std::vector<D2D1_RECT_F> itemRects;
    D2D1_RECT_F footerRect{};
    std::unordered_map<std::wstring, ID2D1Bitmap*> iconCache;

    float dpi = 1.0f;
    int winX = 0, winY = 0;
    int W = 320, H = 220;
    RECT lastWorkArea{};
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

    bool dark = true;
    bool open = false;
    bool inMenu = false;
    int hoverIdx = -1;
    int pressedIdx = -1;
    bool hoverFooter = false;
    bool pressedFooter = false;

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

    void clearResources() {
        for (auto& kv : iconCache) if (kv.second) kv.second->Release();
        iconCache.clear();
        for (IUnknown* o : std::initializer_list<IUnknown*>{fmtTitle, fmtItem, fmtFooter, fmtIcon, fmtChevron, wic})
            if (o) o->Release();
        surf.release();
        brush = nullptr; rt = nullptr; fmtTitle = nullptr; fmtItem = nullptr; fmtFooter = nullptr; fmtIcon = nullptr; fmtChevron = nullptr; wic = nullptr;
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

        // Pure WS_POPUP + WS_EX_NOREDIRECTIONBITMAP: dockglass::Backdrop renders the live dock blur behind us
        // and dockglass::drawSurface renders the exact same translucent tint and 1px Fluent 2 rounded border as the dock.
        hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP, CLS, L"NextValleyTray",
                               WS_POPUP, 0, 0, 320, 220, nullptr, nullptr, GetModuleHandleW(nullptr), this);
        if (!hwnd) return;
        BOOL noTrans = TRUE;
        DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &noTrans, sizeof(noTrans));
        int noRound = 1; // DWMWCP_DONOTROUND (surface renders exact dock rounded corners)
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &noRound, sizeof(noRound));
        backdrop.ensure();

        dark = isDark();

        fdw = fabbriche::testo();
        if (!fdw || !surf.create(hwnd, 320, 220)) return;
        rt = surf.dc;
        brush = surf.brush;

        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));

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

        fdw->CreateTextFormat(uiFont, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.5f * dpi, L"en-us", &fmtTitle);
        fdw->CreateTextFormat(uiFont, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 11.5f * dpi, L"en-us", &fmtItem);
        fdw->CreateTextFormat(uiFont, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 13.0f * dpi, L"en-us", &fmtFooter);
        fdw->CreateTextFormat(iconFont, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 14.0f * dpi, L"en-us", &fmtIcon);
        fdw->CreateTextFormat(iconFont, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 10.0f * dpi, L"en-us", &fmtChevron);

        if (fmtTitle) { fmtTitle->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING); fmtTitle->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER); fmtTitle->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP); }
        if (fmtItem) {
            fmtItem->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            fmtItem->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            fmtItem->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            IDWriteInlineObject* ell = nullptr;
            if (SUCCEEDED(fdw->CreateEllipsisTrimmingSign(fmtItem, &ell)) && ell) {
                DWRITE_TRIMMING trm{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                fmtItem->SetTrimming(&trm, ell);
                ell->Release();
            }
        }
        if (fmtFooter) { fmtFooter->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING); fmtFooter->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER); fmtFooter->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP); }
        if (fmtIcon) { fmtIcon->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER); fmtIcon->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER); }
        if (fmtChevron) { fmtChevron->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER); fmtChevron->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER); }
    }

    ID2D1Bitmap* bitmapFromHBitmap(HBITMAP hbm) {
        if (!hbm || !rt || !wic) return nullptr;
        IWICBitmap* wb = nullptr;
        IWICFormatConverter* cv = nullptr;
        ID2D1Bitmap* out = nullptr;
        if (SUCCEEDED(wic->CreateBitmapFromHBITMAP(hbm, nullptr, WICBitmapUseAlpha, &wb)) &&
            SUCCEEDED(wic->CreateFormatConverter(&cv)) &&
            SUCCEEDED(cv->Initialize(wb, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
            rt->CreateBitmapFromWicBitmap(cv, nullptr, &out);
        }
        if (cv) cv->Release();
        if (wb) wb->Release();
        return out;
    }

    ID2D1Bitmap* bitmapFromPngBytes(const BYTE* data, DWORD len) {
        if (!data || !len || !rt || !wic) return nullptr;
        IWICStream* st = nullptr;
        IWICBitmapDecoder* dec = nullptr;
        IWICBitmapFrameDecode* fr = nullptr;
        IWICFormatConverter* cv = nullptr;
        ID2D1Bitmap* out = nullptr;
        if (SUCCEEDED(wic->CreateStream(&st)) && SUCCEEDED(st->InitializeFromMemory((BYTE*)data, len)) &&
            SUCCEEDED(wic->CreateDecoderFromStream(st, nullptr, WICDecodeMetadataCacheOnLoad, &dec)) &&
            SUCCEEDED(dec->GetFrame(0, &fr)) && SUCCEEDED(wic->CreateFormatConverter(&cv)) &&
            SUCCEEDED(cv->Initialize(fr, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
            rt->CreateBitmapFromWicBitmap(cv, nullptr, &out);
        }
        if (cv) cv->Release();
        if (fr) fr->Release();
        if (dec) dec->Release();
        if (st) st->Release();
        return out;
    }

    ID2D1Bitmap* loadIcon(const std::wstring& exe, const std::wstring& regSub) {
        auto it = iconCache.find(exe);
        if (it != iconCache.end()) return it->second;

        ID2D1Bitmap* bmp = nullptr;

        // 1. High-resolution Shell icon directly from executable (64x64)
        IShellItemImageFactory* sif = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(exe.c_str(), nullptr, IID_PPV_ARGS(&sif))) && sif) {
            HBITMAP hbm = nullptr;
            if (SUCCEEDED(sif->GetImage({64, 64}, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hbm)) && hbm) {
                bmp = bitmapFromHBitmap(hbm);
                DeleteObject(hbm);
            }
            sif->Release();
        }

        // 2. Fallback: Windows NotifyIconSettings IconSnapshot PNG (great for Store / protected apps)
        if (!bmp && !regSub.empty()) {
            HKEY k = nullptr;
            if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\NotifyIconSettings", 0, KEY_READ, &k) == ERROR_SUCCESS) {
                DWORD n = 0;
                if (RegGetValueW(k, regSub.c_str(), L"IconSnapshot", RRF_RT_REG_BINARY, nullptr, nullptr, &n) == ERROR_SUCCESS && n > 0 && n < 2 * 1024 * 1024) {
                    std::vector<BYTE> png(n);
                    if (RegGetValueW(k, regSub.c_str(), L"IconSnapshot", RRF_RT_REG_BINARY, nullptr, png.data(), &n) == ERROR_SUCCESS) {
                        bmp = bitmapFromPngBytes(png.data(), n);
                    }
                }
                RegCloseKey(k);
            }
        }

        iconCache[exe] = bmp;
        return bmp;
    }

    void refreshApps() {
        std::unordered_map<std::wstring, DWORD> activeExes;
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        if (snap != INVALID_HANDLE_VALUE && Process32FirstW(snap, &pe)) {
            do {
                HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
                if (!hp) continue;
                wchar_t buf[MAX_PATH];
                DWORD n = MAX_PATH;
                if (QueryFullProcessImageNameW(hp, 0, buf, &n)) {
                    activeExes.emplace(toLowerW(buf), pe.th32ProcessID);
                }
                CloseHandle(hp);
            } while (Process32NextW(snap, &pe));
        }
        if (snap != INVALID_HANDLE_VALUE) CloseHandle(snap);

        wchar_t winBuf[MAX_PATH] = L"";
        GetWindowsDirectoryW(winBuf, MAX_PATH);
        const std::wstring dirWin = toLowerW(winBuf) + L"\\";

        std::vector<TrayApp> list;
        HKEY k = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\NotifyIconSettings", 0, KEY_READ, &k) == ERROR_SUCCESS) {
            wchar_t sub[256];
            for (DWORD i = 0;; i++) {
                DWORD n = 256;
                if (RegEnumKeyExW(k, i, sub, &n, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
                wchar_t pathBuf[1024] = L"";
                DWORD sz = sizeof(pathBuf);
                if (RegGetValueW(k, sub, L"ExecutablePath", RRF_RT_REG_SZ, nullptr, pathBuf, &sz) != ERROR_SUCCESS) continue;
                const std::wstring exe = toLowerW(resolveKnownFolderPath(pathBuf));
                auto act = activeExes.find(exe);
                if (act == activeExes.end()) continue;
                // Skip Explorer, self, and NextValleyDock itself
                if (exe == dirWin + L"explorer.exe") continue;
                if (exe.find(L"nextvalleydock.exe") != std::wstring::npos || exe.find(L"nextvalleyfluiddock.exe") != std::wstring::npos) continue;
                if (std::any_of(list.begin(), list.end(), [&](const TrayApp& a) { return a.exe == exe; })) continue;

                TrayApp a;
                a.exe = exe;
                a.pid = act->second;
                a.regSub = sub;
                wchar_t tip[256] = L"";
                DWORD ts = sizeof(tip);
                RegGetValueW(k, sub, L"InitialTooltip", RRF_RT_REG_SZ, nullptr, tip, &ts);
                a.fullTooltip = tip;
                if (exe.find(L"securityhealthsystray") != std::wstring::npos) {
                    a.name = tr(L"Windows-beveiliging", L"Windows Security");
                    a.launch = L"windowsdefender:";
                } else {
                    a.name = cleanNameFromTooltip(tip);
                    if (a.name.empty()) a.name = displayNameFromExe(exe);
                    if (exe.rfind(dirWin, 0) == 0) a.launch = L"";
                    else if (exe.find(L"\\windowsapps\\") != std::wstring::npos) a.launch = storeLaunchUri(exe);
                    else a.launch = exe;
                }
                a.icon = loadIcon(a.exe, a.regSub);
                list.push_back(std::move(a));
            }
            RegCloseKey(k);
        }

        std::sort(list.begin(), list.end(), [](const TrayApp& a, const TrayApp& b) {
            return toLowerW(a.name) < toLowerW(b.name);
        });
        apps = std::move(list);
    }

    void layoutAndPosition(int anchorX, int anchorY) {
        const float pad = 12.0f * dpi;
        const float headerH = 26.0f * dpi;
        const float tileW = 74.0f * dpi;
        const float tileH = 66.0f * dpi;
        const float gap = 4.0f * dpi;
        const float footerH = 42.0f * dpi;

        const int count = (int)apps.size();
        const int cols = count > 0 ? std::min(COLS, std::max(3, count)) : 3;
        const int rows = count > 0 ? std::min(6, (count + cols - 1) / cols) : 1;

        W = (int)std::ceil(pad * 2 + cols * tileW + (cols - 1) * gap);
        const float gridH = count > 0 ? (rows * tileH + (rows - 1) * gap) : 44.0f * dpi;
        H = (int)std::ceil(pad + headerH + 6.0f * dpi + gridH + 10.0f * dpi + footerH);

        itemRects.clear();
        const float startY = pad + headerH + 6.0f * dpi;
        for (int i = 0; i < count && i < cols * rows; i++) {
            const int r = i / cols;
            const int c = i % cols;
            const float x = pad + c * (tileW + gap);
            const float y = startY + r * (tileH + gap);
            itemRects.push_back({x, y, x + tileW, y + tileH});
        }

        footerRect = {4.0f * dpi, H - footerH + 5.0f * dpi, W - 4.0f * dpi, H - 4.0f * dpi};

        HMONITOR mon = MonitorFromPoint({anchorX, anchorY}, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(mon, &mi);
        const RECT& wa = mi.rcWork;
        lastWorkArea = wa;
        const int margin = (int)std::round(8.0f * dpi);

        int x = anchorX - W / 2;
        x = std::clamp(x, (int)wa.left + margin, (int)wa.right - W - margin);
        int y = anchorY;
        if (y + H > wa.bottom - margin) {
            y = std::max((int)wa.top + margin, anchorY - H - (int)(16 * dpi));
        }

        winX = x;
        winY = y;
        if (animState == ANIM_NONE) {
            SetWindowPos(hwnd, insertAfterHwnd(), x, y, W, H, SWP_NOACTIVATE);
        }
        surf.resize(W, H);
    }

    void draw() {
        if (!rt || !brush) return;
        rt->BeginDraw();
        rt->Clear(D2D1::ColorF(0, 0, 0, 0));

        // Exact same dock glass surface tint and crisp uniform 1px Fluent 2 rounded border
        dockglass::drawSurface(rt, brush, W, H, dpi, dark);

        const D2D1_COLOR_F ink = dark ? D2D1::ColorF(1, 1, 1, 1.0f) : D2D1::ColorF(0, 0, 0, 0.90f);
        const D2D1_COLOR_F inkSec = dark ? D2D1::ColorF(1, 1, 1, 0.62f) : D2D1::ColorF(0, 0, 0, 0.60f);
        const D2D1_COLOR_F hoverBg = dark ? D2D1::ColorF(1, 1, 1, 0.068f) : D2D1::ColorF(0, 0, 0, 0.048f);
        const D2D1_COLOR_F pressBg = dark ? D2D1::ColorF(1, 1, 1, 0.042f) : D2D1::ColorF(0, 0, 0, 0.028f);
        const D2D1_COLOR_F divider = dark ? D2D1::ColorF(1, 1, 1, 0.085f) : D2D1::ColorF(0, 0, 0, 0.080f);

        const float pad = 12.0f * dpi;
        const float headerH = 26.0f * dpi;

        // Header title
        std::wstring title = tr(L"Systeemvak", L"System Tray");
        if (!apps.empty()) {
            title += L" (" + std::to_wstring(apps.size()) + L")";
        }
        brush->SetColor(inkSec);
        if (fmtTitle) {
            rt->DrawText(title.c_str(), (UINT32)title.size(), fmtTitle, {pad + 2 * dpi, pad, W - pad, pad + headerH}, brush);
        }

        // App grid
        if (apps.empty()) {
            const float y = pad + headerH + 6.0f * dpi;
            brush->SetColor(inkSec);
            const wchar_t* emptyTxt = tr(L"Geen actieve achtergrond-apps", L"No active background apps");
            if (fmtItem) rt->DrawText(emptyTxt, (UINT32)wcslen(emptyTxt), fmtItem, {pad, y, W - pad, y + 40.0f * dpi}, brush);
        } else {
            const float tileR = 6.0f * dpi;
            for (size_t i = 0; i < itemRects.size(); i++) {
                const D2D1_RECT_F& r = itemRects[i];
                if ((int)i == hoverIdx || (int)i == pressedIdx) {
                    brush->SetColor((int)i == pressedIdx ? pressBg : hoverBg);
                    rt->FillRoundedRectangle({r, tileR, tileR}, brush);
                }

                const float cx = (r.left + r.right) * 0.5f;
                const float iconSize = 26.0f * dpi;
                const float iy = r.top + 8.0f * dpi;
                const D2D1_RECT_F ir = {cx - iconSize * 0.5f, iy, cx + iconSize * 0.5f, iy + iconSize};
                if (apps[i].icon) {
                    rt->DrawBitmap(apps[i].icon, ir, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                } else {
                    brush->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.14f) : D2D1::ColorF(0, 0, 0, 0.10f));
                    rt->FillRoundedRectangle({ir, 6.0f * dpi, 6.0f * dpi}, brush);
                }

                brush->SetColor(ink);
                if (fmtItem) {
                    rt->DrawText(apps[i].name.c_str(), (UINT32)apps[i].name.size(), fmtItem,
                                 {r.left + 4.0f * dpi, iy + iconSize + 3.0f * dpi, r.right - 4.0f * dpi, r.bottom - 4.0f * dpi},
                                 brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
            }
        }

        // Divider above footer
        const float divY = std::round(footerRect.top - 5.0f * dpi) + 0.5f;
        brush->SetColor(divider);
        rt->DrawLine({1.0f, divY}, {(float)W - 1.0f, divY}, brush, 1.0f);

        // Footer button: Windows tray fallback
        if (hoverFooter || pressedFooter) {
            brush->SetColor(pressedFooter ? pressBg : hoverBg);
            rt->FillRoundedRectangle({footerRect, 4.0f * dpi, 4.0f * dpi}, brush);
        }
        brush->SetColor(inkSec);
        if (fmtIcon) {
            const wchar_t ic[2] = {L'\uE70D', 0};
            rt->DrawText(ic, 1, fmtIcon, {footerRect.left + 8.0f * dpi, footerRect.top, footerRect.left + 30.0f * dpi, footerRect.bottom}, brush);
        }
        brush->SetColor(ink);
        const wchar_t* footerTxt = tr(L"Windows-systeemvak", L"Windows tray");
        if (fmtFooter) {
            rt->DrawText(footerTxt, (UINT32)wcslen(footerTxt), fmtFooter,
                         {footerRect.left + 36.0f * dpi, footerRect.top, footerRect.right - 26.0f * dpi, footerRect.bottom}, brush);
        }
        brush->SetColor(inkSec);
        if (fmtChevron) {
            const wchar_t ch[2] = {L'\uE76C', 0};
            rt->DrawText(ch, 1, fmtChevron, {footerRect.right - 24.0f * dpi, footerRect.top, footerRect.right - 8.0f * dpi, footerRect.bottom}, brush);
        }

        if (surf.endDraw() == (HRESULT)D2DERR_RECREATE_TARGET) {
            clearResources();
        }
        ValidateRect(hwnd, nullptr);
    }

    int hitItem(float x, float y) const {
        for (size_t i = 0; i < itemRects.size(); i++) {
            const auto& r = itemRects[i];
            if (x >= r.left && x < r.right && y >= r.top && y < r.bottom) return (int)i;
        }
        return -1;
    }

    bool hitFooter(float x, float y) const {
        return x >= footerRect.left && x < footerRect.right && y >= footerRect.top && y < footerRect.bottom;
    }

    void activateApp(const TrayApp& a) {
        close();
        if (HWND hw = findMainWindowForExe(a.exe)) {
            if (IsIconic(hw)) ShowWindow(hw, SW_RESTORE);
            SetForegroundWindow(hw);
            return;
        }
        if (a.launch.empty()) {
            openNativeWindowsTray();
            return;
        }
        const std::wstring dir = (a.launch.find(L'\\') != std::wstring::npos && a.launch.rfind(L"shell:", 0) != 0)
            ? a.launch.substr(0, a.launch.find_last_of(L'\\')) : L"";
        ShellExecuteW(nullptr, L"open", a.launch.c_str(), nullptr, dir.empty() ? nullptr : dir.c_str(), SW_SHOWNORMAL);
    }

    void showItemContextMenu(int idx, POINT screenPt) {
        if (idx < 0 || idx >= (int)apps.size()) return;
        const TrayApp app = apps[idx];
        std::vector<menu::Voce> items = {
            menu::titolo(app.name),
            menu::voce(tr(L"Openen", L"Open"), 1, L'\uE8A7'),
            menu::voce(tr(L"Bestandslocatie openen", L"Open file location"), 2, L'\uE838'),
            menu::separatore(),
            menu::voce(tr(L"Windows-systeemvak…", L"Windows tray…"), 3, L'\uE70D'),
            menu::separatore(),
            menu::voce(tr(L"Sluiten", L"Close"), 4, L'\uE8BB'),
        };
        inMenu = true;
        const UINT cmd = menu::mostra(items, screenPt, hwnd, false);
        inMenu = false;

        if (cmd == 1) {
            activateApp(app);
        } else if (cmd == 2) {
            close();
            ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"/select,\"" + app.exe + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
        } else if (cmd == 3) {
            close();
            openNativeWindowsTray();
        } else if (cmd == 4) {
            closeAppByExe(app.exe);
            Sleep(150);
            if (open) {
                refreshApps();
                draw();
            }
        } else if (open) {
            SetForegroundWindow(hwnd);
            draw();
        }
    }

    static LRESULT CALLBACK wndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
        if (m == WM_NCCREATE) {
            SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams);
        }
        auto* self = (Flyout*)GetWindowLongPtrW(h, GWLP_USERDATA);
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
            case WM_MOUSEMOVE: {
                if (self->animState == ANIM_CLOSING) return 0;
                TRACKMOUSEEVENT tm{sizeof(tm), TME_LEAVE, h, 0};
                TrackMouseEvent(&tm);
                const float x = (float)GET_X_LPARAM(l);
                const float y = (float)GET_Y_LPARAM(l) - (float)self->currentOffY;
                const int hi = self->hitItem(x, y);
                const bool hf = self->hitFooter(x, y);
                if (hi != self->hoverIdx || hf != self->hoverFooter) {
                    self->hoverIdx = hi;
                    self->hoverFooter = hf;
                    self->draw();
                }
                return 0;
            }
            case WM_MOUSELEAVE:
                if (self->animState == ANIM_CLOSING) return 0;
                if (self->hoverIdx != -1 || self->hoverFooter || self->pressedIdx != -1 || self->pressedFooter) {
                    self->hoverIdx = -1;
                    self->pressedIdx = -1;
                    self->hoverFooter = false;
                    self->pressedFooter = false;
                    self->draw();
                }
                return 0;
            case WM_LBUTTONDOWN: {
                if (self->animState == ANIM_CLOSING) return 0;
                const float x = (float)GET_X_LPARAM(l);
                const float y = (float)GET_Y_LPARAM(l) - (float)self->currentOffY;
                self->pressedIdx = self->hitItem(x, y);
                self->pressedFooter = self->hitFooter(x, y);
                self->draw();
                return 0;
            }
            case WM_LBUTTONUP: {
                if (self->animState == ANIM_CLOSING) return 0;
                const float x = (float)GET_X_LPARAM(l);
                const float y = (float)GET_Y_LPARAM(l) - (float)self->currentOffY;
                const int hi = self->hitItem(x, y);
                const bool hf = self->hitFooter(x, y);
                const int pi = self->pressedIdx;
                const bool pf = self->pressedFooter;
                self->pressedIdx = -1;
                self->pressedFooter = false;
                if (hi >= 0 && hi == pi && hi < (int)self->apps.size()) {
                    self->activateApp(self->apps[hi]);
                } else if (hf && pf) {
                    self->close();
                    openNativeWindowsTray();
                } else {
                    self->draw();
                }
                return 0;
            }
            case WM_RBUTTONUP: {
                if (self->animState == ANIM_CLOSING) return 0;
                const float x = (float)GET_X_LPARAM(l);
                const float y = (float)GET_Y_LPARAM(l) - (float)self->currentOffY;
                const int hi = self->hitItem(x, y);
                if (hi >= 0) {
                    POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                    ClientToScreen(h, &pt);
                    self->showItemContextMenu(hi, pt);
                }
                return 0;
            }
            case WM_KEYDOWN:
                if (self->animState == ANIM_CLOSING) return 0;
                if (w == VK_ESCAPE) { self->close(); return 0; }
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
                if (LOWORD(w) == WA_INACTIVE && !self->inMenu) {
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

} // namespace systray
