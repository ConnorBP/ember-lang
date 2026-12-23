// hb_screen.cpp - Hearthbox's window: the shared chrome, the MAKE and SETUP pages and the preset browser. PARTS is in
// hb_screen_parts.cpp, PATTERN and TUNE in hb_screen_pages.cpp. See hb_screen_impl.hpp.
#include "hb_screen_impl.hpp"

#include <algorithm>
#include <cmath>

namespace hb {

using namespace shell;
using ui::Rect;

namespace {
const std::uint8_t kPartCol[5] = {kGold, kOrange, kSky, kSilver, kRed};
const int kMoodTps[4] = {10, 7, 6, 10};
}

HbScreen::HbScreen(Port& p) : port_(p) {
    page_ = std::min(std::max(port_.view().page, 0), int(pgCount) - 1);
    for (int i = 0; i < kPartsN; ++i) seenNotes_[i] = port_.partNotes(i);
}

// ---------------------------------------------------------------------------------------------------------- helpers

void HbScreen::setNorm(std::size_t idx, double n) {
    port_.begin(idx);
    port_.set(idx, std::min(1.0, std::max(0.0, n)));
    port_.end(idx);
    dirty_ = true;
}

void HbScreen::setPlain(std::uint32_t id, double v) {
    const std::size_t i = paramIndex(id);
    if (i >= params().size()) return;
    setNorm(i, params()[i].toNorm(v));
}

HbScreen::Hit& HbScreen::add(const Rect& r, int tag, const std::string& help, int a, int b, std::size_t idx) {
    Hit h;
    h.r = r; h.tag = tag; h.a = a; h.b = b; h.idx = idx; h.help = help;
    hits_.push_back(std::move(h));
    return hits_.back();
}

int HbScreen::hitAt(int x, int y) const {
    for (int i = int(hits_.size()) - 1; i >= 0; --i) if (hits_[std::size_t(i)].r.has(x, y)) return i;
    return -1;
}

void HbScreen::setPage(int p) {
    p = std::min(std::max(p, 0), int(pgCount) - 1);
    if (p == page_ && !presetsOpen_) return;
    page_ = p;
    presetsOpen_ = false;
    port_.view().page = p;
    editing_ = false;
    dirty_ = true;
}

void HbScreen::refreshCache() {
    const std::uint32_t ch = port_.changes();
    if (ch != seenChanges_) {
        seenChanges_ = ch;
        text_ = port_.tuneText();
        rowsFromText(text_, rows_);
        std::string err;
        TuneBox box;
        info_ = TuneInfo{};
        if (parseTune(text_.data(), int(text_.size()), box, err)) tuneInfo(box, info_);
        dirty_ = true;
    }
    for (int i = 0; i < kPartsN; ++i) {
        const std::uint32_t n = port_.partNotes(i);
        if (n != seenNotes_[i]) { seenNotes_[i] = n; lampAt_[i] = now_; }
    }
    const int ps = port_.playStep();
    if (ps != playStep_ || port_.playSection() != playSection_) { playStep_ = ps; playSection_ = port_.playSection(); playSeenAt_ = now_; }
}

bool HbScreen::animating() {
    const std::uint32_t ch = port_.changes();
    std::uint64_t sig = ch;
    sig = sig * 131 + std::uint64_t(port_.meter() * 40.0);
    sig = sig * 131 + std::uint64_t(port_.playStep() + 2);
    sig = sig * 131 + (port_.safetyTripped() ? 1 : 0) + (port_.listening() ? 2 : 0);
    for (int i = 0; i < kPartsN; ++i) sig = sig * 31 + port_.partNotes(i);
    const bool lamps = [&] { for (int i = 0; i < kPartsN; ++i) if (now_ - lampAt_[i] < 0.25) return true; return false; }();
    const bool moved = sig != sig_;
    sig_ = sig;
    return dirty_ || moved || lamps || port_.meter() > 0.0005 || port_.safetyTripped() || (!toast_.empty() && now_ < toastUntil_ + 0.1);
}

void HbScreen::closing() {
    if (dragEditOpen_) { port_.end(dragIdx_); dragEditOpen_ = false; }
    drag_ = -1; dragTag_ = 0;
}

// ---------------------------------------------------------------------------------------------------------- widgets

namespace {
// the number of choices a list shows: a part's filter has 5 that exist (the rest of its 64 are for scripts of the player's own)
int listCount(std::size_t idx) {
    const auto& d = params()[idx];
    if (d.curve == Curve::List && d.id >= 1000 && d.id < 6000 && d.id % 1000 == pFilter) return 5;
    return int(d.hi - d.lo) + 1;
}
std::string fmtValue(const shell::ParamDef& d, double plain) {
    char b[40];
    if (d.curve == Curve::List || d.curve == Curve::Toggle) return d.toString(plain);
    if (d.units == "ms") { std::snprintf(b, sizeof b, "%.0f ms", plain); return std::string(b); }
    if (d.units.empty()) {
        if (d.steps > 0) std::snprintf(b, sizeof b, "%+d", int(std::lround(plain)));
        else std::snprintf(b, sizeof b, "%.1f", plain);
        if (d.steps > 0 && d.lo > 0) std::snprintf(b, sizeof b, "%d", int(std::lround(plain)));
        return std::string(b);
    }
    return d.toString(plain);
}
// a tune's name as the window shows it: capitals, spaces for the underscores
std::string pretty(const std::string& n) { std::string r = ui::upper(n); for (char& c : r) if (c == '_') c = ' '; return r; }
}

void HbScreen::pButton(Canvas& c, const Rect& r, const std::string& label, int tag, const std::string& help, bool lit, int a, int b, bool dim) {
    const bool over = r.has(mx_, my_) && mouseIn_;
    if (dim) {
        ui::panel(c, r, kInk, over ? kSteel : kDeep);
        c.text7c(r.cx(), r.y + (r.h - 7) / 2, ui::fit(label, std::size_t(std::max(1, r.w / 6))), kSteel);
    } else {
        ui::button(c, r, ui::fit(label, std::size_t(std::max(1, (r.w - 2) / 6))), over, lit);
    }
    Hit& h = add(r, tag, help, a, b);
    h.dim = dim;
}

void HbScreen::pSlider(Canvas& c, const Rect& r, std::uint32_t id, const std::string& label, const std::string& help, const std::string& valueOverride) {
    const std::size_t idx = paramIndex(id);
    if (idx >= params().size()) return;
    const auto& d = params()[idx];
    const double v = port_.get(idx);
    const bool over = r.has(mx_, my_) && mouseIn_;
    const bool bipolar = d.lo < 0.0 && d.hi > 0.0 && d.curve == Curve::Linear && d.units == "%";
    if (bipolar) {
        c.rect(r.x, r.y, r.w, r.h, kInk);
        c.frame(r.x, r.y, r.w, r.h, over ? kAmber : kSlate, 1);
        const int mid = r.x + r.w / 2, px = r.x + 1 + int(std::lround(v * (r.w - 3)));
        c.rect(std::min(mid, px), r.y + 1, std::abs(px - mid) + 1, r.h - 2, kOrange);
        c.vline(mid, r.y + 1, r.h - 2, kCream);
    } else {
        ui::slider(c, r, v, over, false, false);
    }
    std::string val = valueOverride.empty() ? fmtValue(d, d.toPlain(v)) : valueOverride;
    if (valueOverride.empty() && d.id >= 1000 && d.id < 6000 && d.id % 1000 == pLevel && d.toPlain(v) <= d.lo + 0.05) val = "OFF";
    const int fillEnd = bipolar ? -1 : r.x + 1 + int(std::lround(v * (r.w - 2)));
    auto over_text = [&](int x, const std::string& str) {
        for (std::size_t i = 0; i < str.size(); ++i) {
            const int cx = x + int(i) * 6;
            c.text7(cx, r.y + (r.h - 7) / 2 + 1, std::string(1, str[i]), (cx + 3 < fillEnd) ? kInk : kCream);
        }
    };
    over_text(r.x + 3, label);
    over_text(r.x + r.w - 3 - Canvas::textWidth7(val), val);
    add(r, tParam, help, 0, 0, idx);
}

void HbScreen::pCycle(Canvas& c, const Rect& r, std::uint32_t id, const std::string& label, const std::string& help) {
    const std::size_t idx = paramIndex(id);
    if (idx >= params().size()) return;
    const auto& d = params()[idx];
    const bool over = r.has(mx_, my_) && mouseIn_;
    ui::panel(c, r, kNight, over ? kAmber : kSlate);
    c.text7(r.x + 4, r.y + (r.h - 7) / 2 + 1, label, kSteel);
    const std::string val = ui::upper(fmtValue(d, d.toPlain(port_.get(idx))));
    c.text7(r.x + r.w - 4 - Canvas::textWidth7(val), r.y + (r.h - 7) / 2 + 1, val, kCream);
    add(r, tParamCycle, help, 0, 0, idx);
}

void HbScreen::pSegments(Canvas& c, int x, int y, int w, int h, std::uint32_t id, const std::vector<int>& dimPositions, const std::string& help, const std::vector<std::string>& shortNames) {
    const std::size_t idx = paramIndex(id);
    if (idx >= params().size()) return;
    const auto& d = params()[idx];
    const int n = listCount(idx);
    const int cur = int(std::lround(d.toPlain(port_.get(idx))));
    int cx = x;
    for (int i = 0; i < n; ++i) {
        const int cw = (w - cx + x) / (n - i);
        const Rect r {cx, y, cw - 1, h};
        const bool dim = std::find(dimPositions.begin(), dimPositions.end(), i) != dimPositions.end();
        std::string label = std::size_t(i) < shortNames.size() ? shortNames[std::size_t(i)] : ui::upper(d.toString(double(i)));
        label = ui::fit(label, std::size_t(std::max(1, (r.w - 2) / 6)));
        const bool over = r.has(mx_, my_) && mouseIn_;
        if (dim) { ui::panel(c, r, kInk, over ? kSteel : kDeep); c.text7c(r.cx(), r.y + (r.h - 7) / 2, label, kSteel); }
        else ui::button(c, r, label, over, i == cur);
        Hit& hh = add(r, tParamSeg, help, i, 0, idx);
        hh.dim = dim;
        cx += cw;
    }
}

void HbScreen::pToggle(Canvas& c, const Rect& r, std::uint32_t id, const std::string& label, const std::string& help) {
    const std::size_t idx = paramIndex(id);
    if (idx >= params().size()) return;
    const bool on = params()[idx].toPlain(port_.get(idx)) >= 0.5;
    const bool over = r.has(mx_, my_) && mouseIn_;
    ui::button(c, r, label, over, on);
    add(r, tParamToggle, help, 0, 0, idx);
}

void HbScreen::pKnob(Canvas& c, int cx, int cy, int radius, std::uint32_t id, const std::string& label, const std::string& help, bool live) {
    const std::size_t idx = paramIndex(id);
    if (idx >= params().size()) return;
    const auto& d = params()[idx];
    const double v = port_.get(idx);
    const Rect r {cx - radius - 3, cy - radius - 3, 2 * radius + 6, 2 * radius + 24};
    const bool over = r.has(mx_, my_) && mouseIn_;
    ui::knob(c, cx, cy, radius, v, over, false, false);
    c.text7c(cx, cy + radius + 4, label, live ? kSilver : kSteel);
    const std::string val = fmtValue(d, d.toPlain(v));
    c.text7c(cx, cy + radius + 13, ui::fit(val, 10), live ? kMist : kDeep);
    add(r, tParamKnob, help, 0, 0, idx);
}

// ---------------------------------------------------------------------------------------------------------- the frame

void HbScreen::draw(Canvas& c, double t) {
    now_ = t;
    refreshCache();
    hover_ = mouseIn_ ? hitAt(mx_, my_) : -1;
    help_ = hover_ >= 0 && hover_ < int(hits_.size()) ? hits_[std::size_t(hover_)].help : std::string();
    hits_.clear();
    c.clear(kInk);
    if (presetsOpen_) drawPresets(c);
    else switch (page_) {
        case pgMake: drawMake(c); break;
        case pgParts: drawParts(c); break;
        case pgPattern: drawPattern(c); break;
        case pgTune: drawTune(c); break;
        default: drawSetup(c); break;
    }
    chrome(c);
    dirty_ = false;
}

void HbScreen::chrome(Canvas& c) {
    c.rect(0, 0, 320, 26, kNight);
    c.rect(0, 25, 320, 2, kAmber);
    const double meter = port_.meter();
    const bool quiet = meter < 0.0005;
    ui::flameSprite(c, 6, 5, 1, int(now_ * 14.0), false, quiet);
    c.text(22, 8, "HEARTHBOX", kCream, 2);
    // the preset box and its arrows
    {
        const Rect prev {100, 4, 14, 17}, next {236, 4, 14, 17}, box {116, 4, 118, 17};
        for (const Rect& r : {prev, next}) {
            const bool hot = r.has(mx_, my_) && mouseIn_;
            ui::panel(c, r, kInk, hot ? kAmber : kSlate);
            c.text7c(r.cx(), r.y + 5, r.x == prev.x ? "<" : ">", hot ? kCream : kSilver);
        }
        const bool hot = box.has(mx_, my_) && mouseIn_;
        ui::panel(c, box, presetsOpen_ ? kDeep : kInk, hot || presetsOpen_ ? kAmber : kSlate);
        std::string name = port_.presetName();
        if (name.empty()) name = port_.tuneName();
        name = ui::fit(pretty(name), 17);
        c.text7(box.x + 5, box.y + 5, name, kCream);
        if (presetApplied_ && port_.changes() != presetBase_) c.text7(box.x + 5 + Canvas::textWidth7(name) + 3, box.y + 5, "*", kGold);
        add(prev, tPresetPrev, "PREVIOUS PRESET (PAGE UP)");
        add(next, tPresetNext, "NEXT PRESET (PAGE DOWN)");
        add(box, tPresetOpen, "PRESETS: CLICK TO CHOOSE A TUNE");
    }
    // the safety mark and the meters
    {
        const Rect k {256, 4, 58, 17};
        if (port_.safetyTripped()) {
            const bool blink = std::fmod(now_, 0.8) < 0.5;
            c.rect(k.x, k.y, k.w, k.h, blink ? kBlood : kWine);
            c.frame(k.x, k.y, k.w, k.h, kRed, 1);
            c.text(k.x + 6, k.y + 2, "SAFETY", kCream, 2);
            c.text7c(k.cx(), k.y + 12, "CLICK", kCream);
            add(k, tSafety, "RUNAWAY MUTED. CLICK TO RESUME");
        } else {
            c.text7(k.x + 1, k.y, "OUT", kSteel);
            c.rect(k.x + 20, k.y + 1, 36, 5, kInk);
            const int w = int(std::lround(std::min(1.0, std::sqrt(meter)) * 34));
            if (w > 0) c.rect(k.x + 21, k.y + 2, w, 3, w > 30 ? kRed : kOrange);
            c.text7(k.x + 1, k.y + 9, "LIM", kSteel);
            c.rect(k.x + 20, k.y + 10, 36, 5, kInk);
            const int g = int(std::lround(std::min(1.0, port_.reductionDb() / 12.0) * 34));
            if (g > 0) c.rect(k.x + 21, k.y + 11, g, 3, kSky);
        }
    }
    // the help line and the tabs
    c.rect(0, 256, 320, 14, kNight);
    c.hline(0, 256, 320, kSlate);
    std::string h = now_ < toastUntil_ && !toast_.empty() ? toast_ : help_;
    if (h.empty()) {
        static const char* const dflt[pgCount] = {"PICK A MOOD, THEN NEW SEED", "CLICK A PART, THEN SHAPE ITS SOUND",
                                                  "CLICK THE GRID TO CHANGE THE TUNE", "TYPE OVER A ROW TO EDIT THE TUNE", "SETTINGS FOR THE HOST AND THE OUTPUTS"};
        h = presetsOpen_ ? "CLICK A TUNE. ESC CLOSES" : dflt[page_];
    }
    c.text(6, 259, ui::fit(ui::upper(h), 39), now_ < toastUntil_ && !toast_.empty() ? kCream : kGold, 2);
    c.rect(0, 270, 320, 18, kInk);
    static const char* const tabs[pgCount] = {"MAKE", "PARTS", "PATTERN", "TUNE", "SETUP"};
    static const char* const tabHelp[pgCount] = {"MAKE: MOOD, KEY, SEED, LOCKS", "PARTS: MIX, SOUND AND FILTER", "PATTERN: SEE AND EDIT THE NOTES", "TUNE: THE TUNE AS TEXT", "SETUP: HOST, MIDI, OUTPUTS, SAFETY"};
    for (int i = 0; i < pgCount; ++i) {
        const Rect r {6 + i * 61, 273, 57, 14};
        const bool on = i == page_ && !presetsOpen_;
        const bool hot = r.has(mx_, my_) && mouseIn_;
        c.rect(r.x, r.y, r.w, r.h, on ? kDeep : kInk);
        c.frame(r.x, r.y, r.w, r.h, on ? kAmber : hot ? kSteel : kSlate, 1);
        c.text7c(r.cx(), r.y + 4, tabs[i], on ? kCream : hot ? kSilver : kMist);
        add(r, tTab, tabHelp[i], i);
    }
}

// ---------------------------------------------------------------------------------------------------------- MAKE

void HbScreen::moodIcon(Canvas& c, int cx, int cy, int mood, bool lit) {
    const std::uint8_t dim = lit ? kCream : kSilver;
    switch (mood) {
    case 0:   // calm: a moon
        c.disc(cx, cy, 7, lit ? kCream : kSky);
        c.disc(cx + 4, cy - 2, 6, lit ? kBlood : kNight);
        break;
    case 1:   // tense: a bolt
        c.line(cx + 3, cy - 8, cx - 3, cy, lit ? kCream : kOrange);
        c.line(cx - 3, cy, cx + 3, cy, lit ? kCream : kOrange);
        c.line(cx + 3, cy, cx - 2, cy + 8, lit ? kCream : kOrange);
        c.line(cx + 4, cy - 8, cx - 2, cy, lit ? kCream : kOrange);
        c.line(cx - 2, cy, cx + 4, cy, lit ? kCream : kOrange);
        c.line(cx + 4, cy, cx - 1, cy + 8, lit ? kCream : kOrange);
        break;
    case 2:   // upbeat: a sun
        c.disc(cx, cy, 4, lit ? kCream : kGold);
        for (int a = 0; a < 8; ++a) {
            const double ang = a * 0.785398;
            c.line(cx + int(std::lround(std::cos(ang) * 6)), cy + int(std::lround(std::sin(ang) * 6)), cx + int(std::lround(std::cos(ang) * 9)), cy + int(std::lround(std::sin(ang) * 9)), lit ? kCream : kGold);
        }
        break;
    default:  // wistful: a cloud and rain
        c.disc(cx - 4, cy - 1, 4, dim); c.disc(cx + 2, cy - 3, 5, dim); c.disc(cx + 7, cy, 3, dim); c.rect(cx - 6, cy, 15, 4, dim);
        c.line(cx - 3, cy + 6, cx - 4, cy + 9, kSky); c.line(cx + 2, cy + 6, cx + 1, cy + 9, kSky); c.line(cx + 7, cy + 6, cx + 6, cy + 9, kSky);
        break;
    }
}

void HbScreen::miniPattern(Canvas& c, const Rect& r, int part) {
    ui::panel(c, r, kInk, kDeep);
    const int steps = int(rows_.chords.size()) * 16;
    if (steps <= 0) return;
    const double sw = double(r.w - 2) / double(steps);
    auto px = [&](int s) { return r.x + 1 + int(s * sw); };
    const int inner = r.h - 4;
    const int w1 = std::max(1, int(std::ceil(sw)));
    auto row = [&](const std::string& s, int i) { return i < int(s.size()) ? s[std::size_t(i)] : '.'; };
    if (part == kLead) {
        for (int i = 0; i < steps; ++i) { const char ch = row(rows_.lead, i); if (isDegree(ch)) c.rect(px(i), r.y + 2 + (inner - 2) - (degreeOf(ch) * (inner - 2)) / 14, w1, 2, kGold); else if (ch == '~') c.rect(px(i), r.y + r.h / 2, w1, 1, kOrange); }
    } else if (part == kBass) {
        for (int i = 0; i < steps; ++i) { const char ch = row(rows_.bass, i); const int lv = ch == 'r' ? 0 : ch == 't' ? 1 : ch == 'f' ? 2 : ch == 'o' ? 3 : -1; if (lv >= 0) c.rect(px(i), r.y + r.h - 4 - lv * (inner - 3) / 3, w1, 2, kOrange); }
    } else if (part == kArp) {
        bool on = false;
        for (int i = 0; i < steps; ++i) { const char ch = row(rows_.arp, i); if (ch >= '2' && ch <= '4') on = true; else if (ch == '-') on = false; if (on) c.rect(px(i), r.y + r.h / 2 - 1, w1, 2, kSky); }
    } else if (part == kChords) {
        for (std::size_t b = 0; b < rows_.chords.size(); ++b) {
            const int x0 = px(int(b) * 16);
            c.text7(x0 + 2, r.y + (r.h - 7) / 2, std::string(1, rows_.chords[b]), kSilver);
            if (b > 0) c.vline(x0, r.y + 2, r.h - 4, kDeep);
        }
    } else {
        for (int i = 0; i < steps; ++i) {
            const char ch = row(rows_.drums, i);
            if (ch < '1' || ch > '7') continue;
            const int v = ch - '0';
            if (v & 1) c.rect(px(i), r.y + r.h - 4, w1, 2, kRed);
            if (v & 2) c.rect(px(i), r.y + r.h / 2 - 1, w1, 2, kCream);
            if (v & 4) c.rect(px(i), r.y + 2, w1, 2, kSteel);
        }
    }
    if (playStep_ >= 0 && now_ - playSeenAt_ < 1.5 && playSection_ == 0) c.vline(px(playStep_ % steps), r.y + 1, r.h - 2, kAmber);
}

void HbScreen::autoName(Recipe& r) {
    static const char* const adj[4][12] = {
        {"quiet", "soft", "slow", "still", "warm", "gentle", "hushed", "mellow", "sleepy", "golden", "lazy", "pale"},
        {"cold", "sharp", "tight", "hollow", "grim", "dark", "narrow", "bitter", "restless", "thin", "iron", "ashen"},
        {"bright", "brisk", "merry", "bouncy", "sunny", "lively", "jolly", "zesty", "happy", "swift", "giddy", "bold"},
        {"faded", "distant", "last", "fallen", "lost", "old", "lonely", "silver", "misty", "autumn", "late", "drifting"}};
    static const char* const noun[4][12] = {
        {"harbor", "orchard", "meadow", "lantern", "kettle", "hearth", "porch", "garden", "river", "cabin", "window", "blanket"},
        {"corridor", "signal", "vault", "tunnel", "engine", "bridge", "wire", "border", "chase", "alarm", "furnace", "stairwell"},
        {"parade", "market", "picnic", "carnival", "kite", "trolley", "fiesta", "harvest", "skiff", "festival", "sprint", "balloon"},
        {"letter", "station", "lighthouse", "snowfall", "postcard", "rooftop", "shoreline", "carousel", "orchard", "train", "photograph", "evening"}};
    const int m = r.mood & 3, a = (r.seed % 12 + 12) % 12, n = ((r.seed / 12) % 12 + 12) % 12;
    std::snprintf(r.name, sizeof r.name, "%s_%s", adj[m][a], noun[m][n]);
}

void HbScreen::newTune(int part) {
    if (part < 0) { Recipe r = port_.recipe(); autoName(r); port_.setRecipe(r); }
    port_.generate(part);
    port_.setPresetName({});
    presetApplied_ = false;
    dirty_ = true;
}

void HbScreen::drawMake(Canvas& c) {
    const Recipe r = port_.recipe();
    // the tune's name, and where the music is
    c.text(8, 31, ui::fit(pretty(port_.tuneName()), 24), kCream, 2);
    {
        std::string where;
        const bool playing = playStep_ >= 0 && now_ - playSeenAt_ < 1.5;
        if (playing) {
            static const char* const sec[5] = {"MAIN", "B", "C", "D", "E"};
            where = "BAR " + std::to_string(playStep_ / 16 + 1) + "  " + sec[std::min(4, std::max(0, playSection_))];
        } else {
            where = port_.listening() ? "LISTENING" : "READY";
        }
        c.text7(312 - Canvas::textWidth7(where), 34, where, playing ? kAmber : kSteel);
        if (r.edited) c.text7(312 - Canvas::textWidth7(where) - 44, 34, "EDITED", kGold);
    }
    // mood
    for (int m = 0; m < 4; ++m) {
        const Rect t {8 + m * 76, 48, 72, 38};
        const bool lit = r.mood == m, over = t.has(mx_, my_) && mouseIn_;
        c.rect(t.x, t.y, t.w, t.h, lit ? kBlood : kNight);
        c.frame(t.x, t.y, t.w, t.h, lit ? kRed : over ? kAmber : kSlate, 1);
        c.hline(t.x + 1, t.y + 1, t.w - 2, lit ? kRed : kDeep);
        moodIcon(c, t.cx(), t.y + 15, m, lit);
        const std::string n = ui::upper(kMoodNames[m]);
        c.text7c(t.cx(), t.y + 28, n, lit ? kCream : over ? kCream : kSilver);
        add(t, tMood, std::string("MOOD: ") + n + ". MAKES A NEW TUNE", m);
    }
    // key
    c.text7(8, 93, "KEY", kSteel);
    static const bool sharp[12] = {false, true, false, true, false, false, true, false, true, false, true, false};
    for (int k = 0; k < 12; ++k) {
        const Rect t {34 + k * 23, 89, 22, 16};
        const bool lit = r.key == k, over = t.has(mx_, my_) && mouseIn_;
        c.rect(t.x, t.y, t.w, t.h, lit ? kBlood : sharp[k] ? kInk : kNight);
        c.frame(t.x, t.y, t.w, t.h, lit ? kRed : over ? kAmber : kSlate, 1);
        c.text7c(t.cx(), t.y + 5, kKeyNames[k], lit ? kCream : over ? kCream : sharp[k] ? kMist : kSilver);
        add(t, tKey, std::string("KEY OF ") + kKeyNames[k] + ". MAKES A NEW TUNE", k);
    }
    // mode, seed, the new-tune button
    c.text7(8, 113, "MODE", kSteel);
    {
        const Rect m {34, 108, 102, 16};
        const bool over = m.has(mx_, my_) && mouseIn_;
        ui::panel(c, m, kNight, over ? kAmber : kSlate);
        c.text7c(m.cx(), m.y + 5, ui::fit(pretty(kModeWords[r.mode & 7]), 16), kCream);
        add(m, tModeCycle, "MODE: CLICK FOR THE NEXT, RIGHT: BACK");
        c.text7(142, 113, "SEED", kSteel);
        const Rect sp {168, 108, 12, 16}, sv {182, 108, 44, 16}, sn {228, 108, 12, 16};
        for (const Rect& q : {sp, sn}) { const bool hot = q.has(mx_, my_) && mouseIn_; ui::panel(c, q, kInk, hot ? kAmber : kSlate); c.text7c(q.cx(), q.y + 5, q.x == sp.x ? "<" : ">", hot ? kCream : kSilver); }
        ui::panel(c, sv, kInk, kSlate);
        c.text7c(sv.cx(), sv.y + 5, std::to_string(r.seed), kAmber);
        add(sp, tSeedPrev, "THE SEED BEFORE THIS ONE");
        add(sn, tSeedNext, "THE SEED AFTER THIS ONE");
    }
    {
        const Rect nb {244, 108, 68, 16};
        const bool over = nb.has(mx_, my_) && mouseIn_;
        c.rect(nb.x, nb.y, nb.w, nb.h, over ? kOrange : kAmber);
        c.frame(nb.x, nb.y, nb.w, nb.h, kCream, 1);
        c.text7c(nb.cx(), nb.y + 5, "NEW SEED", kInk);
        add(nb, tNewSeed, "A NEW TUNE. LOCKED PARTS STAY");
    }
    // the parts
    c.text7(8, 129, "PARTS", kAmber);
    c.hline(40, 132, 272, kDeep);
    for (int p = 0; p < kPartsN; ++p) {
        const int y = 138 + p * 18;
        const bool lamp = now_ - lampAt_[p] < 0.15;
        c.rect(8, y + 5, 4, 4, lamp ? kCream : kDeep);
        c.text7(16, y + 4, partName(p), kPartCol[p]);
        miniPattern(c, {60, y, 94, 14}, p);
        pButton(c, {158, y, 52, 14}, "REROLL", tReroll, std::string("MAKE ") + partName(p) + " AGAIN. THE REST STAYS", false, p);
        pButton(c, {214, y, 42, 14}, (r.locks >> p) & 1 ? "KEPT" : "LOCK", tLock, std::string("KEEP ") + partName(p) + " WHEN YOU MAKE A NEW TUNE", (r.locks >> p) & 1, p);
        if (p == kLead) pButton(c, {260, y, 52, 14}, r.slides == 0 ? "NO SLIDE" : r.slides == 1 ? "SLIDE" : "SLIDE++", tSlides, "SLIDES BETWEEN LEAD NOTES: 0/FEW/MANY", r.slides > 0, p);
        else if (p == kArp) pButton(c, {260, y, 52, 14}, r.arp ? "ARP ON" : "ARP OFF", tToggleArp, "THE ARPEGGIO ON OR OFF", r.arp, p);
        else if (p == kDrums) pButton(c, {260, y, 52, 14}, r.drums ? "DRUMS ON" : "DRUMS OFF", tToggleDrums, "THE DRUMS ON OR OFF", r.drums, p);
    }
    // the bottom row
    const int y = 234;
    pButton(c, {8, y, 40, 16}, "UNDO", tUndo, "UNDO THE LAST CHANGE", false, 0, 0, !port_.canUndo());
    pButton(c, {52, y, 64, 16}, "SAVE MIDI", tSaveMidi, "SAVE A .MID, 4 PASSES IF VARY IS ON", false);
    {
        const Rect lb {120, y, 76, 16};
        const bool on = port_.listening(), over = lb.has(mx_, my_) && mouseIn_;
        c.rect(lb.x, lb.y, lb.w, lb.h, on ? kBlood : over ? kDeep : kNight);
        c.frame(lb.x, lb.y, lb.w, lb.h, on ? kRed : over ? kAmber : kOrange, 1);
        if (on) c.rect(lb.x + 14, lb.y + 5, 6, 6, kCream);
        else for (int i = 0; i < 6; ++i) c.vline(lb.x + 14 + i, lb.y + 4 + i / 2, 8 - i, kAmber);
        c.text7(lb.x + 26, lb.y + 5, on ? "STOP" : "LISTEN", kCream);
        add(lb, tListen, "PLAY THE TUNE HERE, WITHOUT THE PROGRAM");
    }
    pButton(c, {200, y, 50, 16}, std::to_string(r.bars) + (r.bars == 1 ? " BAR" : " BARS"), tBars, "LENGTH: 1, 2, 4 OR 8 BARS", false);
    pButton(c, {254, y, 58, 16}, r.vary ? "VARY ON" : "VARY OFF", tVary, "VARY: THE LOOP CHANGES EVERY PASS", r.vary);
}

// ---------------------------------------------------------------------------------------------------------- SETUP

void HbScreen::drawSetup(Canvas& c) {
    int y = 30;
    auto head = [&](const char* s) { c.text7(8, y, s, kAmber); c.hline(10 + Canvas::textWidth7(s), y + 3, 300 - Canvas::textWidth7(s), kSlate); y += 10; };
    auto label = [&](const char* s) { c.text7(8, y + 3, s, kSteel); };
    head("SOUND");
    label("SOUND");   pSegments(c, 80, y, 232, 12, kSound, {}, "CONSOLE: PLAIN. STUDIO: MIX AND FILTERS"); y += 14;
    label("OUTPUTS"); pSegments(c, 80, y, 232, 12, kOutputs, {}, "SEPARATE: A STEREO OUTPUT FOR EACH PART"); y += 14;
    label("MIDI OUT"); pSegments(c, 80, y, 232, 12, kMidiOut, {}, "SEND THE NOTES OUT AS MIDI", {"OFF", "ON"}); y += 16;
    head("TRANSPORT");
    label("SPEED");   pSegments(c, 80, y, 232, 12, kSpeed, {}, "SPEED AGAINST THE PROGRAM'S TEMPO"); y += 14;
    label("START");   pSegments(c, 80, y, 232, 12, kStart, {}, "WHERE THE TUNE STARTS ON PLAY"); y += 14;
    label("CHANGE");  pSegments(c, 80, y, 232, 12, kChange, {}, "WHEN A NEW TUNE TAKES OVER"); y += 14;
    label("SECTION"); pSegments(c, 80, y, 232, 12, kSection, {}, "THE ORDER, OR ONE SECTION ALONE"); y += 16;
    head("KEYS AND SCALE");
    label("KEYS");    pSegments(c, 80, y, 232, 12, kKeys, {kKeysTrigger, kKeysPlayLead}, "WHAT NOTES FROM YOUR KEYBOARD DO", {"KEY", "TRANSPOSE", "TRIGGER", "PLAY LEAD", "OFF"}); y += 14;
    label("SHIFT");   pSlider(c, {80, y, 150, 12}, kTranspose, "SEMITONES", "TRANSPOSE THE WHOLE TUNE"); pCycle(c, {234, y, 78, 12}, kMode, "SCALE", "PLAY THE TUNE IN ANOTHER SCALE"); y += 14;
    label("ARP GRID"); pSegments(c, 80, y, 232, 12, kArpGrid, {kGridEven}, "ARPEGGIO TIMING"); y += 16;
    head("SAFETY AND LEVEL");
    label("LIMITER"); pToggle(c, {80, y, 60, 12}, kLimOn, params()[paramIndex(kLimOn)].toPlain(port_.get(paramIndex(kLimOn))) >= 0.5 ? "ON" : "OFF", "THE SAFETY LIMITER. LEAVE IT ON"); pSlider(c, {144, y, 90, 12}, kCeiling, "CEIL", "THE LIMITER'S CEILING"); pSlider(c, {238, y, 74, 12}, kRelease, "REL", "HOW FAST THE LIMITER LETS GO"); y += 14;
    label("OUTPUT");  pSlider(c, {80, y, 150, 12}, kOutputGain, "LEVEL", "OUTPUT LEVEL OF EVERY OUTPUT"); pCycle(c, {234, y, 78, 12}, kQuality, "QUAL", "SOUND QUALITY AGAINST CPU"); y += 14;
    label("RUN");     pToggle(c, {80, y, 60, 12}, kRun, params()[paramIndex(kRun)].toPlain(port_.get(paramIndex(kRun))) >= 0.5 ? "RUN" : "HELD", "HOLD THE TUNE WHILE THE PROGRAM PLAYS"); pToggle(c, {144, y, 60, 12}, kBypass, "BYPASS", "PASS NOTHING: SILENCE");
    {
        const std::string uf = port_.userFolder();
        pButton(c, {208, y, 104, 12}, "OPEN FOLDER", tOpenFolder, uf.empty() ? "NO FOLDER" : "SAVED FILES: " + ui::fitTail(ui::upper(uf), 26), false, 0, 0, uf.empty());
    }
}

// ---------------------------------------------------------------------------------------------------------- presets

std::vector<const Preset*> HbScreen::allPresets() {
    std::vector<const Preset*> v;
    for (const auto& p : factoryPresets()) v.push_back(&p);
    for (const auto& p : user_) v.push_back(&p);
    return v;
}

void HbScreen::refreshUser() { user_ = loadUserPresets(port_.userFolder()); }

void HbScreen::applyPreset(const Preset& p) {
    // everything the preset covers goes back to its default, then the preset's own values
    for (const auto& d : params().all()) if (presetCovers(d.id) && !d.hidden) setPlain(d.id, d.def);
    for (const auto& pv : p.v) setPlain(pv.id, pv.plain);
    Recipe r = p.recipe;
    r.locks = 0;
    if (!p.text.empty()) port_.replaceTune(p.text, r);
    else { port_.setRecipe(r); port_.generate(-1); }
    port_.setPresetName(p.name);
    presetBase_ = port_.changes();
    presetApplied_ = true;
    toast("PRESET: " + ui::upper(p.name));
    dirty_ = true;
}

void HbScreen::stepPreset(int dir) {
    const auto all = allPresets();
    if (all.empty()) return;
    int cur = -1;
    const std::string name = port_.presetName();
    for (std::size_t i = 0; i < all.size(); ++i) if (all[i]->name == name) cur = int(i);
    const int n = cur < 0 ? (dir > 0 ? 0 : int(all.size()) - 1) : (cur + dir + int(all.size())) % int(all.size());
    applyPreset(*all[std::size_t(n)]);
}

void HbScreen::drawPresets(Canvas& c) {
    c.rect(0, 27, 320, 229, kInk);
    ui::panel(c, {8, 30, 304, 224}, kNight, kAmber);
    c.text(16, 34, "TUNES", kCream, 2);
    {
        const Rect sv {232, 32, 72, 12};
        pButton(c, sv, "SAVE THIS", tSavePreset, "KEEP THIS TUNE AND SOUND AS A PRESET", false);
    }
    const auto all = allPresets();
    const std::string cur = port_.presetName();
    const Preset* shown = nullptr;
    auto row = [&](int x, int y, std::size_t i) {
        const Preset& p = *all[i];
        const Rect r {x - 2, y, 144, 10};
        const bool now = p.name == cur, over = r.has(mx_, my_) && mouseIn_;
        if (over) shown = &p;
        c.rect(r.x, r.y, r.w, r.h, now ? kBlood : over ? kDeep : kNight);
        {   // the mood's own colour in a small square
            static const std::uint8_t moodCol[4] = {kSky, kOrange, kGold, kSteel};
            c.rect(r.x + 3, r.y + 3, 3, 4, moodCol[p.recipe.mood & 3]);
        }
        const std::string nm = ui::fit(ui::upper(p.name), 22);
        c.text7(x + 8, y + 2, nm, now ? kCream : kSilver);
        if (now && presetApplied_ && port_.changes() != presetBase_) c.text7(x + 12 + Canvas::textWidth7(nm), y + 2, "*", kGold);
        add(r, tPickPreset, "LOAD " + ui::upper(p.name), int(i));
    };
    auto header = [&](int x, int y, const char* s) { c.text7(x, y + 2, s, kAmber); c.hline(x + Canvas::textWidth7(s) + 4, y + 5, 140 - Canvas::textWidth7(s) - 4, kSlate); };
    int yl = 48;
    header(14, yl, "CONSOLE"); yl += 12;
    std::size_t i = 0;
    for (; i < all.size() && all[i]->group == 0; ++i) { row(14, yl, i); yl += 10; }
    int yr = 48;
    header(164, yr, "STUDIO"); yr += 12;
    for (; i < all.size() && all[i]->group == 1; ++i) { row(164, yr, i); yr += 10; }
    yl += 4;
    header(14, yl, "MINE"); yl += 12;
    const std::size_t firstUser = i;
    const std::size_t perPage = 4;
    if (user_.empty()) c.text7(16, yl + 2, "NONE YET", kSteel);
    const std::size_t start = firstUser + std::size_t(userPage_) * perPage;
    for (std::size_t k = start; k < all.size() && k < start + perPage; ++k) { row(14, yl, k); yl += 10; }
    if (user_.size() > perPage) {
        pButton(c, {118, yl + 2, 14, 11}, "<", tUserPrev, "PREVIOUS PAGE OF YOUR TUNES");
        pButton(c, {134, yl + 2, 14, 11}, ">", tUserNext, "NEXT PAGE OF YOUR TUNES");
    }
    // what the tune under the pointer is
    c.hline(14, 206, 292, kDeep);
    if (shown) {
        const Recipe& r = shown->recipe;
        std::string l1 = std::string(ui::upper(kMoodNames[r.mood & 3])) + "  " + kKeyNames[r.key % 12] + " " + pretty(kModeWords[r.mode & 7]) + "  " + std::to_string(r.bars) + " BARS";
        c.text7(14, 212, l1, kCream);
        std::string l2 = shown->group == 0 ? "CONSOLE SOUND, AS THE MUSIC TOOL MAKES IT" : shown->user ? "YOUR OWN TUNE AND SOUND" : "STUDIO SOUND";
        std::string fl;
        for (const auto& pv : shown->v) {
            const std::uint32_t id = pv.id;
            if (id >= 1000 && id < 6000 && id % 1000 == pFilter && pv.plain >= 1 && pv.plain <= 4) {
                static const char* const fn[5] = {"", "HOWL", "CASCADE", "PRISM", "SQUELCH"};
                fl += std::string(fl.empty() ? "" : "  ") + partName(int(id / 1000) - 1) + " " + fn[int(pv.plain)];
            }
        }
        c.text7(14, 224, l2, kMist);
        c.text7(14, 236, fl.empty() ? (shown->group == 1 ? "NO FILTERS" : "") : "FILTERS: " + fl, kAmber);
    } else {
        c.text7(14, 214, "POINT AT A TUNE TO SEE WHAT IT IS", kSteel);
        c.text7(14, 240, "PAGE UP AND DOWN STEP THROUGH THEM", kSteel);
    }
}

// ---------------------------------------------------------------------------------------------------------- input

void HbScreen::pointerLeft() { mouseIn_ = false; dirty_ = true; }

void HbScreen::mouseMove(int x, int y, int buttons, int mods) {
    (void)mods;
    mx_ = x; my_ = y; mouseIn_ = true;
    dirty_ = true;
    if (drag_ >= 0 && (buttons & kLeft)) {
        if (dragTag_ == tParam) {
            const Hit& h = hits_[std::size_t(drag_)];
            const double w = double(std::max(1, h.r.w - 3));
            const double fine = (mods & kShift) ? 0.1 : 1.0;
            setNormDrag(dragStart_ + fine * double(x - dragX_) / w);
        } else if (dragTag_ == tParamKnob) {
            const double fine = (mods & kShift) ? 0.1 : 1.0;
            setNormDrag(dragStart_ + fine * double(dragY_ - y) / 100.0);
        } else if (dragTag_ == tCell) {
            patternClick(x, y, false, true);
        }
    } else if (drag_ >= 0 && !(buttons & kLeft)) {
        mouseUp(x, y, kLeft, mods);
    }
}

void HbScreen::setNormDrag(double n) {
    n = std::min(1.0, std::max(0.0, n));
    port_.set(dragIdx_, n);
    dirty_ = true;
}

void HbScreen::mouseDown(int x, int y, int button, int mods, bool dbl) {
    mx_ = x; my_ = y; mouseIn_ = true;
    dirty_ = true;
    const int hi = hitAt(x, y);
    if (hi < 0) { editing_ = false; return; }
    const Hit h = hits_[std::size_t(hi)];
    const bool right = button == kRight;
    if (button != kLeft && !right) return;
    if (h.tag != tTextArea && h.tag != tCell) editing_ = false;
    if (h.dim && h.tag == tParamSeg) { toast("NOT IN THIS BUILD YET"); return; }
    if (h.dim) return;
    if (h.tag == tParam || h.tag == tParamKnob) {
        if (right || dbl || (mods & kCtrl)) { setPlain(params()[h.idx].id, params()[h.idx].def); return; }
        drag_ = hi; dragTag_ = h.tag; dragIdx_ = h.idx; dragX_ = x; dragY_ = y;
        dragStart_ = port_.get(h.idx);
        if (h.tag == tParam) {
            // a click on the bar jumps to that place
            const double n = double(x - h.r.x - 1) / double(std::max(1, h.r.w - 3));
            dragStart_ = std::min(1.0, std::max(0.0, n));
            dragX_ = x;
        }
        port_.begin(h.idx); dragEditOpen_ = true;
        if (h.tag == tParam) setNormDrag(dragStart_);
        return;
    }
    if (h.tag == tCell) {
        drag_ = hi; dragTag_ = tCell; dragStep_ = -1;
        patternClick(x, y, right, false);
        return;
    }
    runTag(h, mods, right);
}

void HbScreen::mouseUp(int x, int y, int button, int mods) {
    (void)x; (void)y; (void)button; (void)mods;
    if (dragEditOpen_) { port_.end(dragIdx_); dragEditOpen_ = false; }
    drag_ = -1; dragTag_ = 0; dragStep_ = -1;
    dirty_ = true;
}

void HbScreen::wheel(int x, int y, float notches, int mods) {
    mx_ = x; my_ = y; mouseIn_ = true;
    if (page_ == pgTune && !presetsOpen_) {
        if (mods & kShift) leftCol_ = std::max(0, leftCol_ - int(std::lround(notches * 6)));
        else topLine_ = std::max(0, std::min(int(buf_.size()) - 1, topLine_ - int(std::lround(notches * 3))));
        dirty_ = true;
        return;
    }
    const int hi = hitAt(x, y);
    if (hi < 0) return;
    const Hit& h = hits_[std::size_t(hi)];
    if (h.tag == tParam || h.tag == tParamKnob) {
        const double step = (mods & kShift) ? 0.002 : 0.02;
        setNorm(h.idx, port_.get(h.idx) + double(notches) * step);
    } else if (h.tag == tParamCycle || h.tag == tParamSeg) {
        stepParam(h.idx, notches > 0 ? 1 : -1);
    }
}

void HbScreen::stepParam(std::size_t idx, int dir) {
    const auto& d = params()[idx];
    const int n = listCount(idx);
    int cur = int(std::lround(d.toPlain(port_.get(idx))));
    if (cur >= n) cur = 0;
    cur = (cur + dir + n) % n;
    setNorm(idx, d.toNorm(d.lo + cur));
}

void HbScreen::runTag(const Hit& h, int mods, bool right) {
    Recipe r = port_.recipe();
    const int dir = (right || (mods & kShift)) ? -1 : 1;
    switch (h.tag) {
    case tTab: setPage(h.a); break;
    case tPresetPrev: stepPreset(-1); break;
    case tPresetNext: stepPreset(+1); break;
    case tPresetOpen: presetsOpen_ = !presetsOpen_; if (presetsOpen_) { refreshUser(); userPage_ = 0; } dirty_ = true; break;
    case tClosePresets: presetsOpen_ = false; dirty_ = true; break;
    case tSafety: port_.safetyReset(); break;
    case tPickPreset: { const auto all = allPresets(); if (h.a >= 0 && std::size_t(h.a) < all.size()) { applyPreset(*all[std::size_t(h.a)]); } break; }
    case tSavePreset: {
        Preset p;
        p.recipe = port_.recipe(); p.text = port_.tuneText();
        for (const auto& d : params().all()) if (presetCovers(d.id) && !d.hidden) p.v.push_back({d.id, d.toPlain(port_.get(paramIndex(d.id)))});
        const std::string name = saveUserPreset(port_.userFolder(), p, "");
        if (name.empty()) toast("COULD NOT SAVE THE PRESET");
        else { toast("SAVED: " + ui::upper(name)); refreshUser(); port_.setPresetName(name); presetBase_ = port_.changes(); presetApplied_ = true; }
        break;
    }
    case tUserPrev: userPage_ = std::max(0, userPage_ - 1); break;
    case tUserNext: userPage_ = std::min(int(user_.size() / 4), userPage_ + 1); break;
    case tMood: r.mood = h.a; r.tps = kMoodTps[h.a & 3]; autoName(r); port_.setRecipe(r); newTune(-1); break;
    case tKey: r.key = h.a; autoName(r); port_.setRecipe(r); newTune(-1); break;
    case tModeCycle: r.mode = (r.mode + 8 + dir) % 8; port_.setRecipe(r); newTune(-1); break;
    case tSeedNext: r.seed = (r.seed + 1) % 1000000; autoName(r); port_.setRecipe(r); newTune(-1); break;
    case tSeedPrev: r.seed = (r.seed + 999999) % 1000000; autoName(r); port_.setRecipe(r); newTune(-1); break;
    case tNewSeed: port_.newSeed(); newTune(-1); break;
    case tReroll: newTune(h.a); break;
    case tLock: r.locks ^= 1u << h.a; port_.setRecipe(r); dirty_ = true; break;
    case tSlides: r.slides = (r.slides + 3 + dir) % 3; port_.setRecipe(r); newTune(-1); break;
    case tToggleArp: r.arp = !r.arp; port_.setRecipe(r); newTune(-1); break;
    case tToggleDrums: r.drums = !r.drums; port_.setRecipe(r); newTune(-1); break;
    case tBars: { static const int cyc[4] = {1, 2, 4, 8}; int k = 0; for (int i = 0; i < 4; ++i) if (cyc[i] == r.bars) k = i; r.bars = cyc[(k + 4 + dir) % 4]; port_.setRecipe(r); newTune(-1); break; }
    case tVary: r.vary = !r.vary; port_.setRecipe(r); newTune(-1); break;
    case tUndo: if (!port_.undo()) toast("NOTHING TO UNDO"); break;
    case tSaveMidi: { const std::string r = port_.saveMidi(); toast(r.size() > 39 ? ui::fitTail(r, 39) : r, 8.0); break; }
    case tOpenFolder: port_.openFolder(); toast("OPENING THE FOLDER", 3.0); break;
    case tListen: port_.setListen(!port_.listening()); dirty_ = true; break;
    case tSelectPart: port_.view().part = h.a; dirty_ = true; break;
    case tParamCycle: stepParam(h.idx, dir); break;
    case tParamSeg: setNorm(h.idx, params()[h.idx].toNorm(params()[h.idx].lo + h.a)); break;
    case tParamToggle: { const auto& d = params()[h.idx]; setNorm(h.idx, d.toPlain(port_.get(h.idx)) >= 0.5 ? 0.0 : 1.0); break; }
    case tBarsPrev: patBar_ = std::max(0, patBar_ - 2); break;
    case tBarsNext: patBar_ = std::min(std::max(0, info_.passBars - 1), patBar_ + 2); break;
    case tTool: tool_ = h.a; break;
    case tSaveTune: { const std::string f = port_.saveTuneFile(); toast(f.empty() ? "COULD NOT SAVE THE FILE" : "SAVED " + ui::fitTail(f, 30), 8.0); break; }
    case tLoadTune: { const std::string e = port_.loadTuneFile(); if (e.empty()) { toast("TUNE LOADED"); bufChanges_ = ~0u; } else toast(ui::upper(e).substr(0, 39)); break; }
    case tTextArea: editing_ = true; caretFromMouse(mx_, my_); break;
    default: break;
    }
    dirty_ = true;
}

bool HbScreen::key(int vk, Steinberg::char16 ch, int mods, bool down) {
    using namespace Steinberg::VirtualKey;
    if (!down) return false;
    if (vk == KEY_PAGEUP && !(page_ == pgTune && editing_)) { stepPreset(-1); return true; }
    if (vk == KEY_PAGEDOWN && !(page_ == pgTune && editing_)) { stepPreset(+1); return true; }
    if (vk == KEY_ESCAPE) {
        if (presetsOpen_) { presetsOpen_ = false; dirty_ = true; return true; }
        if (editing_) { editing_ = false; dirty_ = true; return true; }
        return false;
    }
    if (page_ == pgTune && !presetsOpen_ && editing_) return tuneKey(vk, ch < 127 ? char(ch) : char(0), mods);
    return false;
}

std::unique_ptr<shell::Screen> makeScreen(Port& port) { return std::make_unique<HbScreen>(port); }

} // namespace hb
