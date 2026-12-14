// lit.hpp - the FX-off display picture: palette bytes through the backlight (docs/planning/plan_DISPLAY.md 3, 4.2).
// A C++ copy of LUT row r at floor 0: shown = (P * r + 50) / 100 in integers. console_run --dump-lit writes it, and
// console_headless_test checks it against console/tests/display_lut_vectors.json (the same file the JS and ref.py
// are checked against), so the three cannot drift. Header-only and outside console/core: the core stays index-only.
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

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

// The whole FX-off picture as RGB, each game pixel k x k: `out` holds (w*k) * (h*k) * 3 bytes, rows top to bottom.
// console_run --dump-lit writes it as a P6 PPM; the headless test reads the same buffer.
inline void frame(const uint8_t* fb, const uint8_t* pal, const uint8_t* plane, int level, int w, int h, int k, uint8_t* out) {
    const size_t rowBytes = size_t(w) * size_t(k) * 3;
    for (int y = 0; y < h; ++y) {
        uint8_t* row = out + size_t(y) * size_t(k) * rowBytes;
        for (int x = 0; x < w; ++x)
            for (int dx = 0; dx < k; ++dx) rgb(pal, fb[y * w + x], pixel_level(plane, y * w + x, level), row + size_t(x * k + dx) * 3);
        for (int dy = 1; dy < k; ++dy)
            for (size_t b = 0; b < rowBytes; ++b) row[size_t(dy) * rowBytes + b] = row[b];
    }
}

// The console_run "display" line for a dumped tick, or "" at the default block ({backlight 100, plane off}), so every
// dump of a cart that never touches the display is unchanged. lp_fnv is the FNV-1a of the light plane (only printed
// when the plane is on).
inline std::string display_line(int t, const uint8_t* disp, uint32_t lp_fnv) {
    if (disp[1] == 100 && disp[2] == 0) return std::string();
    char buf[96];
    std::snprintf(buf, sizeof buf, "display t=%d bl=%d plane=%d", t, int(disp[1]), int(disp[2]));
    std::string s = buf;
    if (disp[2]) { std::snprintf(buf, sizeof buf, " lp_fnv=%08x", lp_fnv); s += buf; }
    return s;
}

}  // namespace ember::console::lit
