// console/native/pocket_message.cpp - see pocket_message.hpp.
#include "pocket_message.hpp"

#include <algorithm>
#include <cstring>

namespace {
#include "console_font.inc"   // kFont3x5: 3x5 glyphs for ASCII 32..126, lower case drawn as upper case

// The panel's four own colours (slots 12..15 of the palette); slots 0..11 hold the game's picture, dimmed.
constexpr uint8_t kBg[3] = {14, 18, 40};
constexpr uint8_t kFrame[3] = {120, 150, 210};
constexpr uint8_t kText[3] = {248, 248, 248};
constexpr uint8_t kAccent[3] = {255, 208, 96};
constexpr int kSlotBg = 12, kSlotFrame = 13, kSlotText = 14, kSlotAccent = 15;
constexpr int kPicSlots = 12;
constexpr int kDimPercent = 50;   // how much of its brightness the game's picture keeps

struct Canvas {
    uint8_t* px;
    void set(int x, int y, int c) const {
        if (x >= 0 && y >= 0 && x < ember::pocket::kMsgW && y < ember::pocket::kMsgH) px[y * ember::pocket::kMsgW + x] = uint8_t(c);
    }
    void rect(int x, int y, int w, int h, int c) const {
        for (int j = 0; j < h; ++j)
            for (int i = 0; i < w; ++i) set(x + i, y + j, c);
    }
    void frame(int x, int y, int w, int h, int c) const {
        rect(x, y, w, 1, c); rect(x, y + h - 1, w, 1, c); rect(x, y, 1, h, c); rect(x + w - 1, y, 1, h, c);
    }
    // One glyph at scale s (1 or 2); returns nothing, the caller advances 4 * s.
    void glyph(int x, int y, char ch, int c, int s) const {
        const int code = (ch >= 32 && ch <= 126) ? ch - 32 : '?' - 32;
        const unsigned g = kFont3x5[code];
        for (int r = 0; r < 5; ++r)
            for (int col = 0; col < 3; ++col)
                if ((g >> (3 * (4 - r) + (2 - col))) & 1u) rect(x + col * s, y + r * s, s, s, c);
    }
    void text(int x, int y, const std::string& t, int c, int s = 1) const {
        for (char ch : t) { glyph(x, y, ch, c, s); x += 4 * s; }
    }
};
int text_w(const std::string& t, int s = 1) { return int(t.size()) * 4 * s - (t.empty() ? 0 : s); }

}  // namespace

namespace ember::pocket {

std::vector<std::string> wrap_message_text(const std::string& text, int width) {
    std::string clean;
    for (char ch : text) {
        const unsigned char u = static_cast<unsigned char>(ch);
        if (u >= 'a' && u <= 'z') clean.push_back(char(u - 'a' + 'A'));
        else if (u >= 32 && u <= 126) clean.push_back(ch);
        else clean.push_back('?');
    }
    std::vector<std::string> out;
    if (clean.empty()) { out.emplace_back(); return out; }
    width = std::max(width, 4);
    std::string cur;
    size_t i = 0;
    while (i < clean.size()) {
        size_t e = clean.find(' ', i);
        if (e == std::string::npos) e = clean.size();
        std::string word = clean.substr(i, e - i);
        i = e + 1;
        if (word.empty()) continue;
        while (int(word.size()) > width) {   // a word longer than the line is cut
            if (!cur.empty()) { out.push_back(cur); cur.clear(); }
            out.push_back(word.substr(0, size_t(width)));
            word.erase(0, size_t(width));
        }
        if (cur.empty()) cur = word;
        else if (int(cur.size() + 1 + word.size()) <= width) cur += " " + word;
        else { out.push_back(cur); cur = word; }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

void stamp_text(uint8_t* idx, int x, int y, const std::string& text, int fg, int bg) {
    if (!idx) return;
    Canvas cv{idx};
    cv.rect(x, y, text_w(text) + 2, 7, bg);
    cv.text(x + 1, y + 1, wrap_message_text(text, 40)[0], fg);
}

const uint8_t* MessageScreen::glow() {
    static const uint8_t zero[32] = {};
    return zero;
}

void MessageScreen::open(const Message& m, const uint8_t* fb, const uint8_t* pal_rgba, int held_bits) {
    msg_ = m;
    if (msg_.choices.empty()) msg_.choices.push_back({"OK", kMsgResume});
    const size_t cap = msg_.adjustable ? 6 : 3;
    if (msg_.choices.size() > cap) msg_.choices.resize(cap);
    adjust_ = 0;
    sel_ = std::clamp(msg_.first, 0, int(msg_.choices.size()) - 1);

    // The game's colours (a plain grey ramp when there are none).
    uint8_t src[16][3];
    for (int i = 0; i < 16; ++i) {
        for (int k = 0; k < 3; ++k) src[i][k] = pal_rgba ? pal_rgba[i * 4 + k] : uint8_t(i * 16);
    }
    // The 12 colours the picture uses most keep a slot; any other colour goes to the nearest of those.
    int count[16] = {};
    if (fb) for (int i = 0; i < kMsgW * kMsgH; ++i) ++count[fb[i] & 15];
    int order[16];
    for (int i = 0; i < 16; ++i) order[i] = i;
    std::stable_sort(order, order + 16, [&](int a, int b) { return count[a] > count[b]; });
    int slot_of[16];
    int chosen[kPicSlots];
    for (int s = 0; s < kPicSlots; ++s) { chosen[s] = order[s]; slot_of[order[s]] = s; }
    for (int i = 0; i < 16; ++i) {
        if (count[i] > 0 || fb == nullptr) {
            bool is_chosen = false;
            for (int s = 0; s < kPicSlots; ++s) is_chosen = is_chosen || chosen[s] == i;
            if (is_chosen) continue;
        }
        int best = 0;
        long bd = -1;
        for (int s = 0; s < kPicSlots; ++s) {
            long d = 0;
            for (int k = 0; k < 3; ++k) { const long e = long(src[i][k]) - long(src[chosen[s]][k]); d += e * e; }
            if (bd < 0 || d < bd) { bd = d; best = s; }
        }
        slot_of[i] = best;
    }
    for (int s = 0; s < kPicSlots; ++s) {
        for (int k = 0; k < 3; ++k) pal_[s * 4 + k] = uint8_t(int(src[chosen[s]][k]) * kDimPercent / 100);
        pal_[s * 4 + 3] = 255;
    }
    const uint8_t* own[4] = {kBg, kFrame, kText, kAccent};
    for (int s = 0; s < 4; ++s) {
        for (int k = 0; k < 3; ++k) pal_[(12 + s) * 4 + k] = own[s][k];
        pal_[(12 + s) * 4 + 3] = 255;
    }
    for (int i = 0; i < kMsgW * kMsgH; ++i) base_[i] = uint8_t(fb ? slot_of[fb[i] & 15] : 0);

    prev_bits_ = blocked_ = held_bits;
    active_ = true;
    draw();
    changed_ = true;
}

void MessageScreen::close() {
    active_ = false;
    changed_ = false;
}

int MessageScreen::step(int bits) {
    if (!active_) return kMsgNone;
    blocked_ &= bits;                                 // a button held when the screen opened counts again once it has been up
    const int down = bits & ~prev_bits_ & ~blocked_;  // pressed now
    prev_bits_ = bits;
    const int n = int(msg_.choices.size());
    if (down & kMsgBtnUp) { sel_ = (sel_ + n - 1) % n; draw(); changed_ = true; }
    else if (down & kMsgBtnDown) { sel_ = (sel_ + 1) % n; draw(); changed_ = true; }
    else if (msg_.adjustable && (down & kMsgBtnLeft)) adjust_ = -1;
    else if (msg_.adjustable && (down & kMsgBtnRight)) adjust_ = 1;
    else if (down & kMsgBtnA) return msg_.choices[size_t(sel_)].id;
    else if ((down & kMsgBtnB) && msg_.cancel_id != kMsgNone) return msg_.cancel_id;
    return kMsgNone;
}

void MessageScreen::set_row(int i, const std::string& label, const std::string& value) {
    if (i < 0 || i >= int(msg_.choices.size())) return;
    msg_.choices[size_t(i)].label = label;
    msg_.choices[size_t(i)].value = value;
    if (active_) { draw(); changed_ = true; }
}

void MessageScreen::render_rgba(uint32_t* dst) const {
    if (!dst) return;
    for (int i = 0; i < kMsgW * kMsgH; ++i) {
        const uint8_t* p = pal_ + (idx_[i] & 15) * 4;
        dst[i] = uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | 0xFF000000u;
    }
}

void MessageScreen::draw() {
    std::memcpy(idx_, base_, sizeof(idx_));
    Canvas cv{idx_};
    struct Row { std::string t; Tone tone; bool gap; };
    std::vector<Row> rows;
    for (const MessageLine& l : msg_.lines) {
        if (l.text.empty()) { rows.push_back({"", l.tone, true}); continue; }
        for (const std::string& w : wrap_message_text(l.text)) rows.push_back({w, l.tone, false});
    }
    const int n = int(msg_.choices.size());
    const int kChoiceH = 12, kPad = 6, kTitleH = 10, kAfterTitle = 7;
    auto rows_h = [&]() { int h = 0; for (const Row& r : rows) h += r.gap ? 4 : 8; return h; };
    auto total = [&]() { return kPad + kTitleH + kAfterTitle + rows_h() + 5 + n * kChoiceH + kPad; };
    while (total() > kMsgH - 4 && rows.size() > 1) rows.pop_back();
    const int H = total(), W = 150, X = (kMsgW - W) / 2, Y = std::max(2, (kMsgH - H) / 2);
    cv.rect(X, Y, W, H, kSlotBg);
    cv.frame(X, Y, W, H, kSlotFrame);
    cv.frame(X + 1, Y + 1, W - 2, H - 2, kSlotBg);
    // title, centred, double size, with a rule under it
    std::string title;
    for (const std::string& w : wrap_message_text(msg_.title, 17)) { title = w; break; }
    cv.text(X + (W - text_w(title, 2)) / 2, Y + kPad, title, kSlotAccent, 2);
    cv.rect(X + 6, Y + kPad + kTitleH + 2, W - 12, 1, kSlotFrame);
    int y = Y + kPad + kTitleH + kAfterTitle;
    for (const Row& r : rows) {
        if (r.gap) { y += 4; continue; }
        const int slot = r.tone == Tone::Accent ? kSlotAccent : r.tone == Tone::Dim ? kSlotFrame : kSlotText;
        cv.text(X + 7, y, r.t, slot);
        y += 8;
    }
    y += 5;
    for (int i = 0; i < n; ++i) {
        const bool on = i == sel_;
        if (on) cv.rect(X + 5, y, W - 10, kChoiceH - 1, kSlotText);
        const int slot = on ? kSlotBg : kSlotText;
        if (on) cv.text(X + 8, y + 3, ">", slot);
        const MessageChoice& ch = msg_.choices[size_t(i)];
        cv.text(X + 16, y + 3, wrap_message_text(ch.label, ch.value.empty() ? 28 : 14)[0], slot);
        if (!ch.value.empty()) {   // "< SOFT >" at the right end of the row
            const std::string v = wrap_message_text(ch.value, 10)[0];
            const std::string shown = "< " + v + " >";
            cv.text(X + W - 8 - text_w(shown), y + 3, shown, slot);
        }
        y += kChoiceH;
    }
}

}  // namespace ember::pocket
