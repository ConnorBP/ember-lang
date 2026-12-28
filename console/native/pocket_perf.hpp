// console/native/pocket_perf.hpp - EMBER_POCKET_PERF=1 timing lines and the catch-up backlog clamp
// (docs/planning/plan_CONSOLE_JIT.md section 7 and D7). SDL-free and header-only so the formats and the clamp are unit tested.
//
//   PERF t=<s> ticks=N tick_ms=mean/max slow=N units=mean/max steps_frame=mean/max draw_ms=mean/max present_ms=mean/max
//        frames=N backlog_ms=N backend=jit-x64|jit-arm64|interp show_ms=mean/max vox_ms=mean/max skipped=N      (once per wall second)
//   show_ms is the cost of showing the picture apart from the tick (shell compose + present, per frame); vox_ms is the time the
//   cart spent inside vox_draw per tick (it is part of tick_ms). skipped counts the frames that showed the picture before again, because the shaders'
//   run time limit had slowed the cart to every other picture (shader_pace.hpp): `frames` counts them, too, so a second with skipped > 0 is not a fast one.
//   PERF_SUMMARY t=<s> ticks=N tick_ms_p50 tick_ms_p99 tick_ms_p999 tick_ms_max slow=N backend=...   (every 60 s and at exit)
//
// "slow" counts ticks over 16.7 ms (a 60 Hz frame). tick_ms is the wall time of ec_tick alone.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <string>
#include <vector>

namespace ember::pocket {

constexpr double kSlowTickMs = 16.7;

// The backend name used in the lines, from ec_stat(16): 1 = jit-x64, 2 = jit-arm64, else interp.
inline const char* perf_backend_name(int ec_stat_16) {
    return ec_stat_16 == 1 ? "jit-x64" : ec_stat_16 == 2 ? "jit-arm64" : "interp";
}

// The same with the code generation level (ec_stat(19): 0, 1, 2, 3 = a list of option words) for a JIT module. The PERF lines read
// "backend=jit-arm64 level=2"; the interpreter has no level.
inline std::string perf_backend_name(int ec_stat_16, int level) {
    std::string n = perf_backend_name(ec_stat_16);
    if (ec_stat_16 != 1 && ec_stat_16 != 2) return n;
    return n + " level=" + (level == 3 ? "custom" : std::to_string(level));
}

// The "backend:" line's wording, which the logs and tests grep: "jit-arm64 level 2" (the interpreter's line is written by the caller).
inline std::string backend_line_name(int ec_stat_16, int level) {
    std::string n = perf_backend_name(ec_stat_16);
    if (ec_stat_16 != 1 && ec_stat_16 != 2) return n;
    return n + " level " + (level == 3 ? "custom" : std::to_string(level));
}

struct PerfStats {
    // ---- per-second counters ----
    int ticks = 0, slow = 0, frames = 0, steps_max = 0, units_max = 0, skipped = 0;
    // The picture, apart from the tick: show_ms = the shell's compose + present per frame; vox_ms = the block world's draw inside ticks.
    double show_sum = 0, show_max = 0, vox_sum = 0, vox_max = 0;
    double tick_sum = 0, tick_max = 0, draw_sum = 0, draw_max = 0, present_sum = 0, present_max = 0;
    long long units_sum = 0, steps_sum = 0;
    // ---- the summary window: every tick since the last summary ----
    std::vector<double> window_ms;
    int window_slow = 0;

    void add_tick(double ms, int units) {
        ++ticks;
        tick_sum += ms;
        tick_max = std::max(tick_max, ms);
        if (ms > kSlowTickMs) { ++slow; ++window_slow; }
        units_sum += units;
        units_max = std::max(units_max, units);
        window_ms.push_back(ms);
    }
    void add_vox(double ms) { vox_sum += ms; vox_max = std::max(vox_max, ms); }
    void add_frame(int steps, double draw_ms, double present_ms) {
        ++frames;
        steps_sum += steps;
        steps_max = std::max(steps_max, steps);
        draw_sum += draw_ms;
        draw_max = std::max(draw_max, draw_ms);
        present_sum += present_ms;
        present_max = std::max(present_max, present_ms);
        show_sum += draw_ms + present_ms;
        show_max = std::max(show_max, draw_ms + present_ms);
    }
    // Formats the second's counters (and resets them; the summary window keeps accumulating).
    std::string take_second(int t_sec, double backlog_ms, const char* backend) {
        const double tn = ticks > 0 ? double(ticks) : 1.0, fn = frames > 0 ? double(frames) : 1.0;
        char buf[640];
        std::snprintf(buf, sizeof buf,
                      "PERF t=%d ticks=%d tick_ms=%.2f/%.2f slow=%d units=%d/%d steps_frame=%.2f/%d draw_ms=%.2f/%.2f "
                      "present_ms=%.1f/%.1f frames=%d backlog_ms=%d backend=%s show_ms=%.2f/%.2f vox_ms=%.2f/%.2f skipped=%d",
                      t_sec, ticks, ticks > 0 ? tick_sum / tn : 0.0, tick_max, slow,
                      ticks > 0 ? int(units_sum / ticks) : 0, units_max, frames > 0 ? double(steps_sum) / fn : 0.0, steps_max,
                      frames > 0 ? draw_sum / fn : 0.0, draw_max, frames > 0 ? present_sum / fn : 0.0, present_max, frames,
                      int(backlog_ms), backend, frames > 0 ? show_sum / fn : 0.0, show_max, ticks > 0 ? vox_sum / tn : 0.0, vox_max, skipped);
        ticks = slow = frames = steps_max = units_max = skipped = 0;
        tick_sum = tick_max = draw_sum = draw_max = present_sum = present_max = 0;
        show_sum = show_max = vox_sum = vox_max = 0;
        units_sum = steps_sum = 0;
        return std::string(buf);
    }
    // Formats the summary of every tick since the last summary and resets that window.
    std::string take_summary(int t_sec, const char* backend) {
        std::vector<double> v = window_ms;
        std::sort(v.begin(), v.end());
        auto pct = [&](double q) { return v.empty() ? 0.0 : v[std::min(v.size() - 1, size_t(q * double(v.size())))]; };
        char buf[384];
        std::snprintf(buf, sizeof buf,
                      "PERF_SUMMARY t=%d ticks=%d tick_ms_p50=%.2f tick_ms_p99=%.2f tick_ms_p999=%.1f tick_ms_max=%.1f slow=%d backend=%s",
                      t_sec, int(v.size()), pct(0.5), pct(0.99), pct(0.999), v.empty() ? 0.0 : v.back(), window_slow, backend);
        window_ms.clear();
        window_slow = 0;
        return std::string(buf);
    }
};

// D7: after a frame's tick loop, drop whatever backlog is left beyond one tick. The loop already runs at most 4 ticks a
// frame and caps dt at 0.1 s; without this, a cart that was slow for a while keeps replaying a backlog of fast-forward
// ticks (and queues audio for them) long after it recovered.
inline void clamp_backlog(double& accum, double tick_sec) { accum = std::min(accum, tick_sec); }

// A model of the windowed frame loop (dt cap 0.1 s, at most 4 ticks per frame, optional clamp), for the test: the steps run
// by each frame. Frame k costs tick_cost_ms[k] per tick plus overhead_ms; the next frame's dt is this frame's duration.
inline std::vector<int> simulate_catch_up(const std::vector<double>& tick_cost_ms, bool clamp, double overhead_ms = 2.0) {
    const double tick_sec = 1.0 / 60.0;
    std::vector<int> steps_per_frame;
    double accum = 0.0, dt = tick_sec;
    for (double cost : tick_cost_ms) {
        accum += std::min(dt, 0.1);
        int steps = 0;
        while (accum >= tick_sec && steps < 4) { accum -= tick_sec; ++steps; }
        if (clamp) clamp_backlog(accum, tick_sec);
        steps_per_frame.push_back(steps);
        dt = (double(steps) * cost + overhead_ms) / 1000.0;
    }
    return steps_per_frame;
}

}  // namespace ember::pocket
