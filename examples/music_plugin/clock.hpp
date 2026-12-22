// clock.hpp - the plugin's clock (plan_MUSIC_PLUGIN section 3): from the host's position in every block to the samples at which
// steps and ticks fall. Plain arithmetic: no host types, no audio, so a test can run it alone.
//
// A step is a sixteenth note: a quarter of the host's beat (divided by Speed). A tick is a step divided by the tune's `tps`.
// The console counts the same ticks at 60 a second; at a project tempo of 900 / tps the two are the same instants.
#pragma once

#include <cmath>
#include <cstdint>

namespace hb {

struct ClockIn {
    bool playing {false};
    bool free {false};           // no usable position from the host: count on our own, at `tempo` (the tune's, when the host gave none)
    double tempo {120.0};
    double ppq {0.0};            // the host's position in quarter notes at the first sample of the block
    bool cycle {false};          // the host's loop is active
    double cycleStart {0.0}, cycleEnd {0.0};
    double speed {1.0};          // 0.5, 1, 2
    double origin {0.0};         // quarter note of the host where bar 1 of the tune begins
    double rate {48000.0};
    int frames {0};
};

struct ClockEvent {
    enum Kind { Step, Tick, Jump } kind {Step};
    int sample {0};              // in the block
    std::int64_t step {0};       // Step and Jump: the step index; Tick: the step it belongs to
    int tick {0};                // Tick: 1 .. T - 1
};

class StepClock {
public:
    static constexpr double kContinuity = 0.125;       // steps: a block that starts further off than this is a jump
    static constexpr int kMaxEvents = 4096;

    void reset() { havePred_ = false; nextStep_ = 0; tickJ_ = 0; ticksInStep_ = 0; curStep_ = -1; free_ = 0.0; }

    // Plan one block: the clock events in sample order, written to `out`; returns how many (capped at `cap`).
    // `ticksAfterStep(step)` must be answered by the caller between events: use next() below instead when the tune decides T.
    // This form is for the tests and takes a fixed T.
    int plan(const ClockIn& in, int ticksPerStep, ClockEvent* out, int cap) {
        int n = 0;
        begin(in);
        ClockEvent e;
        while (n < cap && next(e)) { out[n++] = e; if (e.kind == ClockEvent::Step) setTicks(ticksPerStep); }
        end();
        return n;
    }

    // ---- the cursor form the engine uses
    void begin(const ClockIn& in);
    // The next event of the block, false when there is none. After a Step event the caller says how many ticks that step has.
    bool next(ClockEvent& e);
    void setTicks(int t) { ticksInStep_ = t < 1 ? 1 : t; tickJ_ = ticksInStep_ > 1 ? 1 : ticksInStep_; }
    void end();

    // the sample of a position (in steps) within the current segment of the block; 2e9 when far past the block
    int sampleOfPos(double x) const { return sampleOf(seg_[curSeg_ < nSeg_ ? curSeg_ : (nSeg_ > 0 ? nSeg_ - 1 : 0)], x); }
    double samplesPerStep() const { return sps_; }
    // For the window and the meter: the step index the clock stands before
    std::int64_t nextStep() const { return nextStep_; }
    double predictedX() const { return predX_; }
    bool playing() const { return playing_; }

private:
    struct Seg { int s0 {0}, s1 {0}; double x0 {0}; };      // samples [s0, s1) of the block, x0 = the step position at s0
    double sps() const { return sps_; }
    int sampleOf(const Seg& g, double x) const {
        const double s = double(g.s0) + (x - g.x0) * sps_ - 1e-6;
        const double c = std::ceil(s);
        return c < double(g.s0) ? g.s0 : (c > 2e9 ? 2000000000 : int(c));
    }
    void startSegment(const ClockIn& in, int s0, int s1, double ppq);

    ClockIn in_ {};
    double sps_ {1.0};                       // samples per step
    Seg seg_[2];
    int nSeg_ {0}, curSeg_ {0};
    bool pendingJump_ {false};
    std::int64_t jumpStep_ {0};
    bool havePred_ {false};
    double predX_ {0.0};
    bool wasPlaying_ {false};
    bool playing_ {false};
    std::int64_t nextStep_ {0};
    std::int64_t curStep_ {-1};
    int tickJ_ {0}, ticksInStep_ {0};
    double free_ {0.0};
    bool segJump_[2] {false, false};
};

inline void StepClock::startSegment(const ClockIn& in, int s0, int s1, double ppq) {
    Seg& g = seg_[nSeg_];
    g.s0 = s0; g.s1 = s1;
    g.x0 = (ppq - in.origin) * in.speed * 4.0;
    ++nSeg_;
}

inline void StepClock::begin(const ClockIn& in) {
    in_ = in;
    nSeg_ = 0; curSeg_ = 0; segJump_[0] = segJump_[1] = false;
    playing_ = in.playing;
    const double beatsPerSample = in.tempo / (60.0 * in.rate);
    sps_ = 1.0 / (beatsPerSample * 4.0 * in.speed);        // samples per step
    if (!in.playing) { wasPlaying_ = false; havePred_ = false; return; }
    double ppq = in.ppq;
    if (in.free) { ppq = free_ / 4.0 / in.speed + in.origin; }
    // loops: a block that crosses the end of an active loop goes on from the loop's start inside the block
    int cut = -1;
    if (!in.free && in.cycle && in.cycleEnd > in.cycleStart && ppq < in.cycleEnd) {
        const double endPpq = ppq + double(in.frames) * beatsPerSample;
        if (endPpq > in.cycleEnd + 1e-12) {
            const double c = std::ceil((in.cycleEnd - ppq) / beatsPerSample - 1e-6);
            cut = c < 0 ? 0 : (c > double(in.frames) ? in.frames : int(c));
        }
    }
    if (cut < 0 || cut >= in.frames) {
        startSegment(in, 0, in.frames, ppq);
    } else {
        startSegment(in, 0, cut, ppq);
        startSegment(in, cut, in.frames, in.cycleStart);
        segJump_[1] = true;
    }
    // is the first segment where the last block led to?
    const double x0 = seg_[0].x0;
    const bool continuous = wasPlaying_ && havePred_ && std::fabs(x0 - predX_) <= kContinuity;
    if (!continuous) {
        pendingJump_ = true;
        jumpStep_ = x0 <= 0.0 ? 0 : std::int64_t(std::ceil(x0 - 1e-9));
        if (jumpStep_ < 0) jumpStep_ = 0;
    }
    wasPlaying_ = true;
}

inline bool StepClock::next(ClockEvent& e) {
    if (!in_.playing) return false;
    if (pendingJump_) {
        pendingJump_ = false;
        e = ClockEvent{ClockEvent::Jump, 0, jumpStep_, 0};
        nextStep_ = jumpStep_; curStep_ = -1; tickJ_ = 0; ticksInStep_ = 0;
        return true;
    }
    for (;;) {
        if (curSeg_ >= nSeg_) return false;
        const Seg& g = seg_[curSeg_];
        if (curSeg_ == 1 && segJump_[1]) {          // the loop's end: the first event of the second segment is the jump
            segJump_[1] = false;
            const double x0 = g.x0;
            const std::int64_t js = x0 <= 0.0 ? 0 : std::int64_t(std::ceil(x0 - 1e-9));
            e = ClockEvent{ClockEvent::Jump, g.s0, js, 0};
            nextStep_ = js; curStep_ = -1; tickJ_ = 0; ticksInStep_ = 0;
            return true;
        }
        // candidate: the next tick of the current step, or the next step
        const bool haveTick = curStep_ >= 0 && ticksInStep_ > 1 && tickJ_ >= 1 && tickJ_ < ticksInStep_;
        const double stepPos = double(nextStep_);
        const double tickPos = haveTick ? double(curStep_) + double(tickJ_) / double(ticksInStep_) : 1e300;
        const bool useTick = haveTick && tickPos < stepPos;
        const double pos = useTick ? tickPos : stepPos;
        int s = sampleOf(g, pos);
        // a step just before the block (continuity) plays on its first sample; nothing earlier than the segment's start
        if (s >= g.s1) { ++curSeg_; continue; }          // the jump at a loop's end drops what is left of the old step
        if (useTick) {
            e = ClockEvent{ClockEvent::Tick, s, curStep_, tickJ_};
            ++tickJ_;
            return true;
        }
        e = ClockEvent{ClockEvent::Step, s, nextStep_, 0};
        curStep_ = nextStep_;
        ++nextStep_;
        tickJ_ = 0;
        return true;
    }
}

inline void StepClock::end() {
    if (!in_.playing) return;
    const Seg& g = seg_[nSeg_ - 1];
    predX_ = g.x0 + double(g.s1 - g.s0) / sps_;
    havePred_ = true;
    if (in_.free) free_ = predX_;               // free running: the position is ours; `free_` is in steps
}

} // namespace hb
