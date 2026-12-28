// The SDL-free pad mapping of the native frontend (plan_CONSOLE_STICKS 4, 5). Pure functions over snapshots, so a
// fake controller tests them without SDL. pocket_sdl.cpp fills the snapshots from SDL and calls these.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

namespace ember::pocket {

// Button bits as the cart sees them (2.2). 0..7 are the original eight, in pocket_host.hpp's constants.
constexpr int kPadLeft = 1 << 0, kPadRight = 1 << 1, kPadUp = 1 << 2, kPadDown = 1 << 3;
constexpr int kPadA = 1 << 4, kPadB = 1 << 5, kPadStart = 1 << 6, kPadSelect = 1 << 7;
constexpr int kPadX = 1 << 8, kPadY = 1 << 9, kPadL1 = 1 << 10, kPadR1 = 1 << 11, kPadL2 = 1 << 12, kPadR2 = 1 << 13;
// 14..17: the physical D-pad by itself (buttons 0..3 also fire from the left stick and the keyboard, so a cart cannot tell them apart);
// 18 and 19: the stick clicks, where a pad has them (plan_BLOCK_GAME_FULL 3).
constexpr int kPadDpadUp = 1 << 14, kPadDpadDown = 1 << 15, kPadDpadLeft = 1 << 16, kPadDpadRight = 1 << 17, kPadL3 = 1 << 18, kPadR3 = 1 << 19;
// What pad_caps() tells a cart: the bits of what the player has in hand.
constexpr int kCapLeftStick = 1 << 0, kCapRightStick = 1 << 1, kCapXY = 1 << 2, kCapShoulders = 1 << 3, kCapTriggers = 1 << 4,
              kCapDpad = 1 << 5, kCapClicks = 1 << 6, kCapKeyboard = 1 << 7, kCapMouse = 1 << 8, kCapTouch = 1 << 9;

constexpr int kStickDeadzone = 4096;        // provisional until the ANS13 measurement (plan section 11)
constexpr int kFoldThreshold = 12000;       // the left stick sets a D-pad bit past this raw value (4.2: 37 % of the travel) ...
constexpr int kFoldRelease = 8800;          // ... and holds it down to this one (27 %), so the noise of a stick at the edge is one press, not several
constexpr int kTriggerThreshold = 16384;    // an analog trigger counts as down above this (4.3)
constexpr int kLookChordWindow = 6;         // L1 and R1 within this many ticks form the look chord (5.4)

// 4.1: the pinned integer formula. raw is -32768..32767, dz 0..32766. Returns -127..127, 127 exactly at full travel.
inline int axis_value(int raw, int dz) {
    int a = raw < 0 ? -raw : raw;
    if (a > 32767) a = 32767;
    if (a <= dz) return 0;
    const int v = ((a - dz) * 127 + (32767 - dz) / 2) / (32767 - dz);
    return raw < 0 ? -v : v;
}

// EMBER_POCKET_STICK_DEADZONE: raw units 0..32766. Anything else keeps `def` and sets *bad.
inline int parse_deadzone(const char* s, int def, bool* bad) {
    if (bad) *bad = false;
    if (!s || !*s) return def;
    char* end = nullptr;
    const long v = std::strtol(s, &end, 10);
    if (end == s || end != s + std::strlen(s) || v < 0 || v > 32766) {
        if (bad) *bad = true;
        return def;
    }
    return int(v);
}

struct PadFrame {
    int bits = 0;                 // bits 0..19
    int fold = 0;                 // the part of bits 0..3 that the left stick made: the next tick's `held`
    int axes[4] = {0, 0, 0, 0};   // lx, ly, rx, ry, -127..127
};

// SDL_GameController indices, mirrored so this header needs no SDL (pocket_sdl.cpp static_asserts they match).
enum : int {
    kGcA = 0, kGcB = 1, kGcX = 2, kGcY = 3, kGcBack = 4, kGcGuide = 5, kGcStart = 6, kGcLeftShoulder = 9,
    kGcLeftStick = 7, kGcRightStick = 8, kGcRightShoulder = 10, kGcDpadUp = 11, kGcDpadDown = 12, kGcDpadLeft = 13, kGcDpadRight = 14, kGcButtons = 21
};
enum : int { kGcLeftX = 0, kGcLeftY = 1, kGcRightX = 2, kGcRightY = 3, kGcTriggerLeft = 4, kGcTriggerRight = 5, kGcAxes = 6 };

struct ControllerSnap {
    bool button[kGcButtons] = {};
    int16_t axis[kGcAxes] = {};
};

struct RawSnap {
    std::string name;
    bool button[32] = {};
    int16_t axis[8] = {};
    uint8_t hat0 = 0;   // SDL_HAT_* bits: UP 1, RIGHT 2, DOWN 4, LEFT 8
    int naxes = 0, nbuttons = 0;
};

// 4.2: a stick as the four directions. `held` is what this function gave on the tick before (0 at first). Two things decide a direction:
//   its travel: past `on` it is pressed, and once pressed it stays down to `off`;
//   its share: the weaker axis counts only past three fifths of the stronger one (31 degrees off the straight push), and once it counts it
//   stays down to two fifths (22 degrees). So a push a little askew is one direction; a push within 14 degrees of the diagonal is the diagonal,
//   and a thumb that goes round the stick finds each diagonal 37 degrees wide.
// The page has the same formula (web/console/app.js foldDirs); both read console/tests/stick_vectors.json. The analog values are not touched.
inline int fold_dirs(int x, int y, int held, int on, int off) {
    const int ax = x < 0 ? -x : x, ay = y < 0 ? -y : y;
    auto pressed = [&](int a, int other, bool was) {
        if (a <= (was ? off : on)) return false;
        return a >= other || a * 5 > other * (was ? 2 : 3);
    };
    int bits = 0;
    const int bx = x < 0 ? kPadLeft : kPadRight, by = y < 0 ? kPadUp : kPadDown;
    if (pressed(ax, ay, (held & bx) != 0)) bits |= bx;
    if (pressed(ay, ax, (held & by) != 0)) bits |= by;
    return bits;
}
inline int fold_left_stick(int rawx, int rawy, int held) { return fold_dirs(rawx, rawy, held, kFoldThreshold, kFoldRelease); }

// `held`: the stick's directions of the tick before; the caller keeps them (PadFrame::fold) and gives them back.
inline PadFrame map_controller(const ControllerSnap& c, int dz, int held = 0) {
    PadFrame f;
    auto b = [&](int i) { return c.button[i]; };
    if (b(kGcDpadLeft)) f.bits |= kPadLeft | kPadDpadLeft;
    if (b(kGcDpadRight)) f.bits |= kPadRight | kPadDpadRight;
    if (b(kGcDpadUp)) f.bits |= kPadUp | kPadDpadUp;
    if (b(kGcDpadDown)) f.bits |= kPadDown | kPadDpadDown;
    if (b(kGcLeftStick)) f.bits |= kPadL3;
    if (b(kGcRightStick)) f.bits |= kPadR3;
    if (b(kGcA)) f.bits |= kPadA;
    if (b(kGcB)) f.bits |= kPadB;
    if (b(kGcStart)) f.bits |= kPadStart;
    if (b(kGcBack)) f.bits |= kPadSelect;
    if (b(kGcX)) f.bits |= kPadX;
    if (b(kGcY)) f.bits |= kPadY;
    if (b(kGcLeftShoulder)) f.bits |= kPadL1;
    if (b(kGcRightShoulder)) f.bits |= kPadR1;
    if (c.axis[kGcTriggerLeft] > kTriggerThreshold) f.bits |= kPadL2;
    if (c.axis[kGcTriggerRight] > kTriggerThreshold) f.bits |= kPadR2;
    f.fold = fold_left_stick(c.axis[kGcLeftX], c.axis[kGcLeftY], held);
    f.bits |= f.fold;
    for (int i = 0; i < 4; ++i) f.axes[i] = axis_value(c.axis[i], dz);
    return f;
}

// 5.3: the raw-joystick fallback. The ans13 row is the firmware's own gamecontrollerdb line for "play_joystick".
inline bool raw_is_ans13(const RawSnap& r) { return r.name == "play_joystick"; }
inline bool name_is_ans13(const char* n) { return n && std::string(n) == "play_joystick"; }

// The ANS13's stick clicks. The firmware's gamecontrollerdb line for "play_joystick" has NO leftstick or rightstick entry (it maps a, b,
// back, the d-pad, the shoulders, the triggers, start, x, y and the four axes only), so SDL's GameController API never shows a click:
// the host reads them from the raw joystick buttons instead. Confirmed from the kernel on the device: raw b11 is the left stick
// (BTN_THUMBL) and b12 the right (BTN_THUMBR); b10 is BTN_MODE and is not a click. EMBER_POCKET_CLICKS=l,r still moves them.
inline int g_ans13_l3 = 11, g_ans13_r3 = 12;

inline PadFrame map_raw(const RawSnap& r, int dz, int held = 0) {
    PadFrame f;
    auto b = [&](int i) { return i >= 0 && i < 32 && r.button[i]; };
    if (raw_is_ans13(r)) {
        if (b(0)) f.bits |= kPadA;
        if (b(1)) f.bits |= kPadB;
        if (b(3)) f.bits |= kPadX;
        if (b(2)) f.bits |= kPadY;
        if (b(4)) f.bits |= kPadL1;
        if (b(5)) f.bits |= kPadR1;
        if (b(6)) f.bits |= kPadL2;
        if (b(7)) f.bits |= kPadR2;
        if (b(8)) f.bits |= kPadSelect;
        if (b(9)) f.bits |= kPadStart;
        if (b(14)) f.bits |= kPadUp | kPadDpadUp;
        if (b(15)) f.bits |= kPadDown | kPadDpadDown;
        if (b(16)) f.bits |= kPadLeft | kPadDpadLeft;
        if (b(17)) f.bits |= kPadRight | kPadDpadRight;
        if (b(g_ans13_l3)) f.bits |= kPadL3;
        if (b(g_ans13_r3)) f.bits |= kPadR3;
        const int lx = r.axis[0], ly = r.axis[3], rx = r.axis[2], ry = r.axis[1];
        f.fold = fold_left_stick(lx, ly, held);
        f.bits |= f.fold;
        f.axes[0] = axis_value(lx, dz);
        f.axes[1] = axis_value(ly, dz);
        f.axes[2] = axis_value(rx, dz);
        f.axes[3] = axis_value(ry, dz);
    } else {
        if (r.hat0 & 8) f.bits |= kPadLeft | kPadDpadLeft;
        if (r.hat0 & 2) f.bits |= kPadRight | kPadDpadRight;
        if (r.hat0 & 1) f.bits |= kPadUp | kPadDpadUp;
        if (r.hat0 & 4) f.bits |= kPadDown | kPadDpadDown;
        if (b(0)) f.bits |= kPadA;
        if (b(1)) f.bits |= kPadB;
        if (b(7)) f.bits |= kPadStart;
        if (b(6)) f.bits |= kPadSelect;
        f.fold = fold_left_stick(r.axis[0], r.axis[1], held);
        f.bits |= f.fold;
        f.axes[0] = axis_value(r.axis[0], dz);
        f.axes[1] = axis_value(r.axis[1], dz);
    }
    return f;
}

// What pad_caps() reports for the attached pad (0 for none): the same facts the cart help needs on its first frame. The ANS13's
// stick clicks are not known yet (EMBER_POCKET_PAD_LOG), so its raw path reports none.
inline int caps_controller() {
    return kCapLeftStick | kCapRightStick | kCapXY | kCapShoulders | kCapTriggers | kCapDpad | kCapClicks;
}
inline int caps_raw(const RawSnap& r) {
    if (raw_is_ans13(r)) return kCapLeftStick | kCapRightStick | kCapXY | kCapShoulders | kCapTriggers | kCapDpad | kCapClicks;
    int c = kCapLeftStick | (r.hat0 != 0 ? kCapDpad : 0);
    if (r.naxes >= 4) c |= kCapRightStick;
    if (r.nbuttons >= 4) c |= kCapXY;
    return c;
}

// 5.4: the L1 + R1 screen-look chord. Input: the pad's own bits (never the keyboard) and all bits. Output: the cart's bits.
class LookChord {
public:
    int filter(int pad_bits, int all_bits, bool* cycle) {
        constexpr int kSh = kPadL1 | kPadR1;
        const bool l = (pad_bits & kPadL1) != 0, r = (pad_bits & kPadR1) != 0;
        if (cycle) *cycle = false;
        if (!l && !r) { since_ = -1; latched_ = false; return all_bits; }
        if (latched_) return all_bits & ~kSh;
        if (l != r) { since_ = since_ < 0 ? 0 : since_ + 1; return all_bits; }
        const int age = since_ < 0 ? 0 : since_ + 1;   // ticks the first shoulder has been down, 0 on the same tick
        since_ = age;
        if (age <= kLookChordWindow) {
            latched_ = true;
            if (cycle) *cycle = true;
            return all_bits & ~kSh;
        }
        return all_bits;
    }
private:
    int since_ = -1;
    bool latched_ = false;
};

}  // namespace ember::pocket
