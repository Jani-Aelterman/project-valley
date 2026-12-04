// Shared Dock-style Windows.UI.Composition Glass Backdrop + Fluent 2 rounded border
// Gives Action Center and System Tray flyouts the exact same live blur, tint, saturation,
// corner radius, and 1px Fluent 2 border as the Project Valley Dock.
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
#include <d2d1.h>
#include <algorithm>
#include "vetro_dock.h"
#include "superficie_dock.h"
#include "raggio.h"

namespace dockglass {

struct Params {
    int blur = 52;
    int opacity = 58;
    int saturation = 175;
    int edgeLight = 18;
};

inline Params& params() {
    static Params p;
    return p;
}

inline float cornerRadius(float dpi) {
    // Match dock corner style (8px Rounded, 4px Slightly rounded, 0px Square)
    const int st = raggio::stile();
    const float base = (st == 2) ? 0.0f : (st == 1 ? 4.0f : 8.0f);
    return base * dpi;
}

inline D2D1_COLOR_F surfaceTint(bool dark) {
    // Exact same dark/light tint as FluidDock (dock.h)
    return dark ? D2D1::ColorF(19.0f / 255.0f, 21.0f / 255.0f, 25.0f / 255.0f, 1.0f)
                : D2D1::ColorF(249.0f / 255.0f, 249.0f / 255.0f, 251.0f / 255.0f, 1.0f);
}

inline D2D1_COLOR_F accentColor(bool dark) {
    // Prefer Windows 11 Explorer AccentPalette (index 1 = SystemAccentColorLight2 in dark mode, index 4 = Dark1 in light mode)
    BYTE pal[32]{};
    DWORD palSz = sizeof(pal);
    if (RegGetValueW(HKEY_CURRENT_USER, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent",
                     L"AccentPalette", RRF_RT_REG_BINARY, nullptr, pal, &palSz) == ERROR_SUCCESS && palSz >= 20) {
        const int idx = dark ? 1 : 4;
        return D2D1::ColorF(pal[idx * 4 + 0] / 255.0f, pal[idx * 4 + 1] / 255.0f, pal[idx * 4 + 2] / 255.0f, 1.0f);
    }

    // Fallback: DWM AccentColor (ABGR) or DwmGetColorizationColor
    DWORD abgr = 0, sz = sizeof(abgr);
    float r = 0.0f, g = 0.471f, b = 0.831f;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM", L"AccentColor",
                     RRF_RT_REG_DWORD, nullptr, &abgr, &sz) == ERROR_SUCCESS && abgr != 0) {
        r = (abgr & 0xFF) / 255.0f;
        g = ((abgr >> 8) & 0xFF) / 255.0f;
        b = ((abgr >> 16) & 0xFF) / 255.0f;
    } else {
        DWORD argb = 0; BOOL opaque = FALSE;
        if (SUCCEEDED(DwmGetColorizationColor(&argb, &opaque))) {
            r = ((argb >> 16) & 0xFF) / 255.0f;
            g = ((argb >> 8) & 0xFF) / 255.0f;
            b = (argb & 0xFF) / 255.0f;
        }
    }
    if (dark) {
        r = r + (1.0f - r) * 0.22f;
        g = g + (1.0f - g) * 0.22f;
        b = b + (1.0f - b) * 0.22f;
    }
    return D2D1::ColorF(r, g, b, 1.0f);
}

inline void drawSurface(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
                        int w, int h, float dpi, bool dark) {
    if (!rt || !brush) return;
    const auto& p = params();
    const float rad = cornerRadius(dpi);
    vetrodock::disegnaSuperficie(rt, brush, {0.0f, 0.0f, (float)w, (float)h}, rad, dpi,
                                 surfaceTint(dark), p.opacity / 100.0f, p.edgeLight / 100.0f);
}

class Backdrop {
public:
    ~Backdrop() { destroy(); }

    bool ensure() {
        if (bgHwnd && ready) return true;
        if (!bgHwnd) {
            static bool reg = false;
            if (!reg) {
                WNDCLASSW wc{};
                wc.lpfnWndProc = DefWindowProcW;
                wc.hInstance = GetModuleHandleW(nullptr);
                wc.lpszClassName = L"NextValley.DockGlassBg";
                RegisterClassW(&wc);
                reg = true;
            }
            bgHwnd = CreateWindowExW(
                WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TRANSPARENT,
                L"NextValley.DockGlassBg", L"", WS_POPUP,
                0, 0, 10, 10, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
            if (!bgHwnd) return false;
            BOOL noTrans = TRUE;
            DwmSetWindowAttribute(bgHwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &noTrans, sizeof(noTrans));
            int noRound = 1; // DWMWCP_DONOTROUND (vetrodock::Sfondo handles rounded clip natively)
            DwmSetWindowAttribute(bgHwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &noRound, sizeof(noRound));
        }
        ready = sfondo.avvia(bgHwnd);
        return ready;
    }

    void placeBehind(HWND fg, int x, int y, int w, int h, float dpi) {
        if (!ensure() || !fg) return;
        const auto& p = params();
        const float rad = cornerRadius(dpi);
        sfondo.imposta((float)p.blur, p.saturation / 100.0f, dpi, rad, w, h, 0, 0);
        // Put bgHwnd directly beneath fg in Z-order
        SetWindowPos(bgHwnd, fg, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }

    void hide() {
        if (bgHwnd) ShowWindow(bgHwnd, SW_HIDE);
    }

    void destroy() {
        sfondo.chiudi();
        ready = false;
        if (bgHwnd) { DestroyWindow(bgHwnd); bgHwnd = nullptr; }
    }

    HWND handle() const { return bgHwnd; }

private:
    HWND bgHwnd = nullptr;
    vetrodock::Sfondo sfondo;
    bool ready = false;
};

} // namespace dockglass
