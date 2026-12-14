// Base comune per le finestre "di vetro" di FluidWin fuori dal dock (indicatore del volume, banner delle notifiche,
// panoramica, ricerca, impostazioni): vetro acrilico di Windows 11 con gli angoli di DWM, disegno Direct2D sopra e
// dissolvenza con l'alfa della finestra. E' lo stesso schema dei menu (menu.h).
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
#include <d2d1.h>
#include <dwrite.h>
#include <string>
#include <vector>
#include <cmath>
#include <algorithm>
#include "raggio.h"
#include "fabbriche.h"
#include "dcomp_surface.h"
#include "testi.h"   // lingua dell'interfaccia (per tutte le finestre di vetro)
#include "ritmo.h"

namespace vetro {

inline int& temaModo() { static int m = 0; return m; } // 0=System, 1=Light, 2=Dark

inline bool temaScuro() {
    const int modo = temaModo();
    if (modo == 1) return false;
    if (modo == 2) return true;
    DWORD v = 1, n = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &n);
    return v == 0;
}

// WinUI 3 / Windows 11 system UI font
inline const wchar_t* famiglia(IDWriteFactory* f) {
    IDWriteFontCollection* c = nullptr; f->GetSystemFontCollection(&c, FALSE);
    const wchar_t* scelta = L"Segoe UI";
    for (const wchar_t* n : {L"Segoe UI Variable Text", L"Segoe UI"}) {
        UINT32 i = 0; BOOL e = FALSE; if (c) c->FindFamilyName(n, &i, &e);
        if (e) { scelta = n; break; }
    }
    if (c) c->Release();
    return scelta;
}

inline float dpiMonitor(HMONITOR mon) {
    UINT dx = 96, dy = 96;
    if (HMODULE sh = GetModuleHandleW(L"shcore.dll") ? GetModuleHandleW(L"shcore.dll") : LoadLibraryW(L"shcore.dll")) {
        typedef HRESULT (WINAPI *Fn)(HMONITOR, int, UINT*, UINT*);
        if (auto f = (Fn)GetProcAddress(sh, "GetDpiForMonitor")) if (SUCCEEDED(f(mon, 0, &dx, &dy))) return dx / 96.0f;
    }
    return 1.0f;
}

// Lo schermo dove sta il dock (si sposta col mouse sul bordo in basso di un altro schermo, come su macOS): vuoto
// finche' il dock non c'e'. Lo usa solo il thread principale
inline RECT& schermoDock() { static RECT r{}; return r; }

// Lo schermo "di lavoro" di FluidWin: quello del dock (volume, ricerca, banner, impostazioni, panoramica compaiono
// li'), altrimenti il principale
inline RECT areaPrincipale(bool lavoro = false) {
    MONITORINFO mi{}; mi.cbSize = sizeof(mi);
    const RECT& d = schermoDock();
    const HMONITOR m = IsRectEmpty(&d) ? MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY) : MonitorFromRect(&d, MONITOR_DEFAULTTOPRIMARY);
    GetMonitorInfoW(m, &mi);
    return lavoro ? mi.rcWork : mi.rcMonitor;
}

// Sempre lo schermo principale (l'angolo della panoramica sta li' e non si sposta col dock)
inline RECT areaPrimaria() {
    MONITORINFO mi{}; mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi);
    return mi.rcMonitor;
}

class Finestra {
public:
    HWND fin = nullptr;
    dcomp::Surface surf;
    ID2D1Factory* f2d = nullptr;
    ID2D1RenderTarget* rt = nullptr;
    ID2D1SolidColorBrush* pen = nullptr;
    IDWriteFactory* fdw = nullptr;
    const wchar_t* fam = L"Segoe UI Variable Text";
    int W = 0, H = 0;
    float dpi = 1;
    bool scuro = false;

    // angoli: preferenza di DWM (1 = squadrati, 2 = arrotondati, 3 = piccoli); attivabile: prende la tastiera
    // inCima: sempre sopra le altre finestre (indicatori, pannelli); senza, e' una finestra normale (impostazioni)
    bool crea(const wchar_t* classe, WNDPROC proc, void* io, bool attivabile, int angoli = 2, bool acrilico = true, bool inCima = true) {
        WNDCLASSW wc{};
        if (!GetClassInfoW(GetModuleHandleW(nullptr), classe, &wc)) {
            wc = {}; wc.lpfnWndProc = proc; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = classe;
            wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
            RegisterClassW(&wc);
        }
        // Use WS_EX_NOREDIRECTIONBITMAP + DirectComposition DXGI_ALPHA_MODE_PREMULTIPLIED (never WS_EX_LAYERED)
        // so Windows 11 OEM Transient Acrylic shines through cleanly with zero black background.
        DWORD ex = WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | (inCima ? WS_EX_TOPMOST : 0);
        if (!attivabile) ex |= WS_EX_NOACTIVATE;
        fin = CreateWindowExW(ex, classe, L"Project Valley", WS_POPUP | WS_THICKFRAME, 0, 0, 10, 10, nullptr, nullptr, GetModuleHandleW(nullptr), io);
        if (!fin) return false;
        scuro = temaScuro();
        MARGINS mg{-1, -1, -1, -1}; DwmExtendFrameIntoClientArea(fin, &mg);
        BOOL sc = scuro; DwmSetWindowAttribute(fin, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &sc, sizeof(sc));
        int tipo = acrilico ? 3 : 1; DwmSetWindowAttribute(fin, 38 /* DWMWA_SYSTEMBACKDROP_TYPE */, &tipo, sizeof(tipo));
        if (angoli == 2) raggio::registra(fin);
        else DwmSetWindowAttribute(fin, DWMWA_WINDOW_CORNER_PREFERENCE, &angoli, sizeof(angoli));
        BOOL niente = TRUE; DwmSetWindowAttribute(fin, DWMWA_TRANSITIONS_FORCEDISABLED, &niente, sizeof(niente));
        // Keep active translucent Acrylic even while unfocused / animating
        struct WinCompAttrData { uint32_t attrib; void* data; size_t cbData; };
        using FnSetWCA = BOOL(WINAPI*)(HWND, WinCompAttrData*);
        static FnSetWCA setWca = []() -> FnSetWCA {
            HMODULE u32 = GetModuleHandleW(L"user32.dll");
            return u32 ? (FnSetWCA)GetProcAddress(u32, "SetWindowCompositionAttribute") : nullptr;
        }();
        if (setWca) {
            BOOL active = TRUE;
            WinCompAttrData data{15 /* WCA_FORCE_ACTIVEWINDOW_APPEARANCE */, &active, sizeof(active)};
            setWca(fin, &data);
        }
        fdw = fabbriche::testo();
        if (!fdw) { DestroyWindow(fin); fin = nullptr; return false; }
        fam = famiglia(fdw);
        W = H = 10; creaRt();
        if (!rt) { DestroyWindow(fin); fin = nullptr; return false; }
        return true;
    }

    // tema chiaro/scuro riletto a ogni apertura
    void aggiornaTema() {
        scuro = temaScuro();
        BOOL sc = scuro; DwmSetWindowAttribute(fin, 20, &sc, sizeof(sc));
    }

    void posiziona(int x, int y, int w, int h, HWND dopo = HWND_TOPMOST, UINT extra = 0) {
        SetWindowPos(fin, dopo, x, y, w, h, SWP_NOACTIVATE | extra);
        const HMONITOR mon = MonitorFromWindow(fin, MONITOR_DEFAULTTONEAREST);
        dpi = dpiMonitor(mon);
        if (w != W || h != H || !rt) {
            W = std::max(1, w); H = std::max(1, h);
            if (rt) { if (!surf.resize(W, H)) { creaRt(); giroRt++; } }
            else creaRt();
        }
    }

    // No LWA_ALPHA on DirectComposition Acrylic windows (keeps real translucency intact)
    void alfa(double) {}

    IDWriteTextFormat* formato(float pt, DWRITE_FONT_WEIGHT peso = DWRITE_FONT_WEIGHT_NORMAL,
                               DWRITE_TEXT_ALIGNMENT al = DWRITE_TEXT_ALIGNMENT_LEADING, bool aCapo = false) {
        IDWriteTextFormat* f = nullptr;
        fdw->CreateTextFormat(fam, nullptr, peso, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, pt, L"it-it", &f);
        if (!f) return nullptr;
        testi::allinea(f, al);   // (in arabo da destra a sinistra, vedi testi.h)
        f->SetParagraphAlignment(aCapo ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR : DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        f->SetWordWrapping(aCapo ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        if (!aCapo) {
            IDWriteInlineObject* puntini = nullptr; fdw->CreateEllipsisTrimmingSign(f, &puntini);
            DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            f->SetTrimming(&tr, puntini);
            if (puntini) puntini->Release();
        }
        return f;
    }

    float larghezza(const std::wstring& s, IDWriteTextFormat* f) {
        IDWriteTextLayout* l = nullptr; float w = 0;
        if (SUCCEEDED(fdw->CreateTextLayout(s.c_str(), (UINT32)s.size(), f, 4000, 200, &l))) {
            DWRITE_TEXT_METRICS tm{}; l->GetMetrics(&tm); w = tm.widthIncludingTrailingWhitespace; l->Release();
        }
        return w;
    }

    void testo(const std::wstring& s, IDWriteTextFormat* f, const D2D1_RECT_F& r, D2D1_COLOR_F c) {
        if (!f || s.empty()) return;
        pen->SetColor(c);
        rt->DrawText(s.c_str(), (UINT32)s.size(), f, r, pen, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    D2D1_COLOR_F inchiostro(float a = 1) const {
        return scuro ? D2D1::ColorF(1, 1, 1, 0.92f * a) : D2D1::ColorF(0.08f, 0.08f, 0.1f, 0.9f * a);
    }

    // inizio del disegno: trasparente (alpha = 0) cosi' l'acrilico nativo di Windows 11 traspare pulito
    bool inizia(float = 1) {
        if (!rt) return false;
        rt->BeginDraw();
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        rt->Clear(D2D1::ColorF(0, 0, 0, 0));
        return true;
    }

    void finisci() {
        if (surf.endDraw() == (HRESULT)D2DERR_RECREATE_TARGET) { surf.release(); pen = nullptr; rt = nullptr; creaRt(); giroRt++; }
        ValidateRect(fin, nullptr);
    }

    // Cambia ogni volta che il render target viene ricreato: le bitmap create col vecchio (icone, anteprime) non valgono
    // sul nuovo. Chi ne tiene lo confronta prima di disegnare e le rifa' (audit FW-AUDIT-012)
    unsigned giroRt = 0;

    // raggio degli angoli del vetro in px (quello di DWM, che la mod di Windhawk puo' cambiare)
    float raggio() const { return raggio::vetro() * dpi; }

    void chiudi() {
        surf.release();
        pen = nullptr; rt = nullptr; fdw = nullptr; f2d = nullptr;
        if (fin) DestroyWindow(fin);
        fin = nullptr;
    }

private:
    void creaRt() {
        if (surf.create(fin, std::max(1, W), std::max(1, H))) {
            f2d = surf.factory();
            rt = surf.dc;
            pen = surf.brush;
        } else {
            f2d = nullptr; rt = nullptr; pen = nullptr;
        }
    }
};

// ---- battito: animazioni al ritmo dello schermo ----
// I timer di Windows (SetTimer da 15 ms) arrivano ~64 volte al secondo e irregolari: accanto al dock e al genio, che
// vanno alla frequenza del monitor, le finestre di vetro sembravano a scatti. Qui un solo thread con un timer ad alta
// risoluzione, alla frequenza dello schermo, manda alle finestre iscritte un messaggio per fotogramma; la procedura
// comune lo gira all'oggetto come un WM_TIMER con lo stesso id. Mai piu' di un messaggio in attesa per finestra.
class Battito {
public:
    static Battito& io() { static Battito* b = new Battito; return *b; }
    const UINT msg = RegisterWindowMessageW(L"FluidWin.Battito");

    void iscrivi(HWND h, UINT id) {
        EnterCriticalSection(&cs);
        bool c = false; for (auto& x : el) if (x.h == h && x.id == id) c = true;
        if (!c) el.push_back({h, id, 0, 0});
        LeaveCriticalSection(&cs);
        SetEvent(sveglia);
    }
    void togli(HWND h, UINT id) {
        EnterCriticalSection(&cs);
        for (size_t i = 0; i < el.size(); i++) if (el[i].h == h && el[i].id == id) { el.erase(el.begin() + i); break; }
        LeaveCriticalSection(&cs);
    }
    void ricevuto(HWND h, UINT id) {
        EnterCriticalSection(&cs);
        for (auto& x : el) if (x.h == h && x.id == id) x.inViaggio = 0;
        LeaveCriticalSection(&cs);
    }

private:
    struct Iscritto { HWND h; UINT id; LONG inViaggio; double quando = 0; };   // quando: prossimo fotogramma (secondi QPC)
    std::vector<Iscritto> el;
    CRITICAL_SECTION cs{};
    HANDLE sveglia = nullptr, timer = nullptr;

    Battito() {
        InitializeCriticalSection(&cs);
        sveglia = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
        if (!timer) timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);   // Windows vecchio: timer normale
        CloseHandle(CreateThread(nullptr, 0, giro, this, 0, nullptr));
    }
    static DWORD WINAPI giro(LPVOID p) {
        Battito* b = (Battito*)p;
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
        LARGE_INTEGER fq; QueryPerformanceFrequency(&fq);
        const auto adesso = [&] { LARGE_INTEGER c; QueryPerformanceCounter(&c); return (double)c.QuadPart / (double)fq.QuadPart; };
        for (;;) {
            // Ogni finestra al ritmo del suo schermo (frequenza letta ogni volta: puo' cambiare, e la finestra puo'
            // passare a un altro schermo)
            const double pDwm = ritmo::periodoDwm();
            const double t = adesso();
            double prossimo = t + 0.1;
            EnterCriticalSection(&b->cs);
            const bool vuoto = b->el.empty();
            for (size_t i = 0; i < b->el.size();) {
                Iscritto& x = b->el[i];
                if (!IsWindow(x.h)) { b->el.erase(b->el.begin() + i); continue; }
                double per = ritmo::periodo(MonitorFromWindow(x.h, MONITOR_DEFAULTTONEAREST));
                if (per <= 0) per = pDwm > 0 ? pDwm : 1.0 / 60;
                per = std::clamp(per, 1.0 / 500, 1.0 / 24);
                if (t >= x.quando - 0.0005) {
                    if (!x.inViaggio && PostMessageW(x.h, b->msg, x.id, 0)) x.inViaggio = 1;
                    x.quando = (t - x.quando < per) ? x.quando + per : t + per;
                }
                prossimo = std::min(prossimo, x.quando);
                i++;
            }
            LeaveCriticalSection(&b->cs);
            if (vuoto) { WaitForSingleObject(b->sveglia, INFINITE); continue; }
            const double attesa = std::clamp(prossimo - adesso(), 0.0005, 1.0 / 24);
            LARGE_INTEGER dt; dt.QuadPart = -(LONGLONG)(attesa * 1e7);   // unita' da 100 ns, negativo = relativo
            if (b->timer && SetWaitableTimer(b->timer, &dt, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(b->timer, 100);
            else Sleep(8);
        }
    }
};
// millisecondi precisi per le animazioni (GetTickCount64 va a scatti di ~15,6 ms: a 180-240 Hz il movimento saltellava)
inline ULONGLONG ms() {
    static const double f = [] { LARGE_INTEGER q; QueryPerformanceFrequency(&q); return (double)q.QuadPart / 1000.0; }();
    LARGE_INTEGER c; QueryPerformanceCounter(&c); return (ULONGLONG)(c.QuadPart / f);
}
// secondi con i decimali, per le molle: con i millisecondi interi a 60 Hz il passo alternava 16 e 17 ms (un piccolo
// tremolio nelle animazioni del notch)
inline double secondi() {
    static const double f = [] { LARGE_INTEGER q; QueryPerformanceFrequency(&q); return (double)q.QuadPart; }();
    LARGE_INTEGER c; QueryPerformanceCounter(&c); return (double)c.QuadPart / f;
}
// al posto di SetTimer(fin, id, 15) e KillTimer(fin, id) per le animazioni
inline void battito(HWND h, UINT id) { if (h) Battito::io().iscrivi(h, id); }
inline void fermaBattito(HWND h, UINT id) { if (h) Battito::io().togli(h, id); }

// procedura comune: WM_NCCALCSIZE (niente bordi), WM_ERASEBKGND; il resto lo gestisce l'oggetto
template <class T> LRESULT CALLBACK procedura(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCREATE) SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams);
    T* io = (T*)GetWindowLongPtrW(h, GWLP_USERDATA);
    // battito (vedi Battito): per l'oggetto e' un WM_TIMER con lo stesso id
    if (m == Battito::io().msg && m) {
        Battito::io().ricevuto(h, (UINT)w);
        LRESULT r = 0; if (io) io->messaggio(h, WM_TIMER, w, 0, r);
        return 0;
    }
    switch (m) {
        case WM_NCCALCSIZE: if (w) return 0; break;
        case WM_NCHITTEST: return HTCLIENT;
        case WM_ERASEBKGND: return 1;
        // Alt+F4 (o un programma che chiede di chiudere): la finestra si chiude come col suo Esc, ma non si distrugge
        // mai (FluidWin la riusa: distrutta, non si sarebbe piu' riaperta fino al riavvio)
        case WM_CLOSE: { LRESULT r = 0; if (!(io && io->messaggio(h, m, w, l, r))) ShowWindow(h, SW_HIDE); return 0; }
        case WM_PAINT: {
            // la zona da ridisegnare si svuota sempre, anche se l'oggetto non ha ancora disegnato (finestra mai
            // mostrata, senza superficie): altrimenti WM_PAINT tornerebbe all'infinito e, avendo la precedenza,
            // bloccherebbe i WM_TIMER di tutto il thread (le animazioni di FluidWin)
            // da nascosta non si disegna: il disegno stesso (Direct2D su una finestra nascosta) la rinvalidava
            LRESULT r = 0;
            if (io && IsWindowVisible(h)) io->messaggio(h, m, w, l, r);
            PAINTSTRUCT ps; BeginPaint(h, &ps); EndPaint(h, &ps);   // (ValidateRect da solo non bastava)
            return 0;
        }
    }
    if (io) { LRESULT r = 0; if (io->messaggio(h, m, w, l, r)) return r; }
    return DefWindowProcW(h, m, w, l);
}

// curve per le animazioni
inline double uscita(double x) { x = std::clamp(x, 0.0, 1.0); return 1 - std::pow(1 - x, 3); }
inline double molla(double x) {   // arriva con un piccolo rimbalzo
    x = std::clamp(x, 0.0, 1.0);
    return 1 - std::exp(-6.5 * x) * std::cos(7.5 * x);
}

}  // namespace vetro
