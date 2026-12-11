#pragma once
#include <d2d1.h>
#include <algorithm>

namespace vetrodock {

// Windows 11 Start Menu / Taskbar Acrylic surface with crisp uniform 1px Fluent 2 rounded border.
inline void disegnaSuperficie(ID2D1RenderTarget* dc, ID2D1SolidColorBrush* pennello,
                              const D2D1_RECT_F& f, float raggio, float dpi,
                              D2D1_COLOR_F tinta, float opacita, float bordo,
                              ID2D1BitmapBrush* grana = nullptr) {
    const bool scuro = 0.2126f * tinta.r + 0.7152f * tinta.g + 0.0722f * tinta.b < 0.55f;

    // Translucent Windows 11 Acrylic tint letting deep wallpaper colors bleed softly through
    if (opacita > 0.001f) {
        tinta.a = std::clamp(opacita, 0.0f, 0.96f);
        pennello->SetColor(tinta);
        dc->FillRoundedRectangle({f, raggio, raggio}, pennello);
    }
    if (grana) {
        dc->FillRoundedRectangle({f, raggio, raggio}, grana);
    }

    // Crisp uniform 1px Fluent 2 border matching Windows 11 Start Menu & Flyout stroke
    const float sp = 1.0f;
    const float mezzo = 0.5f;
    const float r = std::max(0.0f, raggio - mezzo);
    const D2D1_ROUNDED_RECT contorno = {{f.left + mezzo, f.top + mezzo, f.right - mezzo, f.bottom - mezzo}, r, r};

    if (scuro) {
        const float alphaStroke = 0.065f + 0.135f * std::clamp(bordo, 0.0f, 1.0f);
        pennello->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, alphaStroke));
        dc->DrawRoundedRectangle(contorno, pennello, sp);
    } else {
        const float alphaStroke = 0.065f + 0.075f * std::clamp(bordo, 0.0f, 1.0f);
        pennello->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, alphaStroke));
        dc->DrawRoundedRectangle(contorno, pennello, sp);
    }
}

} // namespace vetrodock
