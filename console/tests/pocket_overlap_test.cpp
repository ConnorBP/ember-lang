// pocket_overlap_test: the switch of "tick while the GPU draws" (console/native/pocket_overlap.hpp). SDL-free.
#include "pocket_overlap.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>

using ember::pocket::OverlapSwitch;

static int g_fail = 0;
#define CHECK(c, msg) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); } } while (0)

// Runs `seconds` of a game that shows `fps` turns a second and ticks `tps` times a second; returns the second (1-based) in which the switch came on, 0 never.
static int run(OverlapSwitch& s, double fps, double tps, int seconds, double start = 0.0) {
    const int turns = int(fps * seconds);
    double ticks_owed = 0;
    for (int i = 1; i <= turns; ++i) {
        ticks_owed += tps / fps;
        const int steps = int(ticks_owed);
        ticks_owed -= steps;
        if (s.turn(steps, start + double(i) / fps)) return 1 + int((double(i) / fps) - 1e-9);
    }
    return 0;
}

// A game on a panel of `panel_hz` that the system names `named_hz` (0 = unknown): every turn ends at a vertical sync, a fraction `miss` of the
// turns takes two periods (a late frame), `busy_frac` of a period is the turn's own work, and 60 ticks a second run whatever the turns do.
// Runs from `t` for `seconds`, feeds swaps and turns; returns the time of the first change (0: none) and leaves the state in `s`/`t`.
static double sim(OverlapSwitch& s, double panel_hz, double miss, double busy_frac, double seconds, double& t, int* changes = nullptr) {
    const double end = t + seconds, T = 1.0 / panel_hz;
    double miss_acc = 0, owed = 0, first = 0;
    while (t < end) {
        miss_acc += miss;
        double periods = 1;
        if (miss_acc >= 1.0) { miss_acc -= 1.0; periods = 2; }
        t += periods * T;
        s.swapped(t);
        owed += 60.0 * periods * T;
        const int steps = int(owed);
        owed -= steps;
        if (s.turn(steps, t, busy_frac * T)) { if (changes) ++*changes; if (first == 0) first = t; }
    }
    return first;
}

// As sim(), with the return of every swap `jitter_s` early or late at most (a fixed pseudo-random row): what a real swap looks like. With
// `mid_period` a late frame is two swaps: one that returns at once somewhere inside the period, and the next that waits for the rest of it.
static double sim_jitter(OverlapSwitch& s, double panel_hz, double miss, double jitter_s, double busy_frac, double seconds, double& t, bool mid_period = false) {
    const double T = 1.0 / panel_hz;
    double ideal = t, miss_acc = 0, owed = 0, first = 0;
    const double end = t + seconds;
    uint32_t r = 12345u;
    while (ideal < end) {
        miss_acc += miss;
        double periods = 1;
        if (miss_acc >= 1.0) { miss_acc -= 1.0; periods = 2; }
        ideal += periods * T;
        r = r * 1664525u + 1013904223u;
        t = ideal + (double(r >> 8) / double(1u << 24) * 2.0 - 1.0) * jitter_s;
        if (periods == 2 && mid_period) {   // a late frame: its swap does not wait, it returns in the middle of the period; the next one waits for the rest
            r = r * 1664525u + 1013904223u;
            s.swapped(t - (0.1 + 0.8 * double(r >> 8) / double(1u << 24)) * T, 0.2 * T);   // (0.2 of a period: the swap's own work)
        }
        s.swapped(t, (1.0 - busy_frac) * T);
        owed += 60.0 * periods * T;
        const int steps = int(owed);
        owed -= steps;
        if (s.turn(steps, t, busy_frac * T) && first == 0) first = t;
    }
    return first;
}

// The main loop with the overlap on, as pocket_sdl.cpp runs it: the chip is told to begin, the next tick runs beside it (`tick_ms`), then the loop asks whether
// the chip is through and waits for it at most kChipWaitSeconds; `chip_ms` is the chip's work on a picture, `draw_ms` the processor's. 60 turns a second.
static void play(OverlapSwitch& s, double tick_ms, double draw_ms, double chip_ms, double seconds, double& t) {
    const double end = t + seconds, wait_ms = OverlapSwitch::kChipWaitSeconds * 1000.0;
    while (t < end) {
        t += 1.0 / 60.0;
        s.swapped(t);
        const bool done = chip_ms <= tick_ms + wait_ms;
        const double since_begin_ms = done ? std::max(tick_ms, chip_ms) : tick_ms + wait_ms;
        s.turn(1, t, (tick_ms + draw_ms) / 1000.0 + OverlapSwitch::chip_rest_s(done, since_begin_ms / 1000.0));
    }
}

int main() {
    // the chip's rest in the busy time (measured on the handheld: a small game with a shader, tick 0.7 ms, draw 1.2 ms, the chip 5.3 ms behind the draw calls;
    // a heavy one, 2.6, 3.3 and 12): the small one goes off again a minute after a slow start switched it on, the heavy one stays on
    CHECK(OverlapSwitch::chip_rest_s(true, 0.004) == 0.004 && OverlapSwitch::chip_rest_s(true, -1.0) == 0.0 && OverlapSwitch::chip_rest_s(false, 0.004) == 1.0, "the chip's rest: its time when it is through, a second when it is not");
    CHECK(OverlapSwitch::kChipWaitSeconds >= 0.012 && OverlapSwitch::kChipWaitSeconds <= 0.05, "the loop waits for the chip long enough to learn the rest of a picture that fits a period, and not for long");
    { OverlapSwitch s(2); s.set_named_hz(60.0); double t = 500.0; sim(s, 60.0, 0.09, 0.6, 6.0, t); CHECK(s.on(), "a slow start: on");
      play(s, 0.7, 1.2, 5.3, 75.0, t); CHECK(!s.on(), "a small game whose chip is not through when its short tick ends goes off again"); }
    { OverlapSwitch s(2); s.set_named_hz(60.0); double t = 500.0; sim(s, 60.0, 0.09, 0.6, 6.0, t); CHECK(s.on(), "a slow start: on");
      play(s, 2.6, 3.3, 12.0, 200.0, t); CHECK(s.on(), "a game whose chip has no room stays on, though its processor has"); }
    { OverlapSwitch s(2); s.set_named_hz(60.0); double t = 500.0; sim(s, 60.0, 0.09, 0.6, 6.0, t);
      play(s, 2.6, 3.3, 40.0, 200.0, t); CHECK(s.on(), "a chip that is not through after the wait: on"); }
    CHECK(OverlapSwitch::mode_from(nullptr) == 2 && OverlapSwitch::mode_from("") == 2 && OverlapSwitch::mode_from("0") == 0 && OverlapSwitch::mode_from("1") == 1, "mode text");
    { OverlapSwitch s(2); s.set_named_hz(60.0); CHECK(run(s, 60.0, 60.0, 20) == 0 && !s.on(), "a game at 60 frames never switches it on"); }
    { OverlapSwitch s(2); s.set_named_hz(60.0); CHECK(run(s, 59.6, 60.0, 20) == 0 && !s.on(), "59.6 frames a second is no reason"); }
    { OverlapSwitch s(2); s.set_named_hz(60.0); const int at = run(s, 58.7, 60.0, 20); CHECK(at >= 2 && at <= 4, "58.7 frames a second (Cairnlight by day): on after two or three seconds"); }
    // jitter: a game that averages 58.7 turns with seconds of 57 to 60: on
    { OverlapSwitch s(2); s.set_named_hz(60.0); const double fps[6] = {57.5, 60.0, 58.0, 59.0, 57.8, 59.5}; double t = 0; int at = 0; double owed = 0;
      for (int sec = 0; sec < 6 && !at; ++sec) for (int i = 0; i < int(fps[sec]); ++i) { t += 1.0 / fps[sec]; owed += 60.0 / fps[sec]; const int st = int(owed); owed -= st; if (s.turn(st, t)) { at = sec + 1; break; } }
      CHECK(at >= 2 && s.on(), "a jittery 58.7 average switches on within a few seconds"); }
    // Cairnlight's reeds: about 55 frames a second, the ticks still 60 (catch-up ticks): on after the second second
    { OverlapSwitch s(2); s.set_named_hz(60.0); const int at = run(s, 55.0, 61.0, 20); CHECK((at == 2 || at == 3) && s.on(), "55 frames and 61 ticks a second: on after two seconds"); }
    { OverlapSwitch s(2); s.set_named_hz(60.0); { const int at = run(s, 58.0, 60.0, 20); CHECK(at >= 2 && at <= 4, "58 frames a second: on after two or three seconds"); } }
    // a game far behind (20 frames, 45 ticks): on
    { OverlapSwitch s(2); s.set_named_hz(60.0); { const int at = run(s, 20.0, 45.0, 10); CHECK(at == 2 || at == 3, "20 frames a second: on after two seconds"); } }
    // a menu or a pause (no ticks) says nothing
    { OverlapSwitch s(2); s.set_named_hz(60.0); CHECK(run(s, 30.0, 0.0, 10) == 0, "a window without ticks: not counted"); }
    // one bad second between good ones does not switch it on
    { OverlapSwitch s(2); s.set_named_hz(60.0); int at = run(s, 60.0, 60.0, 3); at += run(s, 50.0, 60.0, 1, 3.0); at += run(s, 60.0, 60.0, 5, 4.0); CHECK(at == 0 && !s.on(), "one bad second is a hitch"); }
    // forced modes and reset
    { OverlapSwitch s(1); CHECK(s.on() && run(s, 60.0, 60.0, 3) == 0 && s.on(), "mode 1 is on from the start"); s.reset(); CHECK(s.on(), "reset keeps mode 1"); }
    { OverlapSwitch s(0); s.set_named_hz(60.0); CHECK(!s.on() && run(s, 30.0, 60.0, 5) == 0 && !s.on(), "mode 0 never"); }
    { OverlapSwitch s(2); s.set_named_hz(60.0); run(s, 55.0, 61.0, 5); CHECK(s.on(), "on"); s.reset(); CHECK(!s.on(), "a new cart starts off"); { const int at = run(s, 55.0, 61.0, 5, 100.0); CHECK(at >= 2 && at <= 3, "and switches on again"); } }

    // ---- the panel's own rate (a 50 Hz panel, a 59.1 Hz panel that is named 60, a 60 Hz panel) ----
    { // a 50 Hz panel that is named 50: a game that keeps up (50 turns a second) is no reason, however long it runs
      OverlapSwitch s(2); s.set_named_hz(50.0); double t = 1000.0; CHECK(sim(s, 50.0, 0.0, 0.3, 40.0, t) == 0.0 && !s.on(), "a 50 Hz panel: 50 turns a second never switch it on");
      CHECK(std::fabs(s.panel_hz() - 50.0) < 0.2, "a 50 Hz panel is measured as 50"); }
    { // ... also when the system names no rate at all
      OverlapSwitch s(2); double t = 1000.0; CHECK(sim(s, 50.0, 0.0, 0.3, 40.0, t) == 0.0 && !s.on(), "a 50 Hz panel with no named rate: not on by itself"); }
    { // a 59.1 Hz panel that the system names 60: a game that keeps up (59.1 turns) is no reason (the old fixed 59.3 switched it on)
      OverlapSwitch s(2); s.set_named_hz(60.0); double t = 1000.0; CHECK(sim(s, 59.1, 0.0, 0.3, 40.0, t) == 0.0 && !s.on(), "a 59.1 Hz panel: 59.1 turns a second never switch it on");
      CHECK(std::fabs(s.panel_hz() - 59.1) < 0.3, "a 59.1 Hz panel is measured as 59.1"); }
    { // ... and a game a little under it is: 5 percent of the turns late is 56.3 turns a second
      OverlapSwitch s(2); s.set_named_hz(60.0); double t = 1000.0; const double at = sim(s, 59.1, 0.05, 0.3, 20.0, t) - 1000.0;
      CHECK(at > 1.5 && at < 4.0 && s.on(), "a 59.1 Hz panel, 5 percent late turns: on after two or three seconds"); }
    { // a 60 Hz panel: 60 turns never, 2.2 percent late turns (58.7 a second) on
      OverlapSwitch s(2); s.set_named_hz(60.0); double t = 1000.0; CHECK(sim(s, 60.0, 0.0, 0.3, 40.0, t) == 0.0, "a 60 Hz panel at 60 turns: off");
      OverlapSwitch s2(2); s2.set_named_hz(60.0); double t2 = 1000.0; const double at = sim(s2, 60.0, 0.022, 0.3, 20.0, t2) - 1000.0; CHECK(at > 1.5 && at < 4.0 && s2.on(), "a 60 Hz panel at 58.7 turns: on"); }
    { // a 50 Hz panel with a game that cannot keep up (15 percent late): on
      OverlapSwitch s(2); s.set_named_hz(50.0); double t = 1000.0; const double at = sim(s, 50.0, 0.15, 0.3, 20.0, t) - 1000.0; CHECK(at > 1.5 && at < 4.0 && s.on(), "a 50 Hz panel, a game 15 percent late: on"); }
    // ---- swaps that jitter, panels faster than the ticks, a slow game on a panel with no named rate ----
    for (const double jit : {0.0002, 0.0005, 0.0008}) {   // the swap returns up to 0.8 ms early or late (an interval up to 1.6 ms off; the handheld's are within 1 ms): the rate must still be the panel's, not the clamp's top
        OverlapSwitch s(2); s.set_named_hz(60.0); double t = 1000.0;
        CHECK(sim_jitter(s, 59.1, 0.0, jit, 0.3, 40.0, t) == 0.0 && !s.on(), "a 59.1 Hz panel with jittering swaps: 59.1 turns a second never switch it on");
        CHECK(std::fabs(s.panel_hz() - 59.1) < 0.15, "a 59.1 Hz panel with jittering swaps is measured as 59.1");
        OverlapSwitch s50(2); s50.set_named_hz(50.0); double t50 = 1000.0;
        CHECK(sim_jitter(s50, 50.0, 0.0, jit, 0.3, 40.0, t50) == 0.0 && std::fabs(s50.panel_hz() - 50.0) < 0.15, "a 50 Hz panel with jittering swaps: 50, and off");
        OverlapSwitch s60(2); s60.set_named_hz(60.0); double t60 = 1000.0;
        CHECK(sim_jitter(s60, 60.0, 0.0, jit, 0.3, 40.0, t60) == 0.0 && std::fabs(s60.panel_hz() - 60.0) < 0.15, "a 60 Hz panel with jittering swaps: 60, and off");
        // three quiet seconds measure the panel, then 5 percent of the turns are late: on, and the late frames do not move the measured rate
        OverlapSwitch sl(2); sl.set_named_hz(60.0); double tl = 1000.0; sim_jitter(sl, 59.1, 0.0, jit, 0.3, 3.0, tl); const double t_late = tl;
        const double at = sim_jitter(sl, 59.1, 0.05, jit, 0.3, 20.0, tl) - t_late;
        CHECK(at > 1.5 && at < 5.0 && sl.on() && std::fabs(sl.panel_hz() - 59.1) < 0.15, "a 59.1 Hz panel with jittering swaps and 5 percent late turns: on, and still measured as 59.1");
        // late from its first frame: no quiet stretch, the named rate stands, and it comes on
        OverlapSwitch sn(2); sn.set_named_hz(60.0); double tn = 1000.0; const double atn = sim_jitter(sn, 59.1, 0.05, jit, 0.3, 20.0, tn) - 1000.0;
        CHECK(atn > 1.5 && atn < 5.0 && sn.on() && !sn.measured() && sn.panel_hz() == 60.0, "late from the first frame: nothing is measured, the named rate stands, on");
    }
    for (const double miss : {0.02, 0.05, 0.3}) {   // late frames whose swap returns in the middle of a period (what the handheld's driver does) do not move the rate
        OverlapSwitch s(2); s.set_named_hz(60.0); double t = 1000.0; sim_jitter(s, 59.1, 0.0, 0.001, 0.3, 3.0, t); sim_jitter(s, 59.1, miss, 0.001, 0.3, 60.0, t, true);
        CHECK(s.measured() && std::fabs(s.panel_hz() - 59.1) < 0.15, "a 59.1 Hz panel, late frames returning mid-period: measured as 59.1");
        OverlapSwitch s60(2); s60.set_named_hz(60.0); double t60 = 1000.0; sim_jitter(s60, 60.0, 0.0, 0.001, 0.3, 3.0, t60); sim_jitter(s60, 60.0, miss, 0.001, 0.3, 60.0, t60, true);
        CHECK(s60.measured() && std::fabs(s60.panel_hz() - 60.0) < 0.15, "a 60 Hz panel, late frames returning mid-period: measured as 60");
    }
    { // a game that is steadily a little slow (17.2 ms a turn on a 60 Hz panel) paces its swaps itself: every interval is alike, but no swap waits
      // (3.5 ms is its own work). That is no 58 Hz panel: nothing is measured, and the game switches it on.
      OverlapSwitch s(2); s.set_named_hz(60.0); double t = 1000.0, owed = 0, first = 0;
      for (int i = 0; i < 58 * 20; ++i) { t += 0.0172; s.swapped(t, 0.0035); owed += 60.0 * 0.0172; const int st = int(owed); owed -= st; if (s.turn(st, t, 0.0137) && first == 0) first = t; }
      CHECK(!s.measured() && s.panel_hz() == 60.0, "a steadily slow game whose swaps do not wait is not taken for a slower panel");
      CHECK(first - 1000.0 > 1.5 && first - 1000.0 < 4.0 && s.on(), "58.1 turns a second on a 60 Hz panel: on"); }
    { // a quiet second is rough (its ends), ten quiet seconds are exact; a later shorter stretch does not replace the longer one
      OverlapSwitch s(2); s.set_named_hz(60.0); double t = 1000.0; sim_jitter(s, 60.12, 0.0, 0.0008, 0.4, 12.0, t);
      const double good = s.panel_hz(); CHECK(std::fabs(good - 60.12) < 0.03, "ten quiet seconds measure a 60.12 Hz panel to a few hundredths");
      sim_jitter(s, 60.12, 0.5, 0.0008, 0.4, 3.0, t, true); sim_jitter(s, 60.12, 0.0, 0.0008, 0.4, 1.5, t);
      CHECK(s.panel_hz() == good, "a short quiet stretch after late frames does not replace the long one"); }
    { // no named rate and a game that is slow and uneven from its first frame (40 turns a second on a 60 Hz panel: one, two, one, two periods): no
      // quiet stretch ever measures the panel; after a few seconds the tick rate stands in and it comes on (it did with the old fixed number)
      OverlapSwitch s(2); double t = 1000.0, owed = 0, first = 0;
      for (int i = 0; i < 40 * 20; ++i) { const double p = (i % 2 ? 1.0 : 2.0) / 60.0; t += p; s.swapped(t, 0.003); owed += 60.0 * p; const int st = int(owed); owed -= st; if (s.turn(st, t, 0.014) && first == 0) first = t; }
      CHECK(first - 1000.0 > 4.0 && first - 1000.0 < 10.0 && s.on(), "no named rate, a game that is slow and uneven from the start: on after a few seconds"); }
    { // ... while a 50 Hz panel without a named rate that hitches for its first three seconds and keeps up from then on stays off
      OverlapSwitch s(2); double t = 1000.0, owed = 0; int ch = 0;
      for (int i = 0; i < 50; ++i) { const double p = (i % 3 ? 3.0 : 4.0) / 50.0; t += p; s.swapped(t, 0.003); owed += 60.0 * p; int st = int(owed); if (st > 4) st = 4; owed -= st; if (s.turn(st, t, 0.05)) ++ch; }
      CHECK(t - 1000.0 > 3.0 && t - 1000.0 < 4.0, "(the hitch is three seconds long)");
      sim_jitter(s, 50.0, 0.0, 0.0005, 0.3, 60.0, t);
      CHECK(ch == 0 && !s.on() && std::fabs(s.panel_hz() - 50.0) < 0.1, "a 50 Hz panel with no named rate and a start hitch: measured as 50, never on"); }
    for (const double hz : {75.0, 120.0, 144.0}) {   // a panel faster than the ticks: 60 turns a second have a tick, and that is the game keeping up
        OverlapSwitch s(2); s.set_named_hz(hz); double t = 1000.0;
        CHECK(sim(s, hz, 0.0, 0.1, 40.0, t) == 0.0 && !s.on(), "a panel faster than 60 Hz: a game that keeps its 60 ticks never switches it on");
        CHECK(std::fabs(s.panel_hz() - hz) < 0.5 && s.target_hz() == OverlapSwitch::kTickHz, "its rate is measured, the game is held to the tick rate");
        OverlapSwitch u(2); double tu = 1000.0;
        CHECK(sim(u, hz, 0.0, 0.1, 40.0, tu) == 0.0 && !u.on(), "the same with no named rate");
    }
    { // a 144 Hz panel and a game that takes 22 ms a turn (three periods, 48 turns a second): on
      OverlapSwitch s(2); s.set_named_hz(144.0); double t = 1000.0; double first = 0, owed = 0;
      for (int i = 0; i < 48 * 10; ++i) { t += 3.0 / 144.0; s.swapped(t); owed += 60.0 * 3.0 / 144.0; const int st = int(owed); owed -= st; if (s.turn(st, t, 0.02) && first == 0) first = t; }
      CHECK(first - 1000.0 > 1.5 && first - 1000.0 < 4.0 && s.on(), "a 144 Hz panel, a game at 48 turns a second: on"); }
    { // no named rate and a game that takes two periods for EVERY frame from its first one (30 turns on a 60 Hz panel): that is no 30 Hz panel
      OverlapSwitch s(2); double t = 1000.0; const double at = sim(s, 60.0, 1.0, 0.9, 20.0, t) - 1000.0;
      CHECK(at > 1.5 && at < 4.0 && s.on(), "no named rate, a game at half the panel's rate from the start: on"); }
    // ---- off again: ten good seconds with room to spare ----
    { OverlapSwitch s(2); s.set_named_hz(60.0); double t = 1000.0; sim(s, 60.0, 0.09, 0.6, 6.0, t); CHECK(s.on(), "on at 55 turns"); sim(s, 60.0, 0.09, 0.6, 60.0, t);   // a quiet minute
      int ch = 0; sim(s, 60.0, 0.0, 0.3, 9.0, t, &ch); CHECK(s.on() && ch == 0, "nine good seconds are not enough");
      sim(s, 60.0, 0.0, 0.3, 3.0, t, &ch); CHECK(!s.on() && ch == 1, "ten good seconds with room to spare: off again"); }
    { OverlapSwitch s(2); s.set_named_hz(60.0); double t = 1000.0; sim(s, 60.0, 0.09, 0.6, 66.0, t); int ch = 0;
      sim(s, 60.0, 0.0, 0.8, 30.0, t, &ch); CHECK(s.on() && ch == 0, "the rate kept but no room to spare (80 percent busy): stays on"); }
    { OverlapSwitch s(2); s.set_named_hz(60.0); double t = 1000.0; sim(s, 60.0, 0.09, 0.6, 66.0, t); int ch = 0;
      sim(s, 60.0, 0.0, 0.3, 6.0, t, &ch); sim(s, 60.0, 0.09, 0.6, 1.0, t, &ch); sim(s, 60.0, 0.0, 0.3, 6.0, t, &ch); CHECK(s.on() && ch == 0, "a bad second inside the ten starts the count again"); }
    // ---- at most two changes a minute; a switch-off needs a quiet minute ----
    { OverlapSwitch s(2); s.set_named_hz(60.0); double t = 1000.0; int ch = 0; sim(s, 60.0, 0.09, 0.6, 5.0, t, &ch);   // on (1)
      sim(s, 60.0, 0.0, 0.3, 11.0, t, &ch);   // off (2)  [the first change of the minute was the switch-on: a switch-off needs a quiet minute]
      CHECK(ch == 1 && s.on(), "a switch-off within a minute of the switch-on does not happen");
      sim(s, 60.0, 0.0, 0.3, 60.0, t, &ch); CHECK(ch == 2 && !s.on(), "after a quiet minute it switches off");
      sim(s, 60.0, 0.09, 0.6, 5.0, t, &ch); CHECK(ch == 3 && s.on(), "and on again when the game is slow (the second change of the minute is kept for it)");
      sim(s, 60.0, 0.0, 0.3, 14.0, t, &ch); CHECK(ch == 3 && s.on(), "no third change in the minute"); }
    // a GPU-bound game that looks roomy: off, slow again within 30 s, on: it stays on from then on (no flapping every minute)
    { OverlapSwitch s(2); s.set_named_hz(60.0); double t = 1000.0; int ch = 0; sim(s, 60.0, 0.09, 0.6, 5.0, t, &ch);
      sim(s, 60.0, 0.09, 0.6, 60.0, t, &ch); sim(s, 60.0, 0.0, 0.3, 11.0, t, &ch); CHECK(!s.on() && ch == 2, "off after ten good seconds");
      sim(s, 60.0, 0.09, 0.6, 6.0, t, &ch); CHECK(s.on() && ch == 3, "slow again within 30 s: on");
      sim(s, 60.0, 0.09, 0.6, 60.0, t, &ch); sim(s, 60.0, 0.0, 0.3, 200.0, t, &ch); CHECK(s.on() && ch == 3, "that cart stays on, however good it looks afterwards");
      s.reset(); CHECK(!s.on(), "a new cart starts off"); sim(s, 60.0, 0.09, 0.6, 5.0, t, &ch); sim(s, 60.0, 0.09, 0.6, 60.0, t, &ch); sim(s, 60.0, 0.0, 0.3, 11.0, t, &ch);
      CHECK(!s.on(), "and may switch off again (the mark belongs to the cart)"); }
    // a new cart starts off, and an unknown busy time never switches it off
    { OverlapSwitch s(2); s.set_named_hz(60.0); double t = 1000.0; sim(s, 60.0, 0.09, 0.6, 6.0, t);
      for (int i = 0; i < 20 * 60; ++i) { t += 1.0 / 60.0; s.swapped(t); s.turn(1, t); }   // busy time not given
      CHECK(s.on(), "no busy time given: no room can be shown, it stays on"); }

    std::printf(g_fail ? "pocket_overlap_test: %d FAILED\n" : "pocket_overlap_test: ok\n", g_fail);
    return g_fail ? 1 : 0;
}
