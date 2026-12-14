// Ritmo dei fotogrammi per schermo. DwmGetCompositionTimingInfo(nullptr) da' i tempi di un solo schermo (il principale):
// con due schermi a frequenze diverse (165 Hz e 75 Hz, audit sul doppio schermo, P1) FluidWin disegnava 165 fotogrammi
// al secondo anche sul secondo schermo, che ne mostra 75: piu' di meta' del lavoro perso e il movimento a strappi
// irregolari (12 e 18 ms invece di 13,3). Qui per ogni schermo:
// - la frequenza esatta (QueryDisplayConfig: 74,97 Hz, non i 74 interi di EnumDisplaySettings) e la scheda che lo
//   pilota (uscita fisica) e quella che rende, scritte nel registro per capire i portatili con due schede;
// - l'uscita DXGI per aspettarne il vblank (WaitForVBlank). Sui portatili con due schede senza MUX l'uscita del monitor
//   esterno puo' comparire sotto la scheda sbagliata o non comparire: allora si aspetta con un timer ad alta
//   risoluzione a scadenze regolari, al periodo di quello schermo (la fase non e' agganciata, la cadenza si').
// Usabile da piu' thread (il battito del vetro e l'onda della ricerca hanno un thread loro).
#pragma once
#include <windows.h>
#include <dxgi1_2.h>
#include <dwmapi.h>
#include <vector>
#include <utility>
#include <algorithm>
#include <cstdio>
#include <cstdarg>
#include <cwchar>

namespace ritmo {

struct Schermo {
    HMONITOR monitor = nullptr;
    IDXGIOutput* uscita = nullptr;   // (puo' mancare: allora attesa a timer)
    double periodo = 0;              // secondi tra due vblank (0 = sconosciuto)
    LUID scheda{};                   // la scheda dell'uscita fisica (QueryDisplayConfig, target)
    bool schedaNota = false;
};

struct Stato {
    SRWLOCK lock = SRWLOCK_INIT;
    std::vector<Schermo> schermi;
    bool letti = false;
};
inline Stato& stato() { static Stato s; return s; }

inline void (*registro)(const char*) = nullptr;

inline void scriviRiga(const char* f, ...) {
    if (!registro) return;
    char b[400]; va_list a; va_start(a, f); vsnprintf(b, sizeof(b), f, a); va_end(a);
    registro(b);
}

inline HMONITOR monitorDaNome(const wchar_t* nome) {
    struct Cerca { const wchar_t* nome; HMONITOR trovato; } c{nome, nullptr};
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR h, HDC, LPRECT, LPARAM l) -> BOOL {
        auto* c = reinterpret_cast<Cerca*>(l);
        MONITORINFOEXW mi{}; mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(h, &mi) && !wcscmp(mi.szDevice, c->nome)) { c->trovato = h; return FALSE; }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&c));
    return c.trovato;
}

// rilegge schermi, frequenze e uscite (all'avvio e a ogni cambio di schermi: WM_DISPLAYCHANGE). Mai nel ciclo dei
// fotogrammi, salvo la prima volta se nessuno l'ha chiamata prima
inline void rileggi() {
    std::vector<Schermo> nuovi;
    struct Scheda { LUID luid; wchar_t nome[128]; };
    std::vector<Scheda> schede;                                // (nomi per LUID: solo per il registro)
    std::vector<std::pair<HMONITOR, IDXGIOutput*>> uscite;     // uscite DXGI per monitor
    IDXGIFactory1* f = nullptr;
    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&f)))) {
        IDXGIAdapter1* ad = nullptr;
        for (UINT i = 0; f->EnumAdapters1(i, &ad) != DXGI_ERROR_NOT_FOUND; i++) {
            DXGI_ADAPTER_DESC1 ds{};
            if (SUCCEEDED(ad->GetDesc1(&ds))) { Scheda s{ds.AdapterLuid, {}}; wcsncpy(s.nome, ds.Description, 127); schede.push_back(s); }
            IDXGIOutput* o = nullptr;
            for (UINT j = 0; ad->EnumOutputs(j, &o) != DXGI_ERROR_NOT_FOUND; j++) {
                DXGI_OUTPUT_DESC d{};
                if (SUCCEEDED(o->GetDesc(&d)) && d.AttachedToDesktop && d.Monitor) { uscite.emplace_back(d.Monitor, o); o = nullptr; }
                if (o) o->Release();
            }
            ad->Release();
        }
        f->Release();
    }
    const auto nomeScheda = [&](const LUID& l) -> const wchar_t* {
        for (const auto& s : schede) if (s.luid.LowPart == l.LowPart && s.luid.HighPart == l.HighPart) return s.nome;
        return L"?";
    };
    // frequenze esatte e schede dai percorsi attivi
    // Gli schermi possono cambiare fra le due chiamate (collegamento, cambio di modo): QueryDisplayConfig risponde
    // ERROR_INSUFFICIENT_BUFFER e si rifanno le misure (come chiede la documentazione). Se non riesce si tiene
    // l'elenco di prima invece di svuotarlo (revisione R20261210-201708-S4): il prossimo WM_DISPLAYCHANGE riprova
    UINT32 np = 0, nm = 0;
    std::vector<DISPLAYCONFIG_PATH_INFO> p;
    std::vector<DISPLAYCONFIG_MODE_INFO> m;
    bool letto = false;
    for (int prova = 0; prova < 4 && !letto; prova++) {
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) != ERROR_SUCCESS) break;
        p.assign(np, {}); m.assign(nm, {});
        const LONG r = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, p.data(), &nm, m.data(), nullptr);
        if (r == ERROR_SUCCESS) letto = true;
        else if (r != ERROR_INSUFFICIENT_BUFFER) break;
    }
    {
        if (letto) {
            for (UINT32 i = 0; i < np; i++) {
                DISPLAYCONFIG_SOURCE_DEVICE_NAME sn{};
                sn.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME; sn.header.size = sizeof(sn);
                sn.header.adapterId = p[i].sourceInfo.adapterId; sn.header.id = p[i].sourceInfo.id;
                if (DisplayConfigGetDeviceInfo(&sn.header) != ERROR_SUCCESS) continue;
                const HMONITOR mon = monitorDaNome(sn.viewGdiDeviceName);
                if (!mon) continue;
                bool gia = false;
                for (const auto& s : nuovi) if (s.monitor == mon) gia = true;   // (schermi duplicati: un percorso basta)
                if (gia) continue;
                Schermo s; s.monitor = mon;
                const auto& r = p[i].targetInfo.refreshRate;
                if (r.Numerator && r.Denominator) s.periodo = std::clamp((double)r.Denominator / r.Numerator, 1.0 / 500, 1.0 / 24);
                s.scheda = p[i].targetInfo.adapterId; s.schedaNota = true;
                for (auto& u : uscite) if (u.first == mon && u.second && !s.uscita) { s.uscita = u.second; u.second = nullptr; }
                MONITORINFO mi{}; mi.cbSize = sizeof(mi); GetMonitorInfoW(mon, &mi);
                scriviRiga("ritmo: schermo %ls (%ld,%ld-%ld,%ld)%s a %.2f Hz; uscita fisica su %ls, resa da %ls; vblank %s",
                           sn.viewGdiDeviceName, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right, mi.rcMonitor.bottom,
                           (mi.dwFlags & MONITORINFOF_PRIMARY) ? " principale" : "", s.periodo > 0 ? 1.0 / s.periodo : 0.0,
                           nomeScheda(p[i].targetInfo.adapterId), nomeScheda(p[i].sourceInfo.adapterId),
                           s.uscita ? "dall'uscita DXGI" : "a timer (uscita DXGI non trovata)");
                nuovi.push_back(s);
            }
        }
    }
    for (auto& u : uscite) if (u.second) u.second->Release();   // (uscite di schermi non attivi o duplicati)
    Stato& st = stato();
    if (!letto) {
        for (auto& s : nuovi) if (s.uscita) s.uscita->Release();
        scriviRiga("ritmo: lettura degli schermi non riuscita, resta quella di prima");
        AcquireSRWLockExclusive(&st.lock); st.letti = true; ReleaseSRWLockExclusive(&st.lock);
        return;
    }
    AcquireSRWLockExclusive(&st.lock);
    for (auto& s : st.schermi) if (s.uscita) s.uscita->Release();
    st.schermi = std::move(nuovi);
    st.letti = true;
    ReleaseSRWLockExclusive(&st.lock);
}

// periodo del vblank del compositore (lo schermo che DWM usa come orologio: il principale)
inline double periodoDwm() {
    DWM_TIMING_INFO ti{}; ti.cbSize = sizeof(ti);
    if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &ti)) && ti.rateRefresh.uiNumerator && ti.rateRefresh.uiDenominator)
        return std::clamp((double)ti.rateRefresh.uiDenominator / ti.rateRefresh.uiNumerator, 1.0 / 500, 1.0 / 24);
    return 0;
}

// periodo dello schermo (0 se sconosciuto)
inline double periodo(HMONITOR m) {
    Stato& st = stato();
    if (!st.letti) rileggi();
    double p = 0;
    AcquireSRWLockShared(&st.lock);
    for (const auto& s : st.schermi) if (s.monitor == m) { p = s.periodo; break; }
    ReleaseSRWLockShared(&st.lock);
    return p;
}

// la scheda video che pilota lo schermo m (uscita fisica): false se non si sa
inline bool schedaDi(HMONITOR m, LUID& out) {
    Stato& st = stato();
    if (!st.letti) rileggi();
    bool ok = false;
    AcquireSRWLockShared(&st.lock);
    for (const auto& s : st.schermi) if (s.monitor == m && s.schedaNota) { out = s.scheda; ok = true; break; }
    ReleaseSRWLockShared(&st.lock);
    return ok;
}

// Lo schermo m e' sensibilmente piu' lento dell'orologio di DWM? (75 Hz contro 165 Hz). Con frequenze uguali o quasi
// tutto resta com'era (attese di DWM e Present(1)): il ritmo per schermo serve solo quando l'orologio di DWM e' piu'
// veloce dello schermo dove si anima
inline bool piuLento(HMONITOR m, double* per = nullptr) {
    const double pm = periodo(m), pd = periodoDwm();
    if (per) *per = pm;
    return pm > 0 && pd > 0 && pm > pd * 1.15;
}

inline double adesso() {
    static const double f = [] { LARGE_INTEGER q; QueryPerformanceFrequency(&q); return (double)q.QuadPart; }();
    LARGE_INTEGER c; QueryPerformanceCounter(&c); return (double)c.QuadPart / f;
}

// Aspetta il prossimo vblank dello schermo m: dall'uscita DXGI se c'e', altrimenti a timer a scadenze regolari (per
// thread: ogni thread che anima ha le sue). false: periodo sconosciuto, nessuna attesa fatta
inline bool aspettaVBlank(HMONITOR m) {
    Stato& st = stato();
    if (!st.letti) rileggi();
    IDXGIOutput* o = nullptr; double per = 0;
    AcquireSRWLockShared(&st.lock);
    for (const auto& s : st.schermi) if (s.monitor == m) { per = s.periodo; o = s.uscita; if (o) o->AddRef(); break; }
    ReleaseSRWLockShared(&st.lock);
    if (o) {
        const bool ok = SUCCEEDED(o->WaitForVBlank());
        o->Release();
        if (ok) return true;
    }
    if (per <= 0) return false;
    thread_local HANDLE timer = [] {
        HANDLE t = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
        return t ? t : CreateWaitableTimerW(nullptr, FALSE, nullptr);
    }();
    thread_local double scadenza = 0;
    thread_local HMONITOR di = nullptr;
    const double t = adesso();
    // ripartenza dopo una pausa, un cambio di schermo o un ritardo di piu' di un periodo: da adesso
    if (di != m || scadenza < t - per) { di = m; scadenza = t; }
    scadenza += per;
    const double attesa = scadenza - adesso();
    if (attesa > 0.0005) {
        LARGE_INTEGER dt; dt.QuadPart = -(LONGLONG)(attesa * 1e7);   // unita' da 100 ns, negativo = relativo
        if (timer && SetWaitableTimer(timer, &dt, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, 100);
        else Sleep((DWORD)(attesa * 1000));
    }
    return true;
}

}  // namespace ritmo
