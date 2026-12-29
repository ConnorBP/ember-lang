// pocket_pad_test: the SDL-free pad mapping of the native frontend (plan_CONSOLE_STICKS 9.4), driven by a fake controller.
//   pocket_pad_test --repo <REPO>
#include "json_lite.hpp"
#include "../native/pad_map.hpp"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

using namespace ember::pocket;

static int g_fail = 0, g_pass = 0;
static void check(bool ok, const std::string& what) {
    if (ok) { ++g_pass; return; }
    ++g_fail;
    std::printf("FAIL %s\n", what.c_str());
}

static void vectors(const std::string& repo) {
    std::ifstream f(repo + "/console/tests/stick_vectors.json", std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    jl::Value root;
    const std::string text = ss.str();
    jl::Parser p(text);
    check(f.good() || f.eof(), "stick_vectors.json opens");
    if (!p.parse(root)) { check(false, "stick_vectors.json parses"); return; }
    const jl::Value& rows = root.at("rows");
    check(rows.size() >= 40, "stick_vectors.json has the rows");
    for (size_t i = 0; i < rows.size(); ++i) {
        const jl::Value& r = rows.at(i);
        const int got = axis_value(r.at("r").i(), r.at("dz").i());
        check(got == r.at("v").i(), "axis_value(" + std::to_string(r.at("r").i()) + ", " + std::to_string(r.at("dz").i()) +
                                    ") = " + std::to_string(got) + ", want " + std::to_string(r.at("v").i()));
    }
}

// the left stick as the four directions: the shared rows, then whole pushes tick by tick through the pad map (the tick before is remembered)
static void fold(const std::string& repo) {
    std::ifstream f(repo + "/console/tests/stick_vectors.json", std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    jl::Value root;
    const std::string text = ss.str();
    jl::Parser p(text);
    if (!p.parse(root)) { check(false, "stick_vectors.json parses"); return; }
    const jl::Value& rows = root.at("fold");
    check(rows.size() >= 40, "stick_vectors.json has the fold rows");
    for (size_t i = 0; i < rows.size(); ++i) {
        const jl::Value& r = rows.at(i);
        const int x = r.at("x").i(), y = r.at("y").i(), was = r.at("was").i(), got = fold_left_stick(x, y, was);
        check(got == r.at("bits").i(), "fold(" + std::to_string(x) + ", " + std::to_string(y) + ", was " + std::to_string(was) + ") = " +
                                       std::to_string(got) + ", want " + std::to_string(r.at("bits").i()));
    }
    const jl::Value& paths = root.at("fold_paths");
    check(paths.size() >= 5, "stick_vectors.json has the fold paths");
    for (size_t i = 0; i < paths.size(); ++i) {
        const jl::Value& pa = paths.at(i);
        const jl::Value& xy = pa.at("xy");
        int held = 0, held_raw = 0, bad = 0, presses[4] = {0, 0, 0, 0};
        for (size_t k = 0; k < xy.size(); ++k) {
            ControllerSnap c;
            c.axis[kGcLeftX] = int16_t(xy.at(k).at(size_t(0)).i());
            c.axis[kGcLeftY] = int16_t(xy.at(k).at(size_t(1)).i());
            const PadFrame a = map_controller(c, kStickDeadzone, held);
            RawSnap r;
            r.name = "play_joystick"; r.naxes = 8; r.nbuttons = 20;
            r.axis[0] = c.axis[kGcLeftX]; r.axis[3] = c.axis[kGcLeftY];
            const PadFrame b = map_raw(r, kStickDeadzone, held_raw);
            const int want = pa.at("bits").at(k).i();
            if ((a.bits & 15) != want || a.fold != want || (b.bits & 15) != want || b.fold != want) ++bad;
            for (int d = 0; d < 4; ++d) presses[d] += ((a.bits & ~held) >> d) & 1;
            held = a.fold;
            held_raw = b.fold;
        }
        const std::string name = "\"" + pa.at("name").s + "\"";
        check(bad == 0, "the stick " + name + ": " + std::to_string(bad) + " ticks differ from the vectors");
        for (int d = 0; d < 4; ++d) check(presses[d] == pa.at("presses").at(size_t(d)).i(), "the stick " + name + ": presses of direction " + std::to_string(d));
    }
}

static ControllerSnap cs() { return ControllerSnap{}; }

static void controller() {
    const int dz = kStickDeadzone;
    {
        ControllerSnap c = cs();
        c.button[kGcX] = c.button[kGcY] = c.button[kGcLeftShoulder] = c.button[kGcRightShoulder] = true;
        const PadFrame f = map_controller(c, dz);
        check((f.bits & 0x3F00) == (kPadX | kPadY | kPadL1 | kPadR1), "controller: X, Y, L1, R1 give bits 8..11");
        check((f.bits & 0xFF) == 0, "controller: those buttons set no low bit");
    }
    {
        ControllerSnap c = cs();
        c.axis[kGcTriggerLeft] = 20000;
        c.axis[kGcTriggerRight] = 10000;
        PadFrame f = map_controller(c, dz);
        check((f.bits & kPadL2) != 0 && (f.bits & kPadR2) == 0, "controller: TRIGGERLEFT 20000 sets L2, TRIGGERRIGHT 10000 does not");
        c.axis[kGcTriggerRight] = 16384;
        check((map_controller(c, dz).bits & kPadR2) == 0, "controller: a trigger at exactly 16384 is not down");
        c.axis[kGcTriggerLeft] = 10000;
        check((map_controller(c, dz).bits & kPadL2) == 0, "controller: TRIGGERLEFT 10000 does not set L2");
        c.axis[kGcTriggerLeft] = 20000;
        c.axis[kGcTriggerRight] = 16385;
        check((map_controller(c, dz).bits & kPadR2) != 0, "controller: a trigger at 16385 is down");
        c.axis[kGcTriggerLeft] = 32767;
        check(map_controller(c, dz).axes[0] == 0 && map_controller(c, dz).axes[3] == 0, "controller: triggers leave the sticks alone");
    }
    {
        ControllerSnap c = cs();
        c.button[kGcA] = c.button[kGcB] = c.button[kGcStart] = c.button[kGcBack] = true;
        c.button[kGcDpadUp] = c.button[kGcDpadDown] = c.button[kGcDpadLeft] = c.button[kGcDpadRight] = true;
        check(map_controller(c, dz).bits == (0xFF | kPadDpadUp | kPadDpadDown | kPadDpadLeft | kPadDpadRight), "controller: A, B, START, BACK and the D-pad are bits 0..7 as before, and the physical D-pad is also 14..17");
    }
    {
        ControllerSnap c = cs();
        c.axis[kGcLeftX] = -20000;
        PadFrame f = map_controller(c, dz);
        check((f.bits & kPadLeft) != 0 && f.axes[0] < 0, "controller: LEFTX -20000 gives LEFT and lx < 0");
        c = cs();
        c.axis[kGcLeftX] = -12000;
        f = map_controller(c, dz);
        check((f.bits & kPadLeft) == 0 && f.axes[0] < 0, "controller: LEFTX -12000 is not past the fold threshold");
        c = cs();
        c.axis[kGcRightY] = 32767;
        c.axis[kGcRightX] = -32768;
        f = map_controller(c, dz);
        check(f.axes[3] == 127 && f.axes[2] == -127 && (f.bits & 0xF) == 0, "controller: RIGHTY 32767 gives ry 127 and no D-pad bit");
        c = cs();
        c.axis[kGcLeftX] = 3000;
        c.axis[kGcLeftY] = -4096;
        f = map_controller(c, dz);
        check(f.axes[0] == 0 && f.axes[1] == 0 && f.bits == 0, "controller: drift inside the deadzone reads 0");
    }
}

static RawSnap raw(const char* name) {
    RawSnap r;
    r.name = name;
    r.naxes = 8;
    r.nbuttons = 20;
    return r;
}

static void rawpad() {
    const int dz = kStickDeadzone;
    {
        RawSnap r = raw("play_joystick");
        r.axis[3] = -32768;   // left stick Y up (a3)
        r.axis[1] = 32767;    // right stick Y (a1)
        PadFrame f = map_raw(r, dz);
        check(f.axes[1] == -127 && (f.bits & kPadUp) != 0, "raw play_joystick: a3 -32768 gives ly -127 and UP");
        check(f.axes[3] == 127, "raw play_joystick: a1 32767 gives ry 127");
        check(f.axes[2] == 0 && f.axes[0] == 0, "raw play_joystick: a0 and a2 untouched");
        r = raw("play_joystick");
        r.axis[0] = 32767;
        r.axis[2] = -32768;
        f = map_raw(r, dz);
        check(f.axes[0] == 127 && (f.bits & kPadRight) != 0 && f.axes[2] == -127 && (f.bits & 0xF) == kPadRight,
              "raw play_joystick: a0 is lx (and RIGHT), a2 is rx (no D-pad bit)");
        r = raw("play_joystick");
        r.button[14] = r.button[15] = r.button[16] = r.button[17] = true;
        check((map_raw(r, dz).bits & 0xFF) == 0xF, "raw play_joystick: b14..b17 give UP, DOWN, LEFT, RIGHT");
        r = raw("play_joystick");
        r.button[8] = r.button[9] = true;
        check(map_raw(r, dz).bits == (kPadSelect | kPadStart), "raw play_joystick: b8/b9 give SELECT/START");
        r = raw("play_joystick");
        r.button[6] = r.button[7] = true;
        check(map_raw(r, dz).bits == (kPadL2 | kPadR2), "raw play_joystick: b6/b7 give L2/R2, not SELECT/START");
        r = raw("play_joystick");
        r.button[0] = r.button[1] = r.button[3] = r.button[2] = r.button[4] = r.button[5] = true;
        check(map_raw(r, dz).bits == (kPadA | kPadB | kPadX | kPadY | kPadL1 | kPadR1), "raw play_joystick: b0 A, b1 B, b3 X, b2 Y, b4 L1, b5 R1");
    }
    {   // an unknown name keeps today's generic map exactly
        RawSnap r = raw("Some Pad");
        r.hat0 = 1 | 8;   // UP + LEFT
        r.button[0] = r.button[1] = r.button[7] = r.button[6] = true;
        r.button[14] = r.button[3] = r.button[4] = true;
        PadFrame f = map_raw(r, dz);
        check(f.bits == (kPadUp | kPadLeft | kPadDpadUp | kPadDpadLeft | kPadA | kPadB | kPadStart | kPadSelect), "raw unknown: hat, b0 A, b1 B, b7 START, b6 SELECT only");
        r = raw("Some Pad");
        r.axis[0] = 20000;
        r.axis[1] = -20000;
        r.axis[2] = 32767;
        r.axis[3] = 32767;
        f = map_raw(r, dz);
        check((f.bits & 0xF) == (kPadRight | kPadUp) && f.axes[0] > 0 && f.axes[1] < 0, "raw unknown: a0/a1 are the left stick and fold");
        check(f.axes[2] == 0 && f.axes[3] == 0, "raw unknown: no right stick");
    }
}

// Feeds the chord a tick sequence; returns the cart bits and whether it cycled.
struct Tick { int pad, all; };
static int run_chord(LookChord& lc, int pad, int all, bool* cycle) { return lc.filter(pad, all, cycle); }

static void chord() {
    const int sh = kPadL1 | kPadR1;
    {   // same tick
        LookChord lc;
        bool cyc = false;
        int out = run_chord(lc, sh, sh, &cyc);
        check(cyc && (out & sh) == 0, "chord, same tick: cycles once and clears both");
        int cycles = cyc ? 1 : 0;
        for (int t = 0; t < 10; ++t) { out = run_chord(lc, sh, sh, &cyc); cycles += cyc; check((out & sh) == 0, "chord, same tick: both stay masked while held"); }
        out = run_chord(lc, kPadL1, kPadL1, &cyc);
        check((out & sh) == 0 && !cyc, "chord: still masked with only L1 held");
        out = run_chord(lc, 0, 0, &cyc);
        check(out == 0 && cycles == 1, "chord: released, one cycle in all");
        out = run_chord(lc, kPadL1, kPadL1, &cyc);
        check((out & kPadL1) != 0 && !cyc, "chord: after release a fresh L1 reaches the cart");
    }
    for (int k = 1; k <= 8; ++k) {   // L1, then R1 after k ticks
        LookChord lc;
        bool cyc = false;
        int delivered = 0, cycles = 0, masked_after = 0;
        for (int t = 0; t < k; ++t) {
            const int out = run_chord(lc, kPadL1, kPadL1, &cyc);
            delivered += (out & kPadL1) != 0;
            cycles += cyc;
        }
        const int out = run_chord(lc, sh, sh, &cyc);
        cycles += cyc;
        masked_after = (out & sh) == 0;
        const bool should = k <= kLookChordWindow;
        check(delivered == k, "chord k=" + std::to_string(k) + ": L1 delivered for k ticks");
        check(cycles == (should ? 1 : 0), "chord k=" + std::to_string(k) + (should ? ": cycles" : ": does not cycle") + " (boundary " + std::to_string(kLookChordWindow) + ")");
        check(masked_after == (should ? 1 : 0), "chord k=" + std::to_string(k) + ": masked after exactly when it fired");
    }
    {   // L1 held 20 ticks, then R1: no cycle, both delivered, and a release plus repress of R1 still does nothing
        LookChord lc;
        bool cyc = false;
        int cycles = 0;
        for (int t = 0; t < 20; ++t) { run_chord(lc, kPadL1, kPadL1, &cyc); cycles += cyc; }
        int out = run_chord(lc, sh, sh, &cyc);
        cycles += cyc;
        check(cycles == 0 && (out & sh) == sh, "chord: L1 held 20 ticks then R1 is a combo, no cycle");
        run_chord(lc, kPadL1, kPadL1, &cyc);
        out = run_chord(lc, sh, sh, &cyc);
        check(!cyc && (out & sh) == sh, "chord: a repress of R1 under a long L1 does not cycle");
    }
    {   // after a chord, release R1 only and press again: no second cycle, still masked
        LookChord lc;
        bool cyc = false;
        run_chord(lc, sh, sh, &cyc);
        run_chord(lc, kPadL1, kPadL1, &cyc);
        const int out = run_chord(lc, sh, sh, &cyc);
        check(!cyc && (out & sh) == 0, "chord: release R1 only, press it again: no second cycle and still masked");
    }
    {   // the first shoulder shows btnp on its first tick only (as bits)
        LookChord lc;
        bool cyc = false;
        const int out = run_chord(lc, kPadL1, kPadL1, &cyc);
        check((out & kPadL1) != 0, "chord: a single shoulder reaches the cart at once");
    }
    {   // keyboard L1 and pad R1: no cycle
        LookChord lc;
        bool cyc = false;
        const int out = run_chord(lc, kPadR1, kPadL1 | kPadR1, &cyc);
        check(!cyc && (out & sh) == sh, "chord: keyboard L1 with pad R1 does not cycle");
    }
    {   // the chord never touches other bits
        LookChord lc;
        bool cyc = false;
        const int out = run_chord(lc, sh, sh | kPadA | kPadX, &cyc);
        check(out == (kPadA | kPadX), "chord: other bits pass through");
    }
}

static void deadzone_env() {
    bool bad = false;
    check(parse_deadzone(nullptr, 4096, &bad) == 4096 && !bad, "deadzone env: unset keeps the default");
    check(parse_deadzone("0", 4096, &bad) == 0 && !bad, "deadzone env: 0 is allowed");
    check(parse_deadzone("2048", 4096, &bad) == 2048 && !bad, "deadzone env: 2048");
    check(parse_deadzone("32766", 4096, &bad) == 32766 && !bad, "deadzone env: 32766 is the top");
    check(parse_deadzone("32767", 4096, &bad) == 4096 && bad, "deadzone env: 32767 is ignored with a warning");
    check(parse_deadzone("-1", 4096, &bad) == 4096 && bad, "deadzone env: negative is ignored");
    check(parse_deadzone("12x", 4096, &bad) == 4096 && bad, "deadzone env: trailing text is ignored");
}

static void ans13_clicks() {
    // the firmware's gamecontrollerdb line for play_joystick has no leftstick or rightstick: the host reads the clicks from the raw
    // buttons (b11 and b12, confirmed from the kernel on the device; b10 is BTN_MODE; EMBER_POCKET_CLICKS=l,r changes them)
    RawSnap r = raw("play_joystick");
    r.button[11] = true;
    check(map_raw(r, 4096).bits == kPadL3, "ans13 raw: b11 is the left stick click (bit 18) and nothing else");
    r = raw("play_joystick");
    r.button[12] = true;
    check(map_raw(r, 4096).bits == kPadR3, "ans13 raw: b12 is the right stick click (bit 19) and nothing else");
    r = raw("play_joystick");
    r.button[10] = true;
    check(map_raw(r, 4096).bits == 0, "ans13 raw: b10 (BTN_MODE) is not a click");
    g_ans13_l3 = 13; g_ans13_r3 = 14;
    r = raw("play_joystick");
    r.button[13] = true; r.button[11] = true;
    check(map_raw(r, 4096).bits == kPadL3, "ans13 raw: the click numbers can be moved (13 is now the left click, 11 nothing)");
    g_ans13_l3 = 11; g_ans13_r3 = 12;
    r = raw("Some Pad");
    r.button[11] = true; r.button[12] = true;
    check((map_raw(r, 4096).bits & (kPadL3 | kPadR3)) == 0, "an unknown raw pad does not get clicks from b11 and b12");
    check(name_is_ans13("play_joystick") && !name_is_ans13("play_joystick2") && !name_is_ans13(nullptr), "the ANS13 is told by its name alone");
}

static void block_game_bits() {
    const int dz = 4096;
    ControllerSnap c = cs();
    c.axis[kGcLeftX] = -32000;   // the left stick folds into 0..3 but never into the D-pad bits 14..17
    PadFrame f = map_controller(c, dz);
    check((f.bits & kPadLeft) && !(f.bits & (kPadDpadLeft | kPadDpadUp | kPadDpadDown | kPadDpadRight)), "block bits: a stick pushed left is button 2 but not the physical D-pad");
    c = cs();
    c.button[kGcDpadUp] = true;
    f = map_controller(c, dz);
    check((f.bits & kPadUp) && (f.bits & kPadDpadUp), "block bits: the D-pad is both button 0 and bit 14");
    c = cs();
    c.button[kGcLeftStick] = true;
    check(map_controller(c, dz).bits == kPadL3, "block bits: a left stick click is bit 18 only");
    c = cs();
    c.button[kGcRightStick] = true;
    check(map_controller(c, dz).bits == kPadR3, "block bits: a right stick click is bit 19 only");
    check((caps_controller() & (kCapLeftStick | kCapRightStick | kCapClicks)) == (kCapLeftStick | kCapRightStick | kCapClicks), "caps: a controller has two sticks and clicks");
    {
        RawSnap gen = raw("Some Pad");
        gen.naxes = 6; gen.nbuttons = 12;
        const int gc = caps_raw(gen);
        check((gc & kCapLeftStick) != 0 && (gc & (kCapRightStick | kCapXY)) == 0,
              "caps: generic raw pad only advertises inputs that map_raw() decodes");
    }
}

int main(int argc, char** argv) {
    std::string repo = ".";
    for (int i = 1; i + 1 < argc; ++i)
        if (std::string(argv[i]) == "--repo") repo = argv[i + 1];
    vectors(repo);
    fold(repo);
    controller();
    rawpad();
    chord();
    deadzone_env();
    block_game_bits();
    ans13_clicks();
    std::printf("pocket_pad_test: %d checks, %d failed\n", g_pass + g_fail, g_fail);
    return g_fail ? 1 : 0;
}
