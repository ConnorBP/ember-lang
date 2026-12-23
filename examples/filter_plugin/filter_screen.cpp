// filter_screen.cpp - the Cinderbox window: chrome, boot, carts, sound page, preset browser and the controls.
// (The code page is in filter_code_page.cpp.) Drawn with the console's palette and fonts, 320 x 288 fine pixels.
#include "filter_screen_impl.hpp"

#include "aot_info.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace fp {

using namespace ui;
using shell::Canvas;

namespace {

const char* const kFilterNames[4] = {"HOWL", "CASCADE", "PRISM", "SQUELCH"};
const char* const kTags[4] = {"SCREAMS WHEN YOU PUSH IT", "WARM AND HEAVY, THE CLASSIC SWEEP", "CLEAN, GLIDES FROM DARK TO BRIGHT", "RUBBERY AND ACID"};
const char* const kBlurb[6][2] = {
    {"A two-pole low and high pass whose", "resonance sings, then howls."},
    {"Four soft stages in a row: thick,", "round bass and a slow, creamy sweep."},
    {"One filter that slides from low pass", "to high pass, with a notch between."},
    {"A diode ladder that bites and bubbles.", "Turn the resonance up and drive it."},
    {"Your own script, playing live. Press", "EDIT A COPY on the code page."},
    {"Nothing: this slot passes the sound", "through. Pick a cart to fill it."},
};

std::uint64_t mix64(std::uint64_t h, std::uint64_t v) { h ^= v + 0x9E3779B97F4A7C15ULL + (h << 6) + (h >> 2); return h; }
std::uint64_t bitsOf(double d) { std::uint64_t u; std::memcpy(&u, &d, 8); return u; }

} // namespace

FilterScreen::FilterScreen(ParamPort& p) : port_(p) {
    UiSettings& u = port_.ui();
    slot_ = std::clamp(u.slot, 0, 1);
    page_ = std::clamp(u.page, 0, 2);
    bootActive_ = !u.bootOff && !u.bootSeen;
    u.bootSeen = true;
    if (bootActive_) page_ = kBoot;
    for (int s = 0; s < 2; ++s) drawnStamp_[s] = ~0ull;
}

std::size_t FilterScreen::pi(int slot, std::uint32_t n) const { return paramIndex(slotId(slot, n)); }
double FilterScreen::plain(std::size_t idx) { return params()[idx].toPlain(port_.get(idx)); }
int FilterScreen::filterPos(int slot) { return int(std::lround(plain(pi(slot, kFilter)))); }

void FilterScreen::edit(std::size_t idx, double norm) {
    port_.begin(idx);
    port_.set(idx, std::clamp(norm, 0.0, 1.0));
    port_.end(idx);
    dirty_ = true;
}
void FilterScreen::setList(std::size_t idx, int pos) {
    const auto& d = params()[idx];
    edit(idx, d.toNorm(double(pos)));
}

std::string FilterScreen::shownName() const {
    std::string n = port_.presetName();
    if (n.empty()) n = "INIT";
    return n;
}

std::vector<double> FilterScreen::currentPlain() {
    const auto& l = params();
    std::vector<double> v(l.size());
    for (std::size_t i = 0; i < l.size(); ++i) v[i] = l[i].toPlain(port_.get(i));
    return v;
}

const Preset* FilterScreen::findPreset(const std::string& name) {
    for (const auto& p : factoryPresets()) if (p.name == name) return &p;
    for (const auto& p : user_) if (p.name == name) return &p;
    return nullptr;
}

bool FilterScreen::presetModified() const {
    auto* self = const_cast<FilterScreen*>(this);
    const std::string n = port_.presetName();
    if (n.empty()) return false;
    const Preset* p = self->findPreset(n);
    if (!p) {
        self->refreshUserPresets();
        p = self->findPreset(n);
    }
    if (!p) return false;
    return !presetMatches(presetPlain(*p), self->currentPlain());
}

void FilterScreen::refreshUserPresets() { user_ = loadUserPresets(port_.userFolder()); }

std::vector<const Preset*> FilterScreen::allPresets() {
    std::vector<const Preset*> v;
    for (const auto& p : factoryPresets()) v.push_back(&p);
    for (const auto& p : user_) v.push_back(&p);
    return v;
}

void FilterScreen::applyPreset(const Preset& p) {
    const auto plainVals = presetPlain(p);
    const auto& l = params();
    for (std::size_t i = 0; i < l.size(); ++i) {
        if (std::isnan(plainVals[i])) continue;
        port_.begin(i);
        port_.set(i, l[i].toNorm(plainVals[i]));
        port_.end(i);
    }
    port_.setPresetName(p.name);
    dirty_ = true;
    focus_ = -1;
}

void FilterScreen::stepPreset(int dir) {
    refreshUserPresets();
    const auto all = allPresets();
    if (all.empty()) return;
    int cur = -1;
    const std::string n = port_.presetName();
    for (std::size_t i = 0; i < all.size(); ++i) if (all[i]->name == n) cur = int(i);
    const int next = cur < 0 ? (dir > 0 ? 0 : int(all.size()) - 1) : (cur + dir + int(all.size())) % int(all.size());
    applyPreset(*all[std::size_t(next)]);
}

void FilterScreen::setPage(int p) {
    page_ = p;
    port_.ui().page = p;
    presetsOpen_ = false;
    focus_ = -1;
    scroll_ = 0;
    codeInit_ = false;
    dirty_ = true;
}
void FilterScreen::setSlot(int s) {
    slot_ = std::clamp(s, 0, 1);
    port_.ui().slot = slot_;
    focus_ = -1;
    codeInit_ = false;
    scroll_ = 0;
    dirty_ = true;
}

// ---- layout -----------------------------------------------------------------------------------------------------------

void FilterScreen::ensureLayout() {
    std::uint64_t key = mix64(mix64(std::uint64_t(page_), std::uint64_t(slot_)), std::uint64_t(filterPos(slot_)));
    key = mix64(key, port_.scriptStamp(slot_));
    if (key != layoutKey_) { layoutKey_ = key; buildLayout(); }
}

void FilterScreen::buildLayout() {
    ctls_.clear();
    auto add = [&](Kind k, Rect r, int idx, int tag, const std::string& label, const std::string& help, std::vector<std::string> names = {}, int opt = 0) {
        Ctl c; c.kind = k; c.r = r; c.idx = idx; c.tag = tag; c.label = label; c.help = help; c.names = std::move(names); c.opt = opt;
        ctls_.push_back(std::move(c));
    };
    if (page_ == kBoot) return;
    // ---- chrome: tabs, preset box, safety mark
    add(Kind::Tab, {6, 273, 58, 14}, -1, kTabCarts, "CARTS", "CARTS: PICK THE FILTER FOR A SLOT");
    add(Kind::Tab, {68, 273, 58, 14}, -1, kTabSound, "SOUND", "SOUND: THE CURVE AND THE KNOBS");
    add(Kind::Tab, {130, 273, 58, 14}, -1, kTabCode, "CODE", filterPos(slot_) == kFilterMyScript ? "CODE: SAVE THE FILE, HEAR IT LIVE" : "CODE: READ THE FILTER, EDIT A COPY");
    add(Kind::Link, {100, 4, 14, 17}, -1, kPresetPrev, "<", "PREVIOUS PRESET (PAGE UP)");
    add(Kind::Link, {236, 4, 14, 17}, -1, kPresetNext, ">", "NEXT PRESET (PAGE DOWN)");
    add(Kind::Link, {116, 4, 118, 17}, -1, kPresetOpen, "", "PRESETS: CLICK TO CHOOSE A SOUND");
    add(Kind::Link, {256, 4, 58, 17}, -1, kSafety, "", "RUNAWAY MUTED. CLICK TO RESUME");
    if (presetsOpen_) return;
    // the slot tabs on the carts and sound pages
    if (page_ == kCarts || page_ == kSound || page_ == kCode) {
        add(Kind::Button, {8, 28, 22, 13}, -1, kSlotA, "A", "SLOT A: THE FIRST FILTER");
        add(Kind::Button, {34, 28, 22, 13}, -1, kSlotB, "B", "SLOT B: A SECOND FILTER AFTER A");
    }
    const int fp_ = filterPos(slot_);
    if (fp_ == kFilterMyScript || page_ == kCode) info_ = port_.scriptInfo(slot_);
    if (page_ == kCarts) {
        const int pos[6] = {kFilterHowl, kFilterCascade, kFilterPrism, kFilterSquelch, kFilterMyScript, kFilterEmpty};
        for (int i = 0; i < 6; ++i) {
            const Rect r {8 + (i % 3) * 104, 46 + (i / 3) * 68, 96, 64};
            const std::string nm = i < 4 ? kFilterNames[i] : (i == 4 ? "MY SCRIPT" : "EMPTY");
            add(Kind::Cart, r, pi(slot_, kFilter), 0, nm, i < 4 ? kTags[i] : (i == 4 ? "YOUR OWN SCRIPT, PLAYING LIVE" : "NOTHING: THE SOUND PASSES THROUGH"), {}, pos[i]);
        }
        add(Kind::Toggle, {222, 189, 86, 10}, -1, kSkipIntro, "SKIP INTRO", "SKIP THE FLAME WHEN THE WINDOW OPENS");
        return;
    }
    if (page_ == kCode) {
        add(Kind::Button, {62, 28, 92, 13}, -1, kOpenFolder, "OPEN FOLDER", "SHOW YOUR PRESETS AND SCRIPTS FOLDER");
        add(Kind::Link, {162, 28, 40, 13}, -1, kJumpKnobs, "KNOBS", "JUMP TO THE @PARAM LINES: THE KNOBS");
        add(Kind::Link, {205, 28, 52, 13}, -1, kJumpProcess, "PROCESS", "JUMP TO THE FUNCTION THAT FILTERS AUDIO");
        const bool mine = fp_ == kFilterMyScript;
        if (mine && info_.state == ScriptInfo::Changed) {
            add(Kind::Button, {8, 244, 120, 12}, -1, kUseFile, "USE THE FILE", "PLAY THE FILE ON DISK INSTEAD");
            add(Kind::Button, {132, 244, 120, 12}, -1, kKeepThis, "KEEP THIS ONE", "KEEP THE VERSION SAVED IN THE PROJECT");
        } else {
            if (mine && !info_.path.empty() && info_.state != ScriptInfo::Missing) add(Kind::Button, {8, 244, 136, 12}, -1, kOpenEditor, "OPEN IN MY EDITOR", "OPEN THE FILE IN YOUR TEXT EDITOR");
            const bool canCopy = (fp_ >= kFilterHowl && fp_ <= kFilterSquelch) || (mine && info_.state == ScriptInfo::Missing);
            if (canCopy) add(Kind::Button, {mine && !info_.path.empty() && info_.state != ScriptInfo::Missing ? 148 : 8, 244, 100, 12}, -1, kEditCopy, mine ? "SAVE A COPY" : "EDIT A COPY", "WRITE A COPY YOU CAN EDIT AND OPEN IT");
            add(Kind::Button, {252, 244, 60, 12}, -1, kNewScript, "+ NEW", "NEW SCRIPT FROM A SMALL TEMPLATE");
        }
        return;
    }
    // ---- the sound page
    const int s = slot_;
    if (fp_ == kFilterEmpty) {
        add(Kind::Button, {96, 150, 128, 16}, -1, kPickFilter, "PICK A FILTER", "OPEN THE CARTS PAGE");
    } else {
        const Rect k[4] = {{8, 116, 72, 68}, {84, 116, 72, 68}, {160, 116, 72, 68}, {236, 116, 72, 68}};
        const std::uint32_t kn[4] = {kCutoff, kReso, kDrive, kLevel};
        const char* names[4] = {"CUTOFF", "RESO", "DRIVE", "LEVEL"};
        const char* helps[4] = {"CUTOFF: WHERE THE SOUND GOES DARK", "RESONANCE: MAKES THE EDGE SING", "DRIVE: PUSHES THE FILTER UNTIL IT BITES", "LEVEL: HOW LOUD THIS FILTER COMES OUT"};
        for (int i = 0; i < 4; ++i) add(Kind::Knob, k[i], pi(s, kn[i]), 0, names[i], helps[i]);
        // the filter's own controls
        auto seg = [&](Rect r, std::uint32_t n, const char* label, const char* help, std::vector<std::string> opts) { add(Kind::Segment, r, pi(s, n), 0, label, help, std::move(opts)); };
        auto sl = [&](Rect r, std::uint32_t n, const char* label, const char* help) { add(Kind::Slider, r, pi(s, n), 0, label, help); };
        const int y1 = 187, y2 = 206;
        if (fp_ == kFilterHowl) {
            seg({8, y1, 148, 17}, kHowlMode, "MODE", "MODE: LOW PASS, HIGH PASS OR BOTH", {"LOW", "HIGH", "BOTH"});
            seg({164, y1, 148, 17}, kHowlCharacter, "CHAR", "CHARACTER: CLASSIC OR LATE REVISION", {"CLASSIC", "LATE"});
            sl({8, y2, 148, 17}, kHowlHpCutoff, "HP CUT", "HP CUT: THE HIGH PASS CORNER (BOTH)");
            sl({164, y2, 148, 17}, kHowlHpPeak, "HP PEAK", "HP PEAK: RESONANCE OF THE HIGH PASS");
        } else if (fp_ == kFilterCascade) {
            seg({8, y1, 304, 17}, kCascadeMode, "MODE", "MODE: LOW 24, LOW 12, BAND, HIGH 24", {"LOW 24", "LOW 12", "BAND 12", "HIGH 24"});
            sl({8, y2, 148, 17}, kCascadeComp, "COMP", "COMP: KEEPS BASS WHEN RESO RISES");
        } else if (fp_ == kFilterPrism) {
            seg({8, y1, 304, 17}, kPrismMode, "MODE", "MODE: MORPH LOW TO HIGH, OR BAND PASS", {"MORPH", "BAND"});
            sl({8, y2, 148, 17}, kPrismMorph, "MORPH", "MORPH: LOW PASS, NOTCH, HIGH PASS");
        } else if (fp_ == kFilterSquelch) {
            sl({8, y1, 148, 17}, kSquelchComp, "COMP", "COMP: HOW MUCH BASS COMES BACK");
            sl({164, y1, 148, 17}, kSquelchThin, "THIN", "THIN: TAKES THE WEIGHT OUT OF THE SOUND");
        } else if (fp_ == kFilterMyScript) {
            int row = 0;
            for (const auto& sp : info_.params) {
                if (sp.knob < 0 || sp.knob >= int(kKnobCount)) continue;
                const Rect r {(row % 2) ? 164 : 8, y1 + (row / 2) * 10, 148, 9};
                add(Kind::Slider, r, pi(s, kKnob1 + std::uint32_t(sp.knob)), 0, upper(sp.name), "KNOB OF YOUR SCRIPT");
                ++row;
            }
        }
    }
    // the global controls
    add(Kind::Slider, {8, 228, 148, 12}, paramIndex(kMix), 0, "MIX", "MIX: DRY AND FILTERED SOUND TOGETHER");
    add(Kind::Slider, {164, 228, 148, 12}, paramIndex(kOutput), 0, "OUT", "OUTPUT: THE FINAL LEVEL");
    add(Kind::Cycle, {8, 243, 96, 12}, paramIndex(kQuality), 0, "QUALITY", "QUALITY: AUTO, ECO (LIGHT) OR GOOD");
    add(Kind::Toggle, {108, 243, 100, 12}, paramIndex(kLimOn), 0, "LIMITER", "LIMITER: A SAFETY CEILING ON THE OUTPUT");
    add(Kind::Toggle, {212, 243, 100, 12}, paramIndex(kBypass), 0, "BYPASS", "BYPASS: HEAR THE SOUND UNFILTERED");
}

int FilterScreen::hit(int x, int y) const {
    if (presetsOpen_) {
        // only the chrome stays live under the overlay (tabs and the preset arrows)
        for (std::size_t i = 0; i < ctls_.size(); ++i)
            if ((ctls_[i].kind == Kind::Tab || ctls_[i].kind == Kind::Link) && ctls_[i].r.has(x, y)) return int(i);
        return -1;
    }
    for (std::size_t i = 0; i < ctls_.size(); ++i) {
        const Ctl& c = ctls_[i];
        if (c.kind == Kind::Link && c.tag == kSafety && !(const_cast<ParamPort&>(port_).safetyTripped())) continue;
        if (c.r.has(x, y)) return int(i);
    }
    return -1;
}

std::uint64_t FilterScreen::paramSig(int slot) {
    std::uint64_t h = 1469598103934665603ULL;
    const std::size_t base = pi(slot, 0);
    for (std::size_t k = 0; k < kSlotParamCount; ++k) h = mix64(h, bitsOf(port_.get(base + k)));
    return h;
}

std::string FilterScreen::helpFor(const Ctl& c) { return c.help; }

// ---- events ----------------------------------------------------------------------------------------------------------

void FilterScreen::mouseMove(int x, int y, int, int mods) {
    ensureLayout();
    if (drag_ >= 0 && drag_ < int(ctls_.size())) {
        const Ctl& c = ctls_[std::size_t(drag_)];
        const bool fine = (mods & kShift) != 0;
        if (c.kind == Kind::Knob) {
            const double range = fine ? 1000.0 : 100.0;                   // canvas pixels for the full range (200 on screen at the normal size)
            port_.set(std::size_t(c.idx), std::clamp(dragStart_ + double(dragY_ - y) / range, 0.0, 1.0));
        } else if (c.kind == Kind::Slider) {
            const double span = double(c.r.w - 2);
            double v;
            if (fine) v = std::clamp(dragStart_ + double(x - dragX_) / (span * 10.0), 0.0, 1.0);
            else v = std::clamp(double(x - c.r.x - 1) / span, 0.0, 1.0);
            port_.set(std::size_t(c.idx), v);
        }
        dirty_ = true;
        return;
    }
    const int h = hit(x, y);
    if (h != hover_) dirty_ = true;
    hover_ = h;
    help_ = h >= 0 ? helpFor(ctls_[std::size_t(h)]) : std::string();
    if (page_ == kCode) { /* hover over the code page is handled by drawCode */ }
}

void FilterScreen::runTag(int tag) {
    switch (tag) {
    case kTabCarts: setPage(kCarts); break;
    case kTabSound: setPage(kSound); break;
    case kTabCode: setPage(kCode); break;
    case kSlotA: setSlot(0); break;
    case kSlotB: setSlot(1); break;
    case kPresetPrev: stepPreset(-1); break;
    case kPresetNext: stepPreset(+1); break;
    case kPresetOpen: presetsOpen_ = !presetsOpen_; if (presetsOpen_) { refreshUserPresets(); userPage_ = 0; } layoutKey_ = ~0ull; dirty_ = true; break;
    case kClosePresets: presetsOpen_ = false; layoutKey_ = ~0ull; dirty_ = true; break;
    case kSafety: port_.safetyReset(); dirty_ = true; break;
    case kSkipIntro: port_.ui().bootOff = !port_.ui().bootOff; dirty_ = true; break;
    case kPickFilter: setPage(kCarts); break;
    case kSavePreset: {
        const std::string folder = port_.userFolder();
        const std::string n = saveUserPreset(folder, currentPlain(), "");
        if (n.empty()) toast("COULD NOT SAVE: NO FOLDER TO WRITE TO");
        else { port_.setPresetName(n); refreshUserPresets(); toast("SAVED AS " + upper(n)); }
        dirty_ = true;
        break;
    }
    case kUserPrev: userPage_ = std::max(0, userPage_ - 1); dirty_ = true; break;
    case kUserNext: ++userPage_; dirty_ = true; break;
    case kEditCopy: port_.scriptAction(ScriptAction::EditCopy, slot_); layoutKey_ = ~0ull; codeInit_ = false; break;
    case kOpenEditor: port_.scriptAction(ScriptAction::OpenInEditor, slot_); break;
    case kOpenFolder: toast(port_.openUserFolder() ? "OPENING THE FOLDER" : "NO FOLDER TO OPEN"); dirty_ = true; break;
    case kNewScript: port_.scriptAction(ScriptAction::NewFromTemplate, slot_); layoutKey_ = ~0ull; codeInit_ = false; break;
    case kUseFile: port_.scriptAction(ScriptAction::UseFile, slot_); codeInit_ = false; break;
    case kKeepThis: port_.scriptAction(ScriptAction::KeepThis, slot_); break;
    case kJumpKnobs: jumpTo("@param"); break;
    case kJumpProcess: jumpTo("fn process_f32"); break;
    default: break;
    }
    dirty_ = true;
}

void FilterScreen::resetControl(const Ctl& c) {
    if (c.idx < 0) return;
    edit(std::size_t(c.idx), params()[std::size_t(c.idx)].defNorm());
}

void FilterScreen::stepControl(const Ctl& c, int dir, bool fine) {
    if (c.idx < 0) return;
    const auto& d = params()[std::size_t(c.idx)];
    const std::size_t i = std::size_t(c.idx);
    switch (c.kind) {
    case Kind::Knob: case Kind::Slider:
        edit(i, port_.get(i) + dir * (fine ? 0.001 : 0.01));
        break;
    case Kind::Segment: {
        const int n = int(c.names.size());
        const int cur = int(std::lround(plain(i)));
        setList(i, std::clamp(cur + dir, 0, n - 1));
        break;
    }
    case Kind::Toggle: edit(i, port_.get(i) >= 0.5 ? 0.0 : 1.0); break;
    case Kind::Cycle: setList(i, (int(std::lround(plain(i))) + (dir > 0 ? 1 : int(d.hi))) % (int(d.hi) + 1)); break;
    case Kind::Cart: setList(i, c.opt); break;
    default: break;
    }
}

void FilterScreen::activate(const Ctl& c, int mods, bool dbl, int x, int y) {
    switch (c.kind) {
    case Kind::Tab: case Kind::Link: case Kind::Button: runTag(c.tag); return;
    case Kind::Knob: case Kind::Slider:
        if (dbl || (mods & kCtrl)) { resetControl(c); return; }
        drag_ = int(&c - ctls_.data());
        dragStart_ = port_.get(std::size_t(c.idx));
        dragY_ = y; dragX_ = x;
        port_.begin(std::size_t(c.idx));
        if (c.kind == Kind::Slider && !(mods & kShift)) port_.set(std::size_t(c.idx), std::clamp(double(x - c.r.x - 1) / double(c.r.w - 2), 0.0, 1.0));
        dirty_ = true;
        return;
    case Kind::Segment: {
        const int n = int(c.names.size());
        // the options share the right part of the control (the label takes the left)
        const int labelW = 34;
        const int w = (c.r.w - labelW) / n;
        const int k = std::clamp((x - c.r.x - labelW) / std::max(1, w), 0, n - 1);
        if (x >= c.r.x + labelW) setList(std::size_t(c.idx), k);
        return;
    }
    case Kind::Toggle:
        if (c.tag == kSkipIntro) { runTag(kSkipIntro); return; }
        edit(std::size_t(c.idx), port_.get(std::size_t(c.idx)) >= 0.5 ? 0.0 : 1.0);
        return;
    case Kind::Cycle: stepControl(c, +1, false); return;
    case Kind::Cart:
        setList(std::size_t(c.idx), c.opt);
        if (dbl) setPage(kSound);
        return;
    }
}

void FilterScreen::mouseDown(int x, int y, int button, int mods, bool dbl) {
    if (page_ == kBoot) { page_ = std::clamp(port_.ui().page, 0, 2); layoutKey_ = ~0ull; dirty_ = true; return; }
    ensureLayout();
    if (button != kLeft) return;
    if (presetsOpen_) {
        std::vector<std::pair<Rect, const Preset*>> rows; std::vector<std::pair<Rect, std::string>> heads;
        presetLayout(rows, heads);
        for (auto& [r, p] : rows) if (r.has(x, y)) { applyPreset(*p); presetsOpen_ = false; layoutKey_ = ~0ull; return; }
        // the buttons of the overlay
        if (Rect{250, 32, 56, 12}.has(x, y)) { runTag(kSavePreset); return; }
        if (Rect{296, 32, 12, 12}.has(x, y) && false) { return; }
        if (Rect{208, 200, 12, 10}.has(x, y)) { runTag(kUserPrev); return; }
        if (Rect{222, 200, 12, 10}.has(x, y)) { runTag(kUserNext); return; }
        const int h = hit(x, y);
        if (h >= 0) activate(ctls_[std::size_t(h)], mods, dbl, x, y);
        else if (!Rect{8, 30, 304, 226}.has(x, y)) { presetsOpen_ = false; layoutKey_ = ~0ull; dirty_ = true; }
        return;
    }
    if (page_ == kCode && codeClick(x, y, dbl)) return;
    const int h = hit(x, y);
    if (h < 0) return;
    focus_ = ctls_[std::size_t(h)].focusable() ? h : focus_;
    activate(ctls_[std::size_t(h)], mods, dbl, x, y);
}

void FilterScreen::mouseUp(int, int, int button, int) {
    if (button != kLeft) return;
    closing();
}

void FilterScreen::closing() {
    if (drag_ >= 0 && drag_ < int(ctls_.size())) port_.end(std::size_t(ctls_[std::size_t(drag_)].idx));
    drag_ = -1;
    dirty_ = true;
}

void FilterScreen::pointerLeft() { hover_ = -1; help_.clear(); dirty_ = true; }

void FilterScreen::wheel(int x, int y, float notches, int mods) {
    if (page_ == kBoot) return;
    ensureLayout();
    if (page_ == kCode && !presetsOpen_) {
        if (mods & kShift) hscroll_ = std::clamp(hscroll_ - int(std::lround(notches * 6)), 0, codeMaxHScroll());
        else scroll_ = std::clamp(scroll_ - int(std::lround(notches * 3)), 0, codeMaxScroll());
        dirty_ = true;
        return;
    }
    const int h = hit(x, y);
    if (h < 0) return;
    const Ctl& c = ctls_[std::size_t(h)];
    if (c.kind == Kind::Knob || c.kind == Kind::Slider) {
        const double step = (mods & kShift) ? 0.002 : 0.02;
        edit(std::size_t(c.idx), port_.get(std::size_t(c.idx)) + double(notches) * step);
    } else if (c.kind == Kind::Segment || c.kind == Kind::Cycle) {
        stepControl(c, notches > 0 ? 1 : -1, false);
    }
}

bool FilterScreen::key(int vk, Steinberg::char16, int mods, bool down) {
    using namespace Steinberg::VirtualKey;
    if (!down) return false;
    if (page_ == kBoot) { page_ = std::clamp(port_.ui().page, 0, 2); layoutKey_ = ~0ull; dirty_ = true; return true; }
    ensureLayout();
    const bool fine = (mods & kShift) != 0;
    if (vk == KEY_PAGEUP) { stepPreset(-1); return true; }
    if (vk == KEY_PAGEDOWN) { stepPreset(+1); return true; }
    if (vk == KEY_ESCAPE) { if (presetsOpen_) { runTag(kClosePresets); return true; } return false; }
    if (presetsOpen_) return false;
    if (page_ == kCode) {
        if (vk == KEY_UP) { scroll_ = std::max(0, scroll_ - 1); dirty_ = true; return true; }
        if (vk == KEY_DOWN) { scroll_ = std::min(codeMaxScroll(), scroll_ + 1); dirty_ = true; return true; }
        if (vk == KEY_HOME) { scroll_ = 0; dirty_ = true; return true; }
        if (vk == KEY_END) { scroll_ = codeMaxScroll(); dirty_ = true; return true; }
        if (vk == KEY_LEFT) { hscroll_ = std::max(0, hscroll_ - 6); dirty_ = true; return true; }
        if (vk == KEY_RIGHT) { hscroll_ = std::min(codeMaxHScroll(), hscroll_ + 6); dirty_ = true; return true; }
        return false;
    }
    // the controls of this page that can take the focus
    std::vector<int> order;
    for (std::size_t i = 0; i < ctls_.size(); ++i) if (ctls_[i].focusable() && ctls_[i].kind != Kind::Button) order.push_back(int(i));
    if (page_ == kCarts) {
        // the carts are a grid: the arrows move over it
        std::vector<int> carts;
        for (std::size_t i = 0; i < ctls_.size(); ++i) if (ctls_[i].kind == Kind::Cart) carts.push_back(int(i));
        int cur = -1;
        for (std::size_t k = 0; k < carts.size(); ++k) if (ctls_[std::size_t(carts[k])].opt == filterPos(slot_)) cur = int(k);
        if (focus_ >= 0) for (std::size_t k = 0; k < carts.size(); ++k) if (carts[k] == focus_) cur = int(k);
        int n = cur < 0 ? 0 : cur;
        if (vk == KEY_LEFT) n = std::max(0, n - 1);
        else if (vk == KEY_RIGHT) n = std::min(int(carts.size()) - 1, n + 1);
        else if (vk == KEY_UP) n = std::max(0, n - 3);
        else if (vk == KEY_DOWN) n = std::min(int(carts.size()) - 1, n + 3);
        else if (vk == KEY_RETURN || vk == KEY_ENTER) { if (cur >= 0) { setList(pi(slot_, kFilter), ctls_[std::size_t(carts[std::size_t(cur)])].opt); } return true; }
        else return false;
        focus_ = carts[std::size_t(n)];
        setList(pi(slot_, kFilter), ctls_[std::size_t(focus_)].opt);
        return true;
    }
    if (order.empty()) return false;
    int pos = -1;
    for (std::size_t k = 0; k < order.size(); ++k) if (order[k] == focus_) pos = int(k);
    if (vk == KEY_LEFT) { pos = pos < 0 ? int(order.size()) - 1 : (pos + int(order.size()) - 1) % int(order.size()); focus_ = order[std::size_t(pos)]; dirty_ = true; return true; }
    if (vk == KEY_RIGHT) { pos = pos < 0 ? 0 : (pos + 1) % int(order.size()); focus_ = order[std::size_t(pos)]; dirty_ = true; return true; }
    if (pos < 0) {
        if (vk == KEY_UP || vk == KEY_DOWN || vk == KEY_HOME) { focus_ = order[0]; dirty_ = true; return true; }   // the first arrow only chooses
        return false;
    }
    const Ctl& c = ctls_[std::size_t(order[std::size_t(pos)])];
    if (vk == KEY_UP) { stepControl(c, +1, fine); return true; }
    if (vk == KEY_DOWN) { stepControl(c, -1, fine); return true; }
    if (vk == KEY_HOME) { resetControl(c); return true; }
    if (vk == KEY_RETURN || vk == KEY_ENTER) { if (c.kind == Kind::Toggle || c.kind == Kind::Cycle) { stepControl(c, +1, false); return true; } }
    return false;
}

// ---- when to draw ---------------------------------------------------------------------------------------------------------

bool FilterScreen::animating() {
    if (dirty_) return true;
    if (page_ == kBoot) return true;
    const double m = port_.meter();
    const int mq = int(std::min(1.0, m) * 24.0);
    const bool flameOn = mq > 0;
    int q = flameOn ? int(now_ * 14.0) : 0;
    if (mq != drawnMeter_) return true;
    if (int(port_.meterIn() * 24.0) != drawnMeterIn_) return true;
    if (int(port_.reductionDb() * 2.0) != drawnGr_) return true;
    if (flameOn && q != drawnQuant_) return true;
    if (port_.safetyTripped()) return true;
    if (autoActive_) return true;
    for (int s = 0; s < 2; ++s) {
        if (paramSig(s) != drawnSig_[s]) return true;
        if (port_.scriptStamp(s) != drawnStamp_[s]) return true;
    }
    if (curvePending_) return true;
    if (toastUntil_ > 0 && now_ > toastUntil_) return true;
    return false;
}

// ---- drawing --------------------------------------------------------------------------------------------------------------

void FilterScreen::draw(Canvas& c, double t) {
    // `t` can only move forward in a running window; a test may set it back
    now_ = t;
    if (page_ == kBoot) {
        const double bt = t;                       // the clock starts when the window opens
        if (bt >= 1.6) { page_ = std::clamp(port_.ui().page, 0, 2); layoutKey_ = ~0ull; }
        else { drawBoot(c, bt); dirty_ = false; return; }
    }
    ensureLayout();
    if (toastUntil_ > 0 && now_ > toastUntil_) { toastUntil_ = 0; toast_.clear(); }
    // what the host moved lately: those controls show a mark
    autoActive_ = false;
    c.clear(kInk);
    switch (page_) {
    case kCarts: drawCarts(c); break;
    case kSound: drawSound(c); break;
    case kCode: drawCode(c); break;
    default: break;
    }
    chrome(c);
    if (presetsOpen_) drawPresets(c);
    drawnMeter_ = int(std::min(1.0, port_.meter()) * 24.0);
    drawnMeterIn_ = int(port_.meterIn() * 24.0);
    drawnGr_ = int(port_.reductionDb() * 2.0);
    drawnQuant_ = drawnMeter_ > 0 ? int(now_ * 14.0) : 0;
    for (int s = 0; s < 2; ++s) { drawnSig_[s] = paramSig(s); drawnStamp_[s] = port_.scriptStamp(s); }
    dirty_ = false;
}

void FilterScreen::drawBoot(Canvas& c, double t) {
    c.clear(kInk);
    // a faint floor line and rising sparks
    const double grow = std::min(1.0, t / 0.8);
    const double ease = 1.0 - (1.0 - grow) * (1.0 - grow);
    const int scale = 1 + int(ease * 4.0);                              // the sprite grows from a spark to 60 x 80
    const int fw = 12 * scale, fh = 16 * scale;
    const int fx = 160 - fw / 2, fy = 118 - fh + 4;
    if (t < 0.12) { c.rect(158, 112, 4, 4, kOrange); c.rect(159, 113, 2, 2, kCream); }
    else flameSprite(c, fx, fy, scale, int(t * 10.0));
    for (int i = 0; i < 14; ++i) {                                      // sparks
        const double ph = std::fmod(t * 0.9 + i * 0.173, 1.0);
        const int sx = 160 + int(std::sin(i * 2.399 + ph * 3.0) * (20 + 10 * (i % 3)));
        const int sy = 112 - int(ph * 70.0 * ease);
        if (ph < 0.85 && grow > 0.3) c.pixel(sx, sy, ph < 0.4 ? kGold : ph < 0.7 ? kOrange : kRed);
    }
    // the name types in
    const std::string name = "CINDERBOX";
    const int letters = std::clamp(int((t - 0.45) / 0.055), 0, int(name.size()));
    if (letters > 0) {
        const int w = Canvas::textWidth(name, 4);
        const int x0 = 160 - w / 2;
        const std::string part = name.substr(0, std::size_t(letters));
        c.text(x0 + 2, 142, part, kBlood, 4);                          // a drop shadow
        c.text(x0, 140, part, kCream, 4);
        if (letters == int(name.size())) {
            const double u = std::min(1.0, (t - 0.45 - 0.055 * name.size()) / 0.2);
            const int half = int(u * (w / 2));
            c.rect(160 - half, 166, half * 2, 2, kAmber);
        }
    }
    if (t > 0.95) {
        const std::string sub = "FILTER CARTS";
        c.textc(160, 176, sub, kSteel, 2);
        const std::string sub2 = "A SMALL CONSOLE FOR BIG FILTERS";
        c.text7c(160, 196, sub2, kMist);
    }
    if (t > 1.0) {                                                       // the four carts, lit one after another
        const char* nm[4] = {"HOWL", "CASCADE", "PRISM", "SQUELCH"};
        int x = 160 - Canvas::textWidth7("HOWL   CASCADE   PRISM   SQUELCH") / 2;
        for (int i = 0; i < 4; ++i) {
            const bool lit = t > 1.0 + 0.06 * i;
            x += c.text7(x, 226, nm[i], lit ? kAmber : kSlate);
            x += Canvas::textWidth7("   ");
        }
    }
    // an ember bed along the floor
    if (grow > 0.5) {
        for (int i = 0; i < 70; ++i) {
            const int ex = (i * 37 + int(t * 6.0) * (i % 3)) % 320;
            const int ey = 270 + (i * 11) % 14;
            c.pixel(ex, ey, (i + int(t * 8.0)) % 5 == 0 ? kOrange : (i % 3 == 0 ? kBlood : kSlate));
        }
    }
    if (t > 1.0 && int(t * 6) % 2 == 0) c.text7c(160, 250, "PRESS ANY KEY", kSilver);
}

void FilterScreen::slotStrip(Canvas& c) {
    // the slot tabs are controls (drawn by drawControl); this draws what sits beside them
    const int pos = filterPos(slot_);
    std::string nm = pos == kFilterEmpty ? "EMPTY" : pos == kFilterMyScript ? "MY SCRIPT" : (pos >= 1 && pos <= 4 ? kFilterNames[pos - 1] : "?");
    c.text(66, 29, nm, kAmber, 2);
    // the signal path, with this slot lit: IN > A > B > OUT
    {
        int x = 312 - Canvas::textWidth7("IN > A > B > OUT");
        const char* parts[] = {"IN", " > ", "A", " > ", "B", " > ", "OUT"};
        for (int i = 0; i < 7; ++i) {
            const bool lit = (i == 2 && slot_ == 0) || (i == 4 && slot_ == 1);
            x += c.text7(x, 31, parts[i], lit ? kAmber : kSteel);
        }
    }
}

void FilterScreen::drawControl(Canvas& c, std::size_t i) {
    const Ctl& k = ctls_[i];
    const bool hot = int(i) == hover_ || int(i) == drag_;
    const bool focus = int(i) == focus_;
    const bool autoMoved = k.idx >= 0 && port_.movedByHostMs(std::size_t(k.idx)) < 900;
    if (autoMoved) autoActive_ = true;
    switch (k.kind) {
    case Kind::Knob: {
        const double v = port_.get(std::size_t(k.idx));
        const int cx = k.r.cx(), cy = k.r.y + 22;
        // a script that does not declare this knob's name leaves it unused: drawn dim, and it says so
        bool unused = false;
        if (filterPos(slot_) == kFilterMyScript) {
            const char* want = k.label == "CUTOFF" ? "cutoff" : k.label == "RESO" ? "resonance" : k.label == "DRIVE" ? "drive" : "output";
            unused = true;
            for (const auto& sp : info_.params) { std::string n = sp.name; for (auto& ch : n) ch = char(std::tolower(static_cast<unsigned char>(ch))); if (n == want) unused = false; }
            if (info_.params.empty()) unused = false;       // nothing live yet: do not claim anything
        }
        const auto& d = params()[std::size_t(k.idx)];
        if (unused) {
            knob(c, cx, cy, 21, v, false, false, false);
            c.rect(cx - 22, cy - 22, 44, 44, kInk);                      // darken the dial
            c.ring(cx, cy, 21, kDeep);
            c.textc(cx, k.r.y + 47, k.label, kDeep, 2);
            c.text7c(cx, k.r.y + 59, "NOT USED", kDeep);
            break;
        }
        knob(c, cx, cy, 21, v, hot, autoMoved, focus);
        c.textc(cx, k.r.y + 47, k.label, hot ? kCream : kSilver, 2);
        c.text7c(cx, k.r.y + 59, d.toString(d.toPlain(v)), hot ? kGold : kMist);
        if (autoMoved) autoMark(c, k.r.x + k.r.w - 9, k.r.y + 4);
        break;
    }
    case Kind::Slider: {
        const double v = port_.get(std::size_t(k.idx));
        const auto& d = params()[std::size_t(k.idx)];
        const bool tiny = k.r.h < 12;
        const int labW = tiny ? 62 : 44;
        const Rect g {k.r.x + (tiny ? 0 : 0), k.r.y, k.r.w, k.r.h};
        if (k.label == "MIX" || k.label == "OUT") {
            // value on the bar itself
            slider(c, g, v, hot, autoMoved, focus);
            const std::string txt = k.label + " " + d.toString(d.toPlain(v));
            c.text7(g.x + 6, g.y + (g.h - 7) / 2 + 1, txt, kInk);
            c.text7(g.x + 6, g.y + (g.h - 7) / 2, txt, kCream);
        } else {
            const bool dim = (k.label == "HP CUT" || k.label == "HP PEAK") && int(std::lround(plain(pi(slot_, kHowlMode)))) != 2;
            const bool dim2 = k.label == "MORPH" && int(std::lround(plain(pi(slot_, kPrismMode)))) == 1;
            const bool off = dim || dim2;
            const int ty = k.r.y + (k.r.h - 7) / 2;
            c.text7(k.r.x + 2, ty, fit(k.label, tiny ? 10 : 8), off ? kSteel : hot ? kCream : kSilver);
            const int gx = k.r.x + (tiny ? 64 : 46);
            const Rect gr {gx, k.r.y + (k.r.h - (tiny ? 7 : 9)) / 2, tiny ? 44 : 56, tiny ? 7 : 9};
            slider(c, gr, v, hot, autoMoved, focus);
            const std::string vs = d.toString(d.toPlain(v));
            c.text7(gr.x + gr.w + 4, ty, fit(vs, 7), off ? kSteel : kMist);
            (void)labW;
        }
        if (autoMoved) autoMark(c, k.r.x + k.r.w - 3, k.r.y + 2);
        break;
    }
    case Kind::Segment: {
        const int n = int(k.names.size());
        const int labelW = 34;
        const int cur = int(std::lround(plain(std::size_t(k.idx))));
        c.rect(k.r.x, k.r.y, k.r.w, k.r.h, kInk);
        c.text7(k.r.x + 2, k.r.y + (k.r.h - 7) / 2, k.label, hot ? kCream : kSilver);
        const int w = (k.r.w - labelW) / n;
        for (int o = 0; o < n; ++o) {
            const Rect r {k.r.x + labelW + o * w, k.r.y + 1, w - 1, k.r.h - 2};
            const bool on = o == cur;
            c.rect(r.x, r.y, r.w, r.h, on ? kBlood : kNight);
            c.frame(r.x, r.y, r.w, r.h, on ? kOrange : (focus ? kGold : kSlate), 1);
            c.text7c(r.cx(), r.y + (r.h - 7) / 2, k.names[std::size_t(o)], on ? kCream : kMist);
        }
        if (autoMoved) autoMark(c, k.r.x + k.r.w - 3, k.r.y + 2);
        break;
    }
    case Kind::Toggle: {
        if (k.tag == kSkipIntro) {
            const bool on = port_.ui().bootOff;
            c.rect(k.r.x, k.r.y, 9, 9, kInk); c.frame(k.r.x, k.r.y, 9, 9, hot ? kAmber : kSlate, 1);
            if (on) { c.rect(k.r.x + 2, k.r.y + 2, 5, 5, kOrange); }
            c.text7(k.r.x + 13, k.r.y + 1, "SKIP INTRO", hot ? kCream : kMist);
            break;
        }
        const bool on = port_.get(std::size_t(k.idx)) >= 0.5;
        const bool isBypass = k.label == "BYPASS";
        std::string t = k.label + (isBypass ? (on ? " ON" : "") : (on ? " ON" : " OFF"));
        // the limiter is "good" when on (steel face, lit text); bypass is "alert" when on
        if (isBypass) button(c, k.r, t, hot, on, focus);
        else button(c, k.r, t, hot, on, focus, kDeep, kSky);
        if (autoMoved) autoMark(c, k.r.x + k.r.w - 4, k.r.y + 3);
        break;
    }
    case Kind::Cycle: {
        const auto& d = params()[std::size_t(k.idx)];
        const std::string t = k.label + " " + upper(d.toString(plain(std::size_t(k.idx))));
        button(c, k.r, t, hot, false, focus);
        break;
    }
    case Kind::Button: {
        const bool slotTab = k.tag == kSlotA || k.tag == kSlotB;
        const bool lit = slotTab && ((k.tag == kSlotA) == (slot_ == 0));
        if (slotTab) {
            c.rect(k.r.x, k.r.y, k.r.w, k.r.h, lit ? kBlood : kNight);
            c.frame(k.r.x, k.r.y, k.r.w, k.r.h, lit ? kOrange : hot ? kAmber : kSlate, 1);
            c.text7c(k.r.cx(), k.r.y + 3, k.label, lit ? kCream : kMist);
        } else button(c, k.r, k.label, hot, false, focus);
        break;
    }
    default: break;
    }
}

void FilterScreen::drawCart(Canvas& c, const Ctl& k, bool hot, bool focus) {
    const bool on = filterPos(slot_) == k.opt;
    const Rect& r = k.r;
    c.rect(r.x, r.y, r.w, r.h, on ? kDeep : kNight);
    c.hline(r.x, r.y, r.w, on ? kSteel : kDeep);                      // a lit top edge
    if (hot && !on) c.frame(r.x, r.y, r.w, r.h, kSlate, 1);
    if (on) { c.frame(r.x - 2, r.y - 2, r.w + 4, r.h + 4, kAmber, 2); }
    else if (focus) c.frame(r.x - 1, r.y - 1, r.w + 2, r.h + 2, kGold, 1);
    const int ix = r.cx() - 20, iy = r.y + 4;
    const std::uint8_t a = on ? kAmber : kSteel, b = on ? kCream : kMist;
    switch (k.opt) {
    case kFilterHowl: {       // a horn calling, with sound arcs
        c.rect(ix + 3, iy + 16, 7, 8, a);
        for (int x = 0; x < 14; ++x) { const int hh = 4 + x; c.rect(ix + 10 + x, iy + 20 - hh / 2 - 1, 1, hh + 2, a); }
        c.rect(ix + 10, iy + 15, 14, 1, b);
        c.rect(ix + 1, iy + 18, 3, 4, b);
        for (int k2 = 0; k2 < 3; ++k2) arc(c, ix + 24, iy + 20, 5 + k2 * 5, -0.9, 0.9, k2 == 0 ? b : a);
        for (int k2 = 0; k2 < 3; ++k2) arc(c, ix + 24, iy + 20, 5 + k2 * 5 + 0.0, -0.9, 0.9, k2 == 0 ? b : a);
        break;
    }
    case kFilterCascade:      // a four-step waterfall
        for (int s = 0; s < 4; ++s) {
            c.rect(ix + s * 9, iy + 4 + s * 8, 12, 3, a);
            c.rect(ix + s * 9 + 10, iy + 4 + s * 8, 2, 11, a);
            if (s < 3) { c.rect(ix + s * 9 + 8, iy + 7 + s * 8, 1, 5, on ? kSky : kMist); c.rect(ix + s * 9 + 6, iy + 9 + s * 8, 1, 3, on ? kSky : kMist); }
        }
        c.rect(ix + 28, iy + 30, 8, 2, on ? kSky : kMist);
        break;
    case kFilterPrism: {      // a ray in, a prism, a fan out
        c.line(ix, iy + 22, ix + 12, iy + 22, b);
        c.line(ix + 12, iy + 8, ix + 12, iy + 32, a); c.line(ix + 12, iy + 8, ix + 26, iy + 32, a); c.line(ix + 12, iy + 32, ix + 26, iy + 32, a);
        c.line(ix + 12, iy + 8, ix + 18, iy + 20, a);
        const std::uint8_t fan[4] = {kRed, kOrange, kGold, kSky};
        for (int f = 0; f < 4; ++f) c.line(ix + 22, iy + 24, ix + 40, iy + 14 + f * 7, on ? fan[f] : kMist);
        break;
    }
    case kFilterSquelch:      // a drop with a splash
        c.disc(ix + 20, iy + 24, 9, a);
        for (int y = 0; y < 14; ++y) { const int hw = 1 + (y * 8) / 14; c.rect(ix + 20 - hw, iy + 8 + y, hw * 2 + 1, 1, a); }
        c.rect(ix + 16, iy + 22, 3, 5, b);
        c.disc(ix + 4, iy + 31, 2, b); c.disc(ix + 36, iy + 30, 2, b); c.disc(ix + 9, iy + 36, 1, b); c.disc(ix + 31, iy + 36, 1, b);
        c.rect(ix + 8, iy + 36, 24, 1, a);
        break;
    case kFilterMyScript: {   // a cart with braces
        c.frame(ix + 4, iy + 2, 32, 36, a, 2);
        c.text(ix + 9, iy + 12, "{ }", b, 3);
        c.rect(ix + 12, iy + 31, 16, 2, a);
        break;
    }
    default:                  // empty: a ring with a bar
        c.ring(ix + 20, iy + 20, 14, a); c.ring(ix + 20, iy + 20, 13, a);
        c.line(ix + 10, iy + 30, ix + 30, iy + 10, b);
        break;
    }
    if (k.label.size() > 7) c.text7c(r.cx(), r.y + 50, k.label, on || hot ? kCream : kSilver);
    else c.textc(r.cx(), r.y + 49, k.label, on ? kCream : hot ? kCream : kSilver, 2);
}

void FilterScreen::drawCarts(Canvas& c) {
    ensureLayout();
    slotStrip(c);
    for (std::size_t i = 0; i < ctls_.size(); ++i) {
        const Ctl& k = ctls_[i];
        if (k.kind == Kind::Cart) drawCart(c, k, int(i) == hover_, int(i) == focus_);
        else if (k.kind != Kind::Tab && k.kind != Kind::Link) drawControl(c, i);
    }
    // the banner for the chosen (or hovered) cart
    const int pos = filterPos(slot_);
    int show = pos;
    if (hover_ >= 0 && ctls_[std::size_t(hover_)].kind == Kind::Cart) show = ctls_[std::size_t(hover_)].opt;
    const int bi = show >= 1 && show <= 4 ? show - 1 : show == kFilterMyScript ? 4 : 5;
    const std::string nm = bi < 4 ? kFilterNames[bi] : bi == 4 ? "MY SCRIPT" : "EMPTY";
    c.rect(8, 184, 304, 68, kNight);
    c.frame(8, 184, 304, 68, kSlate, 1);
    c.text(16, 190, nm, kAmber, 3);
    const std::string tagline = bi < 4 ? kTags[bi] : bi == 4 ? "YOUR OWN SCRIPT, PLAYING LIVE" : "NOTHING: THE SOUND PASSES THROUGH";
    c.text(16, 208, fit(tagline, 38), kGold, 2);
    c.text7(16, 223, kBlurb[bi][0], kSilver);
    c.text7(16, 233, kBlurb[bi][1], kSilver);
}

void FilterScreen::drawSound(Canvas& c) {
    ensureLayout();
    slotStrip(c);
    const int fpos = filterPos(slot_);
    drawCurve(c, {8, 43, 304, 71});
    for (std::size_t i = 0; i < ctls_.size(); ++i) {
        const Ctl& k = ctls_[i];
        if (k.kind == Kind::Tab || k.kind == Kind::Link) continue;
        drawControl(c, i);
    }
    if (fpos == kFilterEmpty) {
        c.textc(160, 126, "THIS SLOT IS EMPTY", kSilver, 2);
        c.text7c(160, 140, "THE SOUND PASSES THROUGH", kMist);
    }
    // a line about the filter where its own controls leave room
    if (fpos == kFilterSquelch) { c.text7(8, 207, kBlurb[3][0], kSteel); c.text7(8, 215, kBlurb[3][1], kSteel); }
    else if (fpos == kFilterMyScript && info_.params.size() <= 4) c.text7(8, 214, "THE CODE TAB SHOWS YOUR FILE. SAVE IT TO HEAR IT.", kSteel);
    // the divider between the filter's and the master controls
    c.hline(8, 225, 304, kDeep);
}

void FilterScreen::drawCurve(Canvas& c, const Rect& r) {
    panel(c, r, kInk, kSlate);
    const Rect plot {r.x + 22, r.y + 4, r.w - 36, r.h - 14};
    const double dbTop = 24.0, dbBot = -36.0;
    auto yOf = [&](double db) { return plot.y + int(std::lround((dbTop - std::clamp(db, dbBot, dbTop)) / (dbTop - dbBot) * (plot.h - 1))); };
    // grid: 0 dB, -12, -24, +12 and the decades
    for (double db : {12.0, 0.0, -12.0, -24.0}) c.hline(plot.x, yOf(db), plot.w, db == 0.0 ? kSlate : kDeep);
    const double f0 = 20.0, f1 = 20000.0;
    auto xOf = [&](double f) { return plot.x + int(std::lround(std::log(f / f0) / std::log(f1 / f0) * (plot.w - 1))); };
    const double marks[] = {50, 100, 200, 500, 1000, 2000, 5000, 10000};
    for (double f : marks) { const bool major = f == 100 || f == 1000 || f == 10000; c.vline(xOf(f), plot.y, plot.h, major ? kSlate : kDeep); }
    c.text7(xOf(100) - 8, plot.y + plot.h + 2, "100", kSteel);
    c.text7(xOf(1000) - 5, plot.y + plot.h + 2, "1K", kSteel);
    c.text7(xOf(10000) - 8, plot.y + plot.h + 2, "10K", kSteel);
    c.text7(r.x + 2, yOf(12.0) - 3, "+12", kSteel);
    c.text7(r.x + 8, yOf(0.0) - 3, "0", kSteel);
    c.text7(r.x + 2, yOf(-12.0) - 3, "-12", kSteel);
    c.text7(r.x + 2, yOf(-24.0) - 3, "-24", kSteel);
    // the measured curve (re-measured at most 15 times a second, and only after a change)
    const std::uint64_t sig = mix64(paramSig(slot_), port_.scriptStamp(slot_));
    if (sig != curveSig_[slot_]) {
        if (now_ - curveAt_[slot_] >= 0.066 || curveAt_[slot_] < 0) {
            curveSig_[slot_] = sig; curveAt_[slot_] = now_;
            port_.curve(slot_, curve_[slot_]);
            curvePending_ = false;
        } else curvePending_ = true;
    } else curvePending_ = false;
    const CurveData& cd = curve_[slot_];
    const int fpos = filterPos(slot_);
    if (fpos == kFilterEmpty || !cd.valid) {
        c.hline(plot.x, yOf(0.0), plot.w, kSteel);
    } else {
        int prevY = -1;
        for (int x = 0; x < plot.w; ++x) {
            const double fr = std::log(1.0 * (x + 0.5) / plot.w * std::log(f1 / f0));
            (void)fr;
            const double pos = double(x) / (plot.w - 1) * (CurveData::kPoints - 1);
            const int i0 = std::min(CurveData::kPoints - 2, int(pos));
            const double fr2 = pos - i0;
            const double db = cd.db[i0] * (1 - fr2) + cd.db[i0 + 1] * fr2;
            const int y = yOf(db);
            // a dithered fill from the curve down to the floor
            for (int yy = y; yy < plot.y + plot.h; ++yy) if (((x + yy) & 1) == 0) c.pixel(plot.x + x, yy, kWine);
            c.pixel(plot.x + x, y, kGold);
            c.pixel(plot.x + x, y + 1, kAmber);
            if (prevY >= 0) { const int lo = std::min(prevY, y), hi = std::max(prevY, y); for (int yy = lo; yy <= hi; ++yy) c.pixel(plot.x + x, yy, kGold); }
            prevY = y;
        }
        // the cutoff marker
        const double fc = plain(pi(slot_, kCutoff));
        const int cx = xOf(fc);
        for (int yy = plot.y; yy < plot.y + plot.h; yy += 3) c.pixel(cx, yy, kSky);
        c.rect(cx - 1, plot.y, 3, 2, kSky);
    }
    // the meters: input on the left edge, output on the right
    auto meterBar = [&](int x, double level) {
        c.rect(x, plot.y, 3, plot.h, kNight);
        const int h = int(std::lround(std::min(1.0, level) * plot.h));
        for (int i = 0; i < h; ++i) c.pixel(x + 1, plot.y + plot.h - 1 - i, i > plot.h * 0.85 ? kRed : i > plot.h * 0.6 ? kGold : kOrange);
    };
    meterBar(r.x + r.w - 9, std::sqrt(port_.meter()));
    meterBar(r.x + r.w - 5, std::sqrt(port_.meterIn()));
}

void FilterScreen::chrome(Canvas& c) {
    // title bar
    c.rect(0, 0, 320, 26, kNight);
    c.rect(0, 25, 320, 2, kOrange);
    const double meter = port_.meter();
    const bool quiet = meter < 0.0005;
    flameSprite(c, 6, 5, 1, int(now_ * 14.0), false, quiet);
    c.text(22, 8, "CINDERBOX", kCream, 2);
    // the preset box
    const bool open = presetsOpen_;
    for (const auto& k : ctls_) {
        if (k.tag == kPresetOpen) {
            panel(c, k.r, open ? kDeep : kInk, (hover_ >= 0 && ctls_[std::size_t(hover_)].tag == kPresetOpen) || open ? kAmber : kSlate);
            std::string name = fit(upper(shownName()), 17);
            const bool mod = presetModified();
            c.text7(k.r.x + 5, k.r.y + 5, name, kCream);
            if (mod) c.text7(k.r.x + 5 + Canvas::textWidth7(name) + 3, k.r.y + 5, "*", kGold);
        } else if (k.tag == kPresetPrev || k.tag == kPresetNext) {
            const bool hot = hover_ >= 0 && &ctls_[std::size_t(hover_)] == &k;
            panel(c, k.r, kInk, hot ? kAmber : kSlate);
            c.text7c(k.r.cx(), k.r.y + 5, k.label, hot ? kCream : kSilver);
        } else if (k.tag == kSafety) {
            if (port_.safetyTripped()) {
                const bool blink = std::fmod(now_, 0.8) < 0.5;
                c.rect(k.r.x, k.r.y, k.r.w, k.r.h, blink ? kBlood : kWine);
                c.frame(k.r.x, k.r.y, k.r.w, k.r.h, kRed, 1);
                c.text(k.r.x + 6, k.r.y + 2, "SAFETY", kCream, 2);
                c.text7c(k.r.cx(), k.r.y + 12, "CLICK", kCream);
            } else {
                // the output meter and the limiter's gain reduction, small
                c.text7(k.r.x + 1, k.r.y, "OUT", kSteel);
                c.rect(k.r.x + 20, k.r.y + 1, 36, 5, kInk);
                const int w = int(std::lround(std::min(1.0, std::sqrt(meter)) * 34));
                if (w > 0) c.rect(k.r.x + 21, k.r.y + 2, w, 3, w > 30 ? kRed : kOrange);
                c.text7(k.r.x + 1, k.r.y + 9, "LIM", kSteel);
                c.rect(k.r.x + 20, k.r.y + 10, 36, 5, kInk);
                const int g = int(std::lround(std::min(1.0, port_.reductionDb() / 12.0) * 34));
                if (g > 0) c.rect(k.r.x + 21, k.r.y + 11, g, 3, kSky);
            }
        }
    }
    // the bottom: help line and tabs
    c.rect(0, 256, 320, 14, kNight);
    c.hline(0, 256, 320, kSlate);
    std::string h = !toast_.empty() ? toast_ : (!help_.empty() ? help_ : std::string());
    if (h.empty()) {
        const int pos = filterPos(slot_);
        h = page_ == kCarts ? "CLICK A CART. DOUBLE CLICK: ITS KNOBS" : page_ == kSound ? "DRAG A KNOB. DOUBLE CLICK RESETS IT" :
            "SCROLL TO READ. EDIT A COPY TO CHANGE";
        if (pos == kFilterEmpty && page_ == kSound) h = "PICK A FILTER ON THE CARTS PAGE";
    }
    c.text(6, 259, fit(upper(h), 39), !toast_.empty() ? kCream : kGold, 2);
    c.rect(0, 270, 320, 18, kInk);
    for (const auto& k : ctls_) {
        if (k.kind != Kind::Tab) continue;
        const bool on = (k.tag == kTabCarts && page_ == kCarts) || (k.tag == kTabSound && page_ == kSound) || (k.tag == kTabCode && page_ == kCode);
        const bool hot = hover_ >= 0 && &ctls_[std::size_t(hover_)] == &k;
        c.rect(k.r.x, k.r.y, k.r.w, k.r.h, on ? kDeep : kInk);
        c.frame(k.r.x, k.r.y, k.r.w, k.r.h, on ? kAmber : hot ? kSteel : kSlate, 1);
        c.text7c(k.r.cx(), k.r.y + 4, k.label, on ? kCream : hot ? kSilver : kMist);
    }
    c.text7(312 - Canvas::textWidth7("v0.1"), 276, "v0.1", kSteel);
}

void FilterScreen::presetLayout(std::vector<std::pair<Rect, const Preset*>>& rows, std::vector<std::pair<Rect, std::string>>& heads) {
    rows.clear(); heads.clear();
    const auto& fac = factoryPresets();
    auto column = [&](int x, int y, int group) {
        heads.push_back({{x, y, 140, 11}, presetGroupName(group)});
        int yy = y + 12;
        for (const auto& p : fac) if (p.group == group) { rows.push_back({{x, yy, 140, 10}, &p}); yy += 10; }
        return yy;
    };
    int y1 = column(14, 48, 1);
    column(14, y1 + 2, 2);
    int y2 = column(164, 48, 3);
    column(164, y2 + 2, 4);
    // stacks and the player's own presets in the bottom row
    column(14, 200, 5);
    heads.push_back({{164, 200, 70, 11}, "MINE"});
    const int perPage = 3;
    const int pages = std::max(1, (int(user_.size()) + perPage - 1) / perPage);
    userPage_ = std::clamp(userPage_, 0, pages - 1);
    for (int i = 0; i < perPage; ++i) {
        const int ui2 = userPage_ * perPage + i;
        if (ui2 < int(user_.size())) rows.push_back({{164, 212 + i * 10, 140, 10}, &user_[std::size_t(ui2)]});
    }
}

void FilterScreen::drawPresets(Canvas& c) {
    c.rect(0, 27, 320, 229, kInk);
    panel(c, {8, 30, 304, 224}, kNight, kAmber);
    c.text(16, 34, "PRESETS", kCream, 2);
    button(c, {250, 32, 56, 12}, "SAVE AS", false, false);
    std::vector<std::pair<Rect, const Preset*>> rows; std::vector<std::pair<Rect, std::string>> heads;
    presetLayout(rows, heads);
    for (auto& [r, h] : heads) {
        c.text7(r.x, r.y + 2, h, kAmber);
        c.hline(r.x + Canvas::textWidth7(h) + 4, r.y + 5, r.w - Canvas::textWidth7(h) - 4, kSlate);
    }
    const std::string cur = port_.presetName();
    for (auto& [r, p] : rows) {
        const bool now = p->name == cur;
        c.rect(r.x - 2, r.y, r.w, r.h, now ? kBlood : kNight);
        c.text7(r.x + 2, r.y + 2, fit(upper(p->name), 22), now ? kCream : kSilver);
        if (now && presetModified()) c.text7(r.x + 2 + Canvas::textWidth7(fit(upper(p->name), 22)) + 4, r.y + 2, "*", kGold);
    }
    if (user_.empty()) c.text7(164, 214, "NONE YET", kSteel);
    if (user_.size() > 3) {
        button(c, {208, 200, 12, 10}, "<", false, false);
        button(c, {222, 200, 12, 10}, ">", false, false);
    }
    c.text7(14, 244, "PAGE UP AND DOWN STEP THROUGH THEM", kSteel);
}

std::unique_ptr<shell::Screen> makeFilterScreen(ParamPort& port) { return std::make_unique<FilterScreen>(port); }

} // namespace fp
