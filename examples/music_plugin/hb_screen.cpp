// hb_screen.cpp - Hearthbox's first window: mood, key, seed, a NEW TUNE and a NEW SEED button, a row for every part with LOCK and
// REROLL, SAVE MIDI and LISTEN, the safety mark. Drawn with the console's palette and font. A test screen: the full menu replaces it.
#include "hb_screen.hpp"

#include "hb_params.hpp"

#include <algorithm>
#include <cmath>

namespace hb {

namespace {

using namespace shell;

struct Rect { int x, y, w, h; bool has(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; } };

class HbScreen final : public Screen {
public:
    explicit HbScreen(Port& p) : port_(p) {
        for (int i = 0; i < 4; ++i) mood_[i] = {10 + i * 76, 50, 72, 20};
        keyR_ = {10, 76, 92, 20}; modeR_ = {108, 76, 100, 20}; seedR_ = {214, 76, 96, 20};
        newTune_ = {10, 102, 150, 22}; newSeed_ = {166, 102, 144, 22};
        for (int i = 0; i < kParts; ++i) { lock_[i] = {128, 132 + i * 24, 80, 20}; roll_[i] = {214, 132 + i * 24, 96, 20}; }
        midi_ = {10, 256, 100, 20}; listen_ = {116, 256, 92, 20}; safe_ = {214, 256, 96, 20};
        runIdx_ = paramIndex(kRun); soundIdx_ = paramIndex(kSound);
    }
    bool animating() override { return true; }

    void draw(Canvas& c, double t) override {
        c.clear(kInk);
        c.rect(0, 0, kCanvasW, 40, kNight);
        c.rect(0, 40, kCanvasW, 2, kAmber);
        c.flame(26, 4, 32, 0.45 + 0.55 * std::min(1.0, port_.meter() * 4.0), t);
        c.text(48, 10, "HEARTHBOX", kCream, 3);
        c.text(50, 28, port_.tuneName(), kSteel, 2);
        const Recipe r = port_.recipe();
        for (int i = 0; i < 4; ++i) button(c, mood_[i], kMoodNames[i], hover_ == i, r.mood == i);
        button(c, keyR_, std::string("KEY ") + kKeyNames[r.key], hover_ == 10);
        button(c, modeR_, std::string(kModeWords[r.mode]).substr(0, 8), hover_ == 11);
        button(c, seedR_, "SEED " + std::to_string(r.seed), hover_ == 12);
        button(c, newTune_, "NEW TUNE", hover_ == 13);
        button(c, newSeed_, "NEW SEED", hover_ == 14);
        static const char* names[kParts] = {"LEAD", "BASS", "ARP", "CHORDS", "DRUMS"};
        for (int i = 0; i < kParts; ++i) {
            c.text(10, 138 + i * 24, names[i], kSilver, 2);
            button(c, lock_[i], (r.locks >> i) & 1 ? "LOCKED" : "LOCK", hover_ == 20 + i, (r.locks >> i) & 1);
            button(c, roll_[i], "REROLL", hover_ == 30 + i);
        }
        button(c, midi_, "SAVE MIDI", hover_ == 40);
        button(c, listen_, port_.listening() ? "LISTENING" : "LISTEN", hover_ == 41, port_.listening());
        if (port_.safetyTripped() && std::fmod(t, 0.8) < 0.5) button(c, safe_, "SAFETY", hover_ == 42, true);
        else {
            const int w = int(std::lround(std::min(1.0, port_.reductionDb() / 12.0) * (safe_.w - 2)));
            c.rect(safe_.x, safe_.y, safe_.w, safe_.h, kNight); c.frame(safe_.x, safe_.y, safe_.w, safe_.h, kSlate, 1);
            if (w > 0) c.rect(safe_.x + 1, safe_.y + 1, w, safe_.h - 2, kAmber);
        }
        c.rect(0, 280, kCanvasW, 8, kNight);
        c.text(4, 280, status_.empty() ? "STEP " + std::to_string(port_.step()) : status_, kGold, 1);
    }

    void mouseMove(int x, int y, int, int) override {
        hover_ = -1;
        for (int i = 0; i < 4; ++i) if (mood_[i].has(x, y)) hover_ = i;
        if (keyR_.has(x, y)) hover_ = 10; if (modeR_.has(x, y)) hover_ = 11; if (seedR_.has(x, y)) hover_ = 12;
        if (newTune_.has(x, y)) hover_ = 13; if (newSeed_.has(x, y)) hover_ = 14;
        for (int i = 0; i < kParts; ++i) { if (lock_[i].has(x, y)) hover_ = 20 + i; if (roll_[i].has(x, y)) hover_ = 30 + i; }
        if (midi_.has(x, y)) hover_ = 40; if (listen_.has(x, y)) hover_ = 41; if (safe_.has(x, y)) hover_ = 42;
    }

    void mouseDown(int x, int y, int button, int mods, bool) override {
        mouseMove(x, y, 0, mods);
        if (button != kLeft) return;
        Recipe r = port_.recipe();
        const int dir = (mods & kShift) ? -1 : 1;
        for (int i = 0; i < 4; ++i) if (mood_[i].has(x, y)) { r.mood = i; port_.setRecipe(r); port_.generate(-1); return; }
        if (keyR_.has(x, y)) { r.key = (r.key + 12 + dir) % 12; port_.setRecipe(r); port_.generate(-1); return; }
        if (modeR_.has(x, y)) { r.mode = (r.mode + 8 + dir) % 8; port_.setRecipe(r); port_.generate(-1); return; }
        if (newTune_.has(x, y)) { port_.generate(-1); return; }
        if (newSeed_.has(x, y) || seedR_.has(x, y)) { port_.newSeed(); port_.generate(-1); return; }
        for (int i = 0; i < kParts; ++i) {
            if (lock_[i].has(x, y)) { r.locks ^= 1u << i; port_.setRecipe(r); return; }
            if (roll_[i].has(x, y)) { port_.generate(i); return; }
        }
        if (midi_.has(x, y)) { status_ = port_.saveMidi(); return; }
        if (listen_.has(x, y)) { port_.setListen(!port_.listening()); return; }
        if (safe_.has(x, y) && port_.safetyTripped()) { port_.safetyReset(); return; }
    }

    void pointerLeft() override { hover_ = -1; }

private:
    static void button(Canvas& c, const Rect& r, const std::string& label, bool hover, bool lit = false) {
        c.rect(r.x, r.y, r.w, r.h, lit ? kBlood : kNight);
        c.frame(r.x, r.y, r.w, r.h, lit ? kRed : hover ? kAmber : kSlate, 1);
        c.text(r.x + (r.w - Canvas::textWidth(label, 2)) / 2, r.y + 4, label, lit ? kCream : kSilver, 2);
    }
    Port& port_;
    Rect mood_[4], keyR_, modeR_, seedR_, newTune_, newSeed_, lock_[kParts], roll_[kParts], midi_, listen_, safe_;
    std::size_t runIdx_, soundIdx_;
    int hover_ {-1};
    std::string status_;
};

} // namespace

std::unique_ptr<shell::Screen> makeScreen(Port& port) { return std::make_unique<HbScreen>(port); }

} // namespace hb
