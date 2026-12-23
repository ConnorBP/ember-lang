#include "shell_canvas.hpp"

#include <cmath>
#include <cstdlib>

// the console's own 3x5 font (an original glyph set); it is file-static there, so included here once
#include "console_font.inc"

namespace shell {

const std::uint8_t kPaletteRGB[16][3] = {
    {0x0b, 0x0e, 0x14}, {0x15, 0x1b, 0x27}, {0x21, 0x2a, 0x3a}, {0x32, 0x3e, 0x53},
    {0x4b, 0x5a, 0x70}, {0x71, 0x81, 0x9a}, {0xa5, 0xb2, 0xc4}, {0xdd, 0xe5, 0xee},
    {0x3e, 0x13, 0x16}, {0x8e, 0x1d, 0x19}, {0xd4, 0x40, 0x1c}, {0xf4, 0x7b, 0x1b},
    {0xff, 0xb5, 0x3d}, {0xff, 0xe3, 0x8b}, {0xff, 0xf8, 0xe7}, {0x4b, 0x9b, 0xc9},
};

const std::uint16_t* fontGlyphs() { return kFont3x5; }

void Canvas::line(int x0, int y0, int x1, int y1, std::uint8_t c) {
    int dx = std::abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -std::abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
    for (;;) {
        pixel(x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        const int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void Canvas::disc(int cx, int cy, int r, std::uint8_t c) {
    for (int y = -r; y <= r; ++y) for (int x = -r; x <= r; ++x) if (x * x + y * y <= r * r) pixel(cx + x, cy + y, c);
}

void Canvas::ring(int cx, int cy, int r, std::uint8_t c) {
    for (int y = -r; y <= r; ++y) for (int x = -r; x <= r; ++x) {
        const int d = x * x + y * y;
        if (d <= r * r && d > (r - 1) * (r - 1)) pixel(cx + x, cy + y, c);
    }
}

int Canvas::text(int x, int y, const std::string& s, std::uint8_t c, int scale) {
    const int x0 = x;
    for (char ch : s) {
        const unsigned u = static_cast<unsigned char>(ch);
        if (u >= 32 && u <= 126) {
            const std::uint16_t g = kFont3x5[u - 32];
            for (int r = 0; r < 5; ++r) for (int k = 0; k < 3; ++k)
                if ((g >> (3 * (4 - r) + (2 - k))) & 1) rect(x + k * scale, y + r * scale, scale, scale, c);
        }
        x += 4 * scale;
    }
    return x - x0;
}

void Canvas::flame(int x, int y, int h, double heat, double t) {
    // a teardrop made of three nested lobes; each row's half-width follows a bulb that narrows to the tip
    heat = heat < 0 ? 0 : heat > 1 ? 1 : heat;
    const int hh = int(h * (0.35 + 0.65 * heat));
    for (int row = 0; row < hh; ++row) {
        const double u = double(row) / double(hh);                       // 0 at the tip, 1 at the base
        const double sway = std::sin(t * 7.0 + u * 5.0) * (1.0 - u) * h * 0.06;
        const double wide = std::sin(u * 3.14159 * 0.5 + 0.15) * h * 0.30 * (u < 0.15 ? u / 0.15 : 1.0);
        const int yy = y + h - hh + row;
        const int cx = x + int(sway);
        const int w = int(wide);
        rect(cx - w, yy, 2 * w + 1, 1, kOrange);
        const int w2 = int(wide * 0.66);
        if (u > 0.25) rect(cx - w2, yy, 2 * w2 + 1, 1, kAmber);
        const int w3 = int(wide * 0.33);
        if (u > 0.5) rect(cx - w3, yy, 2 * w3 + 1, 1, kCream);
    }
}

void Canvas::expand(std::uint32_t* dst, int scale) const {
    std::uint32_t pal[16];
    for (int i = 0; i < 16; ++i) pal[i] = (std::uint32_t(kPaletteRGB[i][0]) << 16) | (std::uint32_t(kPaletteRGB[i][1]) << 8) | kPaletteRGB[i][2];
    const int W = kCanvasW * scale;
    for (int y = 0; y < kCanvasH; ++y) {
        std::uint32_t* row = dst + std::size_t(y) * scale * W;
        for (int x = 0; x < kCanvasW; ++x) {
            const std::uint32_t v = pal[px_[std::size_t(y) * kCanvasW + std::size_t(x)] & 15];
            for (int k = 0; k < scale; ++k) row[x * scale + k] = v;
        }
        for (int k = 1; k < scale; ++k) std::memcpy(row + std::size_t(k) * W, row, std::size_t(W) * 4);
    }
}

} // namespace shell
