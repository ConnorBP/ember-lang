// When the main loop ticks while the GPU draws (plan_ARM_SPEED round two, item 1; used by pocket_sdl.cpp, tested by pocket_overlap_test).
// A game that cannot hold 60 frames a second still runs about 60 ticks a second (up to 4 a turn catch up), so the switch counts the turns
// that ticked, not the ticks: two seconds in a row under kMinTurnsPerSecond turns of a window that ran at least kMinTicks ticks.
#pragma once
#include <cstdint>

namespace ember::pocket {

class OverlapSwitch {
public:
    static constexpr double kMinTurnsPerSecond = 59.3;   // a frame period of 16.9 ms (Cairnlight by day showed 59.2 on the handheld)
    static constexpr int kMinTicks = 30;                 // a window with fewer ticks (a menu, a pause) says nothing
    static constexpr int kSecondsInARow = 2;             // one hitch does not switch it on

    // mode: 0 never, 1 always, 2 automatic (from a text such as the environment's; null or empty = automatic)
    static int mode_from(const char* text) {
        if (!text || !*text) return 2;
        const char c = text[0];
        return c == '0' ? 0 : c == '1' ? 1 : 2;
    }

    explicit OverlapSwitch(int mode = 2) : mode_(mode), on_(mode == 1) {}
    bool on() const { return on_; }
    int mode() const { return mode_; }
    // A new cart starts at today's timing (the forced mode stays).
    void reset() { on_ = mode_ == 1; started_ = false; ticks_ = turns_ = bad_ = 0; }
    // One turn of the main loop that finished its frame: `steps` ticks ran in it, `now_s` is a monotonic clock in seconds.
    // Returns true in the turn that switches it on.
    bool turn(int steps, double now_s) {
        if (mode_ != 2 || on_) return false;
        if (!started_) { started_ = true; t0_ = now_s; }
        ticks_ += steps;
        turns_ += steps > 0 ? 1 : 0;
        const double span = now_s - t0_;
        if (span < 1.0) return false;
        if (ticks_ >= kMinTicks && double(turns_) / span < kMinTurnsPerSecond) ++bad_; else bad_ = 0;
        t0_ = now_s;
        ticks_ = turns_ = 0;
        if (bad_ >= kSecondsInARow) { on_ = true; return true; }
        return false;
    }

private:
    int mode_;
    bool on_;
    bool started_ = false;
    double t0_ = 0.0;
    int ticks_ = 0, turns_ = 0, bad_ = 0;
};

}  // namespace ember::pocket
