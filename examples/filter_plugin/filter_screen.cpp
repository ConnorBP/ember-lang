// filter_screen.cpp - the plugin's first screen: the four filters as carts with an amber frame on the chosen one,
// four knobs (Cutoff, Resonance, Drive, Level), Mix, Quality and Bypass, and a help line. It is drawn with the
// console's palette and font. (A test screen for now: the full menu replaces it without touching anything else.)
#include "filter_screen.hpp"

#include "filter_params.hpp"

#include <algorithm>
#include <cmath>

namespace fp {

namespace {

using namespace shell;

struct Rect { int x, y, w, h; bool has(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; } };

const char* kNames[4] = {"HOWL", "CASCADE", "PRISM", "SQUELCH"};
const char* kLines[4] = {"SCREAMS WHEN YOU PUSH IT", "WARM AND HEAVY, THE CLASSIC SWEEP", "CLEAN, GLIDES FROM DARK TO BRIGHT", "RUBBERY AND ACID"};

class FilterScreen final : public Screen {
public:
    explicit FilterScreen(ParamPort& p) : port_(p) {
        for (int i = 0; i < 4; ++i) carts_[i] = {16 + i * 76, 52, 68, 76};
        const std::uint32_t ids[4] = {kCutoff, kReso, kDrive, kLevel};
        for (int i = 0; i < 4; ++i) { knobIdx_[i] = paramIndex(slotId(0, ids[i])); knobRect_[i] = {16 + i * 76 + 6, 150, 56, 70}; }
        filterIdx_ = paramIndex(slotId(0, kFilter));
        mixIdx_ = paramIndex(kMix); qualIdx_ = paramIndex(kQuality); bypIdx_ = paramIndex(kBypass);
        limIdx_ = paramIndex(kLimOn); limRect_ = {236, 6, 76, 16}; grRect_ = {236, 26, 76, 8}; safeRect_ = {160, 6, 68, 28};
        mixRect_ = {16, 236, 92, 22}; qualRect_ = {116, 236, 92, 22}; bypRect_ = {216, 236, 88, 22};
    }

    bool animating() override { return true; }

    void draw(Canvas& c, double t) override {
        c.clear(kInk);
        c.rect(0, 0, kCanvasW, 40, kNight);
        c.rect(0, 40, kCanvasW, 2, kAmber);
        c.flame(26, 4, 32, 0.45 + 0.55 * std::min(1.0, port_.meter() * 4.0), t);
        c.text(48, 10, "CINDERBOX", kCream, 3);
        c.text(50, 28, "FILTER CARTS", kSteel, 2);
        const int sel = std::clamp(int(std::lround(port_.get(filterIdx_) * (kFilterPositions - 1))), 0, kFilterPositions - 1);
        for (int i = 0; i < 4; ++i) {
            const Rect& r = carts_[i];
            const bool on = sel == i + 1;
            c.rect(r.x, r.y, r.w, r.h, on ? kDeep : kNight);
            if (hover_ == i) c.frame(r.x, r.y, r.w, r.h, kSlate, 2);
            if (on) c.frame(r.x - 2, r.y - 2, r.w + 4, r.h + 4, kAmber, 2);
            icon(c, i, r.x + (r.w - 40) / 2, r.y + 8, on);
            const std::string n = kNames[i];
            c.text(r.x + (r.w - Canvas::textWidth(n, 2)) / 2, r.y + 58, n, on ? kCream : kSilver, 2);
        }
        for (int i = 0; i < 4; ++i) knob(c, i);
        {   // the safety stage: on/off, the gain it takes off now, and the SAFETY mark when the runaway guard has acted
            const bool on = port_.get(limIdx_) >= 0.5;
            button(c, limRect_, on ? "LIMIT ON" : "LIMIT OFF", hover_ == 23, false);
            c.rect(grRect_.x, grRect_.y, grRect_.w, grRect_.h, kNight);
            c.frame(grRect_.x, grRect_.y, grRect_.w, grRect_.h, kSlate, 1);
            const int w = int(std::lround(std::min(1.0, port_.reductionDb() / 12.0) * (grRect_.w - 2)));
            if (w > 0) c.rect(grRect_.x + 1, grRect_.y + 1, w, grRect_.h - 2, kAmber);
            if (port_.safetyTripped() && std::fmod(t, 0.8) < 0.5) {
                c.rect(safeRect_.x, safeRect_.y, safeRect_.w, safeRect_.h, kBlood);
                c.frame(safeRect_.x, safeRect_.y, safeRect_.w, safeRect_.h, kRed, 1);
                c.text(safeRect_.x + 6, safeRect_.y + 4, "SAFETY", kCream, 2);
                c.text(safeRect_.x + 6, safeRect_.y + 16, "CLICK", kCream, 1);
            }
        }
        button(c, mixRect_, "MIX " + shortValue(mixIdx_), hover_ == 20);
        button(c, qualRect_, "QUAL " + shortValue(qualIdx_), hover_ == 21);
        button(c, bypRect_, port_.get(bypIdx_) >= 0.5 ? "BYPASS ON" : "BYPASS", hover_ == 22, port_.get(bypIdx_) >= 0.5);
        // help line
        c.rect(0, 268, kCanvasW, 20, kNight);
        c.rect(0, 268, kCanvasW, 1, kSlate);
        c.text(8, 274, help_.empty() ? (sel >= 1 && sel <= 4 ? kLines[sel - 1] : "PICK A FILTER") : help_, kGold, 2);
    }

    void mouseMove(int x, int y, int buttons, int mods) override {
        if (mixDrag_) { port_.set(mixIdx_, std::clamp(double(x - mixRect_.x) / mixRect_.w, 0.0, 1.0)); return; }
        if (drag_ >= 0) {
            const double range = (mods & kShift) ? 2000.0 : 200.0;
            const double v = std::clamp(dragStart_ + double(dragY_ - y) / range, 0.0, 1.0);
            port_.set(knobIdx_[drag_], v);
            return;
        }
        (void)buttons;
        hover_ = -1; help_.clear();
        for (int i = 0; i < 4; ++i) if (carts_[i].has(x, y)) { hover_ = i; help_ = kLines[i]; }
        const char* helps[4] = {"CUTOFF: WHERE THE SOUND GOES DARK", "RESONANCE: MAKES THE EDGE SING", "DRIVE: PUSHES THE FILTER UNTIL IT BITES", "LEVEL: HOW LOUD THE FILTER COMES OUT"};
        for (int i = 0; i < 4; ++i) if (knobRect_[i].has(x, y)) { hover_ = 10 + i; help_ = helps[i]; }
        if (mixRect_.has(x, y)) { hover_ = 20; help_ = "MIX: DRY AND FILTERED TOGETHER"; }
        if (qualRect_.has(x, y)) { hover_ = 21; help_ = "QUALITY: CLICK TO CHANGE"; }
        if (limRect_.has(x, y)) { hover_ = 23; help_ = "LIMIT: CEILING FOR THE OUTPUT"; }
        if (safeRect_.has(x, y) && port_.safetyTripped()) { hover_ = 24; help_ = "RUNAWAY MUTED. CLICK TO RESUME"; }
        if (bypRect_.has(x, y)) { hover_ = 22; help_ = "BYPASS: HEAR THE SOUND UNFILTERED"; }
    }

    void mouseDown(int x, int y, int button, int mods, bool dbl) override {
        mouseMove(x, y, 0, mods);
        if (button != kLeft) return;
        for (int i = 0; i < 4; ++i)
            if (carts_[i].has(x, y)) { setList(filterIdx_, i + 1, kFilterPositions); return; }
        for (int i = 0; i < 4; ++i)
            if (knobRect_[i].has(x, y)) {
                if (dbl || (mods & kCtrl)) {
                    port_.begin(knobIdx_[i]);
                    port_.set(knobIdx_[i], params()[knobIdx_[i]].defNorm());
                    port_.end(knobIdx_[i]);
                    return;
                }
                drag_ = i; dragY_ = y; dragStart_ = port_.get(knobIdx_[i]);
                port_.begin(knobIdx_[i]);
                return;
            }
        if (limRect_.has(x, y)) { port_.begin(limIdx_); port_.set(limIdx_, port_.get(limIdx_) >= 0.5 ? 0.0 : 1.0); port_.end(limIdx_); return; }
        if (safeRect_.has(x, y) && port_.safetyTripped()) { port_.safetyReset(); return; }
        if (qualRect_.has(x, y)) { setList(qualIdx_, (int(std::lround(port_.get(qualIdx_) * 2)) + 1) % 3, 3); return; }
        if (bypRect_.has(x, y)) { port_.begin(bypIdx_); port_.set(bypIdx_, port_.get(bypIdx_) >= 0.5 ? 0.0 : 1.0); port_.end(bypIdx_); return; }
        if (mixRect_.has(x, y)) {
            mixDrag_ = true; port_.begin(mixIdx_);
            port_.set(mixIdx_, std::clamp(double(x - mixRect_.x) / mixRect_.w, 0.0, 1.0));
        }
    }

    void mouseUp(int, int, int button, int) override {
        if (button != kLeft) return;
        endDrags();
    }

    void wheel(int x, int y, float notches, int mods) override {
        for (int i = 0; i < 4; ++i)
            if (knobRect_[i].has(x, y)) {
                const double step = (mods & kShift) ? 0.002 : 0.02;
                port_.begin(knobIdx_[i]);
                port_.set(knobIdx_[i], std::clamp(port_.get(knobIdx_[i]) + double(notches) * step, 0.0, 1.0));
                port_.end(knobIdx_[i]);
            }
    }

    bool key(int vk, char16, int, bool down) override {
        if (!down) return false;
        const int sel = std::clamp(int(std::lround(port_.get(filterIdx_) * (kFilterPositions - 1))), 0, kFilterPositions - 1);
        using namespace Steinberg::VirtualKey;
        if (vk == KEY_LEFT) { setList(filterIdx_, std::max(1, sel - 1), kFilterPositions); return true; }
        if (vk == KEY_RIGHT) { setList(filterIdx_, std::min(4, sel + 1), kFilterPositions); return true; }
        if (vk == KEY_UP || vk == KEY_DOWN) {
            port_.begin(knobIdx_[0]);
            port_.set(knobIdx_[0], std::clamp(port_.get(knobIdx_[0]) + (vk == KEY_UP ? 0.01 : -0.01), 0.0, 1.0));
            port_.end(knobIdx_[0]);
            return true;
        }
        return false;
    }

    void pointerLeft() override { hover_ = -1; help_.clear(); }
    void closing() override { endDrags(); }

private:
    void endDrags() {
        if (drag_ >= 0) { port_.end(knobIdx_[drag_]); drag_ = -1; }
        if (mixDrag_) { port_.end(mixIdx_); mixDrag_ = false; }
    }
    void setList(std::size_t idx, int pos, int positions) {
        port_.begin(idx);
        port_.set(idx, double(pos) / double(positions - 1));
        port_.end(idx);
    }
    std::string shortValue(std::size_t idx) {
        const auto& d = params()[idx];
        return d.toString(d.toPlain(port_.get(idx)));
    }
    static void button(Canvas& c, const Rect& r, const std::string& label, bool hover, bool lit = false) {
        c.rect(r.x, r.y, r.w, r.h, lit ? kBlood : kNight);
        c.frame(r.x, r.y, r.w, r.h, lit ? kRed : hover ? kAmber : kSlate, 1);
        c.text(r.x + (r.w - Canvas::textWidth(label, 2)) / 2, r.y + 6, label, lit ? kCream : kSilver, 2);
    }
    void knob(Canvas& c, int i) {
        const Rect& r = knobRect_[i];
        const double v = port_.get(knobIdx_[i]);
        const int cx = r.x + r.w / 2, cy = r.y + 24;
        c.disc(cx, cy, 22, kNight);
        c.ring(cx, cy, 22, hover_ == 10 + i || drag_ == i ? kAmber : kSlate);
        // sweep from 225 degrees (min) round to -45 degrees (max)
        const double a0 = 3.92699, a1 = -0.785398;
        for (int s = 0; s <= int(v * 40); ++s) {
            const double ang = a0 - (a0 - a1) * (double(s) / 40.0);
            c.pixel(cx + int(std::lround(std::cos(ang) * 19)), cy - int(std::lround(std::sin(ang) * 19)), kOrange);
            c.pixel(cx + int(std::lround(std::cos(ang) * 18)), cy - int(std::lround(std::sin(ang) * 18)), kOrange);
        }
        const double ang = a0 - (a0 - a1) * v;
        c.line(cx, cy, cx + int(std::lround(std::cos(ang) * 14)), cy - int(std::lround(std::sin(ang) * 14)), kCream);
        const char* names[4] = {"CUTOFF", "RESO", "DRIVE", "LEVEL"};
        c.text(r.x + (r.w - Canvas::textWidth(names[i], 2)) / 2, r.y + 50, names[i], kSilver, 2);
        const std::string val = shortValue(knobIdx_[i]);
        c.text(r.x + (r.w - Canvas::textWidth(val, 1)) / 2, r.y + 62, val, kMist, 1);
    }
    static void icon(Canvas& c, int i, int x, int y, bool on) {
        const std::uint8_t a = on ? kAmber : kSteel, b = on ? kCream : kMist;
        switch (i) {
        case 0:   // a head thrown back and calling: an arc and rays
            c.disc(x + 18, y + 20, 10, a); c.rect(x + 16, y + 6, 14, 6, a);
            for (int k = 0; k < 4; ++k) c.line(x + 30, y + 8 + k * 3, x + 40, y + 2 + k * 5, b);
            break;
        case 1:   // a four-step waterfall
            for (int k = 0; k < 4; ++k) { c.rect(x + k * 9, y + 4 + k * 8, 10, 3, a); c.rect(x + k * 9 + 8, y + 4 + k * 8, 2, 11, b); }
            break;
        case 2:   // a ray that fans out
            c.line(x, y + 22, x + 16, y + 22, b);
            for (int k = -2; k <= 2; ++k) c.line(x + 16, y + 22, x + 40, y + 22 + k * 6, a);
            break;
        default:  // a splashing drop
            c.disc(x + 20, y + 24, 9, a); for (int k = 0; k < 9; ++k) c.rect(x + 20 - (9 - k) / 3, y + 6 + k * 2, 2 * ((9 - k) / 3) + 1, 2, a);
            c.disc(x + 5, y + 30, 2, b); c.disc(x + 36, y + 30, 2, b);
            break;
        }
    }

    ParamPort& port_;
    Rect carts_[4], knobRect_[4], mixRect_, qualRect_, bypRect_;
    std::size_t knobIdx_[4], filterIdx_, mixIdx_, qualIdx_, bypIdx_, limIdx_;
    Rect limRect_, grRect_, safeRect_;
    int hover_ {-1}, drag_ {-1}, dragY_ {0};
    bool mixDrag_ {false};
    double dragStart_ {0};
    std::string help_;
};

} // namespace

std::unique_ptr<shell::Screen> makeFilterScreen(ParamPort& port) { return std::make_unique<FilterScreen>(port); }

} // namespace fp
