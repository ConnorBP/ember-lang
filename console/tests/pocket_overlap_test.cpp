// pocket_overlap_test: the switch of "tick while the GPU draws" (console/native/pocket_overlap.hpp). SDL-free.
#include "pocket_overlap.hpp"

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

int main() {
    CHECK(OverlapSwitch::mode_from(nullptr) == 2 && OverlapSwitch::mode_from("") == 2 && OverlapSwitch::mode_from("0") == 0 && OverlapSwitch::mode_from("1") == 1, "mode text");
    { OverlapSwitch s(2); CHECK(run(s, 60.0, 60.0, 20) == 0 && !s.on(), "a game at 60 frames never switches it on"); }
    { OverlapSwitch s(2); CHECK(run(s, 59.6, 60.0, 20) == 0 && !s.on(), "59.6 frames a second is no reason"); }
    { OverlapSwitch s(2); const int at = run(s, 58.7, 60.0, 20); CHECK(at >= 2 && at <= 4, "58.7 frames a second (Cairnlight by day): on after two or three seconds"); }
    // jitter: a game that averages 58.7 turns with seconds of 57 to 60: on
    { OverlapSwitch s(2); const double fps[6] = {57.5, 60.0, 58.0, 59.0, 57.8, 59.5}; double t = 0; int at = 0; double owed = 0;
      for (int sec = 0; sec < 6 && !at; ++sec) for (int i = 0; i < int(fps[sec]); ++i) { t += 1.0 / fps[sec]; owed += 60.0 / fps[sec]; const int st = int(owed); owed -= st; if (s.turn(st, t)) { at = sec + 1; break; } }
      CHECK(at >= 2 && s.on(), "a jittery 58.7 average switches on within a few seconds"); }
    // Cairnlight's reeds: about 55 frames a second, the ticks still 60 (catch-up ticks): on after the second second
    { OverlapSwitch s(2); const int at = run(s, 55.0, 61.0, 20); CHECK((at == 2 || at == 3) && s.on(), "55 frames and 61 ticks a second: on after two seconds"); }
    { OverlapSwitch s(2); { const int at = run(s, 58.0, 60.0, 20); CHECK(at >= 2 && at <= 4, "58 frames a second: on after two or three seconds"); } }
    // a game far behind (20 frames, 45 ticks): on
    { OverlapSwitch s(2); { const int at = run(s, 20.0, 45.0, 10); CHECK(at == 2 || at == 3, "20 frames a second: on after two seconds"); } }
    // a menu or a pause (no ticks) says nothing
    { OverlapSwitch s(2); CHECK(run(s, 30.0, 0.0, 10) == 0, "a window without ticks: not counted"); }
    // one bad second between good ones does not switch it on
    { OverlapSwitch s(2); int at = run(s, 60.0, 60.0, 3); at += run(s, 50.0, 60.0, 1, 3.0); at += run(s, 60.0, 60.0, 5, 4.0); CHECK(at == 0 && !s.on(), "one bad second is a hitch"); }
    // forced modes and reset
    { OverlapSwitch s(1); CHECK(s.on() && run(s, 60.0, 60.0, 3) == 0 && s.on(), "mode 1 is on from the start"); s.reset(); CHECK(s.on(), "reset keeps mode 1"); }
    { OverlapSwitch s(0); CHECK(!s.on() && run(s, 30.0, 60.0, 5) == 0 && !s.on(), "mode 0 never"); }
    { OverlapSwitch s(2); run(s, 55.0, 61.0, 5); CHECK(s.on(), "on"); s.reset(); CHECK(!s.on(), "a new cart starts off"); { const int at = run(s, 55.0, 61.0, 5, 100.0); CHECK(at >= 2 && at <= 3, "and switches on again"); } }

    std::printf(g_fail ? "pocket_overlap_test: %d FAILED\n" : "pocket_overlap_test: ok\n", g_fail);
    return g_fail ? 1 : 0;
}
