// test_state.cpp - T7, T11 and T12 of the plan: a run after another run, after a trap (in a step, in @entry, in drawing), after a compile error, after
// "too many unknown names" and after the memory limit, two runs in turns, all as if each were the only one; sources that hurt the compiler;
// the total of work of a run. The controls put a value in a static variable, take the name budget away and take the check of the total away.
#include "test_util.hpp"

#include <chrono>
#include <cstring>

using namespace ewt;

namespace {
const char* kProbe =
    "struct P { x: i32; ok: bool; f: f32; }\n"
    "global ps: P[3]; global xs: i64[..]; global m: map[u32]i64; global words: map[string]i64; global acc: i64 = 0; global fl: f64 = 1.5;\n"
    "@entry fn e() { view(200, 100, VIEW_FIT); ps[1].x = -4; ps[2].f = 2.5; }\n"
    "@on_step fn s() {\n"
    "  acc += rnd(1000) + step();\n  if (if_key()) { acc += 7; }\n"
    "  if (step() % 3 == 0) { push(xs, rnd(50)); m[(step() % 7) as u32] = acc; }\n"
    "  if (step() == 5) { words[\"five\"] = 5; }\n"
    "  fl = fl * 1.01;\n"
    "  result(0, acc); result(1, len(xs));\n"
    "  if (step() >= 60) { finish(1); }\n"
    "}\n"
    "fn if_key() -> bool { return key(KEY_A); }\n"
    "@on_draw fn d() { cls(0); acc = -1; ps[0].x = rnd(9) as i32; rect(0, 0, 9, 9); }\n";

struct Probe { uint64_t hash = 0, units = 0; int64_t r0 = 0, r1 = 0; int status = -1; uint32_t steps = 0; bool operator==(const Probe& o) const { return hash == o.hash && units == o.units && r0 == o.r0 && r1 == o.r1 && status == o.status && steps == o.steps; } };
Probe probe(uint32_t seed, bool draw = true) {
    Game g(kProbe, seed);
    Probe p;
    if (g.status() != EW_RUNNING) { std::printf("probe does not start: %s\n", g.diag().c_str()); return p; }
    EwInput in = blank();
    int st = EW_RUNNING;
    for (int i = 0; i < 100 && st == EW_RUNNING; ++i) {
        in.keys[0] = (i % 4 == 0) ? 1u << 4 : 0u;
        in.mouse_x = int16_t((i * 13) % 500);
        st = g.step(&in);
        if (draw) ew_draw(g.run, i & 255, 200, 100);
    }
    p.hash = g.hash(); p.units = ew_units_run(g.run); p.r0 = g.result(0); p.r1 = g.result(1); p.status = g.status(); p.steps = ew_steps(g.run);
    return p;
}

std::string unknown_calls(size_t bytes) {
    std::string s;
    for (size_t i = 0; s.size() + 100 < bytes; ++i) s += "fn some_long_function_name_" + std::to_string(i) + "() -> i64 { return some_long_function_nam_" + std::to_string(i) + "x(); }\n";
    return s + "\n@on_step fn t() {  }\n";
}
std::string long_name(size_t bytes) {
    const std::string a((bytes - 100) / 2, 'a');
    return "fn " + a + "b() {}\n@on_step fn t() { c" + a + "(); }\n";
}
}  // namespace

EW_TEST(runs_do_not_touch_each_other) {
    const Probe first = probe(7);
    CHECK_EQ(first.status, (int)EW_FINISHED);
    CHECK(first.hash != 0);
    CHECK(probe(7) == first);                               // after itself
    const Probe other = probe(8);
    CHECK(other.hash != first.hash);                        // the seed counts
    CHECK(probe(7) == first);
    // after a trap in a step, in @entry, in drawing; after a compile error and a refused start
    { Game g("@on_step fn s() { let z: i64 = 0; result(0, 1 / z); }"); g.step(); CHECK_EQ(g.status(), (int)EW_TRAPPED); }
    CHECK(probe(7) == first);
    { Game g("@entry fn e() { let z: i64 = 0; result(0, 1 / z); }\n@on_step fn s() {}"); CHECK_EQ(g.status(), (int)EW_TRAPPED); }
    CHECK(probe(7) == first);
    { Game g("global xs: i64[..];\n@on_step fn s() {}\n@on_draw fn d() { push(xs, 1); }"); g.step(); CHECK_EQ(ew_draw(g.run, 0, 10, 10), 1); }
    CHECK(probe(7) == first);
    { Game g("@on_step fn s() { this does not compile }"); CHECK_EQ(g.status(), (int)EW_NOT_STARTED); }
    CHECK(probe(7) == first);
    { Game g("@on_step fn s() { while (true) { } }"); CHECK_EQ(g.step(), (int)EW_TRAPPED); }       // the work of a step ran out
    CHECK(probe(7) == first);
    // the same after too many unknown names, the memory of the lists, depth
    { Game g(unknown_calls(260000)); CHECK_EQ(g.status(), (int)EW_NOT_STARTED); CHECK(g.diag().find("too many unknown names") != std::string::npos); }
    CHECK(probe(7) == first);
    {
        EwLimits l = kDefaultLimits; l.work_step = 100000000;
        Game g("global xs: i64[..];\n@on_step fn s() { for (let mut i: i64 = 0; i < 3000000; i += 1) { push(xs, i); } }", 1, 0, &l);
        CHECK_EQ(g.step(), (int)EW_TRAPPED);                // 3 million of 8 bytes do not fit the 16 MiB of lists
        CHECK(g.diag().find("trap") != std::string::npos);
    }
    CHECK(probe(7) == first);
    {   // two runs in turns: each as if alone
        Game a(kProbe, 7), b(kProbe, 8);
        EwInput in = blank();
        for (int i = 0; i < 100; ++i) {
            in.keys[0] = (i % 4 == 0) ? 1u << 4 : 0u; in.mouse_x = int16_t((i * 13) % 500);
            if (a.status() == EW_RUNNING) { a.step(&in); ew_draw(a.run, i & 255, 200, 100); }
            if (b.status() == EW_RUNNING) { b.step(&in); ew_draw(b.run, i & 255, 200, 100); }
        }
        CHECK_EQ(a.hash(), first.hash); CHECK_EQ(b.hash(), other.hash);
    }
    // without drawing the same
    CHECK(probe(7, false) == first);
}

EW_TEST(control_a_static_variable_is_found) {
    ew_test_fault("static_leak", true);
    const Probe a = probe(7), b = probe(7);
    ew_test_fault_clear();
    CHECK_MSG(!(a == b), "a value that a run leaves in a static variable must show in the next run");
    CHECK(probe(7) == probe(7));
}

// The memory of the engine and the allowance of the game are two things. A list that needs more than its 16 MiB is a trap, the same on every machine; a list for which
// the engine has no memory (it holds other runs, say) is EW_R_MEMORY, "no verdict": an honest run must not be refused because the server was full.
EW_TEST(a_full_engine_is_no_verdict_on_a_run) {
    const std::string games[3] = {
        "global xs: i64[..];\n@on_step fn s() { push(xs, 1); if (step() == 3) { finish(0); } }",
        "global m: map[i64]i64;\n@on_step fn s() { m[step()] = 1; if (step() == 3) { finish(0); } }",
        "global m: map[i64]string;\n@entry fn e() { m[1] = \"text\"; }\n@on_step fn s() { if (step() == 3) { finish(0); } }"};
    for (const std::string& src : games) {
        Game g(src, 1, EW_RECORD);
        CHECK_EQ(g.steps(3), (int)EW_FINISHED);
        uint32_t n = 0; const uint8_t* p = ew_log(g.run, &n); const std::vector<uint8_t> log(p, p + n);
        auto again = [&](std::string* diag) {
            EwRun* r = ew_replay(reinterpret_cast<const uint8_t*>(src.data()), uint32_t(src.size()), 1, nullptr, log.data(), n, 0);
            uint32_t len = 0; const char* d = ew_diag(r, &len); if (diag) diag->assign(d, len);
            const int why = ew_reason(r); ew_destroy(r); return why;
        };
        std::string diag;
        CHECK_EQ(again(nullptr), (int)EW_OK);
        ew_test_fault("no_list_memory", true);
        CHECK_EQ(again(&diag), (int)EW_R_MEMORY);
        CHECK_MSG(diag.find("internal\t") != std::string::npos && diag.find("out of memory") != std::string::npos && diag.find("may use") == std::string::npos, diag);
        ew_test_fault("no_memory_note", true);                      // the control: not noted, it looks like the game's own fault
        CHECK_EQ(again(nullptr), (int)EW_R_TRAP);
        ew_test_fault_clear();
        CHECK_EQ(again(nullptr), (int)EW_OK);
    }
    // the allowance itself stays a trap of the game
    const std::string greedy = "global xs: i64[..];\n@on_step fn s() { reserve(xs, 3000000); finish(0); }";
    Game g(greedy, 1, EW_RECORD);
    CHECK_EQ(g.step(), (int)EW_TRAPPED);
    CHECK_MSG(g.diag().find("trap\t") == 0 && g.diag().find("16777216 bytes") != std::string::npos, g.diag());
    uint32_t n = 0; const uint8_t* p = ew_log(g.run, &n);
    EwRun* r = ew_replay(reinterpret_cast<const uint8_t*>(greedy.data()), uint32_t(greedy.size()), 1, nullptr, p, n, 0);
    CHECK_EQ(ew_reason(r), (int)EW_R_TRAP);
    ew_destroy(r);
}

// At most 50 lines come back. Warnings may not take the room of what stopped the game: 60 of them used to hide the error, and the trap.
EW_TEST(warnings_do_not_hide_an_error_or_a_trap) {
    std::string warns;
    for (int i = 0; i < 60; ++i) warns += "enum E" + std::to_string(i) + " : u8 { A, B }\nfn w" + std::to_string(i) + "(e: E" + std::to_string(i) + ") { match (e) { E" + std::to_string(i) + "::A => { } } }\n";
    auto count = [](const std::string& d, const char* kind) { int n = 0; for (const std::string& l : split(d, '\n')) n += l.compare(0, std::strlen(kind), kind) == 0 && l[std::strlen(kind)] == '\t'; return n; };
    Game fine(warns + "@on_step fn s() { }");
    CHECK_EQ(fine.status(), (int)EW_RUNNING);
    CHECK_EQ(count(fine.diag(), "warn"), 50);                       // (else this test looks at nothing)
    Game wrong(warns + "@on_step fn s() { let x: i64 = nowhere; }");
    CHECK_EQ(wrong.status(), (int)EW_NOT_STARTED);
    CHECK_EQ(count(wrong.diag(), "sema"), 1); CHECK_EQ(count(wrong.diag(), "warn"), 49);
    CHECK(wrong.diag().find("nowhere") != std::string::npos);
    Game trap(warns + "global a: i64[2];\n@on_step fn s() { a[step() + 1] = 1; }");
    CHECK_EQ(trap.step(), (int)EW_TRAPPED);
    CHECK_EQ(count(trap.diag(), "trap"), 1); CHECK_EQ(count(trap.diag(), "warn"), 49);
    // errors alone: the first 50, in their order
    std::string many = "@on_step fn s() {\n"; for (int i = 0; i < 70; ++i) many += "nothing" + std::to_string(i) + "();\n";
    Game all(many + "}");
    CHECK_EQ(count(all.diag(), "sema"), 50); CHECK(all.diag().find("'nothing0'") != std::string::npos); CHECK(all.diag().find("'nothing69'") == std::string::npos);
    // the only warning stands at the very beginning, or at the end
    for (const bool first : {true, false}) {
        Diag d;
        if (first) d.add("warn", 1, 1, "w");
        for (uint32_t i = 0; i + 1 < kMaxDiagRecords; ++i) d.add("sema", i, 0, "x");
        if (!first) d.add("warn", 1, 1, "w");
        d.add("warn", 2, 2, "w"); d.add("trap", 7, 7, "t"); d.add("trap", 8, 8, "t");
        CHECK_EQ(d.records, kMaxDiagRecords); CHECK_EQ(count(d.text, "warn"), 0); CHECK_EQ(count(d.text, "trap"), 1); CHECK_EQ(count(d.text, "sema"), 49);
    }
    ew_test_fault("warnings_stay", true);                           // the control
    Game hidden(warns + "@on_step fn s() { let x: i64 = nowhere; }");
    ew_test_fault_clear();
    CHECK_EQ(count(hidden.diag(), "sema"), 0);
}

namespace {
// recursion of five kinds, to the depth `n`
std::string recursion(int kind, int n) {
    const std::string N = std::to_string(n);
    switch (kind) {
        case 0: return "fn f(n: i64) -> i64 { if (n <= 0) { return 0; } return 1 + f(n - 1); }\n@on_step fn s() { result(0, f(" + N + ")); }";
        case 1: return "fn a(n: i64) -> i64 { if (n <= 0) { return 0; } return 1 + b(n - 1); }\nfn b(n: i64) -> i64 { if (n <= 0) { return 0; } return 1 + a(n - 1); }\n@on_step fn s() { result(0, a(" + N + ")); }";
        case 2: return "fn f(n: i64) -> i64 { if (n <= 0) { return 0; } let g = &f; return 1 + g(n - 1); }\n@on_step fn s() { result(0, f(" + N + ")); }";
        case 3: return "global depth: i64 = 0;\nfn f(n: i64) { if (n <= 0) { return; } depth += 1; f(n - 1); }\n@on_step fn s() { f(" + N + "); result(0, depth); }";
        default: return "fn f(n: i64, a: i64, b: i64) -> i64 { if (n <= 0) { return a + b; } let mut k: i64[8]; k[n % 8] = n; return f(n - 1, a + k[n % 8], b + 1); }\n@on_step fn s() { result(0, f(" + N + ", 0, 0)); }";
    }
}
}  // namespace

EW_TEST(depth_at_the_greatest_limit) {
    EwLimits l = kDefaultLimits; l.depth = unsigned(kMostLimits.depth);      // 512
    for (int kind = 0; kind < 5; ++kind) {
        for (int round = 0; round < 3; ++round) {                            // warmed up
            Game ok(recursion(kind, 480), 1, 0, &l);
            CHECK_MSG(ok.step() == EW_RUNNING, "kind " + std::to_string(kind) + " at depth 480: " + ok.diag());
        }
        Game too(recursion(kind, 600), 1, 0, &l);
        CHECK_MSG(too.step() == EW_TRAPPED, "kind " + std::to_string(kind) + " at depth 600 must trap, not run");
        CHECK(too.diag().find("trap") != std::string::npos);
    }
    l.depth = 1024;                                                            // out of range: refused
    Game bad(recursion(0, 10), 1, 0, &l);
    CHECK_EQ(bad.status(), (int)EW_NOT_STARTED);
    CHECK(bad.diag().find("depth") != std::string::npos);
}

// ---- T11: sources of others ---------------------------------------------------------------------------------------------------------
EW_TEST(hostile_unknown_calls_and_long_name_at_1_MiB) {
    for (const bool calls : {true, false}) {
        const std::string src = calls ? unknown_calls(1 << 20) : long_name(1 << 20);
        const auto t0 = std::chrono::steady_clock::now();
        Game g(src);
        const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        CHECK_MSG(g.status() == EW_NOT_STARTED || g.status() == EW_RUNNING, "refused or started");
        CHECK_MSG(sec < 15.0, std::string(calls ? "unknown_calls" : "long_name") + " took " + std::to_string(sec) + " s");
        std::printf("     %s at 1 MiB: %.2f s, status %d\n", calls ? "unknown_calls" : "long_name", sec, g.status());
        if (calls) CHECK_MSG(g.diag().find("too many unknown names; it stopped at 'some_long_function_nam_") != std::string::npos, g.diag().substr(0, 300));
        else CHECK(g.status() == EW_NOT_STARTED && !g.diag().empty());
        if (g.status() == EW_RUNNING) g.step();
    }
    CHECK(probe(7).status == EW_FINISHED);
}

EW_TEST(control_without_the_name_budget) {
    const std::string src = unknown_calls(90000);
    {
        Game g(src);
        CHECK(g.diag().find("too many unknown names") != std::string::npos);
    }
    ew_test_fault("no_name_scope", true);
    const auto t0 = std::chrono::steady_clock::now();
    std::string diag;
    { Game g(src); diag = g.diag(); }
    const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    ew_test_fault_clear();
    CHECK_MSG(diag.find("too many unknown names") == std::string::npos, "without the budget every unknown name is looked at");
    std::printf("     without the budget, 90 KB of unknown calls: %.2f s\n", sec);
}

// ---- T12: the work of a whole run ---------------------------------------------------------------------------------------------------
EW_TEST(work_of_a_run) {
    EwLimits l = kDefaultLimits;
    l.work_run = 2000;
    const std::string src = step_game("global n: i64 = 0;", "for (let mut i: i64 = 0; i < 50; i += 1) { n += i; } if (step() == STOP) { finish(4); }");
    auto with_stop = [&](int stop) { std::string s = src; s.replace(s.find("STOP"), 4, std::to_string(stop)); return s; };
    // find the step in which the total reaches the limit
    Game probe_run(with_stop(1000000), 1, 0, &l);
    int reach = 0;
    while (probe_run.status() == EW_RUNNING) { probe_run.step(); ++reach; }
    CHECK_EQ(probe_run.status(), (int)EW_WORK_LIMIT);
    CHECK(reach >= 3 && reach < 100);
    CHECK(ew_units_run(probe_run.run) >= 2000);
    CHECK_EQ(ew_steps(probe_run.run), (uint32_t)reach);
    // a finish in that very step wins
    Game fin(with_stop(reach), 1, 0, &l);
    while (fin.status() == EW_RUNNING) fin.step();
    CHECK_EQ(fin.status(), (int)EW_FINISHED);
    // a replay of a log of idle steps ends with WORK after the step that reaches it
    Game rec(with_stop(1000000), 1, EW_RECORD);               // the default limits: nothing ends the run
    for (int i = 0; i < 200; ++i) rec.step();
    uint32_t n = 0; const uint8_t* log = ew_log(rec.run, &n);
    std::vector<uint8_t> copy(log, log + n);
    const std::string s1 = with_stop(1000000);
    EwRun* r = ew_replay(reinterpret_cast<const uint8_t*>(s1.data()), uint32_t(s1.size()), 1, &l, copy.data(), n, 0);
    CHECK_EQ(ew_reason(r), (int)EW_R_WORK);                   // the limit is the caller's own: a log made with another one is still the same log
    CHECK_EQ(ew_steps(r), (uint32_t)reach);
    ew_destroy(r);
    // the log that finishes at `reach` is a valid finished run
    Game rec2(with_stop(reach), 1, EW_RECORD);
    while (rec2.status() == EW_RUNNING) rec2.step();
    log = ew_log(rec2.run, &n); copy.assign(log, log + n);
    const std::string s2 = with_stop(reach);
    r = ew_replay(reinterpret_cast<const uint8_t*>(s2.data()), uint32_t(s2.size()), 1, &l, copy.data(), n, 0);
    CHECK_EQ(ew_reason(r), (int)EW_OK);
    ew_destroy(r);
    // the control: without the check of the total the run is not ended
    ew_test_fault("no_work_run", true);
    Game c(with_stop(1000000), 1, 0, &l);
    for (int i = 0; i < 200 && c.status() == EW_RUNNING; ++i) c.step();
    const int st = c.status();
    ew_test_fault_clear();
    CHECK_MSG(st == EW_RUNNING, "control: the total of work is what ends the run");
    // @entry counts too
    Game e("@entry fn e() { for (let mut i: i64 = 0; i < 1000; i += 1) { } }\n@on_step fn s() {}", 1, 0, &l);
    CHECK_EQ(e.status(), (int)EW_WORK_LIMIT);
}
