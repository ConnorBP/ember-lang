// shell_canvas.hpp - the window's drawing surface: 320 x 288 "fine pixels", one byte each, a 16-colour palette
// (the Ember Pocket console's own) and its 3x5 font. A console screen (160 x 144) is drawn at double size. The
// canvas is turned into 32-bit pixels by repeating each pixel, so nothing is ever filtered or blurred.
#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace shell {

inline constexpr int kCanvasW = 320;
inline constexpr int kCanvasH = 288;

// the console's palette, in index order (see console/core/console_device.cpp kPaletteRGBA)
enum Col : std::uint8_t {
    kInk = 0, kNight = 1, kDeep = 2, kSlate = 3, kSteel = 4, kMist = 5, kSilver = 6, kSnow = 7,
    kWine = 8, kBlood = 9, kRed = 10, kOrange = 11, kAmber = 12, kGold = 13, kCream = 14, kSky = 15,
};
extern const std::uint8_t kPaletteRGB[16][3];

// 3x5 glyph row-bit access; lower case draws as upper case, as on the console
extern const std::uint16_t* fontGlyphs();   // 95 entries, ASCII 32..126

class Canvas {
public:
    Canvas() : px_(std::size_t(kCanvasW) * kCanvasH, 0) {}
    int width() const { return kCanvasW; }
    int height() const { return kCanvasH; }
    const std::uint8_t* pixels() const { return px_.data(); }

    void clear(std::uint8_t c) { std::memset(px_.data(), c, px_.size()); }
    void pixel(int x, int y, std::uint8_t c) { if (x >= 0 && y >= 0 && x < kCanvasW && y < kCanvasH) px_[std::size_t(y) * kCanvasW + std::size_t(x)] = c; }
    std::uint8_t get(int x, int y) const { return (x >= 0 && y >= 0 && x < kCanvasW && y < kCanvasH) ? px_[std::size_t(y) * kCanvasW + std::size_t(x)] : 0; }
    void rect(int x, int y, int w, int h, std::uint8_t c) {
        const int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y, x1 = x + w > kCanvasW ? kCanvasW : x + w, y1 = y + h > kCanvasH ? kCanvasH : y + h;
        for (int j = y0; j < y1; ++j) for (int i = x0; i < x1; ++i) px_[std::size_t(j) * kCanvasW + std::size_t(i)] = c;
    }
    void frame(int x, int y, int w, int h, std::uint8_t c, int t = 1) {
        rect(x, y, w, t, c); rect(x, y + h - t, w, t, c); rect(x, y, t, h, c); rect(x + w - t, y, t, h, c);
    }
    void line(int x0, int y0, int x1, int y1, std::uint8_t c);
    void disc(int cx, int cy, int r, std::uint8_t c);
    void ring(int cx, int cy, int r, std::uint8_t c);
    // one glyph row of the console font at `scale` fine pixels per font pixel; returns the advance
    int text(int x, int y, const std::string& s, std::uint8_t c, int scale = 2);
    static int textWidth(const std::string& s, int scale = 2) { return int(s.size()) * 4 * scale - scale; }
    // the 5x7 font with real lower case (shell_font57.cpp): 6 fine pixels per letter, 7 tall
    int text7(int x, int y, const std::string& s, std::uint8_t c);
    static int textWidth7(const std::string& s) { return s.empty() ? 0 : int(s.size()) * 6 - 1; }
    // text centred on cx / right-aligned at x
    void text7c(int cx, int y, const std::string& s, std::uint8_t c) { text7(cx - textWidth7(s) / 2, y, s, c); }
    void textc(int cx, int y, const std::string& s, std::uint8_t c, int scale = 2) { text(cx - textWidth(s, scale) / 2, y, s, c, scale); }
    void hline(int x, int y, int w, std::uint8_t c) { rect(x, y, w, 1, c); }
    void vline(int x, int y, int h, std::uint8_t c) { rect(x, y, 1, h, c); }
    // the flame of the logo, `h` fine pixels tall; `heat` 0..1 grows it, `t` (seconds) makes it flicker
    void flame(int x, int y, int h, double heat, double t);

    // pixels repeated `scale` times into dst (0x00RRGGBB), width kCanvasW*scale
    void expand(std::uint32_t* dst, int scale) const;

private:
    std::vector<std::uint8_t> px_;
};

} // namespace shell
