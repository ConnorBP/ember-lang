// fix_engine_keyed_test — regression gate for the engine-group fix round
// (security + quality audit): keyed dispatch host boundary, padding target,
// module registry reload, W^X page RAII, entry-shape (K5) metadata.
//
//   F29   padding target reads the context REGISTER (x19 / r14), never the
//         first user argument (arm64 wrote byte 8 + a std::string through it).
//   F58   safe keyed API refuses an entry whose declared signature does not
//         match the fixed thunk (slice param, 4 params, struct return, ...);
//         K5 repair: fails CLOSED for an unrecorded shape, refuses
//         expected_argc > 2, and classifies exactly like the hosts'
//         lifecycle.hpp host_signature_ok (full-width i64/u64 params only).
//   F69   padding target zeroes the second result word / float result.
//   F130  lazy identity record: Keyed instance without record refused, mode
//         mismatch refused, concurrent first calls do not race.
//   F139  ImplicitKeyedLayoutV1::plan_route_word + keyed_dispatch_route_word
//         let a host plan with the word the safe API derives (end-to-end).
//   F150  a padding hit through the safe API reports trapped=true.
//   F180  a busy context is refused.
//   F181  the checkpoint is installed even when inst.trap_stub is null; a
//         host-armed checkpoint is preserved.
//   F182  publish_module_generation swaps a generation in one ordered step
//         (keyed -> identity leaves no stale record); the legacy
//         register_module reload never exposes "no record" between
//         generations (Red 7 coherence, concurrent readers).
//   R2    compile_publish_module_checked publishes + hands off correctly.
//   F185  the lease invokes through the keyed thunk and checks the shape.
//   W^X   ScopedExecPage frees an unsealed page and restores the thread's
//         execute mode (Apple MAP_JIT).
//
// The keyed host API executes only on Win64-convention x86-64; on other
// targets those sections assert the fail-closed stub behaviour instead. Under
// the macOS x86-64 (Rosetta) test mirror the JIT is Win64-convention, so the
// trap stub below is declared ms_abi there; the test calls no natives.

#include "../src/engine.hpp"
#include "../src/context.hpp"
#include "../src/dispatch_table.hpp"
#include "../src/module_layout.hpp"
#include "../src/module_instance.hpp"
#include "../src/module_registry.hpp"
#include "../src/key_provider.hpp"
#include "../src/jit_memory.hpp"
#include "../src/codegen.hpp"
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../src/globals.hpp"
#include "../src/lifecycle.hpp"
#include "../src/module_build.hpp"
#include "../src/module_linker.hpp"     // round 2: TC4, TC67, RC69
#include "../src/hot_reload.hpp"        // round 2: TC50 (reload_function)
#include "../src/keyed_hot_reload.hpp"  // round 2: TC50, TC63 (reload_keyed_function)
#include "../src/keyed_dispatch.hpp"    // round 2: TC63 (keyed_dispatch_permute)
#include "../src/store_context.hpp"     // GA-SAFE-12: tls_store_context + pending OutOfMemory

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace ember;

static int g_fail = 0;
static int g_checks = 0;
static void ck(bool c, const char* m) {
    ++g_checks;
    std::printf("[%s] %s\n", c ? "PASS" : "FAIL", m);
    if (!c) g_fail = 1;
}

#if defined(__x86_64__) && !defined(_WIN32) && !defined(__linux__)
#  define FE_TRAP_ABI __attribute__((ms_abi))
#else
#  define FE_TRAP_ABI
#endif

#if defined(__GNUC__) && defined(__x86_64__)
static context_t* g_keyed_oom_expect_ctx = nullptr;
static int g_keyed_oom_saw_ctx = 0;
static FE_TRAP_ABI int64_t fe_keyed_oom_native() {
    g_keyed_oom_saw_ctx = (tls_store_context != nullptr && tls_store_context == g_keyed_oom_expect_ctx) ? 1 : 0;
    raise_pending_trap(tls_store_context, TrapReason::OutOfMemory, "keyed oom");
    return 123;
}
#endif

extern "C" FE_TRAP_ABI void fe_trap(context_t* ctx, int reason, const char* detail) {
    if (ctx) {
        ctx->last_trap = static_cast<TrapReason>(reason);
        ctx->last_error = detail ? detail : "";
        if (ctx->has_checkpoint) EMBER_LONGJMP(ctx->checkpoint, 1);
    }
    std::abort();
}

struct FixedProvider : public DerivedMaterialProvider {
    std::array<uint8_t, 32> material{};
    explicit FixedProvider(uint8_t fill) { material.fill(fill); }
    ExtensionResult<std::array<uint8_t, 32>> derive(const DerivationRequest&) const override {
        return make_extension_result_ok(material);
    }
};

struct Compiled {
    Program prog;
    std::vector<CompiledFn> fns;
    DispatchTable table;
    std::unordered_map<std::string, int> slots;
    std::unordered_map<std::string, NativeSig> natives;
    // Kept alive for a later (hot) reload against the same module.
    OpOverloadTable ov;
    StructLayoutTable layouts;
    std::vector<uint8_t> gbs;
    GlobalsBlock gb;
    CodeGenCtx cg;
    ~Compiled() { for (auto& fn : fns) if (fn.exec) free_executable(fn.exec); }
};

// Parse + sema (+ optionally compile). No natives, no globals. `qualified`
// keys the slot map the way hosts do (assign_script_slots: `Ns::name` for a
// namespaced fn); the default keys every fn by its bare name.
static std::unique_ptr<Compiled> build(const std::string& src, bool compile, void* trap_stub = nullptr,
                                       bool qualified = false,
                                       const std::unordered_map<std::string, NativeSig>* extra_natives = nullptr,
                                       bool debug_locs = false) {
    auto m = std::make_unique<Compiled>();
    if (extra_natives) m->natives = *extra_natives;
    auto lr = tokenize(src, "<fix-engine>"); if (!lr.ok) return nullptr;
    auto pr = parse(std::move(lr.toks)); if (!pr.ok) return nullptr;
    if (qualified) {
        m->slots = assign_script_slots(pr.program);
    } else {
        int si = 0; for (auto& fn : pr.program.funcs) { m->slots[fn.name] = si; fn.slot = si; ++si; }
    }
    m->layouts = build_struct_layouts(pr.program); pr.program.string_xor_key = 0;
    if (!sema(pr.program, m->natives, m->slots, 0, &m->ov, &m->layouts).ok) return nullptr;
    m->prog = std::move(pr.program);
    if (!compile) return m;
    m->table = DispatchTable(m->prog.funcs.size());
    m->gbs.assign(8, 0);
    m->gb.base = int64_t(m->gbs.data());
    g_globals_for_codegen = nullptr;
    CodeGenCtx& ctx = m->cg;
    ctx.globals_base = m->gb.base; ctx.dispatch_base = int64_t(m->table.base());
    ctx.natives = &m->natives; ctx.script_slots = &m->slots; ctx.structs = &m->layouts;
    ctx.globals_index = &m->gb.index; ctx.globals_types = &m->gb.types;
    ctx.use_context_reg = true;
    ctx.emit_depth_checks = true;
    ctx.emit_budget_checks = true;
    ctx.max_call_depth = 64;
    if (trap_stub) { ctx.trap_stub = trap_stub; ctx.trap_ctx = nullptr; }
    ctx.debug_trap_locs = debug_locs;
    for (auto& fn : m->prog.funcs) {
        auto cf = compile_func(fn, ctx);
        if (!cf.exec && !finalize(cf)) return nullptr;
        m->table.set(fn.slot, cf.entry);
        m->fns.push_back(std::move(cf));
    }
    return m;
}

static const FuncDecl* find_fn(const Compiled& m, const char* name) {
    for (const auto& f : m.prog.funcs) if (f.name == name) return &f;
    return nullptr;
}

[[maybe_unused]] static ModuleInstance make_identity(Compiled& m, const std::string& id,
                                    std::shared_ptr<const DerivedMaterialProvider> p) {
    ModuleInstance inst;
    inst.module_id = id;
    inst.provider = std::move(p);
    inst.mode = DispatchMode::Identity;
    inst.physical_slot_count = uint32_t(m.slots.size());
    inst.logical_slot_count = uint32_t(m.slots.size());
    inst.dispatch_base = int64_t(m.table.base());
    inst.entry_table = &m.table;
    for (const auto& [n, s] : m.slots) inst.named_entries[n] = uint32_t(s);
    return inst;
}

[[maybe_unused]] static int64_t lease_body_i64(KeyedLease& lease, int64_t arg) { return lease.invoke_i64(arg); }
[[maybe_unused]] static int64_t lease_body_void(KeyedLease& lease, int64_t) { return lease.invoke_void(); }

// ---------------------------------------------------------------------------
// Round 2 register probes (RC11/F69, RC12/TC61). Asm labels pin the symbol
// names so the Mach-O '_' prefix does not matter.
// ---------------------------------------------------------------------------
// The probe stores the registers a JIT entry could read as arguments:
// arm64: x0..x8 (x8 = AAPCS64 indirect-result pointer) + d0..d7;
// x86-64 (Win64 JIT convention): rcx, rdx, r8, r9.
#if (defined(__aarch64__) && (defined(__APPLE__) || defined(__linux__))) || \
    (defined(__GNUC__) && defined(__x86_64__) && !defined(__linux__))
alignas(16) uint64_t fe_probe_regs[17] __asm__("fe_probe_regs_buf") = {};
extern "C" int64_t fe_reg_probe() __asm__("fe_reg_probe_fn");
#endif
#if (defined(__aarch64__) && (defined(__APPLE__) || defined(__linux__)))
#  define FE_RAW_THUNK_PROBE 1
#  if defined(__APPLE__)
#    define FE_PAGE(s) s "@PAGE"
#    define FE_PAGEOFF(s) s "@PAGEOFF"
#    define FE_THUNK(s) "_" s
#  else
#    define FE_PAGE(s) s
#    define FE_PAGEOFF(s) ":lo12:" s
#    define FE_THUNK(s) s
#  endif
asm(".text\n"
    ".p2align 2\n"
    ".globl fe_reg_probe_fn\n"
    "fe_reg_probe_fn:\n"
    "  hint #34\n"
    "  adrp x9, " FE_PAGE("fe_probe_regs_buf") "\n"
    "  add  x9, x9, " FE_PAGEOFF("fe_probe_regs_buf") "\n"
    "  stp  x0, x1, [x9]\n"
    "  stp  x2, x3, [x9, #16]\n"
    "  stp  x4, x5, [x9, #32]\n"
    "  stp  x6, x7, [x9, #48]\n"
    "  str  x8, [x9, #64]\n"
    "  str  d0, [x9, #72]\n"
    "  str  d1, [x9, #80]\n"
    "  str  d2, [x9, #88]\n"
    "  str  d3, [x9, #96]\n"
    "  str  d4, [x9, #104]\n"
    "  str  d5, [x9, #112]\n"
    "  str  d6, [x9, #120]\n"
    "  str  d7, [x9, #128]\n"
    "  mov  x0, #7\n"
    "  ret\n");
// Wide prototypes over the real raw thunks: the extra integer/float params
// and the >16-byte struct return seed x2..x7, d0..d7 and x8 with sentinels a
// thunk must not forward to the entry.
struct FeBig { uint64_t w[4]; };
extern "C" FeBig fe_void_wide(void*, context_t*, uint64_t, uint64_t, uint64_t, uint64_t,
                              uint64_t, uint64_t, double, double, double, double,
                              double, double, double, double) __asm__(FE_THUNK("ember_call_void_thunk"));
extern "C" FeBig fe_i64_wide(void*, context_t*, int64_t, uint64_t, uint64_t, uint64_t,
                             uint64_t, uint64_t, double, double, double, double,
                             double, double, double, double) __asm__(FE_THUNK("ember_call_i64_thunk"));
extern "C" FeBig fe_i64_i64_wide(void*, context_t*, int64_t, int64_t, uint64_t, uint64_t,
                                 uint64_t, uint64_t, double, double, double, double,
                                 double, double, double, double) __asm__(FE_THUNK("ember_call_i64_i64_thunk"));
#elif defined(__GNUC__) && defined(__x86_64__) && !defined(__linux__)
#  define FE_RAW_THUNK_PROBE 1
asm(".text\n"
    ".p2align 4\n"
    ".globl fe_reg_probe_fn\n"
    "fe_reg_probe_fn:\n"
    "  movq %rcx, fe_probe_regs_buf(%rip)\n"
    "  movq %rdx, fe_probe_regs_buf+8(%rip)\n"
    "  movq %r8,  fe_probe_regs_buf+16(%rip)\n"
    "  movq %r9,  fe_probe_regs_buf+24(%rip)\n"
    "  movl $7, %eax\n"
    "  retq\n");
// Wide Win64 prototypes over the real raw thunks: r8/r9 seeds.
extern "C" FE_TRAP_ABI int64_t fe_void_wide(void*, context_t*, uint64_t, uint64_t)
    __asm__("ember_call_void_thunk");
extern "C" FE_TRAP_ABI int64_t fe_i64_wide(void*, context_t*, int64_t, uint64_t)
    __asm__("ember_call_i64_thunk");
#endif

// RC11 / F69: call `pad` with the context register (x19 / r14) = ctx, a
// poison first argument and sentinels in the second GP result word and the
// first two float result registers; report what the target left in
// out[0..3] = {x0|rax, x1|rdx, d0|xmm0, d1|xmm1}. Returns false when this
// target has no register-level probe.
[[maybe_unused]] static bool pad_result_regs(const void* pad, context_t* ctx, uint64_t out[4]) {
#if defined(__aarch64__) && defined(__GNUC__)
    uint64_t a, b, e, f;
    __asm__ volatile(
        "mov x19, %[c]\n"
        "movz x0, #0x1111\n"
        "movz x1, #0x2222\n"
        "fmov d0, x1\n"
        "fmov d1, x1\n"
        "blr %[p]\n"
        "mov %[a], x0\n"
        "mov %[b], x1\n"
        "fmov %[e], d0\n"
        "fmov %[f], d1\n"
        : [a] "=r"(a), [b] "=r"(b), [e] "=r"(e), [f] "=r"(f)
        : [c] "r"(ctx), [p] "r"(pad)
        : "x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11",
          "x12", "x13", "x14", "x15", "x16", "x17", "x19", "x30", "v0", "v1",
          "memory", "cc");
    out[0] = a; out[1] = b; out[2] = e; out[3] = f;
    return true;
#elif defined(__x86_64__) && defined(__GNUC__)
    uint64_t a, b, e, f;
    __asm__ volatile(
        "movq %[c], %%r14\n"
        "movq $0x1111, %%rcx\n"
        "movq $0x2222, %%rdx\n"
        "movq %%rdx, %%xmm0\n"
        "movq %%rdx, %%xmm1\n"
        "subq $128, %%rsp\n"          // step over the SysV red zone
        "callq *%[p]\n"
        "addq $128, %%rsp\n"
        "movq %%rax, %[a]\n"
        "movq %%rdx, %[b]\n"
        "movq %%xmm0, %[e]\n"
        "movq %%xmm1, %[f]\n"
        : [a] "=r"(a), [b] "=r"(b), [e] "=r"(e), [f] "=r"(f)
        : [c] "r"(ctx), [p] "r"(pad)
        : "rax", "rcx", "rdx", "r8", "r9", "r10", "r11", "r14", "xmm0", "xmm1",
          "memory", "cc");
    out[0] = a; out[1] = b; out[2] = e; out[3] = f;
    return true;
#else
    (void)pad; (void)ctx; (void)out;
    return false;
#endif
}

// A keyed module for the keyed reload checks (TC50 / TC63): manifest + plan +
// record over `m`'s compiled entries.
struct KeyedFixture {
    ModuleManifest man;
    ModuleLayoutPlan plan;
    RecordBuilderStorage st;
    ModuleDispatchRecord rec{};
    bool ok = false;
};
[[maybe_unused]] static std::unique_ptr<KeyedFixture> make_keyed(Compiled& m, const std::string& id,
                                                                 uint64_t route_word) {
    auto kf = std::make_unique<KeyedFixture>();
    kf->man.module_id = id;
    for (const auto& fn : m.prog.funcs) {
        ModuleCallable c;
        c.name = fn.ns.empty() ? fn.name : fn.ns + "::" + fn.name;
        c.logical_slot = uint32_t(fn.slot);
        c.abi_fingerprint = 0x100 + fn.params.size();   // one domain per arity
        c.host_shape = entry_shape_of(fn);
        kf->man.callables.push_back(c);
    }
    std::sort(kf->man.callables.begin(), kf->man.callables.end(),
              [](const ModuleCallable& a, const ModuleCallable& b) { return a.logical_slot < b.logical_slot; });
    auto p = ImplicitKeyedLayoutV1().plan_route_word(kf->man, route_word);
    if (!p) return kf;
    kf->plan = std::move(*p.value);
    auto r = build_module_dispatch_record(kf->st, kf->plan, [&](uint32_t phys) -> void* {
        return m.table.get(int(kf->plan.physical_entries[phys].logical_slot));
    });
    if (!r) return kf;
    kf->rec = *r.value;
    kf->ok = true;
    return kf;
}

int main() {
    std::printf("== fix_engine_keyed_test ==\n");

    // -------------------------------------------------------------------
    // K5 / F58: entry_shape_of classification (all targets).
    // -------------------------------------------------------------------
    {
        auto m = build(
            "struct Big { a: i64; b: i64; c: i64; }\n"
            "enum Color : i64 { Red, Green }\n"
            "fn ok0() -> i64 { return 5; }\n"
            "fn ok1(x: i64) -> i64 { return x * 2; }\n"
            "fn ok2(x: i64, y: u64) -> u8 { return 1 as u8; }\n"
            "fn okv() { }\n"
            "fn okb() -> bool { return true; }\n"
            "fn oke() -> Color { return Color::Green; }\n"
            "fn oku1(x: u64) -> i32 { return 1; }\n"
            "fn bad_i32(x: i32) -> i64 { return 1; }\n"
            "fn bad_i8(x: i8) -> i64 { return 1; }\n"
            "fn bad_u8(x: u8) -> i64 { return 1; }\n"
            "fn bad_bool(x: bool) -> i64 { return 1; }\n"
            "fn bad_enum(c: Color) -> i64 { return 1; }\n"
            "fn bad_handle(f: fn(i64) -> i64) -> i64 { return 1; }\n"
            "fn bad_slice(s: i64[]) -> i64 { return 7; }\n"
            "fn bad_arr(a: i64[4]) -> i64 { return 7; }\n"
            "fn bad_struct(b: Big) -> i64 { return 7; }\n"
            "fn bad3(a: i64, b: i64, c: i64) -> i64 { return b; }\n"
            "fn bad4(a: i64, b: i64, c: i64, d: i64) -> i64 { return b; }\n"
            "fn bad_ret() -> Big { return Big { a: 1, b: 2, c: 3 }; }\n"
            "fn bad_fret() -> f64 { return 1.5; }\n"
            "fn bad_f32ret() -> f32 { return 1.5 as f32; }\n"
            "fn bad_fparam(x: f64) -> i64 { return 1; }\n"
            "fn bad_sret(s: i64[]) -> i64[] { return s; }\n"
            "fn bad_hret() -> fn(i64) -> i64 { return &ok1; }\n"
            "fn main() -> i64 { return 0; }\n", false);
        ck(m != nullptr, "shape: module parses + sema");
        if (m) {
            auto sh = [&](const char* n) { return entry_shape_of(*find_fn(*m, n)); };
            ck(entry_shape_host_callable(sh("ok0"), 0), "shape: fn() -> i64 enterable with 0 args");
            ck(!entry_shape_host_callable(sh("ok0"), 1), "shape: fn() -> i64 NOT enterable with 1 arg");
            ck(entry_shape_host_callable(sh("ok1"), 1), "shape: fn(i64) -> i64 enterable with 1 arg");
            ck(!entry_shape_host_callable(sh("ok1"), 0), "shape: fn(i64) -> i64 NOT enterable with 0 args");
            ck(entry_shape_host_callable(sh("ok2"), 2), "shape: fn(i64, u64) -> u8 enterable with 2 args");
            ck(entry_shape_host_callable(sh("okv"), 0), "shape: fn() (void) enterable with 0 args");
            ck(entry_shape_host_callable(sh("okb"), 0), "shape: bool return enterable");
            ck(entry_shape_host_callable(sh("oke"), 0), "shape: typed-enum return enterable (an integer)");
            ck(entry_shape_host_callable(sh("oku1"), 1), "shape: fn(u64) -> i32 enterable with 1 arg");
            ck(!entry_shape_host_callable(sh("bad_i32"), 1), "shape: narrow i32 param refused (K5 host rule)");
            ck(!entry_shape_host_callable(sh("bad_i8"), 1), "shape: narrow i8 param refused");
            ck(!entry_shape_host_callable(sh("bad_u8"), 1), "shape: narrow u8 param refused");
            ck(!entry_shape_host_callable(sh("bad_bool"), 1), "shape: bool param refused");
            ck(!entry_shape_host_callable(sh("bad_enum"), 1), "shape: typed-enum param refused");
            ck(!entry_shape_host_callable(sh("bad_handle"), 1), "shape: fn-handle param refused");
            ck(!entry_shape_host_callable(sh("bad_slice"), 1) && !entry_shape_host_callable(sh("bad_slice"), 2),
               "shape: slice param never thunk-enterable");
            ck(!entry_shape_host_callable(sh("bad_arr"), 1), "shape: array param refused");
            ck(!entry_shape_host_callable(sh("bad_struct"), 1), "shape: struct param refused");
            ck(!entry_shape_host_callable(sh("bad4"), -1), "shape: 4 params never thunk-enterable");
            ck(!entry_shape_host_callable(sh("bad4"), 4) && !entry_shape_host_callable(sh("bad3"), 3),
               "shape: argc > 2 names no thunk (refused even when param_count == argc)");
            ck(!entry_shape_host_callable(sh("bad_ret"), 0), "shape: struct return (hidden ptr) refused");
            ck(!entry_shape_host_callable(sh("bad_fret"), 0), "shape: f64 return refused");
            ck(!entry_shape_host_callable(sh("bad_f32ret"), 0), "shape: f32 return refused");
            ck(!entry_shape_host_callable(sh("bad_fparam"), 1), "shape: float param refused");
            ck(!entry_shape_host_callable(sh("bad_sret"), 1), "shape: slice param + slice return refused");
            ck(!entry_shape_host_callable(sh("bad_hret"), 0), "shape: fn-handle return refused");
            ck(!entry_shape_host_callable(EntryShape{}, 0), "shape: unrecorded shape is never 'callable'");
            // K5: one rule. The engine's classifier must agree with the hosts'
            // lifecycle.hpp host_signature_ok for every function x thunk.
            const struct { HostThunk k; int argc; } thunks[] = {
                {HostThunk::Void, 0}, {HostThunk::I64Arg, 1}, {HostThunk::I64I64, 2}};
            int disagreements = 0;
            for (const auto& fn : m->prog.funcs) {
                for (const auto& th : thunks) {
                    bool eng = entry_shape_host_callable(entry_shape_of(fn), th.argc);
                    bool host = host_signature_ok(fn, th.k);
                    if (eng != host) {
                        ++disagreements;
                        std::printf("  K5 mismatch: %s argc=%d engine=%d host=%d\n",
                                    fn.name.c_str(), th.argc, int(eng), int(host));
                    }
                }
            }
            ck(disagreements == 0, "K5: engine entry_shape_host_callable == lifecycle host_signature_ok "
                                   "(every fn x void/i64/i64_i64 thunk)");
        }
    }

    // -------------------------------------------------------------------
    // F139: plan(manifest, key) == plan_route_word(manifest, derive_route_word(key)).
    // -------------------------------------------------------------------
    {
        ModuleManifest man;
        man.module_id = "fe.plan";
        for (uint32_t i = 0; i < 6; ++i) {
            ModuleCallable c; c.name = "f" + std::to_string(i); c.logical_slot = i;
            c.abi_fingerprint = 0x1000 + (i % 2);
            man.callables.push_back(c);
        }
        const uint8_t key[8] = {1, 2, 3, 4, 5, 6, 7, 8};
        ImplicitKeyedLayoutV1 planner;
        auto a = planner.plan(man, BuildKeyView{key, sizeof(key)});
        auto b = planner.plan_route_word(man, derive_route_word(BuildKeyView{key, sizeof(key)}));
        ck(a && b, "F139: both planner entry points succeed");
        if (a && b) {
            ck(a.value->build_physical_placement == b.value->build_physical_placement,
               "F139: plan(key) and plan_route_word(derive_route_word(key)) place identically");
        }
        ModuleManifest empty; empty.module_id = "fe.empty";
        ck(!planner.plan_route_word(empty, 1), "F139: plan_route_word validates the manifest");
    }

    // -------------------------------------------------------------------
    // F182 / Red 7: module generations in the registry.
    // -------------------------------------------------------------------
    {
        // Generations of a keyed module: each record names its own table.
        constexpr int G = 5;
        std::vector<std::unique_ptr<DispatchTable>> tabs;
        std::vector<ModuleDispatchRecord> recs(G);
        for (int i = 0; i < G; ++i) {
            tabs.push_back(std::make_unique<DispatchTable>(4 + i));
            recs[i].mode = DispatchMode::Keyed;
            recs[i].physical_slots = tabs[i]->slots.data();
            recs[i].physical_slot_count = uint32_t(4 + i);
            recs[i].logical_slot_count = 2;
        }
        auto coherent = [&](const ModuleDispatchRecord* r) {
            if (!r || r->mode != DispatchMode::Keyed || !r->physical_slots ||
                r->logical_slot_count > r->physical_slot_count) return false;
            for (int i = 0; i < G; ++i)
                if (r == &recs[i]) return r->physical_slots == tabs[i]->slots.data();
            return false;
        };
        // Writer runs `publish(i)` for generations 1..G-1, 20 cycles, while two
        // readers acquire-load the record 300 times each (the shape of
        // examples/keyed_dispatch_modules_test.cpp section 4).
        auto race = [&](ModuleRegistry& reg, uint32_t id, auto publish, int& bad) {
            std::atomic<int> nbad{0};
            std::atomic<bool> stop{false};
            std::thread writer([&] {
                for (int cycle = 0; cycle < 20; ++cycle)
                    for (int i = 1; i < G; ++i) { publish(i); std::this_thread::yield(); }
                stop.store(true);
            });
            auto reader = [&] {
                for (int i = 0; i < 300; ++i) {
                    if (!coherent(reg.dispatch_record(id)) ||
                        reg.dispatch_mode(id) != DispatchMode::Keyed)
                        nbad.fetch_add(1);
                    std::this_thread::yield();
                }
            };
            std::thread r1(reader), r2(reader);
            writer.join(); r1.join(); r2.join();
            bad = nbad.load();
        };
        std::string err;
        {
            // (a) Legacy three-call reload: register_module; set count; publish.
            ModuleRegistry reg(4);
            uint32_t id = reg.register_module("lib", tabs[0]->base(), &err);
            reg.set_dispatch_slot_count(id, 2);
            reg.publish_dispatch_record(id, &recs[0]);
            int bad = -1;
            race(reg, id, [&](int i) {
                reg.register_module("lib", tabs[i]->base(), &err);
                reg.set_dispatch_slot_count(id, 2);
                reg.publish_dispatch_record(id, &recs[i]);
            }, bad);
            ck(bad == 0, "F182/Red 7: legacy register_module reload never exposes 'no record' "
                         "between keyed generations (2 readers x 300 reads)");
            // The legacy reload alone leaves the previous generation published
            // (the caller republishes); an identity relink unpublishes it.
            std::vector<void*> t_id(3, reinterpret_cast<void*>(0x2000));
            reg.register_module("lib", t_id.data(), &err);
            ck(coherent(reg.dispatch_record(id)), "F182: legacy reload keeps the old (complete) generation");
            reg.set_dispatch_slot_count(id, 3);
            reg.publish_dispatch_record(id, nullptr);
            ck(reg.dispatch_mode(id) == DispatchMode::Identity && reg.logical_slot_count(id) == 3,
               "F182: legacy identity relink completed by publishing nullptr");
        }
        {
            // (b) publish_module_generation keyed -> keyed under readers.
            ModuleRegistry reg(4);
            uint32_t id = reg.publish_module_generation("lib", tabs[0]->base(), 2, &recs[0], &err);
            ck(id == 0 && reg.dispatch_record(id) == &recs[0] && reg.dispatch_slot_count(id) == 2,
               "F182: publish_module_generation registers a keyed generation");
            int bad = -1;
            race(reg, id, [&](int i) {
                reg.publish_module_generation("lib", tabs[i]->base(), 2, &recs[i], &err);
            }, bad);
            ck(bad == 0, "F182: publish_module_generation keyed reloads are coherent for readers");
            ck(reg.resolve(id) == tabs[G - 1]->base() && reg.dispatch_record(id) == &recs[G - 1],
               "F182: last keyed generation fully published (record + table)");
            // (c) keyed -> identity: no stale record or count survives.
            std::vector<void*> t_id(3, reinterpret_cast<void*>(0x2000));
            uint32_t id2 = reg.publish_module_generation("lib", t_id.data(), int64_t(t_id.size()),
                                                         nullptr, &err);
            ck(id2 == id, "F182: generation reload keeps the module id");
            ck(reg.dispatch_record(id) == nullptr && reg.dispatch_mode(id) == DispatchMode::Identity,
               "F182: keyed -> identity relink unpublishes the keyed record");
            ck(reg.logical_slot_count(id) == 3 && reg.physical_slot_count(id) == 3 &&
               reg.dispatch_slot_count(id) == 3,
               "F182: counts == the new identity table size (no stale larger logical count)");
            ck(reg.resolve(id) == t_id.data(), "F182: resolve returns the new identity table");
            // (d) identity -> keyed.
            reg.publish_module_generation("lib", tabs[1]->base(), 2, &recs[1], &err);
            ck(reg.dispatch_record(id) == &recs[1] && reg.logical_slot_count(id) == 2,
               "F182: identity -> keyed publishes the new record");
            // Failure modes do not mutate.
            ck(reg.publish_module_generation("lib", nullptr, 1, nullptr, &err) == UINT32_MAX &&
               reg.dispatch_record(id) == &recs[1], "F182: null table refused without mutating");
            ck(reg.publish_module_generation("lib", tabs[2]->base(), -1, nullptr, &err) == UINT32_MAX &&
               reg.dispatch_record(id) == &recs[1], "F182: negative count refused without mutating");
            // Handle record follows a generation reload (no stale wider count).
            uint8_t allow[1] = {0x7};
            reg.publish_module_generation("lib", t_id.data(), 3, nullptr, &err, allow, 3);
            ModuleHandleRecord hr = reg.handle_record(id);
            ck(hr.dispatch_base == t_id.data() && hr.slot_count == 3 && hr.allowlist_base == allow,
               "F182: handle record reflects the new generation");
        }
    }

    // -------------------------------------------------------------------
    // R2 / F182: compile_publish_module_checked publishes through
    // publish_module_generation (a keyed record left under the name is
    // unpublished) and hands the finalized fns to the caller. JIT targets
    // only (like the F29 block).
    // -------------------------------------------------------------------
#if defined(__x86_64__) || (defined(__aarch64__) && (defined(__APPLE__) || defined(__linux__)))
    {
        auto m = build("fn main() -> i64 { return 7; }\nfn two() -> i64 { return 2; }\n", false);
        ck(m != nullptr, "R2: parse + sema");
        if (m) {
            std::string err;
            ModuleRegistry reg(4);
            std::vector<void*> old_t(9, reinterpret_cast<void*>(0x3000));
            DispatchTable old_phys(9);
            ModuleDispatchRecord krec{};
            krec.mode = DispatchMode::Keyed;
            krec.physical_slots = old_phys.slots.data();
            krec.physical_slot_count = 9;
            krec.logical_slot_count = 9;
            uint32_t kid = reg.publish_module_generation("__main__", old_t.data(), 9, &krec, &err);
            DispatchTable table(m->prog.funcs.size());
            std::vector<uint8_t> gbs(8, 0);
            GlobalsBlock gb; gb.base = int64_t(gbs.data());
            g_globals_for_codegen = nullptr;
            OpOverloadTable ov;
            auto layouts = build_struct_layouts(m->prog);
            CodeGenCtx ctx;
            ctx.globals_base = gb.base; ctx.dispatch_base = int64_t(table.base());
            ctx.registry_base = int64_t(reg.base());
            ctx.natives = &m->natives; ctx.script_slots = &m->slots; ctx.structs = &layouts;
            ctx.globals_index = &gb.index; ctx.globals_types = &gb.types;
            ctx.use_context_reg = true;
            ctx.emit_depth_checks = true;
            ctx.emit_budget_checks = true;
            ctx.max_call_depth = 64;
            std::vector<CompiledFn> fns;
            auto rep = compile_publish_module_checked(m->prog.funcs, m->slots, ctx, table, reg,
                                                      "__main__", fns, /*reject_trewalker=*/false, &err);
            ck(rep.ok && rep.published && rep.module_id == kid && fns.size() == 2,
               "R2: module built, published under the existing id, fns handed off");
            ck(reg.dispatch_record(kid) == nullptr && reg.dispatch_slot_count(kid) == 2 &&
               reg.logical_slot_count(kid) == 2 && reg.resolve(kid) == table.base(),
               "F182: the host publication unpublished the stale keyed record (counts == 2)");
            bool entries_match = true;
            for (const auto& f : m->prog.funcs) {
                void* e = table.get(f.slot);
                bool owned = false;
                for (const auto& cf : fns) if (cf.entry == e && cf.exec) owned = true;
                if (!e || !owned) entries_match = false;
            }
            ck(entries_match, "R2: every published slot is a page owned by out_fns (none freed)");
            if (rep.ok) {
                context_t c; c.budget_remaining = 1'000'000'000LL;
                ck(ember_call_void(table.get(m->slots.at("main")), &c) == 7,
                   "R2: the published entry runs (main() == 7)");
            }
            for (auto& cf : fns) if (cf.exec) free_executable(cf.exec);
        }
    }
#endif

    // -------------------------------------------------------------------
    // W^X: ScopedExecPage frees an unsealed page + restores execute mode.
    // -------------------------------------------------------------------
    {
        std::vector<uint8_t> junk(64, 0xCC);
        void* p = nullptr;
        {
            ScopedExecPage page(junk);
            p = page.get();
            ck(p != nullptr, "W^X: ScopedExecPage allocates an RW page");
            // dropped unsealed (an early-exit / exception path)
        }
        ck(p != nullptr, "W^X: unsealed page released by the destructor");
        ScopedExecPage sealed(junk);
        ck(sealed.seal() && sealed.sealed(), "W^X: seal() flips the page RX");
        free_executable(sealed.release());
    }

    // -------------------------------------------------------------------
    // F29 / F69: the installed padding target vs. a poison first argument.
    // -------------------------------------------------------------------
#if defined(__x86_64__) || (defined(__aarch64__) && (defined(__APPLE__) || defined(__linux__)))
    {
        // JIT code runs right after the W^X block above on this thread: a
        // left-behind MAP_JIT write mode would fault here.
        auto m = build("fn main() -> i64 { return 42; }\n", true);
        ck(m != nullptr, "F29: compile a probe module");
        if (m) {
            context_t ctx; ctx.budget_remaining = 1'000'000'000LL;
            ck(ember_call_void(m->table.get(0), &ctx) == 42,
               "W^X: JIT code still executes after an unsealed ScopedExecPage drop");
        }
        alignas(16) static uint8_t victim[512];
        std::memset(victim, 0x5A, sizeof(victim));
        context_t ctx; ctx.budget_remaining = 1'000'000'000LL;
        void* pad = const_cast<void*>(ember_keyed_padding_trap_target());
        int64_t r = ember_call_i64(pad, &ctx, reinterpret_cast<int64_t>(victim));
        bool untouched = true;
        for (uint8_t b : victim) if (b != 0x5A) { untouched = false; break; }
        ck(untouched, "F29: padding target never writes through the first (user) argument");
        ck(ctx.last_trap == TrapReason::KeyedDispatchPadding,
           "F29: padding target records KeyedDispatchPadding on the context REGISTER's ctx");
        ck(r == 0, "F29/F69: padding target returns a neutral 0");
        context_t ctx2;
        int64_t r2 = ember_call_i64(pad, &ctx2, 41);   // pre-fix arm64: SIGSEGV at 41+16
        ck(r2 == 0 && ctx2.last_trap == TrapReason::KeyedDispatchPadding,
           "F29: a non-pointer first argument is harmless");
    }
#endif

    // -------------------------------------------------------------------
    // Keyed host API (x86-64: Win64 and Linux SysV).
    // -------------------------------------------------------------------
#if defined(__x86_64__)
    auto trap = reinterpret_cast<void*>(&fe_trap);
    auto prov = std::make_shared<FixedProvider>(0x11);
    DispatchKeyAdapter adapter(prov);
    {
        auto m = build(
            "struct Big { a: i64; b: i64; c: i64; }\n"
            "fn main() -> i64 { return 5; }\n"
            "fn dbl(x: i64) -> i64 { return x * 2; }\n"
            "fn bad_slice(s: i64[]) -> i64 { return s[0]; }\n"
            "fn bad4(a: i64, b: i64, c: i64, d: i64) -> i64 { return b; }\n"
            "fn bad_ret() -> Big { return Big { a: 1, b: 2, c: 3 }; }\n"
            "fn spin() -> i64 { let mut i: i64 = 0; while (true) { i = i + 1; } return i; }\n"
            "enum Color : i64 { Red, Green }\n"
            "fn col() -> Color { return Color::Green; }\n"
            "fn narrow(a: i8) -> i64 { return a as i64; }\n"
            "fn boolp(b: bool) -> i64 { if (b) { return 1; } return 0; }\n"
            "fn fret() -> f64 { return 2.5; }\n"
            "fn two(a: i64, b: i64) -> i64 { return 78; }\n",
            true, trap);
        ck(m != nullptr, "keyed: compile shape module (with trap stub)");
        if (m) {
            // ---- K5 repair: an instance with NO recorded shapes fails closed ----
            auto legacy = make_identity(*m, "fe.legacy", prov);
            context_t c0; c0.budget_remaining = 1'000'000'000LL;
            auto r0 = ember_call_keyed_void(legacy, "main", c0, adapter);
            ck(!r0.ok && !r0.trapped && c0.call_depth == 0,
               "K5: unrecorded shapes refused (no fail-open legacy entry)");
            auto r0s = ember_call_keyed_void(legacy, "bad_slice", c0, adapter);
            ck(!r0s.ok && !r0s.trapped, "K5: unrecorded slice-param entry refused (was entered with {0,&ctx})");
            auto r0t = ember_call_keyed_i64(legacy, "two", c0, 1, adapter);
            ck(!r0t.ok && !r0t.trapped, "K5: unrecorded 2-param entry via the i64 thunk refused");
            auto r0f = ember_call_keyed_void(legacy, "fret", c0, adapter);
            ck(!r0f.ok && r0f.value == 0, "K5: unrecorded f64-return entry refused (was raw 2.5 bits)");
            auto r0r = resolve_entry_keyed(legacy, LogicalCallableId{uint32_t(m->slots.at("main")), 0}, adapter);
            ck(!r0r, "K5: resolve_entry_keyed refuses an unrecorded slot");
            context_t cl0; cl0.budget_remaining = 1'000'000'000LL;
            auto l0 = resolve_entry_keyed_leased(legacy, LogicalCallableId{uint32_t(m->slots.at("dbl")), 0},
                                                 cl0, 8, &lease_body_i64, adapter);
            ck(!l0.ok && !l0.trapped, "K5: lease over an unrecorded slot refused");
            // Recording AFTER the identity record was assembled (e.g. by
            // thread_init_keyed) updates it in place.
            ck(record_entry_shapes(legacy, m->prog.funcs), "K5: record_entry_shapes after assembly");
            auto r0b = ember_call_keyed_void(legacy, "main", c0, adapter);
            ck(r0b.ok && r0b.value == 5, "K5: shapes recorded after assembly are honoured");

            // ---- F58: shapes recorded ----
            auto inst = make_identity(*m, "fe.shapes", prov);
            ck(record_entry_shapes(inst, m->prog.funcs), "F58: record_entry_shapes");
            context_t c; c.budget_remaining = 1'000'000'000LL;
            auto ok0 = ember_call_keyed_void(inst, "main", c, adapter);
            ck(ok0.ok && ok0.value == 5, "F58: fn main() -> i64 via keyed void: ok");
            ck(ok0.trap == TrapReason::None, "TC42: a normal keyed call reports trap == None");
            auto ok1 = ember_call_keyed_i64(inst, "dbl", c, 21, adapter);
            ck(ok1.ok && ok1.value == 42, "F58: fn dbl(i64) via keyed i64: ok");
            auto w1 = ember_call_keyed_void(inst, "dbl", c, adapter);
            ck(!w1.ok && !w1.trapped, "F58: arity mismatch (dbl via void thunk) refused before entry");
            auto s1 = ember_call_keyed_i64(inst, "bad_slice", c, 0x1000, adapter);
            ck(!s1.ok && !s1.trapped, "F58: slice-param entry refused before entry (would read {a, &ctx})");
            auto s2 = ember_call_keyed_i64_i64(inst, "bad_slice", c, 0x1000, 1 << 20, adapter);
            ck(!s2.ok && !s2.trapped, "F58: slice-param entry refused via i64_i64 too");
            auto s4 = ember_call_keyed_i64_i64(inst, "bad4", c, 1, 2, adapter);
            ck(!s4.ok && !s4.trapped, "F58: 4-param entry refused (would read the route word)");
            auto sr = ember_call_keyed_void(inst, "bad_ret", c, adapter);
            ck(!sr.ok && !sr.trapped, "F58: struct-return entry refused (hidden pointer = entry page)");
            uint32_t slice_slot = uint32_t(m->slots.at("bad_slice"));
            auto rs = resolve_entry_keyed(inst, LogicalCallableId{slice_slot, 0}, adapter);
            ck(!rs, "F58: resolve_entry_keyed refuses a non-thunk-enterable entry");
            auto rm = resolve_entry_by_name_keyed(inst, "dbl", adapter, 1);
            ck(bool(rm), "F58: resolve_entry_by_name_keyed(dbl, argc=1) ok");
            auto rm0 = resolve_entry_by_name_keyed(inst, "dbl", adapter, 0);
            ck(!rm0, "F58: resolve_entry_by_name_keyed(dbl, argc=0) refused");
            auto fp = resolve_entry_keyed(inst, LogicalCallableId{uint32_t(m->slots.at("dbl")), 0xDEAD}, adapter);
            ck(!fp, "F58: a non-zero LogicalCallableId::abi_fingerprint is checked");
            // R3: no fixed thunk passes > 2 args, so expected_argc > 2 is refused.
            uint32_t bad4_slot = uint32_t(m->slots.at("bad4"));
            ck(!resolve_entry_keyed(inst, LogicalCallableId{bad4_slot, 0}, adapter, 4),
               "R3: resolve_entry_keyed(bad4, expected_argc=4) refused (no raw 4-param entry)");
            ck(!resolve_entry_keyed(inst, LogicalCallableId{bad4_slot, 0}, adapter, -1),
               "R3: resolve_entry_keyed(bad4, any arity) refused");
            ck(!resolve_entry_by_name_keyed(inst, "dbl", adapter, 3), "R3: expected_argc=3 refused");
            // R5: the hosts' K5 rules (lifecycle.hpp).
            auto en = ember_call_keyed_i64(inst, "narrow", c, 0x12345, adapter);
            ck(!en.ok && !en.trapped, "R5: narrow (i8) param refused like the hosts do");
            auto eb = ember_call_keyed_i64(inst, "boolp", c, 2, adapter);
            ck(!eb.ok && !eb.trapped, "R5: bool param refused like the hosts do");
            auto ee = ember_call_keyed_void(inst, "col", c, adapter);
            ck(ee.ok && ee.value == 1, "R5: typed-enum return accepted like the hosts do");
            auto ef = ember_call_keyed_void(inst, "fret", c, adapter);
            ck(!ef.ok && !ef.trapped, "F58: f64 return refused");
            auto et = ember_call_keyed_i64(inst, "two", c, 1, adapter);
            ck(!et.ok && !et.trapped, "F58: 2-param entry via the i64 thunk refused");
            auto et2 = ember_call_keyed_i64_i64(inst, "two", c, 1, 2, adapter);
            ck(et2.ok && et2.value == 78, "F58: 2-param entry via the i64_i64 thunk ok");
            ck(c.call_depth == 0 && c.last_trap == TrapReason::None, "F58: refused calls leave ctx untouched");

            // ---- F181: no inst.trap_stub, code compiled with a stub ----
            context_t ct; ct.budget_remaining = 5000;
            auto tr = ember_call_keyed_void(inst, "spin", ct, adapter);
            ck(!tr.ok && tr.trapped, "F181: trap recovered although inst.trap_stub is null");
            ck(tr.trap == TrapReason::BudgetExceeded,
               "TC42: CallResult::trap carries the structured reason (BudgetExceeded)");
            ck(ember_current_keyed_runtime() == nullptr, "F181: TLS runtime cleared after the trap");
            ck(ct.call_depth == 0 && !ct.has_checkpoint, "F181: ctx reset + checkpoint flag restored");
            // Host-armed checkpoint survives a keyed call.
            context_t ch; ch.budget_remaining = 1'000'000'000LL;
            std::memset(&ch.checkpoint, 0xA5, sizeof(ch.checkpoint));
            ch.has_checkpoint = true;
            auto hr = ember_call_keyed_void(inst, "main", ch, adapter);
            bool same = true;
            const uint8_t* cp = reinterpret_cast<const uint8_t*>(&ch.checkpoint);
            for (size_t i = 0; i < sizeof(ch.checkpoint); ++i) if (cp[i] != 0xA5) { same = false; break; }
            ck(hr.ok && ch.has_checkpoint && same, "F181: host checkpoint (jmp_buf + flag) preserved");

            // ---- F180: busy context refused ----
            context_t cb; cb.budget_remaining = 1'000'000'000LL; cb.call_depth = 1;
            auto br = ember_call_keyed_void(inst, "main", cb, adapter);
            ck(!br.ok && !br.trapped && cb.call_depth == 1, "F180: context with live script frames refused");

            // ---- F185: lease invokes through the keyed thunk ----
            context_t cl; cl.budget_remaining = 1'000'000'000LL;
            auto lr = resolve_entry_keyed_leased(inst, LogicalCallableId{uint32_t(m->slots.at("dbl")), 0},
                                                 cl, 8, &lease_body_i64, adapter);
            ck(lr.ok && lr.value == 16, "F185: lease.invoke_i64 runs the entry (dbl(8)==16)");
            auto lw = resolve_entry_keyed_leased(inst, LogicalCallableId{uint32_t(m->slots.at("dbl")), 0},
                                                 cl, 8, &lease_body_void, adapter);
            ck(!lw.ok && !lw.trapped, "F185: lease invoke with the wrong arity refused");
            context_t clt; clt.budget_remaining = 5000;
            auto ltr = resolve_entry_keyed_leased(inst, LogicalCallableId{uint32_t(m->slots.at("spin")), 0},
                                                  clt, 0, &lease_body_void, adapter);
            ck(!ltr.ok && ltr.trapped && ember_current_keyed_runtime() == nullptr,
               "F185: a trap inside the lease is recovered (trapped, TLS cleared)");
            ck(ltr.trap == TrapReason::BudgetExceeded && clt.last_trap == TrapReason::None,
               "TC42: LeaseResult::trap carries the reason captured before the ctx reset");
            ck(lr.trap == TrapReason::None, "TC42: a normal lease result reports trap == None");

            // ---- F130: mode checks + concurrent lazy assembly ----
            auto kin = make_identity(*m, "fe.keyed-norecord", prov);
            kin.mode = DispatchMode::Keyed;
            context_t ck0;
            auto kr = ember_call_keyed_void(kin, "main", ck0, adapter);
            ck(!kr.ok && kin.record.physical_slots == nullptr &&
               kr.reason.find("no keyed dispatch record") != std::string::npos,
               "F130: Keyed instance without a keyed record refused (no identity fallback)");
            ck(!assemble_identity_dispatch_record(kin), "F130: assemble_identity refuses a Keyed instance");
            auto mm = make_identity(*m, "fe.mismatch", prov);
            record_entry_shapes(mm, m->prog.funcs);
            ck(assemble_identity_dispatch_record(mm), "F130: identity assembly");
            mm.mode = DispatchMode::Keyed;
            auto mr = ember_call_keyed_void(mm, "main", ck0, adapter);
            ck(!mr.ok && mr.reason.find("mode") != std::string::npos,
               "F130: instance/record mode mismatch refused");
            for (int round = 0; round < 20; ++round) {
                auto ci = make_identity(*m, "fe.race", prov);
                record_entry_shapes(ci, m->prog.funcs);   // K5: no fail-open entry
                std::atomic<int> okc{0};
                std::vector<std::thread> ts;
                for (int t = 0; t < 4; ++t) ts.emplace_back([&] {
                    context_t tc; tc.budget_remaining = 1'000'000'000LL;
                    DispatchKeyAdapter ad(prov);
                    auto rr = ember_call_keyed_i64(ci, "dbl", tc, 3, ad);
                    if (rr.ok && rr.value == 6) okc.fetch_add(1);
                });
                for (auto& t : ts) t.join();
                if (okc.load() != 4) { ck(false, "F130: concurrent first keyed calls all succeed"); break; }
                if (round == 19) ck(true, "F130: concurrent first keyed calls all succeed (20 rounds x 4 threads)");
            }
        }
    }

    // ---- F139 end-to-end + F150: keyed record planned with the safe API's word ----
    {
        auto m = build("fn main(x: i64) -> i64 { return x + 1; }\n", true, trap);
        ck(m != nullptr, "F139: compile keyed-entry module");
        if (m) {
            ModuleManifest man; man.module_id = "fe.keyed";
            ModuleCallable c; c.name = "main"; c.logical_slot = 0; c.abi_fingerprint = 0x77;
            c.host_shape = entry_shape_of(*find_fn(*m, "main"));
            man.callables.push_back(c);
            auto rw = keyed_dispatch_route_word(adapter, man.module_id, 1);
            ck(bool(rw), "F139: keyed_dispatch_route_word derives");
            auto plan = ImplicitKeyedLayoutV1().plan_route_word(man, rw ? *rw.value : 0);
            ck(bool(plan), "F139: plan_route_word");
            if (rw && plan) {
                ModuleInstance inst = make_identity(*m, man.module_id, prov);
                inst.mode = DispatchMode::Keyed;
                inst.physical_slot_count = plan.value->physical_slot_count;
                void* main_entry = m->table.get(0);
                auto rec = build_module_dispatch_record(inst.record_storage, *plan.value,
                                                        [&](uint32_t) { return main_entry; });
                ck(bool(rec) && rec.value->logical_routes &&
                   rec.value->logical_routes[0].host_shape.recorded,
                   "F139: keyed record built (shapes carried from the manifest)");
                if (rec) {
                    inst.record = *rec.value;
                    context_t kc; kc.budget_remaining = 1'000'000'000LL;
                    auto r = ember_call_keyed_i64(inst, "main", kc, 41, adapter);
                    ck(r.ok && r.value == 42,
                       "F139: safe keyed API resolves a plan_route_word layout with the same adapter");
                    // F150: find a provider whose word routes main to padding.
                    bool found = false;
                    for (int fill = 1; fill < 256 && !found; ++fill) {
                        auto p2 = std::make_shared<FixedProvider>(uint8_t(fill));
                        DispatchKeyAdapter a2(p2);
                        auto w2 = keyed_dispatch_route_word(a2, man.module_id, 1);
                        if (!w2) continue;
                        void* e = ember_resolve_keyed_dispatch(&inst.record, 0, *w2.value);
                        if (e != ember_keyed_padding_trap_target()) continue;
                        found = true;
                        context_t pc; pc.budget_remaining = 1'000'000'000LL;
                        auto pr = ember_call_keyed_i64(inst, "main", pc, 41, a2);
                        ck(!pr.ok && pr.trapped && pr.value == 0,
                           "F150: wrong key landing on padding reports trapped (not ok/0)");
                        ck(pr.trap == TrapReason::KeyedDispatchPadding,
                           "TC42: padding report carries trap == KeyedDispatchPadding");
                        ck(pc.last_trap == TrapReason::None && pc.call_depth == 0,
                           "F150: ctx reset after the padding report (no stale last_trap)");
                    }
                    ck(found, "F150: located a padding route word");
                }
                // K5: a plan-built keyed record whose manifest carried NO
                // host_shape fails closed too.
                ModuleManifest man2 = man;
                man2.callables[0].host_shape = EntryShape{};
                auto plan2 = ImplicitKeyedLayoutV1().plan_route_word(man2, *rw.value);
                ModuleInstance inst2 = make_identity(*m, man2.module_id, prov);
                inst2.mode = DispatchMode::Keyed;
                ck(bool(plan2), "K5: plan without host shapes");
                if (plan2) {
                    auto rec2 = build_module_dispatch_record(inst2.record_storage, *plan2.value,
                                                             [&](uint32_t) { return main_entry; });
                    ck(bool(rec2), "K5: keyed record without host shapes builds");
                    if (rec2) {
                        inst2.physical_slot_count = plan2.value->physical_slot_count;
                        inst2.record = *rec2.value;
                        context_t kc2; kc2.budget_remaining = 1'000'000'000LL;
                        auto r2 = ember_call_keyed_i64(inst2, "main", kc2, 41, adapter);
                        ck(!r2.ok && !r2.trapped, "K5: keyed (plan-built) route without host_shape refused");
                    }
                }
            }
        }
    }
#else
    {
        auto m = build("fn main() -> i64 { return 5; }\n", false);
        ck(m != nullptr, "stub: parse");
        ModuleInstance inst;
        context_t c;
        auto p = std::make_shared<FixedProvider>(1);
        DispatchKeyAdapter ad(p);
        auto r = ember_call_keyed_void(inst, "main", c, ad);
        ck(!r.ok && !r.trapped, "stub: keyed API fails closed on this target");
    }
#endif

    // ===================================================================
    // Round 2
    // ===================================================================

    // -------------------------------------------------------------------
    // RC12 / TC61: the raw host->JIT thunks zero every argument register
    // they do not pass (arm64: x0..x8 + d0..d7; x86 Win64: rcx/rdx/r8/r9),
    // so a callee whose shape does not match reads 0, never the entry
    // address, &ctx or a host value left in a dead register.
    // -------------------------------------------------------------------
#if defined(FE_RAW_THUNK_PROBE)
    {
        context_t pc; pc.budget_remaining = 1'000'000'000LL;
        void* probe = reinterpret_cast<void*>(&fe_reg_probe);
        const uint64_t S = 0x5EED5EED5EED0000ull;
        auto fill = [] { for (auto& w : fe_probe_regs) w = 0xA5A5A5A5A5A5A5A5ull; };
        auto zero_from = [](int first, int last) {
            for (int i = first; i <= last; ++i) if (fe_probe_regs[i] != 0) return false;
            return true;
        };
#if defined(__aarch64__)
        fill();
        (void)fe_void_wide(probe, &pc, S + 2, S + 3, S + 4, S + 5, S + 6, S + 7,
                           1.5, 2.5, 3.5, 4.5, 5.5, 6.5, 7.5, 8.5);
        __asm__ volatile("" ::: "memory");
        ck(zero_from(0, 8), "RC12/TC61: arm64 void thunk zeroes x0..x8 (no entry address / &ctx / x8)");
        ck(zero_from(9, 16), "RC12/TC61: arm64 void thunk zeroes d0..d7");
        fill();
        (void)fe_i64_wide(probe, &pc, 41, S + 3, S + 4, S + 5, S + 6, S + 7,
                          1.5, 2.5, 3.5, 4.5, 5.5, 6.5, 7.5, 8.5);
        __asm__ volatile("" ::: "memory");
        ck(fe_probe_regs[0] == 41 && zero_from(1, 16),
           "RC12/TC61: arm64 i64 thunk passes x0 only (x1..x8, d0..d7 zero)");
        fill();
        (void)fe_i64_i64_wide(probe, &pc, 41, 42, S + 4, S + 5, S + 6, S + 7,
                              1.5, 2.5, 3.5, 4.5, 5.5, 6.5, 7.5, 8.5);
        __asm__ volatile("" ::: "memory");
        ck(fe_probe_regs[0] == 41 && fe_probe_regs[1] == 42 && zero_from(2, 16),
           "RC12/TC61: arm64 i64_i64 thunk passes x0/x1 only (x2..x8, d0..d7 zero)");
#else
        fill();
        (void)fe_void_wide(probe, &pc, S + 8, S + 9);
        __asm__ volatile("" ::: "memory");
        ck(zero_from(0, 3), "RC12/F58: x86 void thunk zeroes rcx/rdx/r8/r9");
        fill();
        (void)fe_i64_wide(probe, &pc, 41, S + 9);
        __asm__ volatile("" ::: "memory");
        ck(fe_probe_regs[0] == 41 && zero_from(1, 3), "RC12/F58: x86 i64 thunk passes rcx only");
        fill();
        (void)ember_call_i64_i64(probe, &pc, 41, 42);
        __asm__ volatile("" ::: "memory");
        ck(fe_probe_regs[0] == 41 && fe_probe_regs[1] == 42 && zero_from(2, 3),
           "RC12/F58: x86 i64_i64 thunk passes rcx/rdx only");
#endif
        ck(ember_call_void(probe, &pc) == 7, "RC12: probe result returns through the raw thunk");
    }
#endif

    // -------------------------------------------------------------------
    // RC11 / F69: register-level check of the installed padding target.
    // The context register carries ctx, the first argument register is a
    // poison value and the second GP / first two float result registers hold
    // sentinels: all four result registers must come back 0.
    // -------------------------------------------------------------------
    {
        context_t rc;
        uint64_t regs[4] = {~0ull, ~0ull, ~0ull, ~0ull};
        if (pad_result_regs(ember_keyed_padding_trap_target(), &rc, regs)) {
            ck(regs[0] == 0, "RC11/F69: padding target returns 0 in x0/rax");
            ck(regs[1] == 0, "RC11/F69: padding target zeroes the second GP result word (x1/rdx)");
            ck(regs[2] == 0 && regs[3] == 0,
               "RC11/F69: padding target zeroes the float results (d0/d1, xmm0/xmm1)");
            ck(rc.last_trap == TrapReason::KeyedDispatchPadding,
               "RC11/F69: padding target records the reason through the context register");
        }
    }

    // -------------------------------------------------------------------
    // TC67 / F182: an identity relink through register_jit_module never
    // leaves the previous keyed generation's (larger) logical count behind.
    // -------------------------------------------------------------------
    {
        ModuleRegistry reg(4);
        DispatchTable big(8), small(2);
        ModuleDispatchRecord krec{};
        krec.mode = DispatchMode::Keyed;
        krec.physical_slots = big.slots.data();
        krec.physical_slot_count = 8;
        krec.logical_slot_count = 8;
        std::string err;
        uint32_t id = register_keyed_jit_module(reg, "lib", big.base(), &krec, nullptr, 0, &err);
        ck(id != UINT32_MAX && reg.logical_slot_count(id) == 8,
           "TC67: keyed generation published (logical count 8)");
        uint32_t id2 = register_jit_module(reg, "lib", small.base(), &err);
        ck(id2 == id && reg.dispatch_record(id) == nullptr && reg.resolve(id) == small.base(),
           "TC67: identity relink swaps the table and unpublishes the keyed record");
        ck(reg.logical_slot_count(id) == 0 && reg.dispatch_slot_count(id) == 0,
           "TC67: identity relink without a count publishes 0 (fail closed), not the stale keyed 8");
        uint32_t fresh = register_jit_module_with_handles(reg, "other", small.base(), nullptr, 0, &err);
        ck(fresh != UINT32_MAX && reg.logical_slot_count(fresh) == 0,
           "TC67: a fresh identity registration starts at count 0");
        uint32_t id3 = register_jit_module(reg, "lib", small.base(), &err, 2);
        ck(id3 == id && reg.logical_slot_count(id) == 2 && reg.dispatch_record(id) == nullptr,
           "TC67: register_jit_module publishes the identity table's real slot count");
        // Back to keyed, then identity-with-handles + count.
        register_keyed_jit_module(reg, "lib", big.base(), &krec, nullptr, 0, &err);
        uint8_t allow[1] = {0x3};
        uint32_t id4 = register_jit_module_with_handles(reg, "lib", small.base(), allow, 2, &err, 2);
        ck(id4 == id && reg.dispatch_record(id) == nullptr && reg.logical_slot_count(id) == 2 &&
           reg.handle_record(id).slot_count == 2,
           "TC67: register_jit_module_with_handles relinks keyed -> identity with its own counts");
        ck(register_jit_module(reg, "lib", small.base(), &err, -1) == UINT32_MAX &&
           reg.logical_slot_count(id) == 2,
           "TC67: a negative count is refused without mutating the registry");
    }

    // -------------------------------------------------------------------
    // TC4 / F19: build_jit_exports(..., structs) stamps struct layout
    // fingerprints, so a cross-module call whose signature mentions a
    // by-value struct links when (and only when) both layouts agree.
    // -------------------------------------------------------------------
    {
        auto lib = build("struct P { a: i64; b: i64; }\n"
                         "fn sum(p: P) -> i64 { return p.a + p.b; }\n"
                         "fn twice(x: i64) -> i64 { return x * 2; }\n", false);
        ck(lib != nullptr, "TC4: lib parses");
        if (lib) {
            auto plain = build_jit_exports(lib->prog, 1);
            auto stamped = build_jit_exports(lib->prog, 1, lib->layouts);
            auto stamped_k = build_jit_exports(lib->prog, 1, DispatchMode::Keyed, lib->layouts);
            const ModuleExport* ps = nullptr;
            for (const auto& e : stamped) if (e.fn_name == "sum") ps = &e;
            ck(ps && ps->struct_fingerprints.count("P") == 1 &&
               ps->struct_fingerprints.at("P") == struct_layout_fingerprint("P", lib->layouts),
               "TC4: the structs overload stamps P's layout fingerprint on sum's export");
            ck(stamped_k.size() == stamped.size() && stamped_k[0].dispatch_mode == DispatchMode::Keyed &&
               !stamped_k[0].struct_fingerprints.empty() == !stamped[0].struct_fingerprints.empty(),
               "TC4: the mode + structs overload keeps the mode");
            // 1 = sema ok, 0 = sema error naming the struct layout, -1 = other failure
            auto importer = [&](const char* src, const std::vector<ModuleExport>& ex) -> int {
                auto lr = tokenize(src, "<tc4>");
                if (!lr.ok) return -1;
                auto pr = parse(std::move(lr.toks));
                if (!pr.ok) return -1;
                auto slots = assign_script_slots(pr.program);
                auto lay = build_struct_layouts(pr.program);
                ModuleExportTable mt; mt["lib"] = ex;
                std::unordered_map<std::string, NativeSig> nat;
                auto sr = sema(pr.program, nat, slots, 0, nullptr, &lay, &mt);
                if (sr.ok) return 1;
                for (const auto& e : sr.errors)
                    if (e.msg.find("same layout") != std::string::npos) return 0;
                return -1;
            };
            const char* same =
                "link \"lib\";\n"
                "struct P { a: i64; b: i64; }\n"
                "fn main() -> i64 { let p = P { a: 1, b: 2 }; return lib::sum(p); }\n";
            const char* forged =
                "link \"lib\";\n"
                "struct P { a: i64; b: i64; c: i64; }\n"
                "fn main() -> i64 { let p = P { a: 1, b: 2, c: 3 }; return lib::sum(p); }\n";
            ck(importer(same, stamped) == 1, "TC4: identical struct layout links through the stamped exports");
            ck(importer(forged, stamped) == 0, "TC4: a same-named struct with another layout is rejected");
            ck(importer(same, plain) == 0, "TC4: the fingerprint-less overload still fails closed");
            ck(importer("link \"lib\";\nfn main() -> i64 { return lib::twice(4); }\n", stamped) == 1,
               "TC4: scalar-signature exports are unaffected");
        }
    }

    // -------------------------------------------------------------------
    // RC69 / R9: build_em_exports(..., allow_unknown_sig = false) leaves
    // signature-less (v1) slots out of the export surface; the default keeps
    // listing them (sema refuses every call / handle to them).
    // -------------------------------------------------------------------
    {
        LoadedModule v1;
        v1.format_version = EM_VERSION_V1;
        v1.name_table.emplace_back("f", 0u);
        auto all = build_em_exports(v1, 3);
        auto strict = build_em_exports(v1, 3, /*allow_unknown_sig=*/false);
        ck(all.size() == 1 && all[0].unknown_sig, "RC69: default keeps the v1 unknown-sig export (compat)");
        ck(strict.empty(), "RC69: allow_unknown_sig=false drops signature-less slots");
        ck(build_em_v6_exports(v1, 3, false).empty(), "RC69: build_em_v6_exports honours the opt-out");
        LoadedModule v2;
        v2.format_version = EM_VERSION_V2;
        v2.name_table.emplace_back("g", 0u);
        EmSignature sg; sg.ret = Type{}; v2.signatures_by_slot.push_back(sg);
        auto v2s = build_em_exports(v2, 4, false);
        ck(v2s.size() == 1 && !v2s[0].unknown_sig, "RC69: signed (v2+) exports are kept under the opt-out");
        std::unordered_map<std::string, NativeSig> nat;
        auto lr = tokenize("link \"old\";\nfn main() -> i64 { return old::f(1); }\n", "<rc69>");
        auto pr = parse(std::move(lr.toks));
        ModuleExportTable mt; mt["old"] = all;
        auto slots = assign_script_slots(pr.program);
        auto lay = build_struct_layouts(pr.program);
        auto sr = sema(pr.program, nat, slots, 0, nullptr, &lay, &mt);
        bool named = false;
        for (const auto& e : sr.errors) if (e.msg.find("no recorded signature") != std::string::npos) named = true;
        ck(!sr.ok && named, "RC69: sema refuses a call to a listed unknown-sig export");
    }

    // -------------------------------------------------------------------
    // TC50: single-function hot reload keys namespaced fns by `Ns::name`
    // (hot_reload.hpp and keyed_hot_reload.cpp), like assign_script_slots.
    // -------------------------------------------------------------------
#if defined(__x86_64__) || (defined(__aarch64__) && (defined(__APPLE__) || defined(__linux__)))
    {
        const char* src =
            "fn foo(x: i64) -> i64 { return x + 1; }\n"
            "namespace N { fn foo(x: i64) -> i64 { return x + 100; } }\n"
            "fn main() -> i64 { return foo(1) * 1000 + N::foo(1); }\n";
        // The domain retires replaced pages; drop m's ownership of them.
        auto disown = [](Compiled& m, void* entry) {
            for (auto& f : m.fns) if (f.entry == entry) { f.exec = nullptr; f.entry = nullptr; }
        };
        {
            auto m = build(src, true, nullptr, /*qualified=*/true);
            ck(m != nullptr, "TC50: compile a module with foo and N::foo");
            if (m) {
                HotReloadDomain dom;
                context_t c; c.budget_remaining = 1'000'000'000LL;
                const int main_slot = m->slots.at("main");
                const int nfoo_slot = m->slots.at("N::foo");
                const int foo_slot = m->slots.at("foo");
                ck(ember_call_void(m->table.get(main_slot), &c) == 2101, "TC50: baseline main() == 2101");
                void* old_nfoo = m->table.get(nfoo_slot);
                void* old_foo = m->table.get(foo_slot);
                auto r1 = reload_function("namespace N { fn foo(x: i64) -> i64 { return x + 200; } }\n",
                                          m->prog, m->table, dom, m->cg, m->natives, &m->ov, &m->layouts);
                if (r1.ok) {
                    disown(*m, m->table.get(nfoo_slot) != old_nfoo ? old_nfoo : old_foo);
                    m->fns.push_back(std::move(r1.new_fn));
                }
                ck(r1.ok && m->table.get(nfoo_slot) != old_nfoo && m->table.get(foo_slot) == old_foo,
                   "TC50: reloading N::foo replaces N::foo's slot, not the top-level foo's");
                c.budget_remaining = 1'000'000'000LL;
                ck(ember_call_void(m->table.get(main_slot), &c) == 2201,
                   "TC50: main() sees the new N::foo and the old foo (2201)");
                void* old_main = m->table.get(main_slot);
                auto r2 = reload_function("fn main() -> i64 { return foo(2) * 1000 + N::foo(2); }\n",
                                          m->prog, m->table, dom, m->cg, m->natives, &m->ov, &m->layouts);
                if (r2.ok) { disown(*m, old_main); m->fns.push_back(std::move(r2.new_fn)); }
                ck(r2.ok, "TC50: reload of a fn calling foo and N::foo passes sema (qualified reload slots)");
                c.budget_remaining = 1'000'000'000LL;
                ck(r2.ok && ember_call_void(m->table.get(main_slot), &c) == 3202,
                   "TC50: reloaded main() dispatches foo / N::foo to their own slots (3202)");
            }
        }
        // Keyed single-function reload (published into the keyed record's
        // physical storage; entered here through the raw thunk).
        {
            auto m = build(src, true, nullptr, /*qualified=*/true);
            auto prov = std::make_shared<FixedProvider>(0x11);
            const uint64_t rw = derive_route_word(BuildKeyView{prov->material.data(), 8});
            auto kf = m ? make_keyed(*m, "fe.kreload", rw) : nullptr;
            ck(kf && kf->ok, "TC50: keyed fixture (plan + record) for the namespaced module");
            if (m && kf && kf->ok) {
                HotReloadDomain dom;
                KeyedReloadRequest q;
                q.build_provider = prov;
                const uint32_t foo_ls = uint32_t(m->slots.at("foo"));
                const uint32_t nfoo_ls = uint32_t(m->slots.at("N::foo"));
                const uint32_t main_ls = uint32_t(m->slots.at("main"));
                const uint32_t foo_ps = kf->plan.build_physical_placement[foo_ls];
                const uint32_t nfoo_ps = kf->plan.build_physical_placement[nfoo_ls];
                const uint32_t main_ps = kf->plan.build_physical_placement[main_ls];
                void* foo_before = kf->st.storage[foo_ps].load();
                q.new_fn_source = "namespace N { fn foo(x: i64) -> i64 { return x + 200; } }\n";
                q.logical_slot = foo_ls;
                auto k1 = reload_keyed_function(q, m->prog, kf->st, kf->rec, kf->plan, dom, m->cg,
                                                m->natives, &m->ov, &m->layouts);
                if (k1.ok) { disown(*m, foo_before); m->fns.push_back(std::move(k1.new_fn)); }
                ck(!k1.ok && kf->st.storage[foo_ps].load() == foo_before,
                   "TC50: keyed reload refuses N::foo at the top-level foo's logical slot");
                void* nfoo_before = kf->st.storage[nfoo_ps].load();
                q.logical_slot = nfoo_ls;
                auto k2 = reload_keyed_function(q, m->prog, kf->st, kf->rec, kf->plan, dom, m->cg,
                                                m->natives, &m->ov, &m->layouts);
                if (k2.ok) { disown(*m, nfoo_before); m->fns.push_back(std::move(k2.new_fn)); }
                ck(k2.ok && k2.physical_slot_published == nfoo_ps,
                   "TC50: keyed reload of N::foo publishes at N::foo's physical slot");
                context_t c; c.budget_remaining = 1'000'000'000LL;
                ck(k2.ok && ember_call_i64(kf->st.storage[nfoo_ps].load(), &c, 1) == 201,
                   "TC50: the published N::foo replacement runs (201)");
                void* main_before = kf->st.storage[main_ps].load();
                q.new_fn_source = "fn main() -> i64 { return foo(2) * 1000 + N::foo(2); }\n";
                q.logical_slot = main_ls;
                auto k3 = reload_keyed_function(q, m->prog, kf->st, kf->rec, kf->plan, dom, m->cg,
                                                m->natives, &m->ov, &m->layouts);
                if (k3.ok) { disown(*m, main_before); m->fns.push_back(std::move(k3.new_fn)); }
                ck(k3.ok, "TC50: keyed reload of a fn calling foo and N::foo passes sema");
                c.budget_remaining = 1'000'000'000LL;
                // main's calls go through m->table (plain ctx): foo(2)=3, N::foo(2)=102.
                ck(k3.ok && ember_call_void(kf->st.storage[main_ps].load(), &c) == 3102,
                   "TC50: keyed-reloaded main() dispatches foo / N::foo to their own slots (3102)");

                // -------------------------------------------------------
                // TC63: the reload never overwrites a DIFFERENT callable.
                // A provider whose word selects another real entry of the
                // same domain (e.g. a host that planned with a different
                // derivation) is refused; storage is left untouched.
                // -------------------------------------------------------
                auto phys_for = [&](uint64_t w, uint32_t ls) -> int64_t {
                    const auto& route = kf->plan.logical_routes[ls];
                    const auto& d = kf->plan.domains[route.domain_index];
                    auto pr = keyed_dispatch_permute(
                        w, KeyedDispatchDomain{d.domain_salt, d.strategy_version, d.physical_count},
                        route.ordinal);
                    return pr ? int64_t(d.physical_base) + int64_t(*pr.value) : -1;
                };
                int wrong_fill = -1;
                for (int fill = 1; fill < 256 && wrong_fill < 0; ++fill) {
                    FixedProvider fp{uint8_t(fill)};
                    const int64_t ps = phys_for(derive_route_word(BuildKeyView{fp.material.data(), 8}), foo_ls);
                    if (ps < 0 || uint32_t(ps) == foo_ps) continue;
                    const auto& pe = kf->plan.physical_entries[size_t(ps)];
                    if (!pe.is_padding && pe.logical_slot != foo_ls) wrong_fill = fill;
                }
                ck(wrong_fill > 0, "TC63: found a provider whose word selects another real callable");
                if (wrong_fill > 0) {
                    std::vector<void*> snap;
                    for (auto& s : kf->st.storage) snap.push_back(s.load());
                    KeyedReloadRequest w;
                    w.build_provider = std::make_shared<FixedProvider>(uint8_t(wrong_fill));
                    w.new_fn_source = "fn foo(x: i64) -> i64 { return x + 7; }\n";
                    w.logical_slot = foo_ls;
                    const uint64_t ep = dom.epoch();
                    auto kw = reload_keyed_function(w, m->prog, kf->st, kf->rec, kf->plan, dom, m->cg,
                                                    m->natives, &m->ov, &m->layouts);
                    bool same = true;
                    for (size_t i = 0; i < snap.size(); ++i)
                        if (kf->st.storage[i].load() != snap[i]) { same = false; disown(*m, snap[i]); }
                    if (kw.ok) m->fns.push_back(std::move(kw.new_fn));
                    ck(!kw.ok && same && dom.epoch() == ep,
                       "TC63: a route word selecting another callable's slot is refused "
                       "(no overwrite, no epoch advance)");
                }

                // TC63: a record planned with the safe keyed API's word
                // (keyed_dispatch_route_word -> plan_route_word) is not
                // silently corrupted by a reload: when the reload's
                // derivation selects a different slot, it is refused.
                int sa_fill = -1;
                std::unique_ptr<KeyedFixture> kf2;
                for (int fill = 1; fill < 256 && sa_fill < 0; ++fill) {
                    auto p2 = std::make_shared<FixedProvider>(uint8_t(fill));
                    auto aw = keyed_dispatch_route_word(DispatchKeyAdapter(p2), "fe.kreload2", 1);
                    if (!aw) continue;
                    auto cand = make_keyed(*m, "fe.kreload2", *aw.value);
                    if (!cand->ok) continue;
                    const auto& route = cand->plan.logical_routes[foo_ls];
                    const auto& d = cand->plan.domains[route.domain_index];
                    auto lp = keyed_dispatch_permute(
                        derive_route_word(BuildKeyView{p2->material.data(), 8}),
                        KeyedDispatchDomain{d.domain_salt, d.strategy_version, d.physical_count},
                        route.ordinal);
                    // ...and lands on ANOTHER REAL callable (so an unchecked
                    // reload would overwrite it rather than hit padding).
                    if (lp && d.physical_base + *lp.value != cand->plan.build_physical_placement[foo_ls] &&
                        !cand->plan.physical_entries[d.physical_base + *lp.value].is_padding) {
                        sa_fill = fill;
                        kf2 = std::move(cand);
                    }
                }
                ck(sa_fill > 0, "TC63: found a provider whose safe-API and reload words select different real callables");
                if (sa_fill > 0) {
                    std::vector<void*> snap;
                    for (auto& s2 : kf2->st.storage) snap.push_back(s2.load());
                    KeyedReloadRequest w;
                    w.build_provider = std::make_shared<FixedProvider>(uint8_t(sa_fill));
                    w.new_fn_source = "fn foo(x: i64) -> i64 { return x + 7; }\n";
                    w.logical_slot = foo_ls;
                    const uint64_t ep = dom.epoch();
                    auto kw = reload_keyed_function(w, m->prog, kf2->st, kf2->rec, kf2->plan, dom, m->cg,
                                                    m->natives, &m->ov, &m->layouts);
                    bool same = true;
                    for (size_t i = 0; i < snap.size(); ++i)
                        if (kf2->st.storage[i].load() != snap[i]) { same = false; disown(*m, snap[i]); }
                    if (kw.ok) m->fns.push_back(std::move(kw.new_fn));
                    ck(!kw.ok && same && dom.epoch() == ep,
                       "TC63: a safe-API-planned record is refused, never corrupted, by a mismatched reload");
                }
            }
        }
    }
#endif

    // -------------------------------------------------------------------
    // GA-SAFE-12 (3): TrapReason::OutOfMemory raised inside a keyed safe
    // call (both the normal-return pending-trap exit and the budget-check
    // longjmp exit), plus tls_store_context save/restore on both exits.
    // Guarded to match keyed execution (src/engine.cpp).
    // -------------------------------------------------------------------
#if defined(__GNUC__) && defined(__x86_64__)
    {
        std::unordered_map<std::string, NativeSig> extra;
        NativeSig sig;
        sig.name = "n_keyed_oom";
        sig.fn_ptr = reinterpret_cast<void*>(&fe_keyed_oom_native);
        sig.ret = type_i64();
        sig.permission = 0;
        extra[sig.name] = std::move(sig);

        auto m = build(
            "fn oom_ret() -> i64 { return n_keyed_oom(); }\n"
            "fn oom_loop() -> i64 { let x: i64 = n_keyed_oom(); let mut i: i64 = 0; while (i < 10) { i = i + 1; } return x + i; }\n",
            true, reinterpret_cast<void*>(&fe_trap), /*qualified=*/false, &extra);
        ck(m != nullptr, "GA-SAFE-12: compile keyed OOM module");
        if (m) {
            auto prov = std::make_shared<FixedProvider>(0x55);
            DispatchKeyAdapter adapter(prov);
            auto inst = make_identity(*m, "fe.oom", prov);
            ck(record_entry_shapes(inst, m->prog.funcs), "GA-SAFE-12: record_entry_shapes");

            context_t sentinel;
            // Exit 1: normal return with pending OutOfMemory trap (no budget check hit).
            context_t c1; c1.budget_remaining = 1'000'000'000LL;
            g_keyed_oom_expect_ctx = &c1; g_keyed_oom_saw_ctx = 0;
            tls_store_context = &sentinel;
            auto r1 = ember_call_keyed_void(inst, "oom_ret", c1, adapter);
            ck(tls_store_context == &sentinel, "GA-SAFE-12: normal-exit OOM restores tls_store_context");
            ck(g_keyed_oom_saw_ctx == 1, "GA-SAFE-12: normal-exit OOM charged active context");
            ck(!r1.ok && r1.trapped && r1.trap == TrapReason::OutOfMemory &&
               r1.reason.find("keyed oom") != std::string::npos,
               "GA-SAFE-12: normal-exit pending OutOfMemory reported by keyed safe call");
            ck(c1.pending_trap == TrapReason::None && c1.call_depth == 0 && !c1.has_checkpoint,
               "GA-SAFE-12: normal-exit OOM resets ctx");

            // Exit 2: budget-check longjmp trap inside the keyed safe call.
            context_t c2; c2.budget_remaining = 1'000'000'000LL;
            g_keyed_oom_expect_ctx = &c2; g_keyed_oom_saw_ctx = 0;
            tls_store_context = &sentinel;
            auto r2 = ember_call_keyed_void(inst, "oom_loop", c2, adapter);
            ck(tls_store_context == &sentinel, "GA-SAFE-12: longjmp-exit OOM restores tls_store_context");
            ck(g_keyed_oom_saw_ctx == 1, "GA-SAFE-12: longjmp-exit OOM charged active context");
            ck(!r2.ok && r2.trapped && r2.trap == TrapReason::OutOfMemory &&
               r2.reason.find("keyed oom") != std::string::npos,
               "GA-SAFE-12: longjmp OutOfMemory reported by keyed safe call");
            ck(c2.pending_trap == TrapReason::None && c2.call_depth == 0 && !c2.has_checkpoint &&
               ember_current_keyed_runtime() == nullptr,
               "GA-SAFE-12: longjmp-exit OOM resets ctx and clears TLS runtime");
            tls_store_context = nullptr;
            g_keyed_oom_expect_ctx = nullptr;
        }
    }

    // GA-DIAG-04: --debug bounds-check trap through ember_call_keyed_void populates r.loc.
    {
        auto m = build(
            "fn bad_idx() -> i64 {\n"
            "    let a: i64[3] = [10, 20, 30];\n"
            "    let i: i64 = 5;\n"
            "    return a[i];\n"
            "}\n",
            true, reinterpret_cast<void*>(&fe_trap), /*qualified=*/false, nullptr, /*debug_locs=*/true);
        ck(m != nullptr, "GA-DIAG-04: compile keyed debug bounds-check module");
        if (m) {
            auto prov = std::make_shared<FixedProvider>(0x66);
            DispatchKeyAdapter adapter(prov);
            auto inst = make_identity(*m, "fe.dbgloc", prov);
            ck(record_entry_shapes(inst, m->prog.funcs), "GA-DIAG-04: record_entry_shapes");

            context_t c; c.budget_remaining = 1'000'000'000LL;
            auto r = ember_call_keyed_void(inst, "bad_idx", c, adapter);
            ck(!r.ok && r.trapped && r.trap == TrapReason::BoundsCheck,
               "GA-DIAG-04: keyed bounds-check trapped");
            ck(r.loc.known && r.loc.site.line == 4 && r.loc.operand_count == 2 &&
               r.loc.operands[0] == 5 && r.loc.operands[1] == 3,
               "GA-DIAG-04: keyed r.loc records site line 4 and operands (5, 3)");
            ck(c.pending_trap == TrapReason::None && !c.last_trap_loc.known,
               "GA-DIAG-04: keyed call resets ctx.last_trap_loc after capturing r.loc");
        }
    }

#if defined(__linux__) && defined(__x86_64__)
    // GA-PLAT-03: @obf_keyed CPUID.1:EAX gate on Linux SysV x64 (ThinIR).
    {
        const char* obf_src =
            "@obf_keyed\n"
            "fn gated(x: i64, y: i64) -> i64 { return x * 10 + y; }\n";
        auto lr = tokenize(obf_src, "<obf-keyed>");
        auto pr = lr.ok ? parse(std::move(lr.toks)) : ParseResult{};
        std::unordered_map<std::string, NativeSig> nats;
        std::unordered_map<std::string, int> slots;
        OpOverloadTable ov;
        StructLayoutTable layouts;
        SemaResult sr;
        if (lr.ok && pr.ok) {
            slots = assign_script_slots(pr.program);
            layouts = build_struct_layouts(pr.program);
            sr = sema(pr.program, nats, slots, 0, &ov, &layouts);
        }
        ck(lr.ok && pr.ok && sr.ok, "GA-PLAT-03: @obf_keyed parse + sema");
        if (lr.ok && pr.ok && sr.ok) {
            DispatchTable tbl(1);
            std::vector<uint8_t> gbs(8, 0);
            auto run_gate = [&](int64_t key, bool& out_ok, bool& out_trapped,
                                TrapReason& out_trap, int64_t& out_val,
                                std::string& out_nsr) {
                CodeGenCtx cg;
                cg.globals_base = int64_t(gbs.data());
                cg.dispatch_base = int64_t(tbl.base());
                cg.natives = &nats;
                cg.script_slots = &slots;
                cg.structs = &layouts;
                cg.use_context_reg = true;
                cg.enable_ir_backend = true;
                cg.trap_stub = reinterpret_cast<void*>(&fe_trap);
                cg.obf.cpuid_key = key;
                CompileResult cr = compile_func_checked(pr.program.funcs[0], cg);
                out_ok = cr.ok();
                out_nsr = cr.compiled.non_serializable_reason;
                out_trapped = false;
                out_trap = TrapReason::None;
                out_val = 0;
                if (!cr.ok()) return;
                if (!finalize(cr.compiled)) { out_ok = false; return; }
                context_t c; c.budget_remaining = 1'000'000'000LL;
                c.has_checkpoint = true;
                if (EMBER_SETJMP(c.checkpoint)) {
                    out_trapped = true;
                    out_trap = c.last_trap;
                } else {
                    out_val = ember_call_i64_i64(cr.compiled.entry, &c, 4, 2);
                }
                free_executable(cr.compiled.exec);
            };
            bool ok_bad = false, trapped_bad = false;
            TrapReason trap_bad = TrapReason::None;
            int64_t val_bad = 0;
            std::string nsr_bad;
            run_gate(0, ok_bad, trapped_bad, trap_bad, val_bad, nsr_bad);
            ck(ok_bad && trapped_bad && trap_bad == TrapReason::IllegalInstruction,
               "GA-PLAT-03: @obf_keyed wrong CPUID key traps recoverably (IllegalInstruction)");
            ck(!nsr_bad.empty(),
               "GA-PLAT-03: @obf_keyed marks compiled fn non-serializable");

            bool ok_good = false, trapped_good = false;
            TrapReason trap_good = TrapReason::None;
            int64_t val_good = 0;
            std::string nsr_good;
            run_gate(current_cpuid_signature(), ok_good, trapped_good, trap_good, val_good, nsr_good);
            ck(ok_good && !trapped_good && val_good == 42,
               "GA-PLAT-03: @obf_keyed matching CPUID key executes and preserves params (42)");
        }
    }

    // GA-PLAT-03: keyed cross-module direct + indirect handle calls on SysV x64.
    {
        auto prov = std::make_shared<FixedProvider>(0x77);
        const uint64_t rw = derive_route_word(BuildKeyView{prov->material.data(), 8});
        // Target module (keyed): mul(a, b) = a * b + 3
        auto target = build("fn mul(a: i64, b: i64) -> i64 { return a * b + 3; }\n",
                            true, reinterpret_cast<void*>(&fe_trap));
        auto t_kf = target ? make_keyed(*target, "ga.target", rw) : nullptr;
        ck(t_kf && t_kf->ok, "GA-PLAT-03: build keyed cross-module target");
        if (target && t_kf && t_kf->ok) {
            ModuleRegistry reg(4);
            std::string rerr;
            std::vector<void*> raw_t(t_kf->rec.physical_slot_count, nullptr);
            for (uint32_t i = 0; i < t_kf->rec.physical_slot_count; ++i)
                raw_t[i] = t_kf->st.storage[i].load(std::memory_order_acquire);
            const uint32_t tid = reg.publish_module_generation(
                "ga.target", raw_t.data(), int(raw_t.size()), &t_kf->rec, &rerr,
                const_cast<uint8_t*>(t_kf->rec.logical_allowlist),
                int64_t(t_kf->rec.logical_slot_count));
            ck(tid == 0, "GA-PLAT-03: registered keyed target module id 0");

            // Caller module (keyed): direct cross-module call + indirect cross-module handle call
            const char* csrc =
                "fn main(a: i64, b: i64) -> i64 {\n"
                "    let direct: i64 = tgt::mul(a, b);\n"
                "    let h = &tgt::mul;\n"
                "    return direct * 100 + h(b, a);\n"
                "}\n";
            auto lr = tokenize(csrc, "<keyed-xmod>");
            auto pr = lr.ok ? parse(std::move(lr.toks)) : ParseResult{};
            std::unordered_map<std::string, NativeSig> nats;
            std::unordered_map<std::string, int> cslots;
            OpOverloadTable ov;
            StructLayoutTable layouts;
            ModuleExportTable exp_tbl;
            ModuleExport ex;
            ex.fn_name = "mul";
            ex.module_id = tid;
            ex.slot = 0;
            ex.ret = type_i64();
            ex.params.push_back(type_i64());
            ex.params.push_back(type_i64());
            ex.dispatch_mode = DispatchMode::Keyed;
            exp_tbl["tgt"].push_back(std::move(ex));
            SemaResult sr;
            if (lr.ok && pr.ok) {
                cslots = assign_script_slots(pr.program);
                layouts = build_struct_layouts(pr.program);
                sr = sema(pr.program, nats, cslots, 0, &ov, &layouts, &exp_tbl);
            }
            ck(lr.ok && pr.ok && sr.ok, "GA-PLAT-03: caller parse + sema with keyed cross-module export");
            if (lr.ok && pr.ok && sr.ok) {
                DispatchTable ctbl(pr.program.funcs.size());
                std::vector<uint8_t> gbs(8, 0);
                ModuleManifest cman;
                cman.module_id = "ga.caller";
                ModuleCallable mc;
                mc.name = "main";
                mc.logical_slot = 0;
                mc.abi_fingerprint = 0x102;
                mc.host_shape = entry_shape_of(pr.program.funcs[0]);
                cman.callables.push_back(mc);
                ImplicitKeyedLayoutV1 klay;
                auto pr_plan = klay.plan_route_word(cman, rw);
                RecordBuilderStorage cst;
                ModuleDispatchRecord crec{};
                void* caller_entry = nullptr;
                bool built = false;
                if (pr_plan) {
                    auto br = build_module_dispatch_record(cst, *pr_plan.value, [&](uint32_t phys) -> void* {
                        return pr_plan.value->physical_entries[phys].is_padding
                            ? const_cast<void*>(ember_keyed_padding_trap_target())
                            : (caller_entry ? caller_entry : reinterpret_cast<void*>(0x1));
                    });
                    if (br) { crec = *br.value; built = true; }
                }
                ck(built, "GA-PLAT-03: build caller keyed record");
                if (built) {
                    KeyedDispatchCodegen kd{};
                    kd.runtime_key = RuntimeKeyLocation::R15;
                    kd.module_record = &crec;
                    CodeGenCtx cg;
                    cg.globals_base = int64_t(gbs.data());
                    cg.dispatch_base = int64_t(ctbl.base());
                    cg.registry_base = int64_t(reg.base());
                    cg.module_dispatch_records_base = int64_t(reg.dispatch_records_base());
                    cg.module_handle_records_base = int64_t(reg.handle_records_base());
                    cg.module_handle_records_count = int64_t(reg.handle_records_count());
                    cg.natives = &nats;
                    cg.script_slots = &cslots;
                    cg.structs = &layouts;
                    cg.use_context_reg = true;
                    cg.enable_ir_backend = true;
                    cg.enable_regalloc = true;
                    cg.trap_stub = reinterpret_cast<void*>(&fe_trap);
                    cg.keyed_dispatch = &kd;
                    CompileResult cr = compile_func_checked(pr.program.funcs[0], cg);
                    ck(cr.ok() && finalize(cr.compiled), "GA-PLAT-03: compile + finalize keyed caller");
                    if (cr.ok() && cr.compiled.entry) {
                        caller_entry = cr.compiled.entry;
                        for (uint32_t i = 0; i < pr_plan.value->physical_slot_count; ++i) {
                            if (!pr_plan.value->physical_entries[i].is_padding)
                                cst.storage[i].store(caller_entry, std::memory_order_release);
                        }
                        context_t ctx; ctx.budget_remaining = 1'000'000'000LL;
                        ctx.has_checkpoint = true;
                        volatile int64_t val = 0;
                        volatile bool trapped = false;
                        if (EMBER_SETJMP(ctx.checkpoint)) {
                            trapped = true;
                        } else {
                            val = ember_keyed_reentry_i64_i64(cr.compiled.entry, &ctx, 5, 4, rw);
                        }
                        // direct = 5*4+3 = 23, indirect h(4,5) = 4*5+3 = 23 -> 2323
                        ck(!trapped && val == 2323,
                           "GA-PLAT-03: keyed cross-module direct + indirect call returned 2323");
                        free_executable(cr.compiled.exec);
                    }
                }
            }
        }
    }
#endif
#endif

    std::printf("== %d checks, %s ==\n", g_checks, g_fail ? "FAILURES" : "ALL PASSED");
    return g_fail;
}
