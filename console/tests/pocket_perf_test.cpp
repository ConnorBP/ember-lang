// pocket_perf_test - the EMBER_POCKET_PERF line formats and the catch-up backlog clamp (console/native/pocket_perf.hpp,
// docs/planning/plan_CONSOLE_JIT.md section 7 and D7). SDL-free; runs under QEMU too.
#include "pocket_perf.hpp"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

using namespace ember::pocket;

static int g_fail = 0, g_checks = 0;
static void check(bool ok, const std::string& what) {
    ++g_checks;
    if (!ok) { ++g_fail; std::printf("FAIL %s\n", what.c_str()); }
}
static void check_eq(const std::string& got, const std::string& want, const std::string& what) {
    ++g_checks;
    if (got != want) { ++g_fail; std::printf("FAIL %s\n  got:  %s\n  want: %s\n", what.c_str(), got.c_str(), want.c_str()); }
}

int main() {
    // ---- the two line formats, exact (field order, decimals) ----
    {
        PerfStats s;
        s.add_tick(2.0, 100);
        s.add_tick(4.0, 200);
        s.add_tick(16.7, 300);    // exactly one 60 Hz frame: not slow
        s.add_tick(16.71, 400);   // over it: slow
        s.add_frame(1, 0.5, 1.0);
        s.add_frame(2, 1.5, 3.0);
        s.skipped += 1;           // one of the two showed the picture before again
        check_eq(s.take_second(3, 12.9, "jit-x64"),
                 "PERF t=3 ticks=4 tick_ms=9.85/16.71 slow=1 units=250/400 steps_frame=1.50/2 draw_ms=1.00/1.50 present_ms=2.0/3.0 "
                 "frames=2 backlog_ms=12 backend=jit-x64 show_ms=3.00/4.50 vox_ms=0.00/0.00 skipped=1",
                 "PERF line");
        // The second's counters reset; the summary window does not.
        check_eq(s.take_second(4, 0.0, "interp"),
                 "PERF t=4 ticks=0 tick_ms=0.00/0.00 slow=0 units=0/0 steps_frame=0.00/0 draw_ms=0.00/0.00 present_ms=0.0/0.0 "
                 "frames=0 backlog_ms=0 backend=interp show_ms=0.00/0.00 vox_ms=0.00/0.00 skipped=0",
                 "PERF line after the counters reset");
        check_eq(s.take_summary(4, "jit-arm64"),
                 "PERF_SUMMARY t=4 ticks=4 tick_ms_p50=16.70 tick_ms_p99=16.71 tick_ms_p999=16.7 tick_ms_max=16.7 slow=1 backend=jit-arm64",
                 "PERF_SUMMARY covers every tick since the last summary");
        check_eq(s.take_summary(5, "jit-x64"),
                 "PERF_SUMMARY t=5 ticks=0 tick_ms_p50=0.00 tick_ms_p99=0.00 tick_ms_p999=0.0 tick_ms_max=0.0 slow=0 backend=jit-x64",
                 "PERF_SUMMARY after a summary starts empty");
    }
    check(std::string(perf_backend_name(1)) == "jit-x64" && std::string(perf_backend_name(2)) == "jit-arm64" &&
              std::string(perf_backend_name(0)) == "interp",
          "backend names from ec_stat(16)");
    check(perf_backend_name(2, 2) == "jit-arm64 level=2" && perf_backend_name(1, 0) == "jit-x64 level=0" &&
              perf_backend_name(2, 3) == "jit-arm64 level=custom" && perf_backend_name(0, 2) == "interp",
          "backend names with the code generation level");
    check(backend_line_name(2, 1) == "jit-arm64 level 1" && backend_line_name(1, 2) == "jit-x64 level 2" && backend_line_name(0, 0) == "interp",
          "the backend line's wording with the level");
    {
        PerfStats s;
        s.add_tick(1.0, 1);
        check_eq(s.take_summary(1, perf_backend_name(2, 2).c_str()),
                 "PERF_SUMMARY t=1 ticks=1 tick_ms_p50=1.00 tick_ms_p99=1.00 tick_ms_p999=1.0 tick_ms_max=1.0 slow=0 backend=jit-arm64 level=2",
                 "the level follows backend= in the PERF line");
    }
    {   // the percentile rule: index min(n - 1, size_t(q * n)) of the sorted values (console_run's rule)
        PerfStats s;
        for (int i = 1; i <= 100; ++i) s.add_tick(double(i), 1);
        check_eq(s.take_summary(1, "interp"),
                 "PERF_SUMMARY t=1 ticks=100 tick_ms_p50=51.00 tick_ms_p99=100.00 tick_ms_p999=100.0 tick_ms_max=100.0 slow=84 backend=interp",
                 "percentiles of 1..100 ms");
    }

    // ---- D7: the backlog clamp ----
    {
        double accum = 0.2;
        clamp_backlog(accum, 1.0 / 60.0);
        check(accum == 1.0 / 60.0, "clamp_backlog caps a big backlog at one tick");
        accum = 0.005;
        clamp_backlog(accum, 1.0 / 60.0);
        check(accum == 0.005, "clamp_backlog leaves a small backlog alone");
    }
    {   // a cart at 60 ms/tick for 20 frames, then 1 ms/tick for 20 frames
        std::vector<double> cost(20, 60.0);
        cost.insert(cost.end(), 20, 1.0);
        const std::vector<int> clamped = simulate_catch_up(cost, true);
        const std::vector<int> unclamped = simulate_catch_up(cost, false);
        // Frame 20 is the first cheap frame and still sees the last expensive frame's dt; judge the ones after it.
        int clamped_max = 0, unclamped_max = 0;
        for (size_t i = 22; i < cost.size(); ++i) {
            clamped_max = std::max(clamped_max, clamped[i]);
            unclamped_max = std::max(unclamped_max, unclamped[i]);
        }
        check(clamped_max <= 1, "clamped: no cheap frame runs more than 1 tick (max " + std::to_string(clamped_max) + ")");
        check(unclamped_max == 4, "unclamped: a cheap frame replays the backlog at 4 ticks (max " + std::to_string(unclamped_max) + ")");
        int clamped_total = 0, unclamped_total = 0;
        for (int v : clamped) clamped_total += v;
        for (int v : unclamped) unclamped_total += v;
        check(clamped_total < unclamped_total, "the clamp drops fast-forward ticks (" + std::to_string(clamped_total) + " < " +
                                                  std::to_string(unclamped_total) + ")");
        for (int v : clamped) check(v <= 4, "never more than 4 ticks a frame");
    }
    std::printf("pocket_perf_test: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
