// Anteprime delle finestre di un'app sopra la sua icona del dock (issue #24: "sarebbe bello vedere le anteprime delle
// app"). Mouse fermo mezzo secondo su un'icona con finestre aperte: sopra compaiono, una per finestra, delle schede di
// vetro separate con il titolo, una "x" per chiuderla e la miniatura dal vivo di DWM (DwmRegisterThumbnail, la stessa
// della panoramica: nessuna finestra vera viene toccata). La scheda sotto il mouse si alza un poco, come un tasto
// pronto a essere premuto (richiesta dell'utente: prima era un unico vetro con le anteprime dentro). Clic su una
// scheda: quella finestra davanti. Le schede non prendono il fuoco (l'app in uso resta attiva). Quando aprirle e
// chiuderle lo decide il dock (dock.h, controllaAnteprime).
// Ogni scheda e' una finestra di vetro sua (acrilico, angoli e ombra di Windows); le finestre si creano la prima volta
// e poi si riusano. Le finestre ridotte a icona non hanno una miniatura (DWM non la disegna): al suo posto la scritta.
#pragma once
#include "vetro.h"
#include "testi.h"
#include <dwmapi.h>
#include <shobjidl.h>
#include <windowsx.h>
#include <vector>
#include <string>
#include <memory>
#include <functional>
#include <algorithm>

namespace anteprime {

class Anteprime {
public:
    std::function<void(HWND)> scegli;           // clic su una scheda: porta davanti quella finestra
    std::function<void(HWND)> chiudiFinestra;   // clic sulla "x": la chiude (con l'animazione di chiusura)

    bool aperta() const { return mostrata && !chiudendo; }
    bool mouseSopra() const { for (const auto& s : schede) if (s->dentro) return true; return false; }
    int icona() const { return iconaDi; }        // indice dell'icona del dock per cui sono aperte (-1 nessuna)

    // Apre (o rifa' per un'altra icona) dal lato interno del dock, accanto all'icona (rettangolo a riposo, coordinate dello
    // schermo; cima: il bordo interno del dock, una y o ai lati una x; latoDock_: vedi latoDock) e oltre il quale stanno le schede,
    // dentro l'area di lavoro, con le finestre nell'ordine dato (al massimo quelle che
    // entrano in larghezza). dietro: la finestra delle icone del dock, sotto la quale le schede escono e rientrano
    void apri(const std::vector<HWND>& finestre, RECT icona, LONG cima, RECT area, int indiceIcona, HWND dietro, int latoDock_ = 0, const std::wstring& iconaApp = L"") {
        for (auto& s : schede) s->togliMiniatura();
        // (cima: per il dock ai lati e' una x, il bordo interno; l'ancora sta li', all'altezza dell'icona)
        const POINT ancora = latoDock_ >= 2 ? POINT{cima, (icona.top + icona.bottom) / 2} : POINT{(icona.left + icona.right) / 2, cima};
        iconaR = icona; hDietro = dietro;
        const HMONITOR mon = MonitorFromPoint(ancora, MONITOR_DEFAULTTONEAREST);
        dpi = vetro::dpiMonitor(mon);
        // quante entrano: n schede larghe largoScheda() con n-1 spazi, piu' 4 px per lato (xGiusta). Prima si contava
        // LARGO senza i bordi: 7 schede a 125% su 1920 px, larghe 1980 (R20261119-205727-S4)
        // (ai lati in colonna: quante ne entrano in altezza)
        latoDock = std::clamp(latoDock_, 0, 3);
        const int spazio = latoDock >= 2 ? (int)(area.bottom - area.top) : (int)(area.right - area.left);
        const int entrano = std::max(1, (int)((spazio - 8 + GAP * dpi) / (lungoScheda() + GAP * dpi)));
        std::vector<UINT> fallbackPx; int fallbackW = 0, fallbackH = 0;
        if (!iconaApp.empty() && iconaApp.rfind(L"*", 0) != 0) {
            pixelDaPercorso(iconaApp, (int)std::lround(48 * dpi), fallbackW, fallbackH, fallbackPx);
        }
        n = 0;
        for (HWND h : finestre) {
            if (n >= std::min(entrano, MAX)) break;
            if (!IsWindow(h)) continue;
            if (n >= (int)schede.size()) schede.push_back(std::make_unique<Scheda>());
            Scheda& s = *schede[n];
            if (!s.v.fin && !s.v.crea(L"FluidWin.Anteprima", vetro::procedura<Anteprime>, this, false)) { schede.pop_back(); break; }
            s.v.aggiornaTema();
            s.h = h;
            wchar_t t[256] = L""; GetWindowTextW(h, t, 256);   // (testo interno: per le finestre di un altro processo nessun messaggio)
            s.titolo = t;
            s.ridotta = IsIconic(h) != FALSE;
            // Register live DWM thumbnail even for minimized windows (DWM keeps cached surface on Windows 11)
            SIZE srcSz{};
            if (SUCCEEDED(DwmRegisterThumbnail(s.v.fin, h, &s.th)) && s.th &&
                SUCCEEDED(DwmQueryThumbnailSourceSize(s.th, &srcSz)) && srcSz.cx > 0 && srcSz.cy > 0) {
                const float fw = (float)srcSz.cx, fh = (float)srcSz.cy;
                const float sc = std::min((LARGO - 2 * RIENTRO) * dpi / fw, (ALTO - 2 * RIENTRO) * dpi / fh);
                s.mw = fw * sc; s.mh = fh * sc;
            } else {
                s.togliMiniatura();
                RECT r{};
                if (s.ridotta) { WINDOWPLACEMENT wp{sizeof(wp)}; if (GetWindowPlacement(h, &wp)) r = wp.rcNormalPosition; }
                else GetWindowRect(h, &r);
                const float fw = (float)std::max(1L, r.right - r.left), fh = (float)std::max(1L, r.bottom - r.top);
                const float sc = std::min((LARGO - 2 * RIENTRO) * dpi / fw, (ALTO - 2 * RIENTRO) * dpi / fh);
                s.mw = fw * sc; s.mh = fh * sc;
            }
            s.rilasciaIcona();
            s.iconaPx.clear(); s.iconaW = 0; s.iconaH = 0;
            if (!pixelIconaFinestra(h, s.iconaW, s.iconaH, s.iconaPx) && !fallbackPx.empty()) {
                s.iconaPx = fallbackPx; s.iconaW = fallbackW; s.iconaH = fallbackH;
            }
            s.dentro = false; s.sopraX = false; s.su = 0;
            s.xPronta = false;   // (posizione da prendere subito, senza scivolare)
            n++;
        }
        if (n == 0) return;
        if (!fTitolo || !fIcona || fDpi != dpi) {
            if (fTitolo) { fTitolo->Release(); fTitolo = nullptr; }
            if (fIcona) { fIcona->Release(); fIcona = nullptr; }
            fTitolo = schede[0]->v.formato(12.5f * dpi, DWRITE_FONT_WEIGHT_NORMAL);
            if (schede[0]->v.fdw) {
                IDWriteFactory* fdw = schede[0]->v.fdw;
                const wchar_t* fIc = L"Segoe Fluent Icons";
                IDWriteFontCollection* col = nullptr;
                if (SUCCEEDED(fdw->GetSystemFontCollection(&col, FALSE)) && col) {
                    UINT32 idx = 0; BOOL ok = FALSE;
                    col->FindFamilyName(fIc, &idx, &ok);
                    if (!ok) fIc = L"Segoe MDL2 Assets";
                    col->Release();
                }
                if (SUCCEEDED(fdw->CreateTextFormat(fIc, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                                    DWRITE_FONT_STRETCH_NORMAL, 10.0f * dpi, L"it-it", &fIcona)) && fIcona) {
                    fIcona->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                    fIcona->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                }
            }
            fDpi = dpi;
        }
        // (ai lati la fila e' una colonna: ancoraX, areaL e areaR sono y, y0 e' la x delle schede)
        const bool vert = latoDock >= 2;
        ancoraX = vert ? ancora.y : ancora.x; areaL = vert ? area.top : area.left; areaR = vert ? area.bottom : area.right;
        switch (latoDock) {
            case 1: y0 = std::min((int)area.bottom - 4 - altoScheda(), (int)ancora.y + (int)(12 * dpi)); break;
            case 2: y0 = std::min((int)area.right - 4 - largoScheda(), (int)ancora.x + (int)(12 * dpi)); break;
            case 3: y0 = std::max((int)area.left + 4, (int)ancora.x - (int)(12 * dpi) - largoScheda()); break;
            default: y0 = std::max((int)area.top + 4, (int)ancora.y - (int)(12 * dpi) - altoScheda());
        }
        iconaDi = indiceIcona;
        mostrata = true; chiudendo = false;
        g = std::min(g, 1.0);   // (riaperte mentre si chiudevano: si riparte da dov'erano)
        t0 = vetro::secondi() - g * durata();
        tPasso = vetro::secondi();
        for (int i = (int)schede.size() - 1; i >= n; i--) schede[i]->nascondi();   // (quelle in piu' di prima)
        aggiorna();
        for (int i = 0; i < n; i++) ShowWindow(schede[i]->v.fin, SW_SHOWNOACTIVATE);
        avvia();
    }

    // chiusura animata: lo stesso percorso dell'apertura all'indietro (le schede si restringono in quadrati che
    // rientrano dietro l'icona), l'ultima uscita per prima
    void chiudi() {
        if (!mostrata || chiudendo) return;
        chiudendo = true;
        t0 = vetro::secondi() - (1 - g) * durata();
        avvia();
    }

    // Le schede delle finestre che non ci sono piu' (distrutte, o nascoste da app che si chiudono nell'area di notifica)
    // se ne vanno, le altre scivolano al loro posto; nessuna rimasta: si chiudono. La chiama il dock a ogni controllo
    // (80 ms) mentre sono aperte. E' anche l'unico modo in cui la "x" toglie una scheda: la toglie la finestra che se
    // ne va davvero, non il clic, cosi' se l'app chiede "Salvare?" e si annulla la scheda resta (R20261119-205727-S1, S2)
    void riconcilia() {
        if (!mostrata || chiudendo) return;
        bool cambiate = false;
        for (int i = n - 1; i >= 0; i--) {
            const HWND h = schede[i]->h;
            if (!IsWindow(h) || !IsWindowVisible(h)) togli(h);
            else {
                Scheda& s = *schede[i];
                const bool rid = IsIconic(h) != FALSE;
                if (rid != s.ridotta) { s.ridotta = rid; cambiate = true; }
                wchar_t t[256] = L""; GetWindowTextW(h, t, 256);
                if (s.titolo != t) { s.titolo = t; cambiate = true; }
                if (!s.th) {
                    SIZE srcSz{};
                    if (SUCCEEDED(DwmRegisterThumbnail(s.v.fin, h, &s.th)) && s.th &&
                        SUCCEEDED(DwmQueryThumbnailSourceSize(s.th, &srcSz)) && srcSz.cx > 0 && srcSz.cy > 0) {
                        const float fw = (float)srcSz.cx, fh = (float)srcSz.cy;
                        const float sc = std::min((LARGO - 2 * RIENTRO) * dpi / fw, (ALTO - 2 * RIENTRO) * dpi / fh);
                        s.mw = fw * sc; s.mh = fh * sc;
                        cambiate = true;
                    } else {
                        s.togliMiniatura();
                    }
                }
            }
            if (!mostrata || chiudendo) return;   // (togli ha chiuso l'ultima)
        }
        if (cambiate) aggiorna();
    }

private:
    void togli(HWND h) {
        for (int i = 0; i < n; i++) if (schede[i]->h == h) {
            schede[i]->togliMiniatura();
            schede[i]->nascondi();
            auto via = std::move(schede[i]);
            schede.erase(schede.begin() + i);
            schede.push_back(std::move(via));   // (la finestra resta, in fondo, per la prossima volta)
            n--;
            if (n == 0) { chiudi(); return; }
            avvia();
            return;
        }
    }

public:
    bool messaggio(HWND w, UINT m, WPARAM wp, LPARAM l, LRESULT& r) {
        Scheda* s = nullptr; int i = -1;
        for (int j = 0; j < (int)schede.size(); j++) if (schede[j]->v.fin == w) { s = schede[j].get(); i = j; }
        if (!s) return false;
        switch (m) {
            case WM_TIMER: if (wp == 1) passo(); return true;
            case WM_PAINT: disegna(*s); return true;
            case WM_MOUSEMOVE: {
                if (!s->dentro) { TRACKMOUSEEVENT tm{sizeof(tm), TME_LEAVE, w, 0}; TrackMouseEvent(&tm); s->dentro = true; avvia(); }
                const bool sx = s->dentro && s->piena && inX(*s, (float)GET_X_LPARAM(l), (float)GET_Y_LPARAM(l));
                if (sx != s->sopraX) { s->sopraX = sx; disegna(*s); }
                return true;
            }
            case WM_MOUSELEAVE: s->dentro = false; s->sopraX = false; avvia(); disegna(*s); return true;
            case WM_LBUTTONUP: {
                if (chiudendo || i >= n) return true;
                const HWND h = s->h;
                // (la x solo a scheda intera: mentre cresce le misure non sono quelle di rettX)
                if (s->dentro && s->piena && inX(*s, (float)GET_X_LPARAM(l), (float)GET_Y_LPARAM(l))) { if (chiudiFinestra) chiudiFinestra(h); }   // (la scheda: riconcilia)
                else { chiudi(); if (scegli) scegli(h); }
                return true;
            }
            case WM_MOUSEACTIVATE: r = MA_NOACTIVATE; return true;   // (il clic non toglie il fuoco all'app in uso)
            case WM_CLOSE: chiudi(); return true;
        }
        return false;
    }

    ~Anteprime() { for (auto& s : schede) s->togliMiniatura(); if (fTitolo) fTitolo->Release(); if (fIcona) fIcona->Release(); }

private:
    static bool pixelDaHicon(HICON hi, int& w, int& h, std::vector<UINT>& px) {
        if (!hi) return false;
        ICONINFO ii{};
        if (!GetIconInfo(hi, &ii)) return false;
        if (!ii.hbmColor) { if (ii.hbmMask) DeleteObject(ii.hbmMask); return false; }
        BITMAP bm{};
        GetObject(ii.hbmColor, sizeof(bm), &bm);
        w = bm.bmWidth; h = bm.bmHeight;
        if (w <= 0 || h <= 0) {
            DeleteObject(ii.hbmColor);
            if (ii.hbmMask) DeleteObject(ii.hbmMask);
            return false;
        }
        px.assign((size_t)w * h, 0);
        BITMAPINFO bi{}; bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
        HDC scr = GetDC(nullptr);
        const int got = GetDIBits(scr, ii.hbmColor, 0, h, px.data(), &bi, DIB_RGB_COLORS);
        bool alfa = false;
        if (got) {
            for (UINT p : px) if (p >> 24) { alfa = true; break; }
            if (!alfa && ii.hbmMask) {
                std::vector<UINT> mask((size_t)w * h, 0);
                if (GetDIBits(scr, ii.hbmMask, 0, h, mask.data(), &bi, DIB_RGB_COLORS)) {
                    for (size_t i = 0; i < px.size(); i++) {
                        const UINT a = (mask[i] & 0x00FFFFFF) ? 0u : 255u;
                        px[i] = (a << 24) | (px[i] & 0x00FFFFFF);
                    }
                    alfa = true;
                }
            }
        }
        ReleaseDC(nullptr, scr);
        DeleteObject(ii.hbmColor);
        if (ii.hbmMask) DeleteObject(ii.hbmMask);
        if (!got) return false;
        for (UINT& p : px) {
            UINT a = alfa ? (p >> 24) : 255;
            UINT r = ((p >> 16) & 255) * a / 255, g = ((p >> 8) & 255) * a / 255, b = (p & 255) * a / 255;
            p = (a << 24) | (r << 16) | (g << 8) | b;
        }
        return true;
    }

    static bool pixelIconaFinestra(HWND hw, int& w, int& h, std::vector<UINT>& px) {
        if (!IsWindow(hw)) return false;
        HICON hi = nullptr;
        DWORD_PTR res = 0;
        if (SendMessageTimeoutW(hw, WM_GETICON, ICON_SMALL2, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 50, &res) && res) hi = (HICON)res;
        if (!hi && SendMessageTimeoutW(hw, WM_GETICON, ICON_BIG, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 50, &res) && res) hi = (HICON)res;
        if (!hi) hi = (HICON)GetClassLongPtrW(hw, GCLP_HICONSM);
        if (!hi) hi = (HICON)GetClassLongPtrW(hw, GCLP_HICON);
        return pixelDaHicon(hi, w, h, px);
    }

    static bool pixelDaPercorso(const std::wstring& percorso, int lato, int& w, int& h, std::vector<UINT>& px) {
        IShellItemImageFactory* fab = nullptr;
        if (FAILED(SHCreateItemFromParsingName(percorso.c_str(), nullptr, IID_PPV_ARGS(&fab))) || !fab) return false;
        HBITMAP hb = nullptr;
        const HRESULT hr = fab->GetImage({lato, lato}, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hb);
        fab->Release();
        if (FAILED(hr) || !hb) return false;
        BITMAP bm{}; GetObject(hb, sizeof(bm), &bm);
        w = bm.bmWidth; h = bm.bmHeight;
        if (w <= 0 || h <= 0) { DeleteObject(hb); return false; }
        px.assign((size_t)w * h, 0);
        BITMAPINFO bi{}; bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
        HDC scr = GetDC(nullptr);
        const int got = GetDIBits(scr, hb, 0, h, px.data(), &bi, DIB_RGB_COLORS);
        ReleaseDC(nullptr, scr);
        DeleteObject(hb);
        if (!got) return false;
        bool alfa = false;
        for (UINT p : px) if (p >> 24) { alfa = true; break; }
        for (UINT& p : px) {
            UINT a = alfa ? (p >> 24) : 255;
            UINT r = ((p >> 16) & 255) * a / 255, g = ((p >> 8) & 255) * a / 255, b = (p & 255) * a / 255;
            p = (a << 24) | (r << 16) | (g << 8) | b;
        }
        return true;
    }

    static constexpr float LARGO = 224, ALTO = 132, TESTA = 30, GAP_T = 6, PAD = 10, GAP = 8, SALITA = 0;
    static constexpr float RIENTRO = 0;
    static constexpr int MAX = 8;
    static constexpr double CORSA = 0.18, SFALSA = 0.025;
    struct Scheda {
        vetro::Finestra v;
        HWND h = nullptr; HTHUMBNAIL th = nullptr;
        std::wstring titolo;
        bool ridotta = false, dentro = false, sopraX = false;
        bool piena = false;   // alla sua misura finale (la x si clicca solo cosi')
        float mw = 0, mh = 0;
        double su = 0;    // 0..1: quanto e' alzata (mouse sopra), inseguito con una molla morbida
        double x = 0;     // posizione orizzontale che si vede (insegue quella giusta quando una scheda se ne va)
        bool xPronta = false;   // x non ancora presa: prima era x < 0, ma sugli schermi a sinistra le x sono negative (R20261121-001416-S17)
        // contenuto disegnato alla misura finale e rimpicciolito nella finestra di adesso (sc, tx, ty), con opacita' op
        float sc = 1, tx = 0, ty = 0, op = 1;
        std::vector<UINT> iconaPx;
        int iconaW = 0, iconaH = 0;
        ID2D1Bitmap* iconaBmp = nullptr;
        unsigned iconaGiro = 0;
        void rilasciaIcona() { if (iconaBmp) { iconaBmp->Release(); iconaBmp = nullptr; } }
        void togliMiniatura() { if (th) DwmUnregisterThumbnail(th); th = nullptr; }
        void nascondi() { if (v.fin) ShowWindow(v.fin, SW_HIDE); dentro = false; sopraX = false; piena = false; }
        ~Scheda() { togliMiniatura(); rilasciaIcona(); }
    };
    std::vector<std::unique_ptr<Scheda>> schede;   // le prime n sono quelle mostrate
    int n = 0;
    IDWriteTextFormat *fTitolo = nullptr, *fIcona = nullptr;
    float fDpi = 0, dpi = 1;
    int y0 = 0, iconaDi = -1;
    int latoDock = 0;          // lato del dock (0 basso, 1 alto, 2 sinistra, 3 destra): le schede escono dal lato interno
    LONG ancoraX = 0, areaL = 0, areaR = 0;
    RECT iconaR{};             // l'icona a riposo, da dove escono le schede
    HWND hDietro = nullptr;    // la finestra delle icone del dock: sotto di lei mentre escono e rientrano
    bool mostrata = false, chiudendo = false;
    double g = 0;              // 0..1: avanzamento lineare di tutta la comparsa (all'indietro mentre si chiudono)
    double t0 = 0, tPasso = 0;

    double durata() const { return CORSA + std::max(0, n - 1) * SFALSA; }
    int largoScheda() const { return (int)std::lround((LARGO + 2 * PAD) * dpi); }
    int altoScheda() const { return (int)std::lround((PAD + TESTA + GAP_T + ALTO + PAD) * dpi); }

    // posizione giusta della scheda i lungo la fila: centrate sull'icona, dentro l'area di lavoro (ai lati, in colonna:
    // ancoraX, areaL e areaR sono allora y)
    int lungoScheda() const { return latoDock >= 2 ? altoScheda() : largoScheda(); }   // lungo la fila (ai lati: in colonna)
    double xGiusta(int i) const {
        const double tot = n * lungoScheda() + (n - 1) * GAP * dpi;
        const double x0 = std::clamp((double)ancoraX - tot / 2, (double)areaL + 4, std::max((double)areaL + 4, (double)areaR - 4 - tot));
        return x0 + i * (lungoScheda() + GAP * dpi);
    }
    D2D1_RECT_F rettX() const { return {(PAD + LARGO - 28) * dpi, (PAD + 3) * dpi, (PAD + LARGO) * dpi, (PAD + 27) * dpi}; }
    bool inX(const Scheda&, float x, float y) const { const D2D1_RECT_F r = rettX(); return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }

    // Animazione al ritmo dello schermo, sempre sulla stessa finestra (la prima scheda creata): le schede cambiano
    // ordine quando una se ne va, e un aggancio sulla "prima" di oggi non si spegnerebbe piu' sulla prima di ieri
    HWND hBattito = nullptr;
    void avvia() { if (!hBattito && !schede.empty()) hBattito = schede[0]->v.fin; if (hBattito) vetro::battito(hBattito, 1); }

    // un fotogramma: comparsa o scomparsa, schede alzate sotto il mouse, schede che scivolano al loro posto
    void passo() {
        const double ora = vetro::secondi(), t = ora - t0;
        const double dt = std::clamp(ora - tPasso, 1.0 / 360, 1.0 / 30);
        tPasso = ora;
        g = std::clamp(chiudendo ? 1 - t / durata() : t / durata(), 0.0, 1.0);
        bool muove = chiudendo || g < 1;
        for (int i = 0; i < n; i++) {
            Scheda& s = *schede[i];
            const double suObj = s.dentro && !chiudendo ? 1.0 : 0.0;
            s.su = suObj + (s.su - suObj) * std::exp(-dt / 0.06);
            if (std::abs(s.su - suObj) < 0.004) s.su = suObj; else muove = true;
            const double xObj = xGiusta(i);
            if (!s.xPronta || std::abs(s.x - xObj) < 0.5) { s.x = xObj; s.xPronta = true; } else { s.x = xObj + (s.x - xObj) * std::exp(-dt / 0.05); muove = true; }
        }
        aggiorna();
        if (chiudendo && g <= 0) {
            vetro::fermaBattito(hBattito, 1);
            for (auto& s : schede) { s->togliMiniatura(); s->nascondi(); }
            mostrata = false; chiudendo = false; iconaDi = -1; n = 0;
            return;
        }
        if (!muove) vetro::fermaBattito(hBattito, 1);
    }

    static double liscia(double x) { x = std::clamp(x, 0.0, 1.0); return x * x * (3 - 2 * x); }

    void aggiorna() {
        const int LW = largoScheda(), LH = altoScheda();
        for (int i = 0; i < n; i++) {
            Scheda& s = *schede[i];
            if (!s.xPronta) { s.x = xGiusta(i); s.xPronta = true; }
            const double r = std::clamp((g * durata() - i * SFALSA) / CORSA, 0.0, 1.0);
            const double ease = vetro::uscita(r);
            const double off = (1.0 - ease) * 10.0 * dpi;
            double px = s.x, py = (double)y0;
            if (latoDock == 0) py += off;
            else if (latoDock == 1) py -= off;
            else if (latoDock == 2) px -= off;
            else px += off;
            s.piena = !chiudendo && r >= 0.4;
            s.v.posiziona((int)std::lround(px), (int)std::lround(py), LW, LH, HWND_TOPMOST);
            s.sc = 1.0f; s.tx = 0.0f; s.ty = 0.0f;
            s.op = (float)liscia(r);
            if (s.th) {
                const float mx = (PAD + LARGO / 2) * dpi, my = (PAD + TESTA + GAP_T + ALTO / 2) * dpi;
                DWM_THUMBNAIL_PROPERTIES p{};
                p.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_OPACITY | DWM_TNP_SOURCECLIENTAREAONLY;
                p.rcDestination = {(LONG)std::lround(mx - s.mw / 2), (LONG)std::lround(my - s.mh / 2),
                                   (LONG)std::lround(mx + s.mw / 2), (LONG)std::lround(my + s.mh / 2)};
                p.fVisible = s.op > 0.01f; p.opacity = (BYTE)std::lround(255 * std::clamp(s.op, 0.0f, 1.0f)); p.fSourceClientAreaOnly = FALSE;
                DwmUpdateThumbnailProperties(s.th, &p);
            }
            disegna(s);
        }
    }

    void disegna(Scheda& s) {
        if (!mostrata || !s.v.fin || !IsWindowVisible(s.v.fin) || !s.v.inizia()) return;
        const float d = dpi;
        // Richer translucent Windows 11 Acrylic tint + subtle hover brighten + crisp 1px inner Fluent border
        s.v.pen->SetColor(s.v.scuro ? D2D1::ColorF(0.12f, 0.12f, 0.14f, 0.24f) : D2D1::ColorF(0.96f, 0.96f, 0.98f, 0.28f));
        s.v.rt->FillRectangle({0, 0, (float)s.v.W, (float)s.v.H}, s.v.pen);
        if (s.su > 0.01) {
            s.v.pen->SetColor(s.v.scuro ? D2D1::ColorF(1, 1, 1, 0.05f * (float)s.su) : D2D1::ColorF(0, 0, 0, 0.03f * (float)s.su));
            s.v.rt->FillRectangle({0, 0, (float)s.v.W, (float)s.v.H}, s.v.pen);
        }
        {
            const float rad = std::max(0.0f, s.v.raggio() - 0.5f);
            s.v.pen->SetColor(s.v.scuro ? D2D1::ColorF(1, 1, 1, 0.09f + 0.06f * (float)s.su)
                                        : D2D1::ColorF(0, 0, 0, 0.08f + 0.05f * (float)s.su));
            s.v.rt->DrawRoundedRectangle({{0.5f, 0.5f, (float)s.v.W - 0.5f, (float)s.v.H - 0.5f}, rad, rad}, s.v.pen, 1.0f);
        }
        if (s.op > 0.01f) {
            if (!s.iconaPx.empty() && (!s.iconaBmp || s.iconaGiro != s.v.giroRt)) {
                s.rilasciaIcona();
                const D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
                s.v.rt->CreateBitmap(D2D1::SizeU((UINT32)s.iconaW, (UINT32)s.iconaH), s.iconaPx.data(), (UINT32)s.iconaW * 4, &bp, &s.iconaBmp);
                s.iconaGiro = s.v.giroRt;
            }
            s.v.rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                    D2D1::IdentityMatrix(), s.op), nullptr);
            if (s.iconaBmp) {
                const float iy = (PAD + (TESTA - 16) / 2.0f) * d;
                s.v.rt->DrawBitmap(s.iconaBmp, {PAD * d, iy, (PAD + 16) * d, iy + 16 * d}, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }
            const D2D1_RECT_F rx = rettX();
            const float titleRight = s.su > 0.05 ? (rx.left - 6 * d) : ((PAD + LARGO) * d);
            const D2D1_COLOR_F titleCol = s.v.scuro ? D2D1::ColorF(1, 1, 1, 0.96f) : D2D1::ColorF(0.08f, 0.08f, 0.10f, 0.92f);
            s.v.testo(s.titolo.empty() ? std::wstring(L"—") : s.titolo, fTitolo,
                      {(s.iconaBmp ? PAD + 24 : PAD) * d, PAD * d, titleRight, (PAD + TESTA) * d}, titleCol);
            // Windows 11 close button: appears only on card hover
            if (s.su > 0.01) {
                const float xa = (float)std::clamp(s.su, 0.0, 1.0);
                if (s.sopraX) {
                    s.v.pen->SetColor(D2D1::ColorF(0xC4 / 255.0f, 0x2B / 255.0f, 0x1C / 255.0f, 0.96f * xa));
                    s.v.rt->FillRoundedRectangle({rx, 4 * d, 4 * d}, s.v.pen);
                }
                s.v.pen->SetColor(s.sopraX ? D2D1::ColorF(1, 1, 1, xa) : s.v.inchiostro(0.85f * xa));
                if (fIcona) {
                    const wchar_t g[2] = {L'\uE8BB', 0};
                    s.v.rt->DrawText(g, 1, fIcona, rx, s.v.pen);
                } else {
                    const float cx = (rx.left + rx.right) / 2, cy = (rx.top + rx.bottom) / 2;
                    s.v.rt->DrawLine({cx - 3.5f * d, cy - 3.5f * d}, {cx + 3.5f * d, cy + 3.5f * d}, s.v.pen, 1.25f * d);
                    s.v.rt->DrawLine({cx + 3.5f * d, cy - 3.5f * d}, {cx - 3.5f * d, cy + 3.5f * d}, s.v.pen, 1.25f * d);
                }
            }
            const float mx = (PAD + LARGO / 2) * d, my = (PAD + TESTA + GAP_T + ALTO / 2) * d;
            const D2D1_RECT_F m = {mx - s.mw / 2, my - s.mh / 2, mx + s.mw / 2, my + s.mh / 2};
            if (s.th) {
                s.v.pen->SetColor(s.v.scuro ? D2D1::ColorF(1, 1, 1, 0.08f) : D2D1::ColorF(0, 0, 0, 0.08f));
                s.v.rt->DrawRectangle({m.left - 0.5f, m.top - 0.5f, m.right + 0.5f, m.bottom + 0.5f}, s.v.pen, 1.0f);
            } else {
                s.v.pen->SetColor(s.v.scuro ? D2D1::ColorF(1, 1, 1, 0.06f) : D2D1::ColorF(0, 0, 0, 0.04f));
                s.v.rt->FillRoundedRectangle({m, 6 * d, 6 * d}, s.v.pen);
                s.v.pen->SetColor(s.v.scuro ? D2D1::ColorF(1, 1, 1, 0.08f) : D2D1::ColorF(0, 0, 0, 0.07f));
                s.v.rt->DrawRoundedRectangle({{m.left + 0.5f, m.top + 0.5f, m.right - 0.5f, m.bottom - 0.5f}, 5.5f * d, 5.5f * d}, s.v.pen, 1.0f);
                if (s.iconaBmp) {
                    const float isz = 36 * d;
                    s.v.rt->DrawBitmap(s.iconaBmp, {mx - isz / 2, my - isz / 2, mx + isz / 2, my + isz / 2}, 0.92f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                } else {
                    s.v.testo(s.ridotta ? testi::t(L"Ridotta a icona", L"Minimized") : testi::t(L"Anteprima non disponibile", L"No preview"),
                              fTitolo, {m.left + 10 * d, m.top, m.right - 10 * d, m.bottom}, s.v.inchiostro(0.6f));
                }
            }
            s.v.rt->PopLayer();
        }
        s.v.finisci();
    }
};

}  // namespace anteprime
