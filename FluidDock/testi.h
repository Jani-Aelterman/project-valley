// Lingua dell'interfaccia di FluidWin, scelta nelle impostazioni (al primo avvio quella di Windows). Solo i testi che
// si vedono cambiano lingua; il codice resta in italiano.
// Uso: testi::t(L"Impostazioni", L"Settings"), letto al momento di disegnare: cambiando lingua basta ridisegnare.
// Italiano e inglese stanno nel codice; le altre lingue in traduzioni.h, cercate con il testo inglese. Un testo senza
// traduzione resta in inglese (con --log lo si legge nel registro, una volta per testo: vedi mancante).
// Arabo: si legge da destra a sinistra. I formati di testo prendono la direzione RTL ma restano allineati dove li ha
// messi il disegno (vedi allinea): l'interfaccia non si capovolge, si legge bene il testo.
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dwrite.h>
#include <atomic>
#include <cwchar>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <mutex>
#include <functional>
#include <string>

namespace testi {

enum Lingua { ITALIANO = 0, INGLESE = 1, SPAGNOLO = 2, FRANCESE = 3, TEDESCO = 4, PORTOGHESE = 5, ARABO = 6, TURCO = 7, NEDERLANDS = 8, N_LINGUE = 9 };

// atomica: la leggono anche i thread di lavoro (aggiornamenti, widget) mentre l'interfaccia la cambia (S12)
inline std::atomic<int>& lingua() { static std::atomic<int> l{ITALIANO}; return l; }
inline int attuale() { const int l = lingua(); return l >= 0 && l < N_LINGUE ? l : INGLESE; }
inline bool inglese() { return attuale() == INGLESE; }
inline bool italiano() { return attuale() == ITALIANO; }
inline bool rtl() { return attuale() == ARABO; }

// nome di ogni lingua nella lingua stessa (scelta nelle impostazioni)
inline const wchar_t* nome(int l) {
    static const wchar_t* n[N_LINGUE] = {L"Italiano", L"English", L"Español", L"Français", L"Deutsch", L"Português", L"العربية", L"Türkçe", L"Nederlands"};
    return l >= 0 && l < N_LINGUE ? n[l] : n[INGLESE];
}

// registro dei testi senza traduzione (lo collega fluidwin.cpp con --log)
inline std::function<void(const wchar_t*)>& registro() { static std::function<void(const wchar_t*)> r; return r; }

}  // namespace testi

#include "traduzioni.h"

namespace testi {

namespace dettagli {
// indice: testo inglese -> riga di traduzioni::RIGHE (fatto una volta, anche da un thread di lavoro: statica locale)
inline const std::unordered_map<std::wstring_view, int>& indice() {
    static const std::unordered_map<std::wstring_view, int> m = [] {
        std::unordered_map<std::wstring_view, int> x;
        x.reserve(sizeof(traduzioni::RIGHE) / sizeof(traduzioni::RIGHE[0]));
        for (int i = 0; i < (int)(sizeof(traduzioni::RIGHE) / sizeof(traduzioni::RIGHE[0])); i++) x.emplace(traduzioni::RIGHE[i][0], i);
        return x;
    }();
    return m;
}
inline void mancante(const wchar_t* en) {
    if (!registro()) return;
    static std::mutex m; static std::unordered_set<std::wstring> visti;
    {
        std::lock_guard<std::mutex> g(m);
        if (!visti.insert(en).second) return;
    }
    registro()(en);
}
}  // namespace dettagli

// il testo nella lingua scelta. Per le lingue in traduzioni.h il puntatore resta valido per sempre; senza traduzione
// torna en stesso (quindi vale finche' vale en)
inline const wchar_t* olandese(const wchar_t* en) {
    if (!en || !*en) return en;
    static const std::unordered_map<std::wstring_view, const wchar_t*> m = {
        {L"Downloads", L"Downloads"},
        {L"Recycle Bin", L"Prullenbak"},
        {L"Apps", L"Apps"},
        {L"Open", L"Openen"},
        {L"Open folder", L"Map openen"},
        {L"Empty Recycle Bin…", L"Prullenbak leegmaken…"},
        {L"Open new window", L"Nieuw venster openen"},
        {L"Run as administrator", L"Als administrator uitvoeren"},
        {L"Open file location", L"Bestandslocatie openen"},
        {L"Remove from dock", L"Verwijderen van dock"},
        {L"Add to dock", L"Vastmaken aan dock"},
        {L"Hide from dock", L"Verbergen van dock"},
        {L"Close", L"Sluiten"},
        {L"Close all windows", L"Alle vensters sluiten"},
        {L"Show desktop", L"Bureaublad weergeven"},
        {L"Restore windows", L"Vensters herstellen"},
        {L"Hidden apps", L"Verborgen apps"},
        {L"Show all", L"Alles weergeven"},
        {L"Tasks", L"Taken"},
        {L"Project Valley settings…", L"Project Valley-instellingen…"},
        {L"Quit Project Valley", L"Project Valley afsluiten"},
        {L"Search for an app", L"Zoek een app"},
        {L"Search apps", L"Zoek apps"},
        {L"Search apps, files…", L"Zoek apps, bestanden…"},
        {L"Search apps, files and folders…", L"Zoek apps, bestanden en mappen…"},
        {L"Files and folders", L"Bestanden en mappen"},
        {L"Search “", L"Zoek “"},
        {L"” in File Explorer", L"” in Verkenner"},
        {L"All apps", L"Alle apps"},
        {L"No apps found", L"Geen apps gevonden"},
        {L"Uninstall", L"Verwijderen"},
        {L"Uninstall…", L"Verwijderen…"},
        {L"Sleep", L"Slaapstand"},
        {L"Hibernate", L"Sluimerstand"},
        {L"Restart", L"Opnieuw opstarten"},
        {L"Shut down", L"Afsluiten"},
        {L"Lock", L"Vergrendelen"},
        {L"Sign out", L"Afmelden"},
        {L"Account settings", L"Accountinstellingen"},
        {L"Start", L"Start"},
        {L"App", L"App"},
        {L"System sounds", L"Systeemgeluiden"},
        {L"Settings", L"Instellingen"},
        {L"Project Valley settings", L"Project Valley-instellingen"},
        {L"Search apps, files, settings…", L"Zoek apps, bestanden, instellingen…"},
        {L"Enter to copy the result", L"Druk op Enter om resultaat te kopiëren"},
        {L"” on the web", L"” op het web"},
        {L"In the default browser", L"In de standaardbrowser"},
        {L"Display", L"Beeldscherm"},
        {L"Sound", L"Geluid"},
        {L"Notifications", L"Meldingen"},
        {L"Bluetooth & devices", L"Bluetooth en apparaten"},
        {L"Wi-Fi", L"Wi-Fi"},
        {L"Network & internet", L"Netwerk en internet"},
        {L"Personalization", L"Persoonlijke instellingen"},
        {L"Background", L"Achtergrond"},
        {L"Colors and dark mode", L"Kleuren en donkere modus"},
        {L"Installed apps", L"Geïnstalleerde apps"},
        {L"Default apps", L"Standaard-apps"},
        {L"Startup apps", L"Opstart-apps"},
        {L"Accounts", L"Accounts"},
        {L"Date & time", L"Tijd en taal"},
        {L"Language & region", L"Taal en regio"},
        {L"Keyboard & typing", L"Toetsenbord en typen"},
        {L"Mouse", L"Muis"},
        {L"Power", L"Energie"},
        {L"Storage", L"Opslag"},
        {L"Windows Update", L"Windows Update"},
        {L"Windows Security", L"Windows-beveiliging"},
        {L"Privacy & security", L"Privacy en beveiliging"},
        {L"Printers & scanners", L"Printers en scanners"},
        {L"About", L"Info"},
        {L"Gaming", L"Gaming"},
        {L"Accessibility", L"Toegankelijkheid"},
        {L"Control Panel", L"Configuratiescherm"},
        {L"Task Manager", L"Taakbeheer"},
        {L"Empty", L"Leeg"},
        {L"Open Downloads", L"Downloads openen"},
        {L"Search", L"Zoeken"},
        {L"Sunny", L"Zonnig"},
        {L"Mostly sunny", L"Overwegend zonnig"},
        {L"Partly cloudy", L"Half bewolkt"},
        {L"Overcast", L"Bewolkt"},
        {L"Fog", L"Mist"},
        {L"Drizzle", L"Motregen"},
        {L"Rain", L"Regen"},
        {L"Snow", L"Sneeuw"},
        {L"Showers", L"Buien"},
        {L"Snow showers", L"Sneeuwbuien"},
        {L"Thunderstorm", L"Onweer"},
        {L"Weather", L"Weer"},
        {L"Desktop", L"Bureaublad"},
    };
    const auto it = m.find(std::wstring_view(en));
    return it != m.end() ? it->second : en;
}

inline const wchar_t* t(const wchar_t* it, const wchar_t* en) {
    const int l = attuale();
    if (l == ITALIANO) return it;
    if (l == INGLESE || !en || !*en) return en;
    if (l == NEDERLANDS) return olandese(en);
    if (it) for (const auto& r : traduzioni::PER_ITALIANO) if (!wcscmp(r[0], it)) return r[l - 1];
    const auto& m = dettagli::indice();
    const auto k = m.find(std::wstring_view(en));
    if (k == m.end()) { dettagli::mancante(en); return en; }
    const wchar_t* s = traduzioni::RIGHE[k->second][l - 1];
    return s && *s ? s : en;
}

// nome della lingua per date e orari (GetDateFormatEx). Arabo d'Egitto: calendario gregoriano (quello saudita e'
// l'egiriano, e le date non corrisponderebbero al resto di Windows)
inline const wchar_t* locale() {
    static const wchar_t* n[N_LINGUE] = {L"it-IT", L"en-US", L"es-ES", L"fr-FR", L"de-DE", L"pt-BR", L"ar-EG", L"tr-TR", L"nl-NL"};
    return n[attuale()];
}
// codice di due lettere (ricerca delle citta' del meteo)
inline const wchar_t* codice() {
    static const wchar_t* n[N_LINGUE] = {L"it", L"en", L"es", L"fr", L"de", L"pt", L"ar", L"tr", L"nl"};
    return n[attuale()];
}
// separatore dei decimali nei risultati dei calcoli
inline wchar_t virgola() { const int l = attuale(); return l == INGLESE || l == ARABO ? L'.' : L','; }

// lingua al primo avvio: quella di Windows se FluidWin la conosce, altrimenti inglese
inline int predefinita() {
    switch (PRIMARYLANGID(GetUserDefaultUILanguage())) {
        case LANG_ITALIAN: return ITALIANO;
        case LANG_SPANISH: return SPAGNOLO;
        case LANG_FRENCH: return FRANCESE;
        case LANG_GERMAN: return TEDESCO;
        case LANG_PORTUGUESE: return PORTOGHESE;
        case LANG_ARABIC: return ARABO;
        case LANG_TURKISH: return TURCO;
        case LANG_DUTCH: return NEDERLANDS;
        default: return INGLESE;
    }
}

// Testo dell'utente (una ricerca, un nome) dentro una frase: in arabo lo si isola (FSI ... PDI) cosi' l'ordine dei suoi
// caratteri non si mescola con quello della frase. Prima "7+5" dentro "Cerca “...” sul web" diventava "5+7"
// (i due caratteri come numeri: scritti nella stringa letterale GCC avvisa di un contesto bidirezionale non chiuso)
inline std::wstring isola(const std::wstring& s) {
    if (!rtl()) return s;
    // (LRE ... PDF: provato, gli isolati FSI ... PDI DirectWrite non li applica e "7+5" restava "5+7")
    std::wstring r(1, (wchar_t)0x202A);
    // i controlli di direzione dentro il testo (incollati) potrebbero chiudere l'incorporamento e capovolgere il resto
    // della frase: in questa copia, che serve solo a disegnare, si tolgono (LRE..RLO, LRI..PDI; R20261121-140048-S10)
    for (const wchar_t c : s) if (!((c >= 0x202A && c <= 0x202E) || (c >= 0x2066 && c <= 0x2069))) r += c;
    r += (wchar_t)0x202C;
    return r;
}

// Allineamento di un formato di testo, da usare al posto di SetTextAlignment. In arabo la direzione e' da destra a
// sinistra, e LEADING/TRAILING si scambiano: cosi' il testo resta dalla parte dove lo mette il disegno (pensato da
// sinistra a destra), ma la punteggiatura e i numeri dentro la frase seguono le regole dell'arabo
inline void allinea(IDWriteTextFormat* f, DWRITE_TEXT_ALIGNMENT al) {
    if (!f) return;
    if (rtl()) {
        f->SetReadingDirection(DWRITE_READING_DIRECTION_RIGHT_TO_LEFT);
        if (al == DWRITE_TEXT_ALIGNMENT_LEADING) al = DWRITE_TEXT_ALIGNMENT_TRAILING;
        else if (al == DWRITE_TEXT_ALIGNMENT_TRAILING) al = DWRITE_TEXT_ALIGNMENT_LEADING;
    }
    f->SetTextAlignment(al);
}

}  // namespace testi
