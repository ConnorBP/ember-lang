// jit_call_layout_test.cpp - the native JIT checks the layout of an indirect call (the interpreter's K1).
//
// A function handle that reaches a call site although its target has another parameter / return layout (sema forbids
// it; a hostile host or a forged word can still produce one) must trap BadCallTarget on the JIT as on the interpreter,
// not run the callee on words it reads another way. The probes write the handle global from outside, as a host would.
//
//   * matching handles, lambdas, struct returns still run (no false trap);
//   * every mismatch class traps, with the check; without it (debug::set_jit_layout_check(false)) the probe reaches the
//     callee, which proves the probe is a real one;
//   * the interpreter (ec_set_backend(1)) gives the same verdict for every probe.
#include "ember_console.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace dbg = ember::console::debug;

static int g_fail = 0, g_pass = 0;
static void check(bool c, const std::string& m) {
    if (c) { ++g_pass; return; }
    ++g_fail;
    std::fprintf(stderr, "FAIL: %s\n", m.c_str());
}

static bool g_trace = std::getenv("JCL_TRACE") != nullptr;
static int load(const std::string& src) {
    if (g_trace) std::fprintf(stderr, "load\n");
    char* buf = ec_src_buffer(int(src.size()));
    if (!buf) return -1;
    std::memcpy(buf, src.data(), src.size());
    return ec_load(int(src.size()), 1);
}
static int64_t gi(const char* n) { int64_t v = -999; dbg::read_global_i64(n, &v); return v; }

// One handle global per call shape, each initialised with a function of that shape. A probe overwrites one handle
// with the slot of another function and ticks `which` (the tick calls exactly one of them).
static const char* kSrc =
    "struct Big { a: i64; b: i64; c: i64; }\n"
    "struct Two { x: f64; y: f64; }\n"
    "fn three(a: i64, b: i64, c: i64) -> i64 { return a + b + c; }\n"
    "fn rd(s: i64[], i: i64) -> i64 { return 7; }\n"
    "fn leak(p: i64, l: i64) -> i64 { return 8; }\n"
    "fn peek(s: Big) -> i64 { return 9; }\n"
    "fn one(a: i64) -> i64 { return a + 1; }\n"
    "fn fsum(a: f64, b: f64) -> f64 { return a + b; }\n"
    "fn isum(a: i64, b: i64) -> i64 { return 10; }\n"
    "fn mkbig() -> Big { return Big { a: 1, b: 2, c: 3 }; }\n"
    "fn mktwo() -> Two { return Two { x: 1.0, y: 2.0 }; }\n"
    "fn sl(s: i64[]) -> i64 { return s[1]; }\n"
    "fn sl8(s: u8[]) -> i64 { return 11; }\n"
    "fn gs() -> i64[] { return A[..2]; }\n"
    "fn gs8() -> u8[] { return B8[..3]; }\n"
    "fn gint() -> i64 { return 12; }\n"
    "global H3: fn(i64, i64, i64) -> i64 = &three;\n"
    "global HS: fn(i64[]) -> i64 = &sl;\n"
    "global H1: fn(i64) -> i64 = &one;\n"
    "global H2: fn(i64, i64) -> i64 = &isum;\n"
    "global HF: fn(f64, f64) -> f64 = &fsum;\n"
    "global HB: fn() -> Big = &mkbig;\n"
    "global HT: fn() -> Two = &mktwo;\n"
    "global HG: fn() -> i64[] = &gs;\n"
    "global A: i64[4] = [10, 20, 30, 40];\n"
    "global B8: u8[4] = [1 as u8, 2 as u8, 3 as u8, 4 as u8];\n"
    "global which: i64 = 0; global out: i64 = 0; global fout: f64 = 0.0; global lam: i64 = 0; global ticks: i64 = 0;\n"
    "@on_tick fn tick() {\n"
    "  ticks += 1;\n"
    "  if (which == 0) { let f = H3; out = f(1, 2, 3); }\n"
    "  if (which == 1) { let f = HS; out = f(A[..4]); }\n"
    "  if (which == 2) { let f = H1; out = f(5); }\n"
    "  if (which == 3) { let f = H2; out = f(5, 6); }\n"
    "  if (which == 4) { let f = HF; fout = f(1.5, 2.0); }\n"
    "  if (which == 5) { let f = HB; let b: Big = f(); out = b.a + b.b + b.c; }\n"
    "  if (which == 6) { let f = HT; let t: Two = f(); out = 5; }\n"
    "  if (which == 7) { let k: i64 = 40; let f = fn(x: i64) -> i64 { return x + k; }; lam = f(2); }\n"
    "  if (which == 8) { let f = HG; let s: i64[] = f(); out = len(s); }\n"
    "}\n";

// reached: what the callee returns when the call gets to it (0: the callee cannot return a marker); `crashes`: the unchecked
// call reads through the forged struct pointer and kills the process on some hosts (AArch64), so it is not run unchecked.
struct Probe { const char* name; int which; const char* handle; const char* target; int64_t reached; bool crashes; };

static void run_all(const char* label) {
    check(load(kSrc) == 0, std::string(label) + ": the cart loads: " + std::string(ec_diag_ptr(), size_t(ec_diag_len())));
    const char* hn[] = {"H3", "HS", "H1", "H2", "HF", "HB", "HT"};
    // matching shapes: no false trap
    auto fresh = [&]() {
        check(load(kSrc) == 0, std::string(label) + ": reload");
    };
    struct Ok { int which; const char* what; };
    const int ok_which[] = {0, 1, 2, 3, 4, 5, 6, 7, 8};
    for (int w : ok_which) {
        fresh();
        dbg::write_global_i64("which", w);
        if (g_trace) std::fprintf(stderr, "match %d\n", w);
        const int r = ec_tick(0);
        check(r == 0, std::string(label) + ": the matching call " + std::to_string(w) + " does not trap");
    }
    fresh(); dbg::write_global_i64("which", 0); ec_tick(0);
    check(gi("out") == 6, std::string(label) + ": matching (i64,i64,i64) == 6");
    fresh(); dbg::write_global_i64("which", 7); ec_tick(0);
    check(gi("lam") == 42, std::string(label) + ": a lambda call == 42");
    (void)hn;
}

int main() {
    ec_set_backend(0);
    // ---- the real thing: the JIT (or whatever backend the host runs) ----
    run_all("backend");
    const bool jit = ec_stat(16) == 1 || ec_stat(16) == 2;
    // ---- probes ----
    const Probe probes[] = {
        {"ints -> slice",        0, "H3", "rd",    7, false},
        {"slice -> two ints",    1, "HS", "leak",  8, false},
        {"int -> struct ptr",    2, "H1", "peek",  9, true},
        {"arity (1 word for 3)", 2, "H1", "three", 5, false},
        {"slice u8 for i64",     1, "HS", "sl8",   11, false},
        {"int word -> f64",      3, "H2", "fsum",  0, false},
        {"struct return vs int", 5, "HB", "mktwo", 0, true},
        // the cart's only lambda (which == 7) is __lambda_0 (env, x): the same two integer words as H2's (i64, i64), so
        // only the lambda-body rule tells them apart
        {"plain handle -> lambda body", 3, "H2", "__lambda_0", 0, true},
        {"slice return of another element", 8, "HG", "gs8", 3, false},
        {"slice return vs int return",      8, "HG", "gint", 0, true},
        {"struct return vs int return",     6, "HT", "gint", 0, true},
    };
    for (int variant = 0; variant < 3; ++variant) {
        // variant 0: checked JIT; variant 1: the check left out (JIT only); variant 2: the interpreter
        if (variant == 1) { if (!jit) continue; dbg::set_jit_layout_check(false); }
        if (variant == 2) ec_set_backend(1);
        for (const Probe& p : probes) {
            if (variant == 1 && p.crashes) continue;
            check(load(kSrc) == 0, "probe load");
            const int slot = dbg::function_slot(p.target);
            check(slot >= 0, std::string("slot of ") + p.target);
            check(dbg::write_global_i64(p.handle, slot), std::string("the handle global ") + p.handle + " is written");
            dbg::write_global_i64("which", p.which);
            dbg::write_global_i64("out", -1);
            if (g_trace) std::fprintf(stderr, "probe %s variant %d\n", p.name, variant);
            const int r = ec_tick(0);
            const std::string msg = std::string(ec_diag_ptr(), size_t(ec_diag_len()));
            if (variant != 1) {
                check(r != 0, std::string(variant == 2 ? "[interp] " : "[checked] ") + p.name + ": traps");
                // the layout check's own message: the range and allowlist guard in front of it says "provenance" instead
                check(msg.find("signature mismatch") != std::string::npos,
                      std::string(variant == 2 ? "[interp] " : "[checked] ") + p.name + ": reports a signature mismatch (" + msg + ")");
            } else if (p.reached != 0) {
                check(gi("out") == p.reached,
                      std::string("[unchecked] ") + p.name + ": reaches the callee (out=" + std::to_string(gi("out")) + ")");
            }
        }
        dbg::set_jit_layout_check(true);
    }
    ec_set_backend(0);
    std::printf("jit_call_layout_test: %d passed, %d failed (jit=%d)\n", g_pass, g_fail, int(jit));
    return g_fail ? 1 : 0;
}
