// stack_limit_test - GA-SAFE-06 / TC43: the byte-based stack limit. Deep recursion with big frames must end in a clean
// StackOverflow trap on a small thread stack (it used to run off the stack: SIGSEGV in the host), and must still run to
// completion when the stack is large enough. The same script runs on stacks of 1 MiB, 2 MiB and 64 MiB, with the call
// depth limit left at 512 and raised to a million (so only the byte check can stop it).
#include "import.hpp"
#include "lexer.hpp"
#include "parser.hpp"
#include "sema.hpp"
#include "codegen.hpp"
#include "context.hpp"
#include "engine.hpp"
#include "globals.hpp"
#include "dispatch_table.hpp"
#include "jit_memory.hpp"

#include <chrono>
#include <pthread.h>
#include <cstdio>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace ember;

static int g_fail = 0;
static void check(bool cond, const std::string& msg) {
    std::printf("[%s] %s\n", cond ? "PASS" : "FAIL", msg.c_str());
    if (!cond) g_fail = 1;
}

extern "C" void slt_trap(ember::context_t* ctx, int reason, const char* detail) {
    if (ctx) {
        ctx->last_trap = static_cast<ember::TrapReason>(reason);
        ctx->last_error = detail ? detail : "";
        if (ctx->has_checkpoint) EMBER_LONGJMP(ctx->checkpoint, 1);
    }
    std::abort();
}

struct Mod {
    std::vector<CompiledFn> fns;
    DispatchTable table;
    std::unordered_map<std::string, int> slots;
    std::unordered_map<std::string, NativeSig> natives;
    void* entry = nullptr;
};

static bool compile(const std::string& src, bool limit_check, Mod& m) {
    std::unordered_set<std::string> seen;
    auto lr = tokenize(resolve_imports(src, "./", seen), "<t>"); if (!lr.ok) return false;
    auto pr = parse(std::move(lr.toks)); if (!pr.ok) return false;
    int si = 0; for (auto& fn : pr.program.funcs) { m.slots[fn.name] = si; fn.slot = si++; }
    auto layouts = build_struct_layouts(pr.program); pr.program.string_xor_key = 0;
    auto sr = sema(pr.program, m.natives, m.slots, 0, nullptr, &layouts);
    if (!sr.ok) { for (auto& e : sr.errors) std::printf("sema: %s\n", e.msg.c_str()); return false; }
    static std::vector<uint8_t> gbs(64, 0);
    static GlobalsBlock gb; gb.base = int64_t(gbs.data());
    ember::g_globals_for_codegen = &gb;
    m.table = DispatchTable(pr.program.funcs.size());
    CodeGenCtx ctx;
    ctx.globals_base = gb.base; ctx.dispatch_base = int64_t(m.table.base());
    ctx.natives = &m.natives; ctx.script_slots = &m.slots; ctx.structs = &layouts;
    ctx.use_context_reg = true; ctx.trap_stub = (void*)&slt_trap;
    ctx.emit_budget_checks = true; ctx.emit_depth_checks = true; ctx.max_call_depth = 512;
    ctx.emit_stack_limit_check = limit_check;
    for (auto& fn : pr.program.funcs) { auto cf = compile_func(fn, ctx); finalize(cf); m.table.set(fn.slot, cf.entry); m.fns.push_back(std::move(cf)); }
    m.entry = m.table.get(m.slots["main"]);
    return m.entry != nullptr;
}

struct Job { Mod* m; int32_t max_depth; int64_t result; bool trapped; TrapReason reason; };
static void* run_job(void* p) {
    Job* j = static_cast<Job*>(p);
    context_t* ctx = new context_t();
    ctx->max_call_depth = j->max_depth;
    ctx->budget_remaining = INT64_MAX / 2;
    ctx->has_checkpoint = true;
    j->trapped = false;
    if (EMBER_SETJMP(ctx->checkpoint)) { j->trapped = true; j->reason = ctx->last_trap; }
    else { j->result = ember_call_void(j->m->entry, ctx); }
    ctx->has_checkpoint = false;
    delete ctx;
    return nullptr;
}
static Job run_on_stack(Mod& m, size_t stack_bytes, int32_t max_depth) {
    Job j{&m, max_depth, 0, false, TrapReason::None};
    pthread_attr_t attr; pthread_attr_init(&attr); pthread_attr_setstacksize(&attr, stack_bytes);
    pthread_t t; pthread_create(&t, &attr, run_job, &j); pthread_join(t, nullptr); pthread_attr_destroy(&attr);
    return j;
}

// `stack_limit_test bench`: the cost of the check on a call-heavy script (fib), with and without it, in ms per run
static int bench() {
    const std::string fib = "fn fib(n: i64) -> i64 { if (n < 2) { return n; } return fib(n - 1) + fib(n - 2); }\nfn main() -> i64 { return fib(34) & 255; }\n";
    for (int round = 0; round < 3; ++round)
        for (bool on : {false, true}) {
            Mod m;
            if (!compile(fib, on, m)) return 1;
            Job j{&m, 512, 0, false, TrapReason::None};
            const auto t0 = std::chrono::steady_clock::now();
            run_on_stack(m, size_t(64) << 20, 512);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            std::printf("fib(34) %s: %.1f ms\n", on ? "with the stack check   " : "without the stack check", ms);
            (void)j;
            for (auto& cf : m.fns) if (cf.exec) free_executable(cf.exec);
        }
    return 0;
}

int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "bench") return bench();
    const bool control = argc > 1;   // `stack_limit_test control`: the check compiled out, a small stack must then crash (proves the test bites)
    setvbuf(stdout, NULL, _IONBF, 0);
    // a 31 KiB frame per call: 100 calls need ~3 MiB of stack
    const std::string fat =
        "fn fat(n: i64) -> i64 { let mut a: i64[3900]; a[n & 2047] = n; if (n <= 0) { return a[0]; } return fat(n - 1) + a[n & 2047]; }\n"
        "fn main() -> i64 { return fat(100); }\n";
    const std::string endless =
        "fn dive(n: i64) -> i64 { let mut a: i64[3900]; a[n & 2047] = n; return dive(n + 1) + a[n & 2047]; }\n"
        "fn main() -> i64 { return dive(0); }\n";
    Mod f, e;
    if (!compile(fat, !control, f) || !compile(endless, !control, e)) { std::printf("FAIL: compile\n"); return 1; }
    const size_t MiB = size_t(1) << 20;
    for (size_t mib : {1, 2}) {
        Job j = run_on_stack(f, mib * MiB, 512);
        check(j.trapped && j.reason == TrapReason::StackOverflow, "100 frames of 31 KiB on a " + std::to_string(mib) + " MiB stack: StackOverflow trap, no crash");
    }
    {
        Job j = run_on_stack(f, 64 * MiB, 512);
        check(!j.trapped, "100 frames of 31 KiB on a 64 MiB stack run to completion (the byte limit does not cut a fitting recursion)");
    }
    for (size_t mib : {1, 2, 8}) {
        Job j = run_on_stack(e, mib * MiB, 1000000);
        check(j.trapped && j.reason == TrapReason::StackOverflow, "endless recursion, depth limit raised to a million, on a " + std::to_string(mib) + " MiB stack: StackOverflow trap");
    }
    {
        Job j = run_on_stack(e, 256 * 1024, 1000000);
        check(j.trapped && j.reason == TrapReason::StackOverflow, "endless recursion on a 256 KiB stack: StackOverflow trap");
    }
    {   // the depth count still wins on a big stack
        Job j = run_on_stack(e, 64 * MiB, 512);
        check(j.trapped && j.reason == TrapReason::StackOverflow, "endless recursion on a big stack: the depth count traps at 512");
    }
    for (auto& cf : f.fns) if (cf.exec) free_executable(cf.exec);
    for (auto& cf : e.fns) if (cf.exec) free_executable(cf.exec);
    std::printf(g_fail ? "stack_limit_test: FAIL\n" : "stack_limit_test: PASS\n");
    return g_fail;
}
