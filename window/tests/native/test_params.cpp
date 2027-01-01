// test_params.cpp - the params of a run (header, "params"): the same numbers in every phase and for the whole run, a trap outside the list, the log and the state hash
// that hold them, every kind of difference refused before anything is played, runs with different lists in turns, damaged logs. The vectors are in test_vectors.cpp.
#include "test_util.hpp"

#include <cstring>

using namespace ewt;

namespace {
using List = std::vector<int64_t>;
const char kSum[] = R"(global seen: i64;
@entry fn e() { for (let mut i: i64 = 0; i < params(); i += 1) { seen = seen * 7 + param(i); } }
@on_step fn t() {
    let n = params();
    let mut now: i64 = 0;
    for (let mut i: i64 = 0; i < n; i += 1) { now = now * 7 + param(i); }
    result(0, now == seen ? step() : -1);
    result(1, n);
    if (n > 0) { result(2, param((step() - 1) % n) >> 12); }
    if (key(KEY_ESCAPE)) { finish(1); }
}
@on_draw fn d() { cls(param(params() - 1)); rect(param(0), params(), 1, 1); })";

EwRun* replay(const std::string& src, uint32_t seed, const List& params, const std::vector<uint8_t>& log, const EwLimits* limits = nullptr) {
    return ew_replay(reinterpret_cast<const uint8_t*>(src.data()), uint32_t(src.size()), seed, limits, log.data(), uint32_t(log.size()), EW_RECORD, params.data(), uint32_t(params.size()));
}
int reason_of(const std::string& src, uint32_t seed, const List& params, const std::vector<uint8_t>& log, const EwLimits* limits = nullptr) {
    EwRun* r = replay(src, seed, params, log, limits);
    const int got = ew_reason(r);
    CHECK_MSG(got != EW_R_PARAMS || (ew_steps(r) == 0 && ew_status(r) == EW_NOT_STARTED && ew_units_run(r) == 0), "a list that differs: nothing may have been played");
    ew_destroy(r);
    return got;
}
std::vector<uint8_t> played(const std::string& src, uint32_t seed, const List& params, int steps = 30) {
    Game g(src, seed, EW_RECORD, nullptr, params);
    for (int i = 1; i < steps; ++i) { EwInput in = blank(); in.mouse_x = int16_t(i * 3); g.step(&in); }
    const EwInput end = with_key(41);
    CHECK_EQ(g.step(&end), (int)EW_FINISHED);
    return g.log();
}
uint64_t g_rng = 0x1234567890abcdefull;
uint32_t rnd32() { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return uint32_t(g_rng >> 16); }
}  // namespace

EW_TEST(params_are_the_same_in_every_phase) {
    for (const List& list : {List{}, List{5}, List{3, -1, INT64_MIN, INT64_MAX, 0, 9007199254740993}, List(kMaxParams, 77)}) {
        Game g(kSum, 1, 0, nullptr, list);
        for (int i = 1; i <= 20; ++i) {
            CHECK_EQ(g.step(), (int)EW_RUNNING);
            CHECK_EQ(g.result(0), (int64_t)i);
            CHECK_EQ(g.result(1), (int64_t)list.size());
            if (!list.empty()) CHECK_EQ(g.result(2), list[size_t(i - 1) % list.size()] >> 12);
            CHECK_EQ(ew_draw(g.run, 0, 640, 360), list.empty() ? 1 : 0);      // (no params: param(-1) traps, and only the picture is lost)
        }
    }
    // one more than there may be: refused like a limit outside its range, by both
    const List much(kMaxParams + 1, 1);
    Game g(kSum, 1, 0, nullptr, much);
    CHECK_EQ(g.status(), (int)EW_NOT_STARTED);
    CHECK_EQ(g.diag(), std::string("load\t0\t0\t4097 params, and a run has at most 4096\n"));
    CHECK_EQ(reason_of(kSum, 1, much, played(kSum, 1, {1})), (int)EW_R_COMPILE);
}

EW_TEST(param_outside_the_list_traps) {
    auto said = [](const std::string& at, const List& list) {
        Game g(step_game("", "\nresult(0, param(" + at + "));"), 1, 0, nullptr, list);
        g.step();
        return std::to_string(g.status()) + " " + g.diag();
    };
    CHECK_EQ(said("step()", {1, 2, 3}), std::string("0 "));
    CHECK_EQ(said("step() + 2", {1, 2, 3}), std::string("2 trap\t3\t11\t@on_step: illegal instruction: param(3): the run has 3 params, numbers 0 to 2\n"));
    CHECK_EQ(said("-step()", {1, 2, 3}), std::string("2 trap\t3\t11\t@on_step: illegal instruction: param(-1): the run has 3 params, numbers 0 to 2\n"));
    CHECK_EQ(said("step()", {1}), std::string("2 trap\t3\t11\t@on_step: illegal instruction: param(1): the run has 1 param, number 0\n"));
    CHECK_EQ(said("step() - 1", {}), std::string("2 trap\t3\t11\t@on_step: illegal instruction: param(0): the run has 0 params\n"));
    CHECK(said("1 << 32", {1, 2, 3}).find("param(4294967296): the run has 3 params") != std::string::npos);
    CHECK(said("1 << 63", {1, 2, 3}).find("param(-9223372036854775808): the run has 3 params") != std::string::npos);
    ew_test_fault("param_anywhere", true);
    const std::string open = said("step() + 2", {1, 2, 3});
    ew_test_fault_clear();
    CHECK_MSG(open == "0 ", "control: without the look at the list there is no trap");
}

// what the log is: the same as for a run without params, but for the count and the numbers behind the head
EW_TEST(params_in_the_log) {
    const List list = {3, -1, INT64_MIN, 9007199254740993};
    const std::vector<uint8_t> with = played(kSum, 5, list), without = played(kSum, 5, {});
    CHECK_EQ(with.size(), without.size() + 8 * list.size());
    CHECK_EQ((int)with[EW_L_PARAMS], 4);
    CHECK(std::equal(with.begin(), with.begin() + EW_L_PARAMS, without.begin()));
    for (size_t i = 0; i < list.size(); ++i) { int64_t v; std::memcpy(&v, with.data() + kLogHead + 8 * i, 8); CHECK_EQ(v, list[i]); }
    CHECK(std::equal(with.begin() + long(kLogHead + 8 * list.size()), with.end(), without.begin() + long(kLogHead)));
    // they count towards log_bytes: the same room for the steps is left, or none at all
    EwLimits l = kDefaultLimits;
    for (const uint32_t room : {0u, 1u, 7u}) {
        l.log_bytes = uint32_t(kLogHead + 8 * list.size() + room);
        Game g(kSum, 5, EW_RECORD, &l, list);
        int n = 0;
        for (; n < 30 && g.status() == EW_RUNNING; ++n) { EwInput in = blank(); in.mouse_x = int16_t(n + 1); g.step(&in); }
        CHECK_EQ(g.status(), (int)EW_LOG_LIMIT);
        CHECK(g.log().size() <= l.log_bytes && ew_steps(g.run) == room / 3);
    }
    l.log_bytes = uint32_t(with.size());
    CHECK_EQ(reason_of(kSum, 5, list, with, &l), (int)EW_OK);
    l.log_bytes -= 1;
    CHECK_EQ(reason_of(kSum, 5, list, with, &l), (int)EW_R_TOO_BIG);
}

EW_TEST(params_that_differ_are_refused_before_anything_is_played) {
    const List list = {3, -1, INT64_MIN, 9007199254740993, 0, 0, 12};
    const std::vector<uint8_t> log = played(kSum, 9, list);
    CHECK_EQ(reason_of(kSum, 9, list, log), (int)EW_OK);
    std::vector<List> others = {{}, {3}, List(list.begin(), list.end() - 1), {-1, 3, INT64_MIN, 9007199254740993, 0, 0, 12}, List(kMaxParams, 3)};
    others.push_back(list); others.back().push_back(0);
    for (size_t i = 0; i < list.size(); ++i) for (int b = 0; b < 64; ++b) { others.push_back(list); others.back()[i] = int64_t(uint64_t(list[i]) ^ uint64_t(1) << b); }
    auto taken = [&] { int n = 0; for (const List& o : others) if (reason_of(kSum, 9, o, log) != EW_R_PARAMS) ++n; return n; };
    CHECK_EQ(taken(), 0);
    CHECK_EQ(reason_of(kSum, 8, {}, log), (int)EW_R_SEED);          // what comes before them in the order
    CHECK_EQ(reason_of(std::string(kSum) + " ", 9, {}, log), (int)EW_R_SOURCE);
    ew_test_fault("params_unseen", true);
    const int open = taken();
    ew_test_fault_clear();
    CHECK_MSG(open > 0, "control: a replay that does not compare them");
}

// two lists that lead to the same globals are two states all the same; without params the hash is that of a game that was never told of them
EW_TEST(params_in_the_state_hash) {
    const std::string src = step_game("global n: i64;", "n += param(0);");
    auto hash = [&](const List& list) { Game g(src, 1, 0, nullptr, list); g.steps(3); return g.hash(); };
    auto differ = [&] { return hash({5, 1}) != hash({5, 2}) && hash({5, 1}) != hash({5}) && hash({5, 1, 2}) != hash({5, 2, 1}); };
    CHECK(differ());
    CHECK_EQ(hash({5, 1}), hash({5, 1}));
    ew_test_fault("hash_no_params", true);
    const bool open = differ();
    ew_test_fault_clear();
    CHECK_MSG(!open, "control: a hash without them does not tell the lists apart");
}

EW_TEST(params_of_runs_in_turns) {
    const List lists[] = {{1, 2, 3}, {}, {-5}, List(40, 9), {1, 2, 4}};
    auto wrong = [&] {
        Game g[5];
        for (int i = 0; i < 5; ++i) g[i].start(kSum, 1, 0, nullptr, lists[i]);
        for (int s = 1; s <= 30; ++s)
            for (int i = 0; i < 5; ++i) {
                g[i].step();
                if (s % 3 == i % 3) ew_draw(g[i].run, 0, 640, 360);
                if (g[i].result(0) != s || g[i].result(1) != int64_t(lists[i].size())) return true;
            }
        return false;
    };
    CHECK(!wrong());
    ew_test_fault("params_shared", true);
    const bool found = wrong();
    ew_test_fault_clear();
    CHECK_MSG(found, "control: one place for the params of all runs");
}

// damage to the head, the numbers and the body of a log with params: a reason of the core, nothing read past the end (the sanitizers look), and what is taken is written again byte for byte
EW_TEST(params_damaged_logs) {
    const List list = {3, -1, INT64_MIN, 9007199254740993, 0, 0, 12};
    const std::vector<uint8_t> good = played(kSum, 9, list, 50);
    const char* e = std::getenv("EW_FUZZ_N");
    const int n = e ? std::atoi(e) : 6000;
    int refused = 0, taken = 0, by_params = 0;
    for (int i = 0; i < n; ++i) {
        std::vector<uint8_t> log = good;
        const size_t from = i % 3 == 0 ? 0 : i % 3 == 1 ? EW_L_PARAMS : kLogHead, to = i % 3 == 2 ? log.size() : kLogHead + 8 * list.size();
        switch (rnd32() % 5) {
            case 0: log[from + rnd32() % (to - from)] ^= uint8_t(1u << (rnd32() % 8)); break;
            case 1: log[from + rnd32() % (to - from)] = uint8_t(rnd32()); break;
            case 2: log.resize(rnd32() % (log.size() + 1)); break;
            case 3: { const uint32_t c = rnd32() % 3 ? rnd32() % 12 : rnd32(); std::memcpy(log.data() + EW_L_PARAMS, &c, 4); break; }
            default: {      // another count with a body that says it fits
                const uint32_t c = rnd32() % 12, body = uint32_t(log.size() - kLogHead) - std::min<uint32_t>(uint32_t(log.size() - kLogHead), 8 * c);
                std::memcpy(log.data() + EW_L_PARAMS, &c, 4); std::memcpy(log.data() + EW_L_BODY, &body, 4);
            }
        }
        EwRun* r = replay(kSum, 9, list, log);
        const int why = ew_reason(r);
        CHECK(why >= 0 && (why <= EW_R_WORK || why == EW_R_PARAMS));
        if (why == EW_OK || why == EW_R_NOT_FINISHED) {
            uint32_t k = 0; const uint8_t* again = ew_log(r, &k);
            CHECK_MSG(k == log.size() && std::memcmp(again, log.data(), k) == 0, "a log that is taken is written again byte for byte");
            CHECK(std::equal(log.begin(), log.begin() + long(kLogHead + 8 * list.size()), good.begin()) || log[EW_L_STEPS] != good[EW_L_STEPS] || log[EW_L_BODY] != good[EW_L_BODY]);
            ++taken;
        } else ++refused;
        by_params += why == EW_R_PARAMS;
        ew_destroy(r);
    }
    CHECK(refused > n / 2 && by_params > n / 20);
    std::printf("     %d damaged logs with params: %d refused (%d as PARAMS), %d taken\n", n, refused, by_params, taken);
}

// the caller's list may go or change once start or replay has begun it
EW_TEST(params_are_copied) {
    List list = {4, 5, 6};
    const std::string src = kSum;
    EwRun* r = ew_start(reinterpret_cast<const uint8_t*>(src.data()), uint32_t(src.size()), 1, nullptr, 0, list.data(), 3);
    list.assign(3, -1);
    for (int i = 1; i <= 9; ++i) { ew_step(r); CHECK_EQ(ew_results(r)[0], (int64_t)i); }
    ew_destroy(r);
}
