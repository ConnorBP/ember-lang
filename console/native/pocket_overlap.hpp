// When the main loop ticks while the GPU draws (plan_ARM_SPEED round two, item 1; used by pocket_sdl.cpp, tested by pocket_overlap_test).
// A game that cannot hold the panel's rate still runs about 60 ticks a second (up to 4 a turn catch up), so the switch counts the turns
// that ticked, not the ticks: two seconds in a row under kRateFraction (98.8 percent) of the PANEL's rate (or of the tick rate where the panel
// is faster than the ticks: a 144 Hz panel) of a window that ran at least kMinTicks ticks switch it on. The panel's rate is measured from the swaps (a quiet
// stretch of the returns of the buffer swap, which waits for the vertical sync), clamped to what the system names for the display (a 59.1 Hz panel is named 60); without a measurement the
// named rate stands; without either the switch does not come on by itself (a 50 Hz panel must not trip it) for the first seconds of play, then the tick rate stands in. It switches off again after
// kGoodSecondsToOff good seconds in a row (the rate kept, and the busy time of a turn at most kRoomFraction of the panel's period: room to
// spare), and changes at most kMaxChangesPerMinute times a minute (a switch-off only when no change happened in the last minute, so the
// second change of the minute is always left for a switch-on). A switch-off that is followed by a switch-on within kFlapSeconds was a
// mistake: that cart then stays on until it ends. (The busy time holds the chip's rest behind the draw calls, which the overlap hides beside the tick: chip_rest_s.
// A game whose processor has room and whose chip has none stays on; a light game whose chip is merely not through yet when its short tick ends goes off again.)
#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

namespace ember::pocket {

class OverlapSwitch {
public:
    static constexpr double kRateFraction = 0.988;       // of the panel's own rate (Cairnlight by day showed 58.7 to 59.2 on a panel that names 60)
    static constexpr int kMinTicks = 30;                 // a window with fewer ticks (a menu, a pause) says nothing
    static constexpr int kSecondsInARow = 2;             // one hitch does not switch it on
    static constexpr int kGoodSecondsToOff = 10;         // so long the game has to keep the rate, with room to spare, before it switches off
    static constexpr double kRoomFraction = 0.5;         // the mean busy time of a turn (all but the waits) at most this part of the panel's period
    static constexpr int kMaxChangesPerMinute = 2;
    static constexpr double kFlapSeconds = 30.0;
    static constexpr int kRunSwaps = 60;                 // one-period intervals in a row that make a quiet stretch (a second: the first one is over before the switch can come on)
    static constexpr int kRunSwapsMax = 600;             // a stretch is not followed further than this (ten seconds)
    static constexpr double kGapWindow = 0.1;            // an interval within this part of the period is one period long (the handheld's quiet ones: within 5 percent)
    static constexpr double kWaitFraction = 0.25;        // a swap that waited this part of a period at least waited for the vertical sync
    static constexpr double kClampLow = 0.97;            // the measured rate lies in [kClampLow, kClampHigh] of the named one
    static constexpr double kClampHigh = 1.003;
    static constexpr double kTickHz = 60.0;              // the console's tick rate: more turns a second than this cannot have a tick in them
    static constexpr int kUnknownSeconds = 5;            // so many seconds of play with no rate known at all, then the tick rate stands in
    static constexpr double kMinBelievedHz = 45.0;       // a measured rate under this, with no named rate, is a slow game and not a panel

    static constexpr double kChipWaitSeconds = 0.02;     // so long the loop waits for the chip before the swap to learn its rest (the swap would wait for it anyway)

    // The chip's rest behind the draw calls of a picture, for the busy time of turn(): `done` says the chip was through when it was asked before the swap
    // (after a wait of at most kChipWaitSeconds), `since_begin_s` is the time from the moment it was told to begin until then. Without the overlap the turn
    // would be longer by this. A chip that is not through after the wait has no room at all: a second.
    static double chip_rest_s(bool done, double since_begin_s) { return done ? std::max(0.0, since_begin_s) : 1.0; }

    // mode: 0 never, 1 always, 2 automatic (from a text such as the environment's; null or empty = automatic)
    static int mode_from(const char* text) {
        if (!text || !*text) return 2;
        const char c = text[0];
        return c == '0' ? 0 : c == '1' ? 1 : 2;
    }

    explicit OverlapSwitch(int mode = 2) : mode_(mode), on_(mode == 1) {}
    bool on() const { return on_; }
    int mode() const { return mode_; }
    // The rate the system names for the display (0 = unknown).
    void set_named_hz(double hz) { named_hz_ = hz > 0.0 ? hz : 0.0; }
    // A buffer swap returned at `now_s` (monotonic seconds) after `waited_s` inside the swap (negative: unknown). A swap that waits returns at the
    // vertical sync, so two such returns are one panel period apart, give or take a millisecond. The panel's rate is taken from a QUIET stretch
    // only: at least kRunSwaps intervals in a row that are each one period long (within kGapWindow of the named period; of the stretch's own mean
    // where no rate is named) and whose swap waited (kWaitFraction of the period at least), the longest stretch seen. Its rate is intervals
    // over time: what one interval has too much the next has too little, and the two ends matter the less the longer it is. Anything else says
    // nothing about the panel and is not used (measured on the handheld: a swap that need not wait returns after 3.5 ms of its own work, in
    // the middle of a period; a late frame makes intervals of 12 to 24 ms; a game that is steadily a little slow paces the swaps itself and would
    // read as a slower panel, which would make the switch deaf to that very game). The last quiet stretch stands: the rate belongs to the panel.
    void swapped(double now_s, double waited_s = -1.0) {
        if (last_swap_ > 0.0) {
            const double d = now_s - last_swap_;
            const double ref = named_hz_ > 0.0 ? 1.0 / named_hz_ : (run_n_ > 0 ? run_time_ / run_n_ : d);
            const bool waited = waited_s < 0.0 || waited_s >= kWaitFraction * ref;
            if (d > 0.0 && waited && d >= ref * (1.0 - kGapWindow) && d <= ref * (1.0 + kGapWindow)) {
                run_time_ += d;
                ++run_n_;
                if (run_n_ >= kRunSwaps && run_n_ >= best_n_) { measured_hz_ = double(run_n_) / run_time_; best_n_ = run_n_; }
                if (run_n_ >= kRunSwapsMax) { run_n_ = 0; run_time_ = 0.0; }
            } else {
                run_n_ = 0; run_time_ = 0.0;
            }
        }
        last_swap_ = now_s;
    }
    // True once a quiet stretch has been seen.
    bool measured() const { return measured_hz_ > 0.0; }
    double named_hz() const { return named_hz_; }
    // The panel's rate: the measured one, clamped to the named one; the named one before a quiet stretch was seen; 0 when neither is known.
    // With no named rate a result under kMinBelievedHz is not a panel but a game that takes two periods for every frame: the tick rate
    // stands in for it then.
    double panel_hz() const {
        if (measured_hz_ <= 0.0) return named_hz_;
        if (named_hz_ > 0.0) return std::min(std::max(measured_hz_, named_hz_ * kClampLow), named_hz_ * kClampHigh);
        return measured_hz_ < kMinBelievedHz ? kTickHz : measured_hz_;
    }
    // The rate the game is held to: the panel's, but never more than the tick rate (a game ticks kTickHz times a second, so on a 75 or 144 Hz
    // panel only that many turns a second have a tick in them, and that is no slow game).
    double target_hz() const { const double hz = panel_hz(); return hz > kTickHz ? kTickHz : hz; }
    // A new cart starts at today's timing (the forced mode stays; the panel's measurement stays, it belongs to the panel).
    void reset() { on_ = mode_ == 1; started_ = false; off_at_ = 0.0; ticks_ = turns_ = bad_ = good_ = 0; busy_sum_ = 0.0; busy_n_ = 0; changes_.clear(); off_blocked_ = false; }
    // One turn of the main loop that finished its frame: `steps` ticks ran in it, `now_s` is a monotonic clock in seconds, `busy_s` the time of
    // this turn that was not a wait (the swap, a sleep for the next tick), with the chip's rest that the overlap hid in it, or negative when unknown. Returns true in the turn that changes the state.
    bool turn(int steps, double now_s, double busy_s = -1.0) {
        if (mode_ != 2) return false;
        if (!started_) { started_ = true; t0_ = now_s; }
        ticks_ += steps;
        turns_ += steps > 0 ? 1 : 0;
        if (steps > 0 && busy_s >= 0.0) { busy_sum_ += busy_s; ++busy_n_; }
        const double span = now_s - t0_;
        if (span < 1.0) return false;
        double hz = target_hz();
        // Neither a named rate nor a quiet stretch yet: after kUnknownSeconds windows of play the tick rate stands in (a game that is slow from
        // its first frame on a display without a named rate must not go without; a 50 Hz panel that keeps up has measured itself long before).
        if (hz <= 0.0 && ticks_ >= kMinTicks && ++unknown_ > kUnknownSeconds) hz = kTickHz;
        const double rate = double(turns_) / span;
        const bool judged = hz > 0.0 && ticks_ >= kMinTicks;
        const bool fast = judged && rate >= kRateFraction * hz;
        const bool room = fast && busy_n_ > 0 && busy_sum_ / busy_n_ <= kRoomFraction / hz;
        t0_ = now_s;
        ticks_ = turns_ = 0;
        busy_sum_ = 0.0; busy_n_ = 0;
        while (!changes_.empty() && now_s - changes_.front() >= 60.0) changes_.erase(changes_.begin());
        if (!on_) {
            if (judged && !fast) ++bad_; else bad_ = 0;
            if (bad_ >= kSecondsInARow && int(changes_.size()) < kMaxChangesPerMinute) { if (off_at_ > 0.0 && now_s - off_at_ < kFlapSeconds) off_blocked_ = true; on_ = true; bad_ = good_ = 0; changes_.push_back(now_s); return true; }
        } else {
            if (room) ++good_; else if (judged) good_ = 0;   // a window that says nothing (a pause) neither counts nor breaks
            if (good_ >= kGoodSecondsToOff && changes_.empty() && !off_blocked_) { off_at_ = now_s; on_ = false; bad_ = good_ = 0; changes_.push_back(now_s); return true; }
        }
        return false;
    }

private:
    int mode_;
    bool on_;
    bool started_ = false;
    double t0_ = 0.0;
    int ticks_ = 0, turns_ = 0, bad_ = 0, good_ = 0;
    double busy_sum_ = 0.0;
    int busy_n_ = 0;
    double off_at_ = 0.0;
    bool off_blocked_ = false;
    double named_hz_ = 0.0, last_swap_ = 0.0, measured_hz_ = 0.0;
    double run_time_ = 0.0;
    int run_n_ = 0, best_n_ = 0, unknown_ = 0;
    std::vector<double> changes_;   // the times of the changes in the last minute
};

}  // namespace ember::pocket
