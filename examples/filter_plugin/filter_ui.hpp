// filter_ui.hpp - the small drawing and layout toolkit of the Cinderbox screens: rectangles, controls, pixel art,
// and the text and colour rules of the Ember Pocket look. Header only; the pages in filter_screen.cpp and
// filter_code_page.cpp use it.
#pragma once

#include "shell_canvas.hpp"

#include <cmath>
#include <string>
#include <vector>

namespace fp::ui {

using namespace shell;

struct Rect {
    int x {0}, y {0}, w {0}, h {0};
    bool has(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; }
    int cx() const { return x + w / 2; }
    int cy() const { return y + h / 2; }
};

enum class Kind { Knob, Slider, Segment, Toggle, Cycle, Cart, Button, Tab, Link };

struct Ctl {
    Kind kind {Kind::Button};
    Rect r;
    int idx {-1};                         // parameter index (list index in params()) when the control edits one
    int opt {0};                          // Cart: the filter position; Segment: unused (see names)
    int tag {0};                          // Button / Tab / Link: what it does
    std::string label;
    std::string help;                     // at most 39 characters
    std::vector<std::string> names;       // Segment options
    bool focusable() const { return kind != Kind::Tab && kind != Kind::Link; }
};

// ---- colours of a "panel": a dark face, a light top edge and a dark bottom edge, like the console's frames
inline void panel(Canvas& c, const Rect& r, std::uint8_t face = kNight, std::uint8_t edge = kSlate) {
    c.rect(r.x, r.y, r.w, r.h, face);
    c.frame(r.x, r.y, r.w, r.h, edge, 1);
}

// the flame of the logo as a sprite (two frames): 12 x 16
inline void flameSprite(Canvas& c, int x, int y, int scale, int frame, bool blue = false, bool embers = false) {
    static const char* const A[16] = {
        "......o.....", ".....oo.....", ".....ooo....", "....oooo.o..", "...ooooooo..", "..oooaaoooo.", "..ooaaaaooo.", ".ooaaaaaaoo.",
        ".ooaaaggaao.", ".oaaagggaao.", ".oaaggggaao.", ".oaagggggao.", ".ooaagggaoo.", "..ooaaaaaoo.", "...oooooooo.", "....oooooo..",
    };
    static const char* const B[16] = {
        ".....o......", ".....oo.....", "....ooo.....", "....oooo....", "..o.ooooo...", "..ooooooooo.", "..oooaaoooo.", ".ooaaaaaooo.",
        ".ooaaaggaao.", ".oaaagggaao.", ".oaaggggaao.", ".oaagggggao.", ".ooaagggaoo.", "..ooaaaaaoo.", "...oooooooo.", "....oooooo..",
    };
    const char* const* S = (frame & 1) ? B : A;
    const std::uint8_t pal[5] = {kOrange, kAmber, kGold, kCream, kRed};
    const std::uint8_t sky[5] = {kSky, kSky, kSnow, kSnow, kSteel};
    const std::uint8_t dim[5] = {kBlood, kBlood, kRed, kRed, kWine};
    for (int j = 0; j < 16; ++j)
        for (int i = 0; i < 12; ++i) {
            const char ch = S[j][i];
            int k = ch == 'o' ? 0 : ch == 'a' ? 1 : ch == 'g' ? 2 : ch == 'c' ? 3 : -1;
            if (k < 0) continue;
            const std::uint8_t col = blue ? sky[k] : embers ? dim[k] : pal[k];
            c.rect(x + i * scale, y + j * scale, scale, scale, col);
        }
    // the white-hot heart
    c.rect(x + 5 * scale, y + 11 * scale, 2 * scale, 3 * scale, blue ? kSnow : embers ? kRed : kCream);
    c.rect(x + 4 * scale, y + 12 * scale, scale, 2 * scale, blue ? kSnow : embers ? kRed : kCream);
}

// a knob: a ring with a 270-degree sweep, a pointer, and a lit arc up to the value
inline void knob(Canvas& c, int cx, int cy, int r, double v, bool hot, bool automated, bool focus) {
    c.disc(cx, cy, r, kNight);
    c.disc(cx, cy, r - 5, kInk);
    c.ring(cx, cy, r, hot ? kAmber : focus ? kGold : kSlate);
    c.ring(cx, cy, r - 1, hot ? kOrange : kDeep);
    const double a0 = 3.92699, a1 = -0.785398;                           // 225 degrees down to -45
    const int steps = int(v * 60);
    for (int s = 0; s <= steps; ++s) {
        const double ang = a0 - (a0 - a1) * (double(s) / 60.0);
        for (int rr = r - 4; rr <= r - 2; ++rr)
            c.pixel(cx + int(std::lround(std::cos(ang) * rr)), cy - int(std::lround(std::sin(ang) * rr)), automated ? kGold : kOrange);
    }
    // the unlit track
    for (int s = steps + 1; s <= 60; ++s) {
        const double ang = a0 - (a0 - a1) * (double(s) / 60.0);
        c.pixel(cx + int(std::lround(std::cos(ang) * (r - 3))), cy - int(std::lround(std::sin(ang) * (r - 3))), kDeep);
    }
    const double ang = a0 - (a0 - a1) * v;
    c.line(cx, cy, cx + int(std::lround(std::cos(ang) * (r - 7))), cy - int(std::lround(std::sin(ang) * (r - 7))), kCream);
    c.disc(cx, cy, 2, kSteel);
}

// a bar slider: a groove with a filled part and a bright end
inline void slider(Canvas& c, const Rect& r, double v, bool hot, bool automated, bool focus) {
    c.rect(r.x, r.y, r.w, r.h, kInk);
    c.frame(r.x, r.y, r.w, r.h, focus ? kGold : hot ? kAmber : kSlate, 1);
    const int w = int(std::lround(v * (r.w - 2)));
    if (w > 0) c.rect(r.x + 1, r.y + 1, w, r.h - 2, automated ? kGold : kOrange);
    if (w > 0 && w < r.w - 2) c.rect(r.x + 1 + w - 1, r.y + 1, 1, r.h - 2, kCream);
}

inline void button(Canvas& c, const Rect& r, const std::string& label, bool hot, bool lit, bool focus = false, std::uint8_t litFace = kBlood, std::uint8_t litEdge = kRed) {
    c.rect(r.x, r.y, r.w, r.h, lit ? litFace : kNight);
    c.frame(r.x, r.y, r.w, r.h, lit ? litEdge : focus ? kGold : hot ? kAmber : kSlate, 1);
    c.hline(r.x + 1, r.y + 1, r.w - 2, lit ? litEdge : kDeep);
    c.text7c(r.cx(), r.y + (r.h - 7) / 2, label, lit ? kCream : hot ? kCream : kSilver);
}

// the automation mark: a small amber diamond at the top right of a control
inline void autoMark(Canvas& c, int x, int y) {
    c.pixel(x, y - 2, kGold); c.rect(x - 1, y - 1, 3, 1, kGold); c.rect(x - 2, y, 5, 1, kAmber); c.rect(x - 1, y + 1, 3, 1, kAmber); c.pixel(x, y + 2, kAmber);
}

// text that does not run past `maxChars`: cut with a "." at the end
// the end of a long text (a path): "...er/my_script.ember"
inline std::string fitTail(const std::string& s, std::size_t maxChars) {
    if (s.size() <= maxChars || maxChars < 4) return s;
    return "..." + s.substr(s.size() - (maxChars - 3));
}
inline std::string fit(const std::string& s, std::size_t maxChars) {
    if (s.size() <= maxChars) return s;
    if (maxChars < 2) return s.substr(0, maxChars);
    return s.substr(0, maxChars - 1) + ".";
}

inline std::string upper(std::string s) { for (auto& ch : s) ch = char(std::toupper(static_cast<unsigned char>(ch))); return s; }

// an arc of a circle between two angles (radians, counter-clockwise from the right), one pixel wide
inline void arc(Canvas& c, int cx, int cy, int r, double a0, double a1, std::uint8_t col) {
    const int steps = std::max(8, int(std::fabs(a1 - a0) * r * 2));
    for (int s = 0; s <= steps; ++s) {
        const double a = a0 + (a1 - a0) * double(s) / steps;
        c.pixel(cx + int(std::lround(std::cos(a) * r)), cy - int(std::lround(std::sin(a) * r)), col);
    }
}

} // namespace fp::ui
