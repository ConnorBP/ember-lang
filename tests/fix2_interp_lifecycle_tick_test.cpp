// fix2_interp_lifecycle_tick_test.cpp - round-2 interp-group regressions for
// the keyed lifecycle tick (extensions/lifecycle):
//
//   TC77 / F183: lifecycle_tick_keyed_ex reports ran / trapped / failed and
//                the first trap reason (the engine's reset_for_call wipes
//                ctx.last_trap, so a host could not see a trapped routine).
//   TC62 / K5:   a routine whose entry shape the host did not record (or
//                whose shape is not fn(i64) -> integer) is refused before
//                entry and counted as failed.
//   (RC53 side)  a stored handle outside [0, UINT32_MAX] - a negative or a
//                bit-63 cross-module handle, which register_routine's bare
//                `fn` parameter admits - is never truncated onto the local
//                slot with the same low 32 bits.
//
// Part A runs on every target (no script is entered). Part B needs keyed
// execution (GNU x86-64 non-Linux: Win64 MinGW, or the Intel-macOS x86 test
// mirror) and compiles real scripts.
//
// Build with -DFIX2_LEGACY_ONLY against a pre-fix ext_lifecycle to print the
// legacy lifecycle_tick_keyed sum only (BEFORE evidence for the slot alias).

#include "../src/engine.hpp"
#include "../src/context.hpp"
#include "../src/dispatch_table.hpp"
#include "../src/module_instance.hpp"
#include "../src/runtime_extension_state.hpp"
#include "../src/key_provider.hpp"
#include "../src/codegen.hpp"
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../src/jit_memory.hpp"
#include "../extensions/lifecycle/ext_lifecycle.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

using namespace ember;

static int g_fail = 0;
static void ck(bool c, const char* m) {
    std::printf("[%s] %s\n", c ? "PASS" : "FAIL", m);
    if (!c) g_fail = 1;
}

static void seed(ModuleInstance& inst, const std::vector<std::pair<int64_t, int64_t>>& rs) {
    auto& s = inst.ext_state->lifecycle;
    std::lock_guard<std::mutex> g(s.mutex);
    s.routines.clear();
    s.free_ids.clear();
    for (const auto& r : rs) s.routines.push_back({true, r.first, r.second});
}

static const int64_t kCrossBit = int64_t(uint64_t(1) << 63);

// -DFIX2_SKIP_PART_B compiles Part B out (it has not been executed on a
// keyed target yet: round 2 could only compile it for x86_64).
#if defined(__GNUC__) && defined(__x86_64__) && !defined(__linux__) && !defined(FIX2_SKIP_PART_B)
#  define FIX2_KEYED_TARGET 1
#else
#  define FIX2_KEYED_TARGET 0
#endif

#if FIX2_KEYED_TARGET
// The JIT calls the trap stub Win64-style (rcx, edx, r8). On Win64 that is
// the default ABI; on the Intel-macOS test mirror it must be declared.
#  if defined(_WIN32)
#    define FIX2_TRAP_ABI
#  else
#    define FIX2_TRAP_ABI __attribute__((ms_abi))
#  endif
extern "C" FIX2_TRAP_ABI void fix2_trap(context_t* ctx, int reason, const char* detail) {
    if (ctx) {
        ctx->last_trap = static_cast<TrapReason>(reason);
        ctx->last_error = detail ? detail : "";
        if (ctx->has_checkpoint) EMBER_LONGJMP(ctx->checkpoint, 1);
    }
    std::abort();
}

struct Compiled {
    Program prog;
    std::vector<CompiledFn> fns;
    DispatchTable table;
    std::unordered_map<std::string, int> slots;
    std::unordered_map<std::string, NativeSig> natives;
    std::vector<uint8_t> allowlist;
    StructLayoutTable layouts;
    ~Compiled() { for (auto& fn : fns) if (fn.exec) free_executable(fn.exec); }
};

static std::unique_ptr<Compiled> compile_module(const std::string& src) {
    auto m = std::make_unique<Compiled>();
    auto lr = tokenize(src, "<fix2_lifecycle>");
    if (!lr.ok) return nullptr;
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) return nullptr;
    int si = 0;
    for (auto& fn : pr.program.funcs) { m->slots[fn.name] = si; fn.slot = si; ++si; }
    ext_lifecycle::register_natives(m->natives);
    OpOverloadTable ov;
    m->layouts = build_struct_layouts(pr.program);
    pr.program.string_xor_key = 0;
    if (!sema(pr.program, m->natives, m->slots, 0, &ov, &m->layouts).ok) return nullptr;
    g_globals_for_codegen = nullptr;
    m->table = DispatchTable(si);
    m->allowlist = build_fn_allowlist(m->slots, si);
    CodeGenCtx ctx;
    ctx.globals_base = 0;
    ctx.dispatch_base = int64_t(m->table.base());
    ctx.natives = &m->natives; ctx.script_slots = &m->slots; ctx.structs = &m->layouts;
    ctx.use_context_reg = true;
    ctx.emit_depth_checks = true;
    ctx.emit_budget_checks = true;
    ctx.max_call_depth = 64;
    ctx.fn_allowlist_base = int64_t(m->allowlist.data());
    ctx.fn_slot_count = si;
    ctx.trap_stub = reinterpret_cast<void*>(fix2_trap);
    ctx.trap_ctx = nullptr;
    KeyedDispatchCodegen kd{};
    kd.runtime_key = RuntimeKeyLocation::R15;
    ctx.keyed_dispatch = &kd;
    for (auto& fn : pr.program.funcs) {
        auto cf = compile_func(fn, ctx);
        if (!finalize(cf) || !cf.entry) return nullptr;
        m->table.set(fn.slot, cf.entry);
        m->fns.push_back(std::move(cf));
    }
    m->prog = std::move(pr.program);
    return m;
}

static void make_identity(ModuleInstance& inst, Compiled& m,
                          std::shared_ptr<const DerivedMaterialProvider> provider,
                          bool record_shapes) {
    inst.module_id = "fix2.lifecycle";
    inst.strategy_version = 1;
    inst.provider = std::move(provider);
    inst.mode = DispatchMode::Identity;
    inst.physical_slot_count = uint32_t(m.slots.size());
    inst.logical_slot_count = uint32_t(m.slots.size());
    inst.dispatch_base = int64_t(m.table.base());
    inst.entry_table = &m.table;
    for (const auto& [n, s] : m.slots) inst.named_entries[n] = uint32_t(s);
    inst.trap_stub = reinterpret_cast<void*>(fix2_trap);
    inst.ext_state = std::make_shared<RuntimeExtensionState>();
    if (record_shapes) record_entry_shapes(inst, m.prog.funcs);
    assemble_identity_dispatch_record(inst);
}
#endif  // FIX2_KEYED_TARGET

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::array<uint8_t, 32> mat{};
    mat.fill(0x5C);
    auto provider = std::make_shared<FixedMaterialProvider>(mat);
    DispatchKeyAdapter adapter(provider);

#ifndef FIX2_LEGACY_ONLY
    std::printf("=== Part A: TickResult accounting (every target, nothing entered) ===\n");
    {
        // A Keyed-mode instance without a keyed record: the engine refuses
        // every routine before entry on every target.
        auto inst = std::make_shared<ModuleInstance>();
        inst->module_id = "fix2.a";
        inst->mode = DispatchMode::Keyed;
        context_t ctx; ctx.budget_remaining = 1'000'000; ctx.max_call_depth = 64;

        ext_lifecycle::TickResult r0 = ext_lifecycle::lifecycle_tick_keyed_ex(*inst, ctx, adapter);
        ck(r0.sum == 0 && r0.ran == 0 && r0.trapped == 0 && r0.failed == 0,
           "[A1] no ext_state: an empty result");

        inst->ext_state = std::make_shared<RuntimeExtensionState>();
        ck(ext_lifecycle::lifecycle_init_keyed(*inst), "[A2] lifecycle_init_keyed");
        seed(*inst, {{0, 1}, {-5, 2}, {kCrossBit | (int64_t(3) << 32), 3},
                     {int64_t(UINT32_MAX) + 1, 4}});
        inst->provider = nullptr;
        ext_lifecycle::TickResult r1 = ext_lifecycle::lifecycle_tick_keyed_ex(*inst, ctx, adapter);
        char b[200];
        std::snprintf(b, sizeof b, "[A2] no provider: all 4 routines counted as failed "
                      "(ran=%u trapped=%u failed=%u)", r1.ran, r1.trapped, r1.failed);
        ck(r1.ran == 0 && r1.trapped == 0 && r1.failed == 4 && r1.sum == 0, b);

        inst->provider = provider;
        ext_lifecycle::TickResult r2 = ext_lifecycle::lifecycle_tick_keyed_ex(*inst, ctx, adapter);
        std::snprintf(b, sizeof b, "[A3] keyed instance without a record: 4 failed, none entered "
                      "(ran=%u trapped=%u failed=%u sum=%lld)", r2.ran, r2.trapped, r2.failed,
                      (long long)r2.sum);
        ck(r2.ran == 0 && r2.trapped == 0 && r2.failed == 4 && r2.sum == 0 &&
           r2.first_trap == TrapReason::None, b);
        ck(ext_lifecycle::lifecycle_tick_keyed(*inst, ctx, adapter) == 0,
           "[A3] legacy lifecycle_tick_keyed == the _ex sum");
        ck(ember_current_keyed_runtime() == nullptr, "[A3] no keyed-runtime TLS left behind");
    }

    // Round 3 (RV21): A2/A3 cannot tell the handle-range refusal or the TC77
    // trapped / first_trap accounting from the old code (the engine refuses
    // every slot before entry here, so nothing is entered either way). A4/A5
    // run the tick's real accounting through lifecycle_tick_keyed_with (the
    // tick with the per-routine keyed call injected; lifecycle_tick_keyed_ex
    // is that function with the engine call) and a scripted call that
    // records the slot it was asked for and returns ok / trapped / refused.
    std::printf("\n=== Part A4/A5: tick accounting with a scripted keyed call (every target) ===\n");
    {
        struct Script {
            std::vector<uint32_t> called;   // logical slots the tick asked for
        };
        // slot 0 -> ok (value = 100 + data); slot 1 -> trapped DivByZero;
        // slot 2 -> trapped BoundsCheck; slot 3 -> refused before entry.
        auto fake = [](ModuleInstance&, uint32_t slot, context_t&, int64_t arg,
                       const DispatchKeyAdapter&, void* user) {
            static_cast<Script*>(user)->called.push_back(slot);
            ext_lifecycle::KeyedSlotOutcome o;
            if (slot == 0) { o.ok = true; o.value = 100 + arg; }
            else if (slot == 1) { o.trapped = true; o.trap = TrapReason::DivByZero; }
            else if (slot == 2) { o.trapped = true; o.trap = TrapReason::BoundsCheck; }
            return o;   // slot 3 and anything else: refused (ok = trapped = false)
        };
        auto inst = std::make_shared<ModuleInstance>();
        inst->module_id = "fix2.a4";
        inst->mode = DispatchMode::Keyed;
        inst->ext_state = std::make_shared<RuntimeExtensionState>();
        inst->provider = provider;
        ck(ext_lifecycle::lifecycle_init_keyed(*inst), "[A4] lifecycle_init_keyed");
        context_t ctx; ctx.budget_remaining = 1'000'000; ctx.max_call_depth = 64;

        // A cross-module handle whose low 32 bits are slot 0, a negative
        // handle (-2^32: its low 32 bits are slot 0 too) and UINT32_MAX + 1
        // (low bits 0) must never reach the call: the old uint32_t(r.slot)
        // truncation ran local slot 0 for each of them.
        seed(*inst, {{0, 1},
                     {kCrossBit | (int64_t(5) << 32), 1000},
                     {-int64_t(uint64_t(1) << 32), 2000},
                     {int64_t(UINT32_MAX) + 1, 3000},
                     {1, 7}, {2, 8}, {3, 9}, {0, 5}});
        Script sc;
        ext_lifecycle::TickResult r =
            ext_lifecycle::lifecycle_tick_keyed_with(*inst, ctx, adapter, fake, &sc);
        const std::vector<uint32_t> want_called = {0, 1, 2, 3, 0};
        char b[260];
        std::snprintf(b, sizeof b, "[A4] out-of-range handles never reach the keyed call "
                      "(%zu calls, want 5: slots 0,1,2,3,0)", sc.called.size());
        ck(sc.called == want_called, b);
        std::snprintf(b, sizeof b, "[A4] ran=%u trapped=%u failed=%u sum=%lld first_trap=%d "
                      "(want ran=2 trapped=2 failed=4 sum=206 DivByZero)",
                      r.ran, r.trapped, r.failed, (long long)r.sum, int(r.first_trap));
        ck(r.ran == 2 && r.trapped == 2 && r.failed == 4 && r.sum == 206 &&
           r.first_trap == TrapReason::DivByZero, b);

        // A5: first_trap is the FIRST trapped routine's reason (BoundsCheck
        // before DivByZero here), the sum wraps instead of overflowing, and
        // a null call refuses every routine.
        seed(*inst, {{2, 0}, {1, 0}, {0, INT64_MAX - 100}, {0, INT64_MAX - 100}});
        sc.called.clear();
        r = ext_lifecycle::lifecycle_tick_keyed_with(*inst, ctx, adapter, fake, &sc);
        const int64_t want_sum = int64_t(uint64_t(INT64_MAX) * 2);   // wraps to -2
        std::snprintf(b, sizeof b, "[A5] first_trap=%d (want BoundsCheck), trapped=%u, "
                      "ran=%u, wrapping sum=%lld (want %lld)", int(r.first_trap), r.trapped,
                      r.ran, (long long)r.sum, (long long)want_sum);
        ck(r.first_trap == TrapReason::BoundsCheck && r.trapped == 2 && r.ran == 2 &&
           r.failed == 0 && r.sum == want_sum, b);
        sc.called.clear();
        r = ext_lifecycle::lifecycle_tick_keyed_with(*inst, ctx, adapter, nullptr, &sc);
        ck(r.failed == 4 && r.ran == 0 && r.trapped == 0 && sc.called.empty(),
           "[A5] a null keyed call counts every routine as failed");
        inst->provider = nullptr;
        r = ext_lifecycle::lifecycle_tick_keyed_with(*inst, ctx, adapter, fake, &sc);
        ck(r.failed == 4 && sc.called.empty(),
           "[A5] no provider: every routine failed, the keyed call is never made");
    }
#endif

#if FIX2_KEYED_TARGET
    std::printf("\n=== Part B: real keyed tick (keyed-execution target) ===\n");
    auto m = compile_module(
        "fn tick(data: i64) -> i64 { return data + 1; }\n"
        "fn boom(data: i64) -> i64 { return 10 / (data - data); }\n"
        "fn two(a: i64, b: i64) -> i64 { return a + b + 1000000; }\n"
        "fn spin(n: i64) -> i64 { let mut i: i64 = 0; while (i < n) { i = i + 1; } return i; }\n"
        "fn main() -> i64 { return 0; }\n");
    ck(m != nullptr, "[B0] compile the routine module (keyed codegen)");
    if (m) {
        const int64_t tick = m->slots["tick"], boom = m->slots["boom"], two = m->slots["two"];
        const int64_t spin = m->slots["spin"];
        {
            ModuleInstance inst;
            make_identity(inst, *m, provider, /*record_shapes=*/true);
            ck(ext_lifecycle::lifecycle_init_keyed(inst), "[B1] lifecycle_init_keyed");
            // tick(41) = 42 runs; a cross-module handle whose low 32 bits are
            // tick's slot must NOT run tick (it used to: 100 + 1 = 101); a
            // negative handle fails; boom traps (DivByZero); two(i64, i64) is
            // refused by the recorded-shape check (it would read its second
            // parameter from a thunk register).
            seed(inst, {{tick, 41}, {kCrossBit | (int64_t(5) << 32) | tick, 100},
                        {-1, 7}, {boom, 3}, {two, 9}});
            context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 64;
#ifndef FIX2_LEGACY_ONLY
            ext_lifecycle::TickResult r = ext_lifecycle::lifecycle_tick_keyed_ex(inst, ctx, adapter);
            char b[240];
            std::snprintf(b, sizeof b, "[B1] ran=%u trapped=%u failed=%u sum=%lld first_trap=%d "
                          "(want ran=1 trapped=1 failed=3 sum=42 DivByZero)",
                          r.ran, r.trapped, r.failed, (long long)r.sum, int(r.first_trap));
            ck(r.ran == 1 && r.trapped == 1 && r.failed == 3 && r.sum == 42 &&
               r.first_trap == TrapReason::DivByZero, b);
#endif
            context_t ctx2; ctx2.budget_remaining = 1'000'000'000LL; ctx2.max_call_depth = 64;
            int64_t legacy = ext_lifecycle::lifecycle_tick_keyed(inst, ctx2, adapter);
            char b2[200];
            std::snprintf(b2, sizeof b2, "[B2] legacy lifecycle_tick_keyed sum == 42 "
                          "(got %lld; 143 = the cross-module handle ran local tick)",
                          (long long)legacy);
            ck(legacy == 42, b2);
        }
#ifndef FIX2_LEGACY_ONLY
        {
            // TC62: the host did not record entry shapes -> refused, never entered.
            ModuleInstance inst;
            make_identity(inst, *m, provider, /*record_shapes=*/false);
            ck(ext_lifecycle::lifecycle_init_keyed(inst), "[B3] lifecycle_init_keyed (no shapes)");
            seed(inst, {{tick, 41}});
            context_t ctx; ctx.budget_remaining = 1'000'000'000LL; ctx.max_call_depth = 64;
            ext_lifecycle::TickResult r = ext_lifecycle::lifecycle_tick_keyed_ex(inst, ctx, adapter);
            char b[200];
            std::snprintf(b, sizeof b, "[B3] unrecorded entry shape: refused before entry "
                          "(ran=%u trapped=%u failed=%u sum=%lld)",
                          r.ran, r.trapped, r.failed, (long long)r.sum);
            ck(r.ran == 0 && r.trapped == 0 && r.failed == 1 && r.sum == 0, b);
            // ... and recording them afterwards (the engine updates the
            // assembled identity record in place) makes it run.
            ck(record_entry_shapes(inst, m->prog.funcs), "[B3] record_entry_shapes after assembly");
            r = ext_lifecycle::lifecycle_tick_keyed_ex(inst, ctx, adapter);
            std::snprintf(b, sizeof b, "[B3] after recording: ran=%u sum=%lld (want 1 / 42)",
                          r.ran, (long long)r.sum);
            ck(r.ran == 1 && r.failed == 0 && r.sum == 42, b);
        }
        {
            // The caller's budget is SHARED by every routine of a tick (the
            // engine never resets it): the first spin(1e6) exhausts it and the
            // second starts with what is left (nothing), so both trap.
            ModuleInstance inst;
            make_identity(inst, *m, provider, /*record_shapes=*/true);
            ck(ext_lifecycle::lifecycle_init_keyed(inst), "[B4] lifecycle_init_keyed");
            seed(inst, {{spin, 2000}, {spin, 2000}});
            context_t ctx; ctx.budget_remaining = 1'000'000; ctx.max_call_depth = 64;
            ext_lifecycle::TickResult r = ext_lifecycle::lifecycle_tick_keyed_ex(inst, ctx, adapter);
            char b[200];
            std::snprintf(b, sizeof b, "[B4] a large budget runs both spin routines "
                          "(ran=%u sum=%lld)", r.ran, (long long)r.sum);
            ck(r.ran == 2 && r.sum == 4000, b);
            context_t ctx2; ctx2.budget_remaining = 1'000'000; ctx2.max_call_depth = 64;
            seed(inst, {{spin, 1'000'000}, {spin, 1'000'000}});
            r = ext_lifecycle::lifecycle_tick_keyed_ex(inst, ctx2, adapter);
            std::snprintf(b, sizeof b, "[B4] one shared budget: the first spin exhausts it and the "
                          "second starts exhausted (ran=%u trapped=%u first_trap=%d)",
                          r.ran, r.trapped, int(r.first_trap));
            ck(r.ran == 0 && r.trapped == 2 && r.first_trap == TrapReason::BudgetExceeded, b);
        }
#endif
    }
#else
#  ifndef FIX2_LEGACY_ONLY
    std::printf("\n(Part B skipped: no keyed execution on this target, or FIX2_SKIP_PART_B. "
                "Part A4/A5 execute the handle-range refusal and the trapped/first_trap "
                "accounting through lifecycle_tick_keyed_with with a scripted call; the "
                "engine's real keyed call is covered only by Part B / "
                "keyed_dispatch_extensions on a keyed target)\n");
#  endif
#endif

    std::printf("\nfix2_interp_lifecycle_tick_test: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail ? 1 : 0;
}
