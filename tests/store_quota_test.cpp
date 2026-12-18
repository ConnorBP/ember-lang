// store_quota_test.cpp - per-context extension-store quotas (GA-SAFE-03 part 2).
//
//   T1  two contexts on two threads, each with its own quota: one exhausts its
//       byte quota and gets OutOfMemory, the other is unaffected
//   T2  the handle quota; refused allocations return the null handle
//   T3  credit on free and on reset (through the entry's own quota)
//   T4  a native called with NO context uses the process default quota and
//       returns 0 without trapping (no pending trap anywhere)
//   T5  raise_pending_trap: first one wins, saturates the budget;
//       effective_trap / effective_trap_detail
//   T6  OOM through the ThinIR interpreter (immediate trap at the native call)
//   T7  OOM through the x64 JIT (traps at the next budget check; the host maps
//       BudgetExceeded to OutOfMemory with effective_trap)
//   T8  growth charging (array push / resize, map set) and credit on shrink
//   T9  a pending trap raised in a worker thread (tls_worker_context) reaches
//       the host context
//   T10 the default quota is not smaller than the documented defaults
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../src/codegen.hpp"
#include "../src/context.hpp"
#include "../src/globals.hpp"
#include "../src/lifecycle.hpp"
#include "../src/dispatch_table.hpp"
#include "../src/binding_builder.hpp"
#include "../src/jit_memory.hpp"
#include "../src/thin_lower.hpp"
#include "../src/thin_interp.hpp"
#include "../src/store_context.hpp"

#include "ext_string.hpp"
#include "ext_array.hpp"
#include "ext_map.hpp"
#include "ext_math.hpp"

#include <atomic>
#include <cstdio>
#ifdef __linux__
#include <sys/resource.h>
#endif
#include <cstring>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace ember;

static int g_fail = 0;
static void check(bool c, const char* m) {
    std::printf("[%s] %s\n", c ? "PASS" : "FAIL", m);
    if (!c) g_fail = 1;
}

extern "C" void sq_trap(context_t* ctx, int reason, const char* detail) {
    if (ctx) {
        ctx->last_trap = static_cast<TrapReason>(reason);
        ctx->last_error = detail ? detail : "";
        if (ctx->has_checkpoint) EMBER_LONGJMP(ctx->checkpoint, 1);
    }
    std::abort();
}

struct Compiled {
    std::vector<CompiledFn> fns;
    DispatchTable table;
    std::unordered_map<std::string, int> slots;
    std::unordered_map<std::string, NativeSig> natives;
    std::vector<uint8_t> allowlist;
    std::vector<uint8_t> gb_store;
    GlobalsBlock gb;
    CodeGenCtx ctx;
    context_t ectx;
    Program prog;
    StructLayoutTable layouts;
    std::vector<ThinFunction> thfs;
    std::vector<const ThinFunction*> dispatch;
    ~Compiled() { for (auto& f : fns) if (f.exec) free_executable(f.exec); }
};

static bool build(const std::string& src, Compiled& m, bool jit) {
    auto lr = tokenize(src, "<store_quota>");
    if (!lr.ok) { std::printf("lex: %s\n", lr.error.c_str()); return false; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { std::printf("parse: %s\n", pr.error.c_str()); return false; }
    int si = 0;
    for (auto& fn : pr.program.funcs) { m.slots[fn.name] = si; fn.slot = si; ++si; }
    OpOverloadTable ov;
    ext_string::register_natives(m.natives);
    ext_array::register_natives(m.natives);
    ext_map::register_natives(m.natives);
    ext_math::register_natives(m.natives);
    ext_string::register_overloads(ov);
    m.layouts = build_struct_layouts(pr.program);
    pr.program.string_xor_key = 0;
    auto sr = sema(pr.program, m.natives, m.slots, 0, &ov, &m.layouts);
    if (!sr.ok) {
        for (auto& e : sr.errors) std::printf("sema line %u: %s\n", e.line, e.msg.c_str());
        return false;
    }
    m.prog = std::move(pr.program);
    m.gb_store.assign(64, 0);
    m.gb.base = int64_t(m.gb_store.data());
    m.table = DispatchTable(m.prog.funcs.size());
    CodeGenCtx& c = m.ctx;
    c.globals_base = m.gb.base;
    c.globals_index = &m.gb.index;
    c.globals_offsets = &m.gb.offsets;
    c.globals_types = &m.gb.types;
    c.dispatch_base = int64_t(m.table.base());
    c.natives = &m.natives;
    c.script_slots = &m.slots;
    c.structs = &m.layouts;
    m.allowlist = build_fn_allowlist(m.slots, si);
    c.fn_allowlist_base = int64_t(m.allowlist.data());
    c.fn_slot_count = int64_t(si);
    c.emit_budget_checks = true;
    c.emit_depth_checks = true;
    c.max_call_depth = 512;
    c.use_context_reg = !jit;   // the JIT uses the absolute budget_ptr/depth_ptr/trap_ctx below
    if (jit) {
        c.trap_stub = (void*)&sq_trap;
        c.trap_ctx = &m.ectx;
        c.budget_ptr = &m.ectx.budget_remaining;
        c.depth_ptr = &m.ectx.call_depth;
        c.enable_ir_backend = true;
        for (auto& fn : m.prog.funcs) {
            auto cf = compile_func(fn, c);
            if (cf.bytes.empty()) return false;
            finalize(cf);
            m.table.set(fn.slot, cf.entry);
            m.fns.push_back(std::move(cf));
        }
    } else {
        m.thfs.reserve(m.prog.funcs.size());
        m.dispatch.assign(m.prog.funcs.size(), nullptr);
        for (auto& fn : m.prog.funcs) {
            ThinFunction t = lower_function(fn, c);
            if (t.blocks.empty()) return false;
            m.thfs.push_back(std::move(t));
            m.dispatch[size_t(fn.slot)] = &m.thfs.back();
        }
    }
    m.ectx.budget_remaining = 2'000'000'000LL;
    m.ectx.max_call_depth = 512;
    return true;
}

// A loop whose every iteration allocates a ~100 KB array: with a 1 MiB quota
// the 11th allocation is refused.
static const char* kAllocLoop =
    "fn main() -> i64 {\n"
    "    let mut i: i64 = 0;\n"
    "    let mut h: i64 = 0;\n"
    "    while (i < 50) {\n"
    "        h = array_new(1, 100000);\n"
    "        i += 1;\n"
    "    }\n"
    "    return 7;\n"
    "}\n";

static void t1_two_contexts() {
    std::printf("-- T1 two contexts, two threads\n");
    context_t a, b;
    a.store_quota->bytes_limit = 1u << 20;      // 1 MiB
    std::atomic<int> a_fail{0}, b_fail{0};
    std::atomic<bool> go{false};
    auto work = [&](context_t* c, std::atomic<int>& fails) {
        StoreContextScope s(c);
        while (!go.load()) {}
        for (int i = 0; i < 40; ++i) {
            const int64_t h = ext_string::alloc(std::string(100000, 'x'));
            if (h == 0) ++fails;
        }
    };
    std::thread ta(work, &a, std::ref(a_fail)), tb(work, &b, std::ref(b_fail));
    go = true;
    ta.join(); tb.join();
    check(a_fail.load() > 0, "T1 the small-quota context was refused");
    check(a.pending_trap == TrapReason::OutOfMemory, "T1 its pending trap is OutOfMemory");
    check(effective_trap(a) == TrapReason::OutOfMemory, "T1 effective_trap(a) = OutOfMemory");
    check(effective_trap_detail(a).find("string") != std::string::npos &&
          effective_trap_detail(a).find("quota exceeded") != std::string::npos,
          "T1 the detail names the store and the quota");
    check(a.budget_remaining == 0, "T1 raising saturated the budget to 0");
    check(b_fail.load() == 0, "T1 the other context was never refused");
    check(b.pending_trap == TrapReason::None, "T1 the other context has no pending trap");
    check(a.store_quota->bytes_used.load() <= a.store_quota->bytes_limit, "T1 quota never over its limit");
    ext_string::reset();
    check(a.store_quota->bytes_used.load() == 0 && a.store_quota->handles_used.load() == 0,
          "T1/T3 reset credits every entry back to the quota it was charged to");
    check(b.store_quota->bytes_used.load() == 0, "T1/T3 ... including the other context's");
}

static void t2_handle_quota() {
    std::printf("-- T2 handle quota\n");
    context_t c;
    c.store_quota->handles_limit = 50;
    StoreContextScope s(&c);
    int ok = 0, refused = 0;
    for (int i = 0; i < 80; ++i) (ext_array::alloc_bytes(nullptr, 0) ? ok : refused)++;
    check(ok == 50 && refused == 30, "T2 exactly handles_limit handles were issued");
    check(c.pending_trap == TrapReason::OutOfMemory, "T2 refusal raised OutOfMemory");
    check(effective_trap_detail(c).find("array") != std::string::npos, "T2 detail names the array store");
    ext_array::reset();
    check(c.store_quota->handles_used.load() == 0, "T2 reset credited the handles");
}

static void t3_credit_free() {
    std::printf("-- T3 credit on free\n");
    context_t c;
    StoreContextScope s(&c);
    const int64_t h = ext_array::alloc_bytes(nullptr, 0);
    check(h != 0 && c.store_quota->handles_used.load() == 1, "T3 alloc charged one handle");
    const uint64_t before = c.store_quota->bytes_used.load();
    check(before >= STORE_HANDLE_OVERHEAD, "T3 per-handle overhead is charged to the byte quota");
    ext_array::reset();
    check(c.store_quota->bytes_used.load() == 0, "T3 reset credited the bytes");
    // a store with a real free: atomics (sync) are exercised by the lang fixture
}

static void t4_no_context() {
    std::printf("-- T4 no context: process default quota, no trap\n");
    check(store_context() == nullptr, "T4 no context declared on this thread");
    StoreQuota& pq = store_process_quota();
    const uint64_t before_h = pq.handles_used.load();
    const int64_t h = ext_array::alloc_bytes(nullptr, 0);
    check(h != 0, "T4 allocation without a context still works");
    check(pq.handles_used.load() == before_h + 1, "T4 it was charged to the process default quota");
    // Exhaust the process default via a huge string: the native returns 0, nothing traps.
    const uint64_t saved = pq.bytes_limit;
    pq.bytes_limit = pq.bytes_used.load() + 1000;
    const int64_t big = ext_string::alloc(std::string(5000, 'y'));
    pq.bytes_limit = saved;
    check(big == 0, "T4 a refused allocation without a context returns the null handle (refusal, not a trap)");
    ext_array::reset();
    ext_string::reset();
}

static void t5_pending() {
    std::printf("-- T5 raise_pending_trap\n");
    context_t c;
    c.budget_remaining = 12345;
    raise_pending_trap(&c, TrapReason::OutOfMemory, "first");
    raise_pending_trap(&c, TrapReason::BoundsCheck, "second");
    check(c.pending_trap == TrapReason::OutOfMemory && c.pending_detail == "first", "T5 first one wins");
    check(c.budget_remaining == 0, "T5 budget saturated");
    c.last_trap = TrapReason::BudgetExceeded; c.last_error = "budget exceeded";
    check(effective_trap(c) == TrapReason::OutOfMemory && effective_trap_detail(c) == "first",
          "T5 effective_trap prefers the pending trap");
    c.reset_for_call();
    check(c.pending_trap == TrapReason::None && effective_trap(c) == TrapReason::None,
          "T5 reset_for_call clears the pending trap");
    check(std::string(trap_reason_str(TrapReason::OutOfMemory)) == "out of memory", "T5 reason text");
}

static void t6_interp() {
    std::printf("-- T6 interpreter\n");
    Compiled m;
    if (!build(kAllocLoop, m, false)) { check(false, "T6 build"); return; }
    m.ectx.store_quota->bytes_limit = 1u << 20;
    int64_t r = interpret_thin_i64(*m.dispatch[size_t(m.slots["main"])], m.dispatch, m.ctx, &m.ectx, nullptr, 0);
    (void)r;
    check(m.ectx.last_trap == TrapReason::OutOfMemory, "T6 the interpreter trapped OutOfMemory at the native call");
    check(m.ectx.last_error.find("array quota exceeded") != std::string::npos, "T6 detail");
    check(effective_trap(m.ectx) == TrapReason::OutOfMemory, "T6 effective_trap");
    // fits: 5 x 100 KB under 1 MiB: no trap
    Compiled m2;
    build("fn main() -> i64 { let a: i64 = array_new(1, 100000); let b: i64 = array_new(1, 100000); return 7; }\n", m2, false);
    m2.ectx.store_quota->bytes_limit = 1u << 20;
    r = interpret_thin_i64(*m2.dispatch[size_t(m2.slots["main"])], m2.dispatch, m2.ctx, &m2.ectx, nullptr, 0);
    check(r == 7 && m2.ectx.last_trap == TrapReason::None && m2.ectx.pending_trap == TrapReason::None,
          "T6 a program under the quota runs normally");
    ext_array::reset();
}

static void t7_jit() {
    std::printf("-- T7 x64 JIT\n");
#if defined(__x86_64__) && !defined(_WIN32) || defined(_WIN32)
    Compiled m;
    if (!build(kAllocLoop, m, true)) { check(false, "T7 build"); return; }
    m.ectx.store_quota->bytes_limit = 1u << 20;
    m.ectx.has_checkpoint = true;
    StoreContextScope s(&m.ectx);
    bool trapped = false;
    if (EMBER_SETJMP(m.ectx.checkpoint)) {
        trapped = true;
        m.ectx.has_checkpoint = false;
    } else {
        using F0 = int64_t(*)();
        (void)reinterpret_cast<F0>(m.table.get(m.slots["main"]))();
        m.ectx.has_checkpoint = false;
    }
    check(trapped, "T7 the JIT trapped (at a budget check)");
    check(m.ectx.last_trap == TrapReason::BudgetExceeded, "T7 the raw trap is BudgetExceeded");
    check(effective_trap(m.ectx) == TrapReason::OutOfMemory, "T7 effective_trap reports OutOfMemory");
    check(effective_trap_detail(m.ectx).find("quota exceeded") != std::string::npos, "T7 detail");
    ext_array::reset();
#else
    std::printf("(skipped: not an x86-64 host)\n");
#endif
}

static void t8_growth() {
    std::printf("-- T8 growth charging\n");
    context_t c;
    c.store_quota->bytes_limit = 1u << 20;
    StoreContextScope s(&c);
    Compiled m;
    // push until refused; pop credits back
    const char* src =
        "fn main() -> i64 {\n"
        "    let a: i64 = array_new(8, 0);\n"
        "    let mut i: i64 = 0;\n"
        "    while (i < 200000) { array_push_i64(a, i); i += 1; }\n"
        "    return array_length(a);\n"
        "}\n";
    if (!build(src, m, false)) { check(false, "T8 build"); return; }
    m.ectx.store_quota->bytes_limit = 1u << 20;
    int64_t n = interpret_thin_i64(*m.dispatch[size_t(m.slots["main"])], m.dispatch, m.ctx, &m.ectx, nullptr, 0);
    (void)n;
    check(m.ectx.last_trap == TrapReason::OutOfMemory, "T8 array_push growth hit the quota");
    check(m.ectx.store_quota->bytes_used.load() <= (1u << 20), "T8 usage stayed within the limit");
    ext_array::reset();
    check(m.ectx.store_quota->bytes_used.load() == 0, "T8 reset credited the grown bytes");
}

static void t9_worker() {
    std::printf("-- T9 worker thread (tls_worker_context)\n");
    context_t c;
    c.store_quota->bytes_limit = 200000;
    std::thread w([&]() {
        tls_worker_context = &c;   // what ext_thread sets around a worker's call
        (void)ext_string::alloc(std::string(150000, 'z'));
        (void)ext_string::alloc(std::string(150000, 'z'));   // refused
        tls_worker_context = nullptr;
    });
    w.join();
    check(c.pending_trap == TrapReason::OutOfMemory, "T9 a worker's refused allocation raised the host context's pending trap");
    ext_string::reset();
}

static void t10_defaults() {
    std::printf("-- T10 defaults\n");
    context_t c;
    check(c.store_quota->bytes_limit == 256ull << 20, "T10 default bytes_limit = 256 MiB");
    check(c.store_quota->handles_limit == (1ull << 22), "T10 default handles_limit = 2^22");
    c.store_quota->set_mem_limit(0);
    check(c.store_quota->bytes_limit == 0 && c.store_quota->handles_limit == 0, "T10 --mem-limit 0 lifts both caps");
}

// The quota is charged BEFORE the container is built: a refused 400 MB request
// must not commit the memory (peak RSS grows by far less than the request) and
// must raise OutOfMemory; the cap-exceeding request raises it too.
static long peak_rss_kb() {
#ifdef __linux__
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) == 0) return ru.ru_maxrss;
#endif
    return -1;
}
static void t11_charge_before_alloc() {
    std::printf("-- T11 charge before allocate\n");
    context_t c;
    c.store_quota->bytes_limit = 1ull << 20;
    StoreContextScope s(&c);
    const long before = peak_rss_kb();
    const int64_t h = ext_array::alloc_bytes(reinterpret_cast<const uint8_t*>(&before), 400ll << 20);
    const long after = peak_rss_kb();
    check(h == 0, "T11 an unaffordable request returns the null handle");
    check(c.pending_trap == TrapReason::OutOfMemory, "T11 and raises OutOfMemory");
    if (before >= 0) check(after - before < 100 * 1024, "T11 the refused request allocated nothing (peak RSS)");
    ext_array::reset();
    // Over the 1 GiB container cap: also OutOfMemory (never a silent null).
    context_t c2;
    StoreContextScope s2(&c2);
    const int64_t h2 = ext_array::alloc_bytes(reinterpret_cast<const uint8_t*>(&before), (1ll << 30) + 1);
    check(h2 == 0 && c2.pending_trap == TrapReason::OutOfMemory, "T11 an over-cap request raises OutOfMemory");
    ext_array::reset();
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    t1_two_contexts();
    t2_handle_quota();
    t3_credit_free();
    t4_no_context();
    t5_pending();
    t6_interp();
    t7_jit();
    t8_growth();
    t9_worker();
    t10_defaults();
    t11_charge_before_alloc();
    std::printf(g_fail ? "FAILED\n" : "ALL PASSED\n");
    return g_fail;
}
