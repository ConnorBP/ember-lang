// test_log.cpp - T6 of the plan (native part): the bad logs, random byte changes and random bytes (a reason or a result, no crash, no hang, and what is accepted is
// written again byte for byte), the records ew_step refuses, the limits of a log, a log of a run that trapped.
#include "test_util.hpp"

#include <chrono>
#include <cstring>

using namespace ewt;

namespace {
struct Base { std::string source; std::vector<uint8_t> log[2]; uint32_t seed[2]; bool load(); };
bool Base::load() {
    source = read_file(g_window_dir + "/tests/contract/contract_game.ember");
    const std::string text = read_file(g_window_dir + "/tests/contract/vectors.txt");
    int n = 0;
    for (const std::string& l : split(text, '\n')) {
        const auto f = split(l, '\t');
        if (f.size() > 3 && f[0] == "good" && n < 2) { seed[n] = uint32_t(std::stoul(f[2])); log[n++] = from_hex(f[3]); }
    }
    return n == 2 && !source.empty();
}
uint64_t g_rng = 88172645463325252ull;
uint32_t rnd32() { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return uint32_t(g_rng >> 16); }
int fuzz_count() { const char* e = std::getenv("EW_FUZZ_N"); return e ? std::atoi(e) : 6000; }

// replay `log` (the engine hash natively is the vectors'); true when it was refused or played without a crash, and a log that was
// accepted (finished, or all steps played) is written again byte for byte
bool core_reason(int r) { return (r >= 0 && r <= EW_R_WORK) || r == EW_R_PARAMS; }
struct Replayed { int reason = -1; bool roundtrip = true; };
Replayed replay_checked(const Base& b, uint32_t seed, const std::vector<uint8_t>& log, const EwLimits* limits = nullptr) {
    Replayed out;
    EwRun* r = ew_replay(reinterpret_cast<const uint8_t*>(b.source.data()), uint32_t(b.source.size()), seed, limits, log.data(), uint32_t(log.size()), EW_RECORD);
    if (!r) return out;
    out.reason = ew_reason(r);
    if (out.reason == EW_OK || out.reason == EW_R_NOT_FINISHED) {
        uint32_t n = 0;
        const uint8_t* w = ew_log(r, &n);
        out.roundtrip = w && n == log.size() && std::memcmp(w, log.data(), n) == 0;
    }
    ew_destroy(r);
    return out;
}
}  // namespace

EW_TEST(log_random_byte_changes) {
    Base b; CHECK(b.load());
    const auto t0 = std::chrono::steady_clock::now();
    int refused = 0, accepted = 0;
    const int n = fuzz_count();
    for (int i = 0; i < n; ++i) {
        const int which = int(rnd32() % 2);
        std::vector<uint8_t> log = b.log[which];
        const int kind = int(rnd32() % 6);
        if (kind == 0) log[rnd32() % log.size()] ^= uint8_t(1u << (rnd32() % 8));
        else if (kind == 1) log[rnd32() % log.size()] = uint8_t(rnd32());
        else if (kind == 2) log.resize(rnd32() % (log.size() + 1));
        else if (kind == 3) { const size_t at = rnd32() % (log.size() + 1); log.insert(log.begin() + long(at), uint8_t(rnd32())); }
        else if (kind == 4) { if (log.size() > kLogHead) log.erase(log.begin() + long(kLogHead + rnd32() % (log.size() - kLogHead))); }
        else { for (int k = 0; k < 4; ++k) log[kLogHead + rnd32() % (log.size() - kLogHead)] = uint8_t(rnd32()); }
        const Replayed r = replay_checked(b, b.seed[which], log);
        CHECK_MSG(r.reason >= 0 && core_reason(r.reason), "a reason of the core");
        CHECK_MSG(r.roundtrip, "a log that was accepted is not written again byte for byte");
        (r.reason == EW_OK ? accepted : refused)++;
    }
    CHECK(refused > n / 2);
    const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("     %d changed logs, %d refused, %d accepted, %.2f s\n", n, refused, accepted, sec);
}

EW_TEST(log_random_bytes) {
    Base b; CHECK(b.load());
    const int n = fuzz_count() / 2;
    for (int i = 0; i < n; ++i) {
        std::vector<uint8_t> log(rnd32() % 400);
        for (auto& x : log) x = uint8_t(rnd32());
        if (i % 2 && log.size() >= kLogHead) {            // a right head with a body of noise: the reader of the body is what is looked at
            std::memcpy(log.data(), b.log[0].data(), kLogHead);
            const uint32_t body = uint32_t(log.size() - kLogHead), steps = rnd32() % 40;
            std::memcpy(log.data() + EW_L_BODY, &body, 4); std::memcpy(log.data() + EW_L_STEPS, &steps, 4);
        }
        const Replayed r = replay_checked(b, 12345, log);
        CHECK_MSG(r.reason >= 1 && core_reason(r.reason), "random bytes are never a run");
        CHECK(r.roundtrip);
    }
}

// a log in which two repeats follow each other: the reader that does not know the rule takes it, and writes it down differently
EW_TEST(log_two_repeats_control) {
    Base b; CHECK(b.load());
    std::vector<uint8_t> log(b.log[0].begin(), b.log[0].begin() + kLogHead);
    const uint32_t steps = 2, body = 2;
    std::memcpy(log.data() + EW_L_STEPS, &steps, 4); std::memcpy(log.data() + EW_L_BODY, &body, 4);
    log.push_back(0x80); log.push_back(0x80);
    Replayed r = replay_checked(b, 12345, log);
    CHECK_EQ(r.reason, (int)EW_R_CODING);
    ew_test_fault("no_repeat_rule", true);
    r = replay_checked(b, 12345, log);
    ew_test_fault_clear();
    CHECK_MSG(r.reason == EW_R_NOT_FINISHED && !r.roundtrip, "without the check the log is accepted and not written again as it was");
}

EW_TEST(log_limits_and_engine) {
    Base b; CHECK(b.load());
    EwLimits l = kDefaultLimits;
    l.log_bytes = kLogHead;
    CHECK_EQ(replay_checked(b, b.seed[0], b.log[0], &l).reason, (int)EW_R_TOO_BIG);
    l = kDefaultLimits; l.steps = 10;                     // the short log has 11 steps
    CHECK_EQ(replay_checked(b, b.seed[0], b.log[0], &l).reason, (int)EW_R_STEP_LIMIT);
    l = kDefaultLimits; l.depth = 255;
    CHECK_EQ(replay_checked(b, b.seed[0], b.log[0], &l).reason, (int)EW_R_LIMITS);
    l = kDefaultLimits; l.work_run = 5;                   // out of range: the start is refused
    CHECK_EQ(replay_checked(b, b.seed[0], b.log[0], &l).reason, (int)EW_R_COMPILE);
    std::vector<uint8_t> log = b.log[0];
    log[EW_L_ENGINE + 3] ^= 1;
    CHECK_EQ(replay_checked(b, b.seed[0], log).reason, (int)EW_R_ENGINE);
    EwRun* r = ew_replay(reinterpret_cast<const uint8_t*>(b.source.data()), uint32_t(b.source.size()), b.seed[0], nullptr, log.data(), uint32_t(log.size()), EW_ANY_ENGINE);
    CHECK_EQ(ew_reason(r), (int)EW_OK);
    ew_destroy(r);
    CHECK_EQ(replay_checked(b, b.seed[0] + 1, b.log[0]).reason, (int)EW_R_SEED);
    EwRun* none = ew_replay(reinterpret_cast<const uint8_t*>(b.source.data()), uint32_t(b.source.size()), b.seed[0], nullptr, nullptr, 0, 0);
    CHECK_EQ(ew_reason(none), (int)EW_R_SHORT);
    CHECK_EQ(ew_status(none), (int)EW_NOT_STARTED);
    CHECK_EQ(ew_steps(none), 0u);
    for (int i = 0; i < 16; ++i) CHECK_EQ(ew_results(none)[i], (int64_t)0);
    ew_destroy(none);
}

EW_TEST(log_of_a_run_that_trapped_and_the_replay_of_it) {
    const std::string src = step_game("", "if (step() == 3) { let z: i64 = 0; result(0, 7 / z); } result(1, step());");
    Game g(src, 5, EW_RECORD);
    CHECK_EQ(g.steps(10), (int)EW_TRAPPED);
    CHECK_EQ(ew_steps(g.run), 3u);
    CHECK_EQ(g.step(), (int)EW_RUN_IS_OVER);
    uint32_t n = 0; const uint8_t* log = ew_log(g.run, &n);
    CHECK_EQ(n, kLogHead + 1u);                               // the step that trapped is in the log: three equal steps are one repeat (a count of 3)
    std::vector<uint8_t> copy(log, log + n);
    EwRun* r = ew_replay(reinterpret_cast<const uint8_t*>(src.data()), uint32_t(src.size()), 5, nullptr, copy.data(), n, 0);
    CHECK_EQ(ew_reason(r), (int)EW_R_TRAP);
    CHECK_EQ(ew_steps(r), 3u);
    CHECK_EQ(ew_status(r), (int)EW_TRAPPED);
    CHECK_EQ(ew_state_hash(r), g.hash());
    ew_destroy(r);
}

EW_TEST(step_refuses_records_that_do_not_belong) {
    Game g(step_game("global n: i64 = 0;", "n += 1; result(0, n); result(1, mouse_x());"), 1, EW_RECORD);
    CHECK_EQ(g.status(), (int)EW_RUNNING);
    const uint64_t h0 = g.hash();
    auto bad = [&](const char* what, EwInput in) {
        const int s = g.step(&in);
        CHECK_MSG(s == EW_BAD_INPUT, what);
        CHECK_MSG(ew_steps(g.run) == 0 && g.hash() == h0, std::string(what) + ": nothing may have happened");
    };
    EwInput in = blank(); in.keys[0] = 1;                       bad("key 0", in);
    in = blank(); in.keys[1] = 1u << (43 - 32);                 bad("key 43 (Tab)", in);
    in = blank(); in.keys[3] = 1u << 31;                        bad("key 127", in);
    in = blank(); in.buttons = 32;                              bad("button 5", in);
    in = blank(); in.flags = 4;                                 bad("flag 4", in);
    in = blank(); in.zero = 1;                                  bad("zero", in);
    in = blank(); in.wheel = -128;                              bad("wheel -128", in);
    in = blank(); in.mouse_x = -32768;                          bad("mouse -32768", in);
    in = blank(); in.mouse_x = 2561;                            bad("beyond 4 w in fit mode", in);        // the view is 640 x 360: 4 * 640 = 2560, 4 * 360 = 1440
    in = blank(); in.mouse_y = 1441;                            bad("beyond 4 h", in);
    in = blank(); in.mouse_y = 1440; in.mouse_x = -2560;
    CHECK_EQ(g.step(&in), (int)EW_RUNNING);                      // the edge itself is in the view
    CHECK_EQ(g.result(1), (int64_t)-2560);
    ew_test_fault("no_input_check", true);
    in = blank(); in.zero = 1;
    const int taken = g.step(&in);
    ew_test_fault_clear();
    CHECK_MSG(taken == EW_RUNNING, "control: without the check the record is taken");
}

EW_TEST(expand_mode_takes_the_whole_range) {
    Game g("@entry fn e() { view(100, 100, VIEW_EXPAND); }\n@on_step fn s() { result(0, mouse_x()); }");
    EwInput in = blank(); in.mouse_x = 32767; in.mouse_y = -32767;
    CHECK_EQ(g.step(&in), (int)EW_RUNNING);
    CHECK_EQ(g.result(0), (int64_t)32767);
}

EW_TEST(log_limit_and_step_limit) {
    EwLimits l = kDefaultLimits;
    l.log_bytes = kLogHead + 4;
    Game g(step_game("", "result(0, mouse_x());"), 1, EW_RECORD, &l);
    EwInput in = blank();
    int moved = 0;
    for (int i = 0; i < 10 && g.status() == EW_RUNNING; ++i) { in.mouse_x = int16_t(i * 7); in.mouse_y = int16_t(i * 5); if (g.step(&in) >= 0) ++moved; }
    CHECK_EQ(g.status(), (int)EW_LOG_LIMIT);
    CHECK_EQ(ew_steps(g.run), (uint32_t)moved - 1);              // the step asked for when the log was full was not played
    uint32_t n = 0; ew_log(g.run, &n);
    CHECK(n <= kLogHead + 4);
    CHECK_EQ(g.step(), (int)EW_RUN_IS_OVER);
    // steps
    l = kDefaultLimits; l.steps = 3;
    Game h(step_game("", "result(0, step());"), 1, 0, &l);
    CHECK_EQ(h.step(), (int)EW_RUNNING); CHECK_EQ(h.step(), (int)EW_RUNNING);
    CHECK_EQ(h.step(), (int)EW_STEP_LIMIT);
    CHECK_EQ(h.step(), (int)EW_RUN_IS_OVER);
    // a finish in the last step wins over the limit
    Game f(step_game("", "if (step() == 3) { finish(1); }"), 1, 0, &l);
    f.steps(3);
    CHECK_EQ(f.status(), (int)EW_FINISHED);
}
