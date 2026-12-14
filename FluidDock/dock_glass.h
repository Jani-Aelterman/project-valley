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
#include <cstdint>
#include <vector>
#include "vetro_dock.h"
#include "superficie_dock.h"
#include "raggio.h"

namespace dockglass {

inline constexpr float TASKBAR_BLUR = 30.0f;
inline constexpr float TASKBAR_SAT = 1.0f;

inline D2D1_COLOR_F taskbarTint(bool dark) {
    return dark ? D2D1::ColorF(34.0f / 255.0f, 34.0f / 255.0f, 34.0f / 255.0f, 1.0f)
                : D2D1::ColorF(243.0f / 255.0f, 243.0f / 255.0f, 243.0f / 255.0f, 1.0f);
}

inline float taskbarOpacity(bool dark) {
    return dark ? 0.50f : 0.55f;
}

inline float taskbarLumOpacity(bool dark) {
    return dark ? 0.92f : 0.85f;
}

struct Params {
    int blur = 56;
    int opacity = 62;
    int saturation = 145;
    int edgeLight = 15;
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
    return taskbarTint(dark);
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

    void placeBehind(HWND fg, int x, int y, int w, int h, float dpi, float overrideRadius = -1.0f) {
        if (!ensure() || !fg) return;
        const auto& p = params();
        const float rad = (overrideRadius >= 0.0f) ? overrideRadius : cornerRadius(dpi);
        sfondo.imposta((float)p.blur, p.saturation / 100.0f, dpi, rad, w, h, 0, 0);
        // Put bgHwnd directly beneath fg in Z-order
        SetWindowPos(bgHwnd, fg, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }

    void placeBehindClipped(HWND fg, int winX, int curY, int w, int h, int clipTop, int clipBot, float dpi, float overrideRadius = -1.0f) {
        if (!ensure() || !fg) return;
        const int visTop = std::max(clipTop, curY);
        const int visBot = std::min(clipBot, curY + h);
        const int visH = visBot - visTop;
        if (visH < 2) {
            hide();
            return;
        }
        const auto& p = params();
        const float rad = (overrideRadius >= 0.0f) ? overrideRadius : cornerRadius(dpi);
        sfondo.imposta((float)p.blur, p.saturation / 100.0f, dpi, rad, w, h, 0, curY - visTop);
        SetWindowPos(bgHwnd, fg, winX, visTop, w, visH, SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOREDRAW);
    }

    void placeBehindCustom(HWND fg, int x, int y, int w, int h, float dpi, float blur, float sat, float rad,
                           float lumR = 0.0f, float lumG = 0.0f, float lumB = 0.0f, float lumA = 0.0f) {
        if (!ensure() || !fg) return;
        sfondo.imposta(blur, sat, dpi, rad, w, h, 0, 0, lumR, lumG, lumB, lumA);
        SetWindowPos(bgHwnd, fg, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }

    void placeBehindCustomClipped(HWND fg, int winX, int curY, int w, int h, int clipTop, int clipBot, float dpi,
                                  float blur, float sat, float rad,
                                  float lumR = 0.0f, float lumG = 0.0f, float lumB = 0.0f, float lumA = 0.0f) {
        if (!ensure() || !fg) return;
        const int visTop = std::max(clipTop, curY);
        const int visBot = std::min(clipBot, curY + h);
        const int visH = visBot - visTop;
        if (visH < 2) {
            hide();
            return;
        }
        sfondo.imposta(blur, sat, dpi, rad, w, h, 0, curY - visTop, lumR, lumG, lumB, lumA);
        SetWindowPos(bgHwnd, fg, winX, visTop, w, visH, SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOREDRAW);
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

class NoiseBrush {
public:
    ~NoiseBrush() { release(); }

    void release() {
        if (brush) { brush->Release(); brush = nullptr; }
        owner = nullptr;
    }

    ID2D1BitmapBrush* get(ID2D1RenderTarget* rt, bool dark) {
        if (!rt) return nullptr;
        const float op = dark ? 0.025f : 0.022f;
        if (brush && owner == rt) {
            brush->SetOpacity(op);
            return brush;
        }
        release();

        constexpr UINT sz = 256;
        std::vector<uint32_t> px(sz * sz);
        uint32_t s = 0x6D2B79F5u;
        auto nextByte = [&s]() -> uint32_t {
            s ^= s << 13;
            s ^= s >> 17;
            s ^= s << 5;
            return s & 0xFFu;
        };
        for (size_t i = 0; i < px.size(); i++) {
            // Triangular monochrome micro-grain (subtle frosted texture matching Windows 11 Acrylic)
            const uint32_t v = (nextByte() + nextByte()) >> 1;
            px[i] = (0xFFu << 24) | (v << 16) | (v << 8) | v;
        }

        ID2D1Bitmap* bmp = nullptr;
        D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        if (FAILED(rt->CreateBitmap(D2D1::SizeU(sz, sz), px.data(), sz * sizeof(uint32_t), &bp, &bmp)) || !bmp) {
            return nullptr;
        }

        D2D1_BITMAP_BRUSH_PROPERTIES bbp = D2D1::BitmapBrushProperties(
            D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        const HRESULT hr = rt->CreateBitmapBrush(bmp, &bbp, nullptr, &brush);
        bmp->Release();
        if (FAILED(hr) || !brush) {
            brush = nullptr;
            return nullptr;
        }
        brush->SetOpacity(op);
        owner = rt;
        return brush;
    }

private:
    ID2D1RenderTarget* owner = nullptr;
    ID2D1BitmapBrush* brush = nullptr;
};

} // namespace dockglass
