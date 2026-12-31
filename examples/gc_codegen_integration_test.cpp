// gc_codegen_integration_test.cpp — comprehensive end-to-end tests for Tier 3
// Tracing GC codegen integration:
//   - Script-visible `new T{...}` / `new T(...)` / `delete p;` / `null` / `*T`
//   - Precise JIT shadow-stack root scanning across calls & recursive frames
//   - Cycle reclamation, nested `new` under low auto-collect thresholds,
//     packed/unaligned GC fields (staged RefMap path), typed globals
//   - Double-delete safety, null-deref trap, and aliased use-after-free trap
//     (zero UAF under ASan+UBSan!)
//   - By-reference lambda captures (`fn[&x]`) backed by GC shared mutable cells,
//     escaping counter closure factories, two closures sharing one cell
//     (`inc`/`get`), by-ref capture of `*T`, parameter by-ref capture,
//     transitive nested escaping by-ref capture, and write-barrier observability
//   - Verified across BOTH native JIT (compile_func, default & IR+regalloc)
//     AND Thin Interpreter (`thin_interp`, WASM/frontend-only path)!
#include "../src/gc.hpp"
#include "../src/gc_roots.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../src/import.hpp"
#include "../src/codegen.hpp"
#include "../src/context.hpp"
#include "../src/engine.hpp"
#include "../src/globals.hpp"
#include "../src/lifecycle.hpp"
#include "../src/dispatch_table.hpp"
#include "../src/binding_builder.hpp"
#include "../src/jit_memory.hpp"
#include "../src/thin_lower.hpp"
#include "../src/thin_interp.hpp"

#include "ext_vec.hpp"
#include "ext_quat.hpp"
#include "ext_mat.hpp"
#include "ext_string.hpp"
#include "ext_array.hpp"
#include "ext_map.hpp"
#include "ext_math.hpp"
#include "ext_gc.hpp"

#include <cstdio>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace ember;

static int g_fail = 0;
static void check(bool cond, const char* msg) {
    std::printf("  [%s] %s\n", cond ? "PASS" : "FAIL", msg);
    if (!cond) g_fail = 1;
}

extern "C" void gci_trap(ember::context_t* ctx, int reason, const char* detail) {
    if (ctx) {
        ctx->last_trap = static_cast<ember::TrapReason>(reason);
        ctx->last_error = detail ? detail : "";
        if (ctx->has_checkpoint) EMBER_LONGJMP(ctx->checkpoint, 1);
    }
    std::abort();
}

struct GciModule {
    std::vector<CompiledFn> fns;
    DispatchTable table;
    std::unordered_map<std::string, int> slots;
    void* main_entry = nullptr;
    std::unordered_map<std::string, NativeSig> natives;
    std::vector<uint8_t> allowlist;
    int slot_count = 0;
    ember::context_t ctx{};
    std::vector<uint8_t> gb_store;
    ember::GlobalsBlock gb;
    ember::gc::GcGlobalRoots global_roots;
};

static bool compile_gci(const std::string& src, GciModule& m, bool enable_ir = true) {
    auto lr = tokenize(src, "<gc_codegen_test>");
    if (!lr.ok) { std::printf("  FAIL: lex: %s\n", lr.error.c_str()); return false; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { std::printf("  FAIL: parse: %s\n", pr.error.c_str()); return false; }
    int si = 0;
    for (auto& fn : pr.program.funcs) { m.slots[fn.name] = si++; fn.slot = m.slots[fn.name]; }
    m.slot_count = si;
    OpOverloadTable ov;
    ext_vec::register_natives(m.natives); ext_quat::register_natives(m.natives);
    ext_mat::register_natives(m.natives); ext_string::register_natives(m.natives);
    ext_array::register_natives(m.natives); ext_math::register_natives(m.natives);
    ext_map::register_natives(m.natives); ext_gc::register_natives(m.natives);
    ext_vec::register_overloads(ov); ext_quat::register_overloads(ov);
    ext_mat::register_overloads(ov); ext_string::register_overloads(ov);
    auto layouts = build_struct_layouts(pr.program);
    pr.program.string_xor_key = 0;
    SemaLimits limits;
    limits.gc_env = true;
    auto sr = sema(pr.program, m.natives, m.slots, 0, &ov, &layouts, nullptr, &limits);
    if (!sr.ok) {
        std::printf("  FAIL: sema (%zu errors):\n", sr.errors.size());
        for (auto& e : sr.errors) std::printf("    line %u: %s\n", e.line, e.msg.c_str());
        return false;
    }

    HostGlobalsLayout tgl;
    std::string lerr;
    if (!compute_host_globals_layout(pr.program, layouts, tgl, &lerr)) {
        std::printf("  FAIL: globals layout: %s\n", lerr.c_str());
        return false;
    }
    if (!register_host_globals(pr.program, tgl, m.gb, &lerr)) {
        std::printf("  FAIL: register globals: %s\n", lerr.c_str());
        return false;
    }
    m.gb_store.assign(size_t(tgl.total_size) + 16, 0);
    m.gb.base = int64_t(m.gb_store.data());
    m.global_roots.base = uint64_t(m.gb.base);
    for (const auto& g : pr.program.globals) {
        if (!g.ty) continue;
        auto oit = m.gb.offsets.find(g.key());
        if (oit != m.gb.offsets.end()) {
            collect_gc_ref_offsets(g.ty.get(), int32_t(oit->second), &layouts, m.global_roots.offs);
        }
    }
    GlobalInitCtx gic{m.gb_store, m.gb.index, m.gb.types};
    gic.offsets = &m.gb.offsets; gic.sizes = &m.gb.sizes;
    gic.backing_offsets = &tgl.backing_offsets; gic.structs = &layouts;
    eval_global_initializers(pr.program, gic);

    m.table = DispatchTable(pr.program.funcs.size());
    CodeGenCtx ctx;
    ctx.globals_base = m.gb.base;
    ctx.globals_index = &m.gb.index;
    ctx.globals_offsets = &m.gb.offsets;
    ctx.globals_types = &m.gb.types;
    ctx.dispatch_base = int64_t(m.table.base());
    ctx.natives = &m.natives;
    ctx.script_slots = &m.slots;
    ctx.structs = &layouts;
    m.allowlist = build_fn_allowlist(m.slots, m.slot_count);
    ctx.fn_allowlist_base = int64_t(m.allowlist.data());
    ctx.fn_slot_count = int64_t(m.slot_count);
    m.ctx.budget_remaining = 2'000'000'000LL;
    m.ctx.max_call_depth = 512;
    m.ctx.call_depth = 0;
    ctx.trap_stub = (void*)&gci_trap;
    ctx.trap_ctx = &m.ctx;
    ctx.budget_ptr = &m.ctx.budget_remaining;
    ctx.emit_budget_checks = true;
    ctx.depth_ptr = &m.ctx.call_depth;
    ctx.max_call_depth = 512;
    ctx.emit_depth_checks = true;
    ctx.use_gc_env = true;
    ctx.gc_frame_head_ptr = reinterpret_cast<void**>(&m.ctx.gc_frame_head);
    if (enable_ir) {
        ctx.enable_ir_backend = true;
        ctx.enable_regalloc = true;
    }

    for (auto& fn : pr.program.funcs) {
        auto cf = compile_func(fn, ctx);
        if (cf.bytes.empty()) {
            std::printf("  FAIL: compile_func produced empty bytes for %s\n", fn.name.c_str());
            return false;
        }
        finalize(cf);
        m.table.set(fn.slot, cf.entry);
        m.fns.push_back(std::move(cf));
    }
    auto sit = m.slots.find("main");
    if (sit == m.slots.end()) return false;
    m.main_entry = m.table.get(sit->second);
    return m.main_entry != nullptr;
}

static void cleanup_gci(GciModule& m) {
    for (auto& fn : m.fns) if (fn.exec) free_executable(fn.exec);
}

struct RunOut {
    bool compiled = false;
    bool trapped = false;
    TrapReason trap_reason = TrapReason::None;
    std::string trap_msg;
    int64_t value = 0;
    int64_t live_after = 0;
    int64_t barrier_count = 0;
};

static RunOut run_jit(const std::string& src, int64_t threshold = 1024, bool enable_ir = true) {
    RunOut out;
    ext_gc::gc_init();
    ext_gc::gc_reset();
    ext_gc::gc_set_threshold(threshold);
    GciModule m;
    out.compiled = compile_gci(src, m, enable_ir);
    if (!out.compiled) {
        cleanup_gci(m);
        ext_gc::gc_reset();
        return out;
    }
    m.ctx.call_depth = 0;
    m.ctx.gc_frame_head = nullptr;
    m.ctx.has_checkpoint = true;
    ext_gc::gc_attach_context(&m.ctx, m.global_roots.empty() ? nullptr : &m.global_roots);
    if (EMBER_SETJMP(m.ctx.checkpoint)) {
        out.trapped = true;
        out.trap_reason = m.ctx.last_trap;
        out.trap_msg = m.ctx.last_error;
        m.ctx.has_checkpoint = false;
        ext_gc::gc_detach_context(&m.ctx);
        m.ctx.reset_for_call();
    } else {
        using F0 = int64_t(*)();
        out.value = reinterpret_cast<F0>(m.main_entry)();
        m.ctx.has_checkpoint = false;
        ext_gc::gc_detach_context(&m.ctx);
    }
    ext_gc::gc_collect();
    out.live_after = ext_gc::gc_live_count();
    out.barrier_count = ext_gc::gc_barrier_count();
    cleanup_gci(m);
    ext_gc::gc_reset();
    return out;
}

static RunOut run_interp(const std::string& src, int64_t threshold = 1024) {
    RunOut out;
    ext_gc::gc_init();
    ext_gc::gc_reset();
    ext_gc::gc_set_threshold(threshold);

    auto lr = tokenize(src, "<gc_interp_test>");
    if (!lr.ok) { std::printf("  FAIL(interp): lex: %s\n", lr.error.c_str()); ext_gc::gc_reset(); return out; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { std::printf("  FAIL(interp): parse: %s\n", pr.error.c_str()); ext_gc::gc_reset(); return out; }
    std::unordered_map<std::string, int> slots;
    int si = 0;
    for (auto& fn : pr.program.funcs) { slots[fn.name] = si++; fn.slot = si - 1; }
    std::unordered_map<std::string, NativeSig> natives;
    OpOverloadTable ov;
    ext_vec::register_natives(natives); ext_quat::register_natives(natives);
    ext_mat::register_natives(natives); ext_string::register_natives(natives);
    ext_array::register_natives(natives); ext_math::register_natives(natives);
    ext_map::register_natives(natives); ext_gc::register_natives(natives);
    auto layouts = build_struct_layouts(pr.program);
    SemaLimits limits;
    limits.gc_env = true;
    auto sr = sema(pr.program, natives, slots, 0, &ov, &layouts, nullptr, &limits);
    if (!sr.ok) {
        std::printf("  FAIL(interp): sema (%zu errors)\n", sr.errors.size());
        ext_gc::gc_reset();
        return out;
    }

    HostGlobalsLayout tgl;
    GlobalsBlock gb;
    std::string lerr;
    if (!compute_host_globals_layout(pr.program, layouts, tgl, &lerr) ||
        !register_host_globals(pr.program, tgl, gb, &lerr)) {
        ext_gc::gc_reset();
        return out;
    }
    std::vector<uint8_t> gb_store(size_t(tgl.total_size) + 16, 0);
    gb.base = int64_t(intptr_t(gb_store.data()));
    gc::GcGlobalRoots global_roots;
    global_roots.base = uint64_t(gb.base);
    for (const auto& g : pr.program.globals) {
        if (!g.ty) continue;
        auto oit = gb.offsets.find(g.key());
        if (oit != gb.offsets.end())
            collect_gc_ref_offsets(g.ty.get(), int32_t(oit->second), &layouts, global_roots.offs);
    }
    GlobalInitCtx gic{gb_store, gb.index, gb.types};
    gic.offsets = &gb.offsets; gic.sizes = &gb.sizes;
    gic.backing_offsets = &tgl.backing_offsets; gic.structs = &layouts;
    eval_global_initializers(pr.program, gic);

    CodeGenCtx ctx;
    ctx.globals_base = gb.base;
    ctx.globals_index = &gb.index;
    ctx.globals_offsets = &gb.offsets;
    ctx.globals_types = &gb.types;
    ctx.natives = &natives;
    ctx.script_slots = &slots;
    ctx.structs = &layouts;
    ctx.use_gc_env = true;
    ctx.use_context_reg = true;
    ctx.emit_budget_checks = true;
    ctx.emit_depth_checks = true;
    ctx.max_call_depth = 512;
    auto allowlist = build_fn_allowlist(slots, si);
    ctx.fn_allowlist_base = int64_t(allowlist.data());
    ctx.fn_slot_count = int64_t(si);

    std::vector<ThinFunction> thfs;
    thfs.reserve(pr.program.funcs.size());
    std::vector<const ThinFunction*> dispatch(pr.program.funcs.size(), nullptr);
    for (auto& fn : pr.program.funcs) {
        ThinFunction thf = lower_function(fn, ctx);
        if (thf.blocks.empty()) {
            std::printf("  FAIL(interp): lower_function failed on %s: %s\n",
                        fn.name.c_str(), thf.non_serializable_reason.c_str());
            ext_gc::gc_reset();
            return out;
        }
        size_t idx = thfs.size();
        thfs.push_back(std::move(thf));
        dispatch[fn.slot] = &thfs[idx];
    }
    out.compiled = true;

    context_t ectx{};
    ectx.budget_remaining = 2'000'000'000LL;
    ectx.max_call_depth = 512;
    ectx.last_trap = TrapReason::None;
    ext_gc::gc_attach_context(&ectx, global_roots.empty() ? nullptr : &global_roots);

    int64_t val = interpret_thin_i64(*dispatch[slots.at("main")], dispatch, ctx, &ectx, nullptr, 0);
    ext_gc::gc_detach_context(&ectx);
    if (ectx.last_trap != TrapReason::None) {
        out.trapped = true;
        out.trap_reason = ectx.last_trap;
        out.trap_msg = ectx.last_error;
    } else {
        out.value = val;
    }
    ext_gc::gc_collect();
    out.live_after = ext_gc::gc_live_count();
    out.barrier_count = ext_gc::gc_barrier_count();
    ext_gc::gc_reset();
    return out;
}

#if defined(__x86_64__) || defined(_M_X64)
namespace tw_probe {
#ifdef _WIN32
#define TW_W64
#else
#define TW_W64 __attribute__((ms_abi))
void* g_real[16];
using SysV4 = int64_t(*)(int64_t, int64_t, int64_t, int64_t);
template <int I> TW_W64 int64_t thunk(int64_t a, int64_t b, int64_t c, int64_t d) {
    return reinterpret_cast<SysV4>(g_real[I])(a, b, c, d);
}
template <int... Is> struct Thunks { static inline void* const v[] = { reinterpret_cast<void*>(&thunk<Is>)... }; };
template <int N, int... Is> struct Mk : Mk<N - 1, N - 1, Is...> {};
template <int... Is> struct Mk<0, Is...> { using T = Thunks<Is...>; };
bool wrap_gc_natives(std::unordered_map<std::string, NativeSig>& natives) {
    int n = 0;
    for (auto& kv : natives) {
        if (!kv.second.fn_ptr || kv.second.params.size() > 4 || n >= 16) return false;
        g_real[n] = kv.second.fn_ptr;
        kv.second.fn_ptr = Mk<16>::T::v[n];
        ++n;
    }
    return true;
}
#endif
extern "C" TW_W64 void trap(ember::context_t* ctx, int reason, const char* detail) {
    if (ctx) {
        ctx->last_trap = static_cast<ember::TrapReason>(reason);
        ctx->last_error = detail ? detail : "";
        if (ctx->has_checkpoint) EMBER_LONGJMP(ctx->checkpoint, 1);
    }
    std::abort();
}
using Fn0 = int64_t(TW_W64*)();
}  // namespace tw_probe
#endif

static const char* kBarrierOwnerProbeSrc =
    "struct Node { val: i64; }\n"
    "struct Inner { pad: i64; f: *Node; }\n"
    "struct Holder {\n"
    "    pad: i64;\n"
    "    f: *Node;\n"
    "    nested: Inner;\n"
    "    a: Inner[3];\n"
    "    child: *Holder;\n"
    "}\n"
    "global g_p: *Holder = null;\n"
    "global g_child: *Holder = null;\n"
    "global g_q: *Node = null;\n"
    "global g_pp: **Node = null;\n"
    "global g_parr: *Inner[3] = null;\n"
    "fn idx_collect() -> i64 {\n"
    "    gc_collect();\n"
    "    return 2;\n"
    "}\n"
    "fn setup() -> i64 {\n"
    "    g_q = new Node { val: 7 };\n"
    "    g_child = new Holder {};\n"
    "    g_p = new Holder {};\n"
    "    g_pp = new *Node();\n"
    "    g_parr = new Inner[3]();\n"
    "    return 1;\n"
    "}\n"
    "fn run_stores() -> i64 {\n"
    "    let p = g_p;\n"
    "    let q = g_q;\n"
    "    let pp = g_pp;\n"
    "    let parr = g_parr;\n"
    "    p.f = q;\n"
    "    p.nested.f = q;\n"
    "    p.a[1].f = q;\n"
    "    p.a[idx_collect()].f = q;\n"
    "    p.child = g_child;\n"
    "    p.child.a[1].f = q;\n"
    "    *pp = q;\n"
    "    (*parr)[1].f = q;\n"
    "    let mut local_arr: Inner[3];\n"
    "    local_arr[1].f = q;\n"
    "    return p.f.val + p.nested.f.val + p.a[1].f.val + p.a[2].f.val + p.child.a[1].f.val + (*pp).val + (*parr)[1].f.val + local_arr[1].f.val;\n"
    "}\n"
    "fn main() -> i64 {\n"
    "    let _ = setup();\n"
    "    return run_stores();\n"
    "}\n";

static int test_tw_barrier_owner() {
#if !defined(__x86_64__) && !defined(_M_X64)
    return 0;
#else
    // Tree-walker AssignExpr write barrier owner check: verify every heap
    // store passes the owning GC object base pointer (never a shifted
    // interior address) for p.f, p.nested.f, p.a[i].f, p.a[collect()].f,
    // p.child.a[i].f, (*pp) = q, (*parr)[i].f, and skips stack arrays.
    const char* src = kBarrierOwnerProbeSrc;

    ext_gc::gc_init();
    ext_gc::gc_reset();
    ext_gc::gc_set_threshold(1024);
    GciModule m;
    auto lr = tokenize(src, "<tw_barrier_owner>");
    check(lr.ok, "F1a: TW barrier-owner probe lexes");
    if (!lr.ok) { ext_gc::gc_reset(); return 1; }
    auto pr = parse(std::move(lr.toks));
    check(pr.ok, "F1b: TW barrier-owner probe parses");
    if (!pr.ok) { ext_gc::gc_reset(); return 1; }
    int si = 0;
    for (auto& fn : pr.program.funcs) { m.slots[fn.name] = si++; fn.slot = m.slots[fn.name]; }
    m.slot_count = si;
    ext_gc::register_natives(m.natives);
    auto layouts = build_struct_layouts(pr.program);
    pr.program.string_xor_key = 0;
    SemaLimits limits;
    limits.gc_env = true;
    auto sr = sema(pr.program, m.natives, m.slots, 0, nullptr, &layouts, nullptr, &limits);
    check(sr.ok, "F1c: TW barrier-owner probe passes sema");
    if (!sr.ok) { ext_gc::gc_reset(); return 1; }
#ifndef _WIN32
    if (!tw_probe::wrap_gc_natives(m.natives)) {
        check(false, "F1d: ms_abi wrap for ext_gc natives failed");
        ext_gc::gc_reset();
        return 1;
    }
#endif
    HostGlobalsLayout tgl;
    std::string lerr;
    if (!compute_host_globals_layout(pr.program, layouts, tgl, &lerr) ||
        !register_host_globals(pr.program, tgl, m.gb, &lerr)) {
        check(false, "F1e: globals layout failed");
        ext_gc::gc_reset();
        return 1;
    }
    m.gb_store.assign(size_t(tgl.total_size) + 16, 0);
    m.gb.base = int64_t(m.gb_store.data());
    m.global_roots.base = uint64_t(m.gb.base);
    for (const auto& g : pr.program.globals) {
        if (!g.ty) continue;
        auto oit = m.gb.offsets.find(g.key());
        if (oit != m.gb.offsets.end())
            collect_gc_ref_offsets(g.ty.get(), int32_t(oit->second), &layouts, m.global_roots.offs);
    }
    m.table = DispatchTable(pr.program.funcs.size());
    CodeGenCtx ctx;
    ctx.globals_base = m.gb.base;
    ctx.globals_index = &m.gb.index;
    ctx.globals_offsets = &m.gb.offsets;
    ctx.globals_types = &m.gb.types;
    ctx.dispatch_base = int64_t(m.table.base());
    ctx.natives = &m.natives;
    ctx.script_slots = &m.slots;
    ctx.structs = &layouts;
    m.allowlist = build_fn_allowlist(m.slots, m.slot_count);
    ctx.fn_allowlist_base = int64_t(m.allowlist.data());
    ctx.fn_slot_count = int64_t(m.slot_count);
    m.ctx.budget_remaining = 2'000'000'000LL;
    m.ctx.max_call_depth = 512;
    m.ctx.call_depth = 0;
    ctx.trap_stub = reinterpret_cast<void*>(&tw_probe::trap);
    ctx.trap_ctx = &m.ctx;
    ctx.use_gc_env = true;
    ctx.use_context_reg = false;
    ctx.gc_frame_head_ptr = reinterpret_cast<void**>(&m.ctx.gc_frame_head);

    bool compiled = true;
    for (auto& fn : pr.program.funcs) {
        CompiledFn cf;
        std::string err;
        if (!compile_tree_walker_emit_only(fn, ctx, &cf, &err) || !finalize(cf)) {
            std::printf("  FAIL: tw compile %s: %s\n", fn.name.c_str(), err.c_str());
            compiled = false;
            break;
        }
        m.table.set(fn.slot, cf.entry);
        m.fns.push_back(std::move(cf));
    }
    check(compiled, "F1: TW barrier-owner probe compiles via tree-walker");
    if (compiled) {
        m.ctx.call_depth = 0;
        m.ctx.gc_frame_head = nullptr;
        m.ctx.has_checkpoint = true;
        ext_gc::gc_attach_context(&m.ctx, m.global_roots.empty() ? nullptr : &m.global_roots);
        auto call_fn = [&](const char* name) -> int64_t {
            auto it = m.slots.find(name);
            if (it == m.slots.end()) return -1;
            return reinterpret_cast<tw_probe::Fn0>(m.table.get(it->second))();
        };
        std::vector<std::pair<void*, void*>> events;
        volatile ember::gc::GcBarrierToken tok = 0;
        volatile int64_t ret = -1;
        volatile bool trapped = false;
        if (EMBER_SETJMP(m.ctx.checkpoint)) {
            trapped = true;
            m.ctx.has_checkpoint = false;
            ext_gc::gc_detach_context(&m.ctx);
            m.ctx.reset_for_call();
        } else {
            call_fn("setup");
            tok = ext_gc::gc_register_barrier_observer(&events,
                [](void* ud, void* owner, void* child) {
                    static_cast<std::vector<std::pair<void*, void*>>*>(ud)->push_back({owner, child});
                });
            ret = call_fn("run_stores");
            m.ctx.has_checkpoint = false;
            ext_gc::gc_detach_context(&m.ctx);
        }
        if (tok) ext_gc::gc_unregister_barrier_observer(tok);
        auto read_global_ptr = [&](const char* name) -> void* {
            auto oit = m.gb.offsets.find(name);
            if (oit == m.gb.offsets.end()) return nullptr;
            void* ptr = nullptr;
            std::memcpy(&ptr, m.gb_store.data() + oit->second, sizeof(void*));
            return ptr;
        };
        void* p_base = read_global_ptr("g_p");
        void* child_base = read_global_ptr("g_child");
        void* q_base = read_global_ptr("g_q");
        void* pp_base = read_global_ptr("g_pp");
        void* parr_base = read_global_ptr("g_parr");
        check(!trapped && ret == 56, "F2: TW barrier-owner probe returned 56 without trap");
        check(p_base && child_base && q_base && pp_base && parr_base,
              "F3: TW barrier-owner probe global GC pointers non-null");
        const std::vector<std::pair<void*, void*>> expected = {
            {p_base, q_base},     // p.f = q
            {p_base, q_base},     // p.nested.f = q
            {p_base, q_base},     // p.a[1].f = q
            {p_base, q_base},     // p.a[idx_collect()].f = q
            {p_base, child_base}, // p.child = g_child
            {child_base, q_base}, // p.child.a[1].f = q
            {pp_base, q_base},    // *pp = q
            {parr_base, q_base},  // (*parr)[1].f = q
        };
        check(events == expected,
              "F4: TW AssignExpr write barrier receives exact owning GC object base for all store shapes");
        if (events != expected) {
            std::printf("    expected %zu events, got %zu (p=%p child=%p q=%p pp=%p parr=%p)\n",
                        expected.size(), events.size(), p_base, child_base, q_base, pp_base, parr_base);
            for (size_t i = 0; i < events.size(); ++i)
                std::printf("    [%zu] owner=%p child=%p\n", i, events[i].first, events[i].second);
        }
    }
    cleanup_gci(m);
    ext_gc::gc_reset();
    return 0;
#endif
}


static int test_thinir_barrier_owner() {
    // ThinIR store_place write barrier owner check: verify both x64 JIT and
    // ThinInterp emit the exact owning GC object base pointer (never a
    // shifted IndexAddr interior address) for all 8 heap store shapes and
    // emit no barrier for the stack array.
    ext_gc::gc_init();
    ext_gc::gc_reset();
    ext_gc::gc_set_threshold(1024);
    GciModule m;
    const bool compiled = compile_gci(kBarrierOwnerProbeSrc, m, /*enable_ir=*/true);
    check(compiled, "F5: ThinIR barrier-owner probe compiles via ThinIR JIT");
    if (compiled) {
        using Fn0 = int64_t(*)();
        auto call_fn = [&](const char* name) -> int64_t {
            auto it = m.slots.find(name);
            if (it == m.slots.end()) return -1;
            return reinterpret_cast<Fn0>(m.table.get(it->second))();
        };
        auto read_global_ptr = [&](const char* name) -> void* {
            auto oit = m.gb.offsets.find(name);
            if (oit == m.gb.offsets.end()) return nullptr;
            void* ptr = nullptr;
            std::memcpy(&ptr, m.gb_store.data() + oit->second, sizeof(void*));
            return ptr;
        };
        m.ctx.call_depth = 0;
        m.ctx.gc_frame_head = nullptr;
        m.ctx.has_checkpoint = true;
        ext_gc::gc_attach_context(&m.ctx, m.global_roots.empty() ? nullptr : &m.global_roots);
        std::vector<std::pair<void*, void*>> events;
        volatile ember::gc::GcBarrierToken tok = 0;
        volatile int64_t ret = -1;
        volatile bool trapped = false;
        if (EMBER_SETJMP(m.ctx.checkpoint)) {
            trapped = true;
            m.ctx.has_checkpoint = false;
            ext_gc::gc_detach_context(&m.ctx);
            m.ctx.reset_for_call();
        } else {
            call_fn("setup");
            tok = ext_gc::gc_register_barrier_observer(&events,
                [](void* ud, void* owner, void* child) {
                    static_cast<std::vector<std::pair<void*, void*>>*>(ud)->push_back({owner, child});
                });
            ret = call_fn("run_stores");
            m.ctx.has_checkpoint = false;
            ext_gc::gc_detach_context(&m.ctx);
        }
        if (tok) ext_gc::gc_unregister_barrier_observer(tok);
        void* p_base = read_global_ptr("g_p");
        void* child_base = read_global_ptr("g_child");
        void* q_base = read_global_ptr("g_q");
        void* pp_base = read_global_ptr("g_pp");
        void* parr_base = read_global_ptr("g_parr");
        check(!trapped && ret == 56, "F6: ThinIR JIT barrier-owner probe returned 56 without trap");
        const std::vector<std::pair<void*, void*>> expected = {
            {p_base, q_base},     // p.f = q
            {p_base, q_base},     // p.nested.f = q
            {p_base, q_base},     // p.a[1].f = q
            {p_base, q_base},     // p.a[idx_collect()].f = q
            {p_base, child_base}, // p.child = g_child
            {child_base, q_base}, // p.child.a[1].f = q
            {pp_base, q_base},    // *pp = q
            {parr_base, q_base},  // (*parr)[1].f = q
        };
        check(p_base && child_base && q_base && pp_base && parr_base && events == expected,
              "F7: ThinIR JIT store_place write barrier receives exact owning GC object base");
        if (events != expected) {
            std::printf("    expected %zu events, got %zu (p=%p child=%p q=%p pp=%p parr=%p)\n",
                        expected.size(), events.size(), p_base, child_base, q_base, pp_base, parr_base);
            for (size_t i = 0; i < events.size(); ++i)
                std::printf("    [%zu] owner=%p child=%p\n", i, events[i].first, events[i].second);
        }
    }
    cleanup_gci(m);
    ext_gc::gc_reset();
    // ThinInterp parity check
    ext_gc::gc_init();
    ext_gc::gc_reset();
    ext_gc::gc_set_threshold(1024);
    {
        auto lr = tokenize(kBarrierOwnerProbeSrc, "<interp_barrier_owner>");
        auto pr = lr.ok ? parse(std::move(lr.toks)) : ParseResult{};
        std::unordered_map<std::string, int> slots;
        int si = 0;
        if (pr.ok) for (auto& fn : pr.program.funcs) { slots[fn.name] = si++; fn.slot = slots[fn.name]; }
        std::unordered_map<std::string, NativeSig> natives;
        ext_gc::register_natives(natives);
        auto layouts = pr.ok ? build_struct_layouts(pr.program) : std::unordered_map<std::string, StructLayout>{};
        SemaLimits limits; limits.gc_env = true;
        auto sr = (lr.ok && pr.ok) ? sema(pr.program, natives, slots, 0, nullptr, &layouts, nullptr, &limits) : SemaResult{};
        HostGlobalsLayout tgl; GlobalsBlock gb; std::string lerr;
        bool ok = lr.ok && pr.ok && sr.ok &&
                  compute_host_globals_layout(pr.program, layouts, tgl, &lerr) &&
                  register_host_globals(pr.program, tgl, gb, &lerr);
        std::vector<uint8_t> gb_store(size_t(tgl.total_size) + 16, 0);
        gb.base = int64_t(gb_store.data());
        ember::gc::GcGlobalRoots global_roots;
        global_roots.base = uint64_t(gb.base);
        CodeGenCtx ctx;
        std::vector<uint8_t> allowlist;
        std::vector<ThinFunction> thfs;
        std::vector<const ThinFunction*> dispatch;
        if (ok) {
            for (const auto& g : pr.program.globals) {
                if (!g.ty) continue;
                auto oit = gb.offsets.find(g.key());
                if (oit != gb.offsets.end())
                    collect_gc_ref_offsets(g.ty.get(), int32_t(oit->second), &layouts, global_roots.offs);
            }
            ctx.globals_base = gb.base; ctx.globals_index = &gb.index;
            ctx.globals_offsets = &gb.offsets; ctx.globals_types = &gb.types;
            ctx.natives = &natives; ctx.script_slots = &slots; ctx.structs = &layouts;
            ctx.use_gc_env = true; ctx.use_context_reg = true;
            ctx.emit_budget_checks = true; ctx.emit_depth_checks = true;
            ctx.max_call_depth = 512;
            allowlist = build_fn_allowlist(slots, si);
            ctx.fn_allowlist_base = int64_t(allowlist.data());
            ctx.fn_slot_count = int64_t(si);
            thfs.reserve(pr.program.funcs.size());
            dispatch.assign(pr.program.funcs.size(), nullptr);
            for (auto& fn : pr.program.funcs) {
                ThinFunction tf = lower_function(fn, ctx);
                if (tf.blocks.empty()) { ok = false; break; }
                size_t idx = thfs.size();
                thfs.push_back(std::move(tf));
                dispatch[fn.slot] = &thfs[idx];
            }
        }
        check(ok, "F8: ThinInterp barrier-owner probe lowers cleanly");
        if (ok) {
            ember::context_t ectx{};
            ectx.budget_remaining = 2'000'000'000LL; ectx.max_call_depth = 512;
            ectx.last_trap = ember::TrapReason::None;
            ext_gc::gc_attach_context(&ectx, global_roots.empty() ? nullptr : &global_roots);
            std::vector<std::pair<void*, void*>> events;
            (void)interpret_thin_i64(*dispatch[slots.at("setup")], dispatch, ctx, &ectx, nullptr, 0);
            auto tok = ext_gc::gc_register_barrier_observer(&events,
                [](void* ud, void* owner, void* child) {
                    static_cast<std::vector<std::pair<void*, void*>>*>(ud)->push_back({owner, child});
                });
            int64_t run_v = interpret_thin_i64(*dispatch[slots.at("run_stores")], dispatch, ctx, &ectx, nullptr, 0);
            ext_gc::gc_unregister_barrier_observer(tok);
            ext_gc::gc_detach_context(&ectx);
            bool r_ok = (ectx.last_trap == ember::TrapReason::None);
            auto rgp = [&](const char* name) -> void* {
                auto oit = gb.offsets.find(name);
                if (oit == gb.offsets.end()) return nullptr;
                void* ptr = nullptr;
                std::memcpy(&ptr, gb_store.data() + oit->second, sizeof(void*));
                return ptr;
            };
            void* p_base = rgp("g_p");
            void* child_base = rgp("g_child");
            void* q_base = rgp("g_q");
            void* pp_base = rgp("g_pp");
            void* parr_base = rgp("g_parr");
            const std::vector<std::pair<void*, void*>> expected = {
                {p_base, q_base}, {p_base, q_base}, {p_base, q_base}, {p_base, q_base},
                {p_base, child_base}, {child_base, q_base}, {pp_base, q_base}, {parr_base, q_base},
            };
            check(r_ok && run_v == 56 && p_base && child_base && q_base && pp_base && parr_base && events == expected,
                  "F9: ThinInterp store_place write barrier receives exact owning GC object base");
            if (events != expected) {
                std::printf("    expected %zu events, got %zu (p=%p child=%p q=%p pp=%p parr=%p)\n",
                            expected.size(), events.size(), p_base, child_base, q_base, pp_base, parr_base);
                for (size_t i = 0; i < events.size(); ++i)
                    std::printf("    [%zu] owner=%p child=%p\n", i, events[i].first, events[i].second);
            }
        }
    }
    ext_gc::gc_reset();
    return 0;
}

static int test_no_gc_natives() {
    std::unordered_map<std::string, NativeSig> natives;
    ext_math::register_natives(natives);
    ext_string::register_natives(natives);
    ext_array::register_natives(natives);
    ext_map::register_natives(natives);
    ext_gc::register_natives(natives);
    auto has_no_gc = [&](const char* nm) {
        auto it = natives.find(nm);
        return it != natives.end() && it->second.no_gc;
    };
    check(has_no_gc("abs_i64") && has_no_gc("sqrt_f64") &&
          has_no_gc("string_length") && has_no_gc("string_find") &&
          has_no_gc("array_length") && has_no_gc("array_get_i64") &&
          has_no_gc("map_length") && has_no_gc("map_get"),
          "G1: pure math/string/array/map query natives are marked no_gc");
    check(!has_no_gc("gc_collect") && !has_no_gc("string_new") &&
          !has_no_gc("array_set_i64") && !has_no_gc("map_set"),
          "G2: mutating/allocating/GC natives stay conservatively collecting");

    const char* src =
        "struct Node { val: i64; }\n"
        "struct Slot { n: *Node; }\n"
        "struct Holder { a: Slot[3]; }\n"
        "fn idx_collect(x: i64) -> i64 { gc_collect(); return x; }\n"
        "fn del_nogc(p: *Holder, x: i64) -> i64 { delete p.a[abs_i64(x)].n; return 1; }\n"
        "fn del_coll(p: *Holder, x: i64) -> i64 { delete p.a[idx_collect(x)].n; return 1; }\n"
        "fn tw_nogc(p: *Holder, x: i64) -> i64 { return (p.a[abs_i64(x)].n != null) ? 1 : 0; }\n"
        "fn tw_coll(p: *Holder, x: i64) -> i64 { return (p.a[idx_collect(x)].n != null) ? 1 : 0; }\n"
        "fn main() -> i64 {\n"
        "    let p = new Holder {};\n"
        "    p.a[1].n = new Node { val: 42 };\n"
        "    let _1 = del_nogc(p, -1);\n"
        "    p.a[1].n = new Node { val: 99 };\n"
        "    let _2 = del_coll(p, 1);\n"
        "    return (p.a[1].n == null) ? 7 : 0;\n"
        "}\n";
    auto lr = tokenize(src, "<no_gc_test>");
    auto pr = lr.ok ? parse(std::move(lr.toks)) : ParseResult{};
    std::unordered_map<std::string, int> slots;
    int si = 0;
    if (pr.ok) for (auto& fn : pr.program.funcs) { slots[fn.name] = si++; fn.slot = slots[fn.name]; }
    auto layouts = pr.ok ? build_struct_layouts(pr.program) : std::unordered_map<std::string, StructLayout>{};
    SemaLimits limits; limits.gc_env = true;
    auto sr = (lr.ok && pr.ok) ? sema(pr.program, natives, slots, 0, nullptr, &layouts, nullptr, &limits) : SemaResult{};
    bool ok = lr.ok && pr.ok && sr.ok;
    size_t roots_nogc = 999, roots_coll = 0;
    int32_t frame_nogc = 99999, frame_coll = 0;
    if (ok) {
        CodeGenCtx ctx;
        ctx.natives = &natives; ctx.script_slots = &slots; ctx.structs = &layouts;
        ctx.use_gc_env = true; ctx.use_context_reg = true;
        for (auto& fn : pr.program.funcs) {
            if (fn.name == "del_nogc" || fn.name == "del_coll") {
                ThinFunction tf = lower_function(fn, ctx);
                if (fn.name == "del_nogc") { roots_nogc = tf.frame.gc_ptr_frame_offs.size(); frame_nogc = tf.frame.frame_size; }
                else { roots_coll = tf.frame.gc_ptr_frame_offs.size(); frame_coll = tf.frame.frame_size; }
            }
        }
    }
    check(ok && (roots_nogc < roots_coll || frame_nogc < frame_coll),
          "G3: ThinIR skips durable GC slot/root for delete place indexing via no_gc native");
    if (!ok || (roots_nogc >= roots_coll && frame_nogc >= frame_coll))
        std::printf("    ok=%d roots=%zu/%zu frame=%d/%d\n", int(ok), roots_nogc, roots_coll, frame_nogc, frame_coll);
#if defined(__x86_64__) || defined(_M_X64)
    if (ok) {
        CodeGenCtx ctx;
        ctx.natives = &natives; ctx.script_slots = &slots; ctx.structs = &layouts;
        ctx.use_gc_env = true; ctx.use_context_reg = false;
        void* dummy_head = nullptr;
        ctx.gc_frame_head_ptr = &dummy_head;
        auto count_tw_roots = [&](const char* nm) -> size_t {
            for (auto& fn : pr.program.funcs) {
                if (fn.name != nm) continue;
                CompiledFn cf; std::string err;
                if (!compile_tree_walker_emit_only(fn, ctx, &cf, &err)) return 999;
                return cf.gc_frame_map ? cf.gc_frame_map->offs.size() : 0;
            }
            return 999;
        };
        const size_t tw_r_nogc = count_tw_roots("tw_nogc");
        const size_t tw_r_coll = count_tw_roots("tw_coll");
        check(tw_r_nogc < tw_r_coll, "G3b: TW skips GC root across no_gc native index (tw_nogc < tw_coll)");
        if (tw_r_nogc >= tw_r_coll) std::printf("    tw roots=%zu/%zu\n", tw_r_nogc, tw_r_coll);
    }
#endif
    auto r = run_jit(src, /*threshold=*/1024);
    check(r.compiled && !r.trapped && r.value == 7 && r.live_after == 0,
          "G4: JIT executes no_gc and collecting delete places cleanly (7, 0 live)");
    return 0;
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);

    std::printf("=== PART A: script-visible new / delete / *T / null ===\n");
    {
        const char* src =
            "struct Point { x: i64; y: i64; }\n"
            "fn bump(p: *Point, dx: i64, dy: i64) -> i64 {\n"
            "    p.x += dx;\n"
            "    p.y += dy;\n"
            "    return p.x + p.y;\n"
            "}\n"
            "fn make_pt(a: i64, b: i64) -> *Point {\n"
            "    return new Point(a, b);\n"
            "}\n"
            "fn main() -> i64 {\n"
            "    let p1 = new Point { x: 10, y: 20 };\n"
            "    let p2 = make_pt(3, 4);\n"
            "    let p3 = new Point();\n"
            "    let s1 = bump(p1, 5, 7);       // (15, 27) -> 42\n"
            "    let s2 = p2.x * 10 + p2.y;     // 34\n"
            "    let copy: Point = *p1;\n"
            "    *p3 = copy;                    // p3 = (15, 27)\n"
            "    let bx = new i64(100);\n"
            "    *bx += 23;                     // 123\n"
            "    let bf = new f64(2.5);\n"
            "    *bf = *bf + 1.5;               // 4.0\n"
            "    let eq_ok: i64 = (p1 != null && p1 != p2 && p3 != null) ? 1 : 0;\n"
            "    let res = s1 + s2 + p3.x + p3.y + *bx + (*bf as i64) + eq_ok;\n"
            "    return res; // 42 + 34 + 15 + 27 + 123 + 4 + 1 = 246\n"
            "}\n";
        auto r = run_jit(src);
        check(r.compiled && !r.trapped && r.value == 246, "A1: JIT new/field/deref/cross-fn returns 246");
        check(r.live_after == 0, "A2: JIT all heap objects reclaimed after main exits");
        auto ri = run_interp(src);
        check(ri.compiled && !ri.trapped && ri.value == 246 && ri.live_after == 0,
              "A3: ThinInterp parity for new/field/deref/cross-fn (246, 0 live after)");
    }

    std::printf("=== PART B: precise JIT frame rooting, recursion, globals & staged RefMap ===\n");
    {
        const char* src =
            "struct Node { val: i64; next: *Node; }\n"
            "global g_root: *Node = null;\n"
            "fn build_list(n: i64) -> *Node {\n"
            "    // Allocate an unreachable decoy at every recursion level.\n"
            "    let mut junk: *Node = new Node { val: -1, next: null };\n"
            "    junk = null;\n"
            "    if (n <= 0) {\n"
            "        gc_collect();\n"
            "        return null;\n"
            "    }\n"
            "    let head = new Node { val: n, next: null };\n"
            "    head.next = build_list(n - 1);\n"
            "    gc_collect();\n"
            "    return head;\n"
            "}\n"
            "fn sum_list(cur: *Node) -> i64 {\n"
            "    let mut acc: i64 = 0;\n"
            "    let mut p: *Node = cur;\n"
            "    while (p != null) {\n"
            "        acc += p.val;\n"
            "        p = p.next;\n"
            "    }\n"
            "    return acc;\n"
            "}\n"
            "fn main() -> i64 {\n"
            "    let mut list = build_list(10);  // sum 1..10 = 55, 10 live nodes\n"
            "    gc_collect();\n"
            "    let live1 = gc_live();          // must be 10 (all junk swept!)\n"
            "    g_root = list;\n"
            "    list = null;\n"
            "    gc_collect();\n"
            "    let live2 = gc_live();          // must still be 10 (rooted via g_root!)\n"
            "    let s = sum_list(g_root);       // 55\n"
            "    g_root = null;\n"
            "    gc_collect();\n"
            "    let live3 = gc_live();          // must be 0!\n"
            "    return s * 10000 + live1 * 100 + live2 + live3;\n"
            "}\n";
        auto r = run_jit(src);
        // 55*10000 + 10*100 + 10 + 0 = 551010
        check(r.compiled && !r.trapped && r.value == 551010,
              "B1: recursive shadow-stack & global rooting preserves live nodes and sweeps junk (551010)");
        check(r.live_after == 0, "B2: zero live objects after teardown");
        auto ri = run_interp(src);
        check(ri.compiled && !ri.trapped && ri.value == 551010 && ri.live_after == 0,
              "B3: ThinInterp parity for recursive rooting + global root (551010)");
    }
    {
        // Nested `new` under aggressive auto-collect threshold (threshold = 2)
        // + packed struct with UNALIGNED GC pointer field (offset 1 -> staged RefMap path!)
        const char* src =
            "struct Leaf { v: i64; }\n"
            "struct Unaligned { tag: u8; ptr: *Leaf; }\n"
            "struct Tree { val: i64; left: *Tree; right: *Tree; }\n"
            "fn main() -> i64 {\n"
            "    let t = new Tree {\n"
            "        val: 10,\n"
            "        left: new Tree { val: 20, left: new Tree { val: 3, left: null, right: null }, right: null },\n"
            "        right: new Tree { val: 30, left: null, right: new Tree { val: 7, left: null, right: null } }\n"
            "    };\n"
            "    let u = new Unaligned { tag: 5 as u8, ptr: new Leaf { v: 100 } };\n"
            "    gc_collect();\n"
            "    let sum = t.val + t.left.val + t.left.left.val + t.right.val + t.right.right.val;\n"
            "    return sum + (u.tag as i64) + u.ptr.v; // 70 + 5 + 100 = 175\n"
            "}\n";
        auto r = run_jit(src, /*threshold=*/2);
        check(r.compiled && !r.trapped && r.value == 175 && r.live_after == 0,
              "B4: nested `new` under threshold=2 + unaligned packed GC field (staged RefMap) returns 175");
        auto ri = run_interp(src, /*threshold=*/2);
        check(ri.compiled && !ri.trapped && ri.value == 175 && ri.live_after == 0,
              "B5: ThinInterp parity for nested `new` + unaligned packed GC field");
    }

    std::printf("=== PART C: cycle reclamation & bounded heap ===\n");
    {
        const char* src =
            "struct Node { val: i64; next: *Node; }\n"
            "fn make_cycle() -> i64 {\n"
            "    let mut a = new Node { val: 11, next: null };\n"
            "    let mut b = new Node { val: 22, next: a };\n"
            "    a.next = b;  // cycle: a <-> b\n"
            "    gc_collect();\n"
            "    let live_while_rooted = gc_live();  // 2\n"
            "    let sum = a.val + a.next.val + a.next.next.val; // 11 + 22 + 11 = 44\n"
            "    a = null;\n"
            "    b = null;\n"
            "    gc_collect();\n"
            "    let live_after_drop = gc_live();    // 0 (cycle reclaimed!)\n"
            "    return sum * 100 + live_while_rooted * 10 + live_after_drop;\n"
            "}\n"
            "fn main() -> i64 {\n"
            "    let r = make_cycle(); // 4420\n"
            "    let mut i: i64 = 0;\n"
            "    while (i < 2000) {\n"
            "        let a = new Node { val: i, next: null };\n"
            "        let b = new Node { val: i + 1, next: a };\n"
            "        a.next = b;\n"
            "        i += 1;\n"
            "    }\n"
            "    gc_collect();\n"
            "    return r + gc_live(); // 4420 + 0 = 4420\n"
            "}\n";
        auto r = run_jit(src, /*threshold=*/64);
        check(r.compiled && !r.trapped && r.value == 4420 && r.live_after == 0,
              "C1: JIT cycle survives while rooted, 2000 cycles reclaimed (4420, 0 live)");
        check(r.barrier_count > 0, "C2: JIT heap pointer writes fired write barrier");
        auto ri = run_interp(src, /*threshold=*/64);
        check(ri.compiled && !ri.trapped && ri.value == 4420 && ri.live_after == 0,
              "C3: ThinInterp parity for cycle reclamation");
    }

    std::printf("=== PART D: explicit delete, double-delete, null-deref & UAF traps ===\n");
    {
        const char* src =
            "struct Box { v: i64; next: *Box; }\n"
            "fn main() -> i64 {\n"
            "    let mut a = new Box { v: 77, next: null };\n"
            "    let mut b = a;\n"
            "    let live0 = gc_live();     // 1\n"
            "    delete a;\n"
            "    let is_null = (a == null) ? 1 : 0;  // 1 (delete zeroed lvalue a)\n"
            "    let live1 = gc_live();     // 0 (immediately decremented)\n"
            "    delete a;                  // double-delete on nulled var: safe no-op\n"
            "    delete b;                  // double-delete via alias: safe no-op\n"
            "    let b_null = (b == null) ? 1 : 0;   // 1\n"
            "    // Tight new/delete loop stays bounded\n"
            "    let mut i: i64 = 0;\n"
            "    while (i < 1500) {\n"
            "        let mut p = new Box { v: i, next: null };\n"
            "        delete p;\n"
            "        i += 1;\n"
            "    }\n"
            "    gc_collect();\n"
            "    let live2 = gc_live();     // 0\n"
            "    return live0 * 1000 + is_null * 100 + b_null * 10 + live1 + live2; // 1110\n"
            "}\n";
        auto r = run_jit(src, /*threshold=*/64);
        check(r.compiled && !r.trapped && r.value == 1110 && r.live_after == 0,
              "D1: delete zeroes lvalue, decrements gc_live, double-delete & alias-delete safe (1110)");
        auto ri = run_interp(src, /*threshold=*/64);
        check(ri.compiled && !ri.trapped && ri.value == 1110 && ri.live_after == 0,
              "D2: ThinInterp parity for delete & double-delete safety");
    }
    {
        // Null pointer deref must trap cleanly with TrapReason::NullDeref
        const char* src =
            "struct Node { val: i64; }\n"
            "fn main() -> i64 {\n"
            "    let p: *Node = null;\n"
            "    return p.val;\n"
            "}\n";
        auto r = run_jit(src);
        check(r.compiled && r.trapped && r.trap_reason == TrapReason::NullDeref,
              "D3: JIT null dereference traps cleanly with TrapReason::NullDeref");
        auto ri = run_interp(src);
        check(ri.compiled && ri.trapped && ri.trap_reason == TrapReason::NullDeref,
              "D4: ThinInterp null dereference traps cleanly with TrapReason::NullDeref");
    }
    {
        // Aliased use-after-free AFTER `delete a;` AND mid-way `gc_collect()` must trap cleanly (zero ASan UAF!)
        const char* src =
            "struct Node { val: i64; }\n"
            "fn main() -> i64 {\n"
            "    let mut a = new Node { val: 42 };\n"
            "    let b = a;\n"
            "    delete a;\n"
            "    gc_collect();   // b is still on stack -> zombie header kept safe for trap!\n"
            "    return b.val;   // MUST trap NullDeref (use-after-free), never crash or ASan UAF!\n"
            "}\n";
        auto r = run_jit(src);
        check(r.compiled && r.trapped && r.trap_reason == TrapReason::NullDeref && r.live_after == 0,
              "D5: JIT aliased UAF after delete+gc_collect traps cleanly with NullDeref (0 leaks)");
        auto ri = run_interp(src);
        check(ri.compiled && ri.trapped && ri.trap_reason == TrapReason::NullDeref && ri.live_after == 0,
              "D6: ThinInterp aliased UAF after delete+gc_collect traps cleanly with NullDeref");
    }

    std::printf("=== PART E: by-reference lambda captures (GC shared mutable cells) ===\n");
    {
        // Escaping counter closure factory + two independent counter instances + GC collects!
        const char* src =
            "fn make_counter(start: i64) -> lambda fn() -> i64 {\n"
            "    let mut n: i64 = start;\n"
            "    return fn[&n]() -> i64 {\n"
            "        n += 1;\n"
            "        return n;\n"
            "    };\n"
            "}\n"
            "fn make_from_param(start: i64) -> lambda fn() -> i64 {\n"
            "    return fn[&start]() -> i64 {\n"
            "        start += 10;\n"
            "        return start;\n"
            "    };\n"
            "}\n"
            "fn main() -> i64 {\n"
            "    let c1 = make_counter(0);\n"
            "    let c2 = make_counter(100);\n"
            "    let p1 = make_from_param(5);\n"
            "    gc_collect();\n"
            "    let a = c1();     // 1\n"
            "    let b = c1();     // 2\n"
            "    gc_collect();\n"
            "    let c = c2();     // 101\n"
            "    let d = c1();     // 3\n"
            "    let e = p1();     // 15\n"
            "    let f = p1();     // 25\n"
            "    return a + b + c + d + e + f; // 1 + 2 + 101 + 3 + 15 + 25 = 147\n"
            "}\n";
        auto r = run_jit(src);
        check(r.compiled && !r.trapped && r.value == 147 && r.live_after == 0,
              "E1: escaping counter closure factory (local & param cells) survives gc_collect (147, 0 live)");
        check(r.barrier_count > 0, "E2: lambda env -> by-ref cell store fired write barrier");
        auto ri = run_interp(src);
        check(ri.compiled && !ri.trapped && ri.value == 147 && ri.live_after == 0,
              "E3: ThinInterp parity for escaping counter closure factory");
    }
    {
        // Two closures (`inc` and `get`) sharing ONE captured mutable cell inside a heap `*Counter`!
        const char* src =
            "struct Counter {\n"
            "    inc: lambda fn(i64) -> i64;\n"
            "    get: lambda fn() -> i64;\n"
            "}\n"
            "fn make_pair(init: i64) -> *Counter {\n"
            "    let mut count: i64 = init;\n"
            "    let inc = fn[&count](delta: i64) -> i64 { count += delta; return count; };\n"
            "    let get = fn[&count]() -> i64 { return count; };\n"
            "    return new Counter { inc: inc, get: get };\n"
            "}\n"
            "fn main() -> i64 {\n"
            "    let mut c = make_pair(10);\n"
            "    gc_collect();\n"
            "    let v0 = c.get();    // 10\n"
            "    let v1 = c.inc(5);   // 15\n"
            "    gc_collect();\n"
            "    let v2 = c.get();    // 15\n"
            "    let v3 = c.inc(20);  // 35\n"
            "    let v4 = c.get();    // 35\n"
            "    c = null;\n"
            "    gc_collect();\n"
            "    let after = gc_live(); // 0 (Counter + both envs + shared cell ALL swept!)\n"
            "    return v0 + v1 + v2 + v3 + v4 + after * 1000; // 10+15+15+35+35 = 110\n"
            "}\n";
        auto r = run_jit(src);
        check(r.compiled && !r.trapped && r.value == 110 && r.live_after == 0,
              "E4: inc/get shared mutable cell closures in *Counter survive collect & fully reclaim (110)");
        auto ri = run_interp(src);
        check(ri.compiled && !ri.trapped && ri.value == 110 && ri.live_after == 0,
              "E5: ThinInterp parity for shared inc/get mutable cell closures");
    }
    {
        // Transitive nested escaping by-ref capture + by-ref capture of a `*Node` GC pointer!
        const char* src =
            "struct Node { val: i64; next: *Node; }\n"
            "fn make_nested_inc(init: i64) -> lambda fn() -> i64 {\n"
            "    let mut x: i64 = init;\n"
            "    let mid = fn[&x]() -> lambda fn() -> i64 {\n"
            "        return fn[&x]() -> i64 { x += 7; return x; };\n"
            "    };\n"
            "    return mid();\n"
            "}\n"
            "fn make_cursor() -> lambda fn() -> i64 {\n"
            "    let n3 = new Node { val: 30, next: null };\n"
            "    let n2 = new Node { val: 20, next: n3 };\n"
            "    let mut cur: *Node = new Node { val: 10, next: n2 };\n"
            "    return fn[&cur]() -> i64 {\n"
            "        if (cur == null) { return 0; }\n"
            "        let v = cur.val;\n"
            "        cur = cur.next;\n"
            "        return v;\n"
            "    };\n"
            "}\n"
            "fn main() -> i64 {\n"
            "    let f = make_nested_inc(1);\n"
            "    let next_val = make_cursor();\n"
            "    gc_collect();\n"
            "    let r1 = f();        // 8\n"
            "    let c1 = next_val(); // 10 (n1 now unreachable!)\n"
            "    gc_collect();\n"
            "    let r2 = f();        // 15\n"
            "    let c2 = next_val(); // 20\n"
            "    gc_collect();\n"
            "    let c3 = next_val(); // 30\n"
            "    let c4 = next_val(); // 0\n"
            "    return r1 + r2 + c1 + c2 + c3 + c4; // 8 + 15 + 10 + 20 + 30 + 0 = 83\n"
            "}\n";
        auto r = run_jit(src);
        check(r.compiled && !r.trapped && r.value == 83 && r.live_after == 0,
              "E6: transitive nested escaping by-ref + by-ref *Node cell tracing (83, 0 live)");
        auto ri = run_interp(src);
        check(ri.compiled && !ri.trapped && ri.value == 83 && ri.live_after == 0,
              "E7: ThinInterp parity for transitive by-ref + by-ref *Node cell tracing");
    }
    test_tw_barrier_owner();
    test_thinir_barrier_owner();
    test_no_gc_natives();

    std::printf("\ngc_codegen_integration_test: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail;
}
