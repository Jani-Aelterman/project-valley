// DirectComposition + Direct2D premultiplied-alpha surface for Windows 11 Acrylic/Mica popup windows.
// Unlike ID2D1HwndRenderTarget (which always presents opaque RGB(0,0,0) with alpha=255 and covers DWM backdrops),
// DXGI_ALPHA_MODE_PREMULTIPLIED via CreateSwapChainForComposition lets DWMWA_SYSTEMBACKDROP_TYPE shine through cleanly.
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <d2d1_1.h>
#include <dcomp.h>
#include <algorithm>
#include "gpu.h"

namespace dcomp {

struct Shared {
    ID2D1Factory1* f2d = nullptr;
    ID2D1Device* d2dev = nullptr;
    IDCompositionDevice* comp = nullptr;
    IDXGIFactory2* dxgi = nullptr;

    static Shared& get() {
        static Shared s = [] {
            Shared r;
            ID3D11Device* dev = gpu::condivisa().dev;
            if (!dev) return r;
            IDXGIDevice1* dd = nullptr;
            if (FAILED(dev->QueryInterface(__uuidof(IDXGIDevice1), (void**)&dd)) || !dd) return r;
            D2D1_FACTORY_OPTIONS fo{};
            if (SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &fo, (void**)&r.f2d)) && r.f2d) {
                r.f2d->CreateDevice(dd, &r.d2dev);
            }
            DCompositionCreateDevice(dd, __uuidof(IDCompositionDevice), (void**)&r.comp);
            CreateDXGIFactory2(0, __uuidof(IDXGIFactory2), (void**)&r.dxgi);
            dd->Release();
            return r;
        }();
        return s;
    }

    bool ok() const { return f2d && d2dev && comp && dxgi && gpu::condivisa().dev; }
};

class Surface {
public:
    ID2D1DeviceContext* dc = nullptr;
    ID2D1SolidColorBrush* brush = nullptr;

    ~Surface() { release(); }

    bool create(HWND hwnd, int w, int h) {
        release();
        auto& s = Shared::get();
        if (!s.ok() || !hwnd) return false;
        W = std::max(1, w);
        H = std::max(1, h);

        DXGI_SWAP_CHAIN_DESC1 sd{};
        sd.Width = (UINT)W;
        sd.Height = (UINT)H;
        sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 2;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        sd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;

        if (FAILED(s.dxgi->CreateSwapChainForComposition(gpu::condivisa().dev, &sd, nullptr, &sc)) || !sc) { release(); return false; }
        if (FAILED(s.comp->CreateTargetForHwnd(hwnd, TRUE, &target)) || !target) { release(); return false; }
        if (FAILED(s.comp->CreateVisual(&visual)) || !visual) { release(); return false; }
        if (FAILED(visual->SetContent(sc)) || FAILED(target->SetRoot(visual)) || FAILED(s.comp->Commit())) { release(); return false; }
        if (FAILED(s.d2dev->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc)) || !dc) { release(); return false; }
        dc->SetDpi(96.0f, 96.0f);
        dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        if (!bindBackbuffer()) { release(); return false; }
        if (FAILED(dc->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), &brush)) || !brush) { release(); return false; }
        offX = 0.0f;
        offY = 0.0f;
        return true;
    }

    void setOffset(float ox, float oy) {
        if (!visual || (ox == offX && oy == offY)) return;
        offX = ox;
        offY = oy;
        visual->SetOffsetX(ox);
        visual->SetOffsetY(oy);
        if (auto* c = Shared::get().comp) c->Commit();
    }

    bool resize(int w, int h) {
        w = std::max(1, w);
        h = std::max(1, h);
        if (w == W && h == H && bmp) return true;
        if (!sc || !dc) return false;
        dc->SetTarget(nullptr);
        if (bmp) { bmp->Release(); bmp = nullptr; }
        if (FAILED(sc->ResizeBuffers(2, (UINT)w, (UINT)h, DXGI_FORMAT_B8G8R8A8_UNORM, 0))) return false;
        W = w;
        H = h;
        return bindBackbuffer();
    }

    HRESULT endDraw() {
        if (!dc || !sc) return E_FAIL;
        HRESULT hr = dc->EndDraw();
        if (SUCCEEDED(hr)) {
            hr = sc->Present(0, 0);
            if (auto* c = Shared::get().comp) c->Commit();
        }
        return hr;
    }

    void release() {
        if (dc) dc->SetTarget(nullptr);
        if (brush) { brush->Release(); brush = nullptr; }
        if (bmp) { bmp->Release(); bmp = nullptr; }
        if (dc) { dc->Release(); dc = nullptr; }
        if (visual) { visual->SetContent(nullptr); visual->Release(); visual = nullptr; }
        if (target) { target->SetRoot(nullptr); target->Release(); target = nullptr; }
        if (auto* c = Shared::get().comp) c->Commit();
        if (sc) { sc->Release(); sc = nullptr; }
        W = H = 0;
        offX = offY = 0.0f;
    }

    ID2D1Factory1* factory() const { return Shared::get().f2d; }

private:
    IDXGISwapChain1* sc = nullptr;
    IDCompositionTarget* target = nullptr;
    IDCompositionVisual* visual = nullptr;
    ID2D1Bitmap1* bmp = nullptr;
    int W = 0, H = 0;
    float offX = 0.0f, offY = 0.0f;

    bool bindBackbuffer() {
        IDXGISurface* surf = nullptr;
        if (FAILED(sc->GetBuffer(0, __uuidof(IDXGISurface), (void**)&surf)) || !surf) return false;
        D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);
        HRESULT hr = dc->CreateBitmapFromDxgiSurface(surf, &bp, &bmp);
        surf->Release();
        if (FAILED(hr) || !bmp) return false;
        dc->SetTarget(bmp);
        return true;
    }
};

} // namespace dcomp
