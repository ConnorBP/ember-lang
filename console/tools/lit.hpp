// lit.hpp - the FX-off display picture: palette bytes through the backlight (docs/planning/plan_DISPLAY.md 3, 4.2).
// A C++ copy of LUT row r at floor 0: shown = (P * r + 50) / 100 in integers. console_run --dump-lit writes it, and
// console_headless_test checks it against console/tests/display_lut_vectors.json (the same file the JS and ref.py
// are checked against), so the three cannot drift. Header-only and outside console/core: the core stays index-only.
#pragma once
#include <cstdint>

namespace ember::console::lit {

// One shown channel at backlight level `r` (clamped 0..100): (c * r + 50) / 100.
inline uint8_t channel(uint8_t c, int r) {
    r = r < 0 ? 0 : (r > 100 ? 100 : r);
    return uint8_t((c * r + 50) / 100);
}

// The shown RGB of palette index `idx` at the screen backlight `level`; `pal` is ec_palette_rgba() (16 x RGBA).
inline void rgb(const uint8_t* pal, int idx, int level, uint8_t out[3]) {
    const uint8_t* p = pal + 4 * (idx & 15);
    for (int k = 0; k < 3; ++k) out[k] = channel(p[k], level);
}

// The level a pixel shows at: the light plane's value when the plane is on and holds 0..100 there, else the screen
// backlight (255 = ambient, and anything above 100 is ambient too, as in the shader's levelAt()). `plane` is null when
// ec_display()[2] == 0.
inline int pixel_level(const uint8_t* plane, int i, int backlight) {
    return plane && plane[i] <= 100 ? plane[i] : backlight;
}

}  // namespace ember::console::lit
