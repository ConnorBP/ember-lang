// x86tw_repair_test - regressions for the x86 tree-walker repair pass
// (src/codegen.cpp) that a tests/lang script cannot express (they need a
// host-chosen globals layout, string key, pass manager or a compile-failure
// oracle). Portable: every case runs on x86-64 (tree-walker, the default x86
// backend) and on ARM64 (IR backend), so both sides of each contract hold.
//
//   [1] K6 / R3: a host that sizes the globals block as count*8 and wires only
//       globals_index/globals_types (no globals_offsets - the
//       hotreload_demo / tick_demo shape) must get a COMPILE ERROR for an
//       aggregate or slice global. The x86 tree-walker used to fall back to
//       `index*8`: a[1] aliased the next global and a[1023] wrote past the
//       16-byte block. A scalar-only program still compiles and runs.
//   [2] R1 / R6 (F78): a function whose frame would exceed the 128 KiB cap
//       fails to compile (it used to be emitted with a multi-MB `sub rsp`
//       and no stack probe), > 32 KiB of string-literal frame copies in one
//       function fails to compile, and (x86) the frame plus the deepest stack
//       of live call argument areas is held to the same cap.
//   [3] R1: many struct-argument / copy / return sites of a 6 KB struct still
//       compile and run under the 128 KiB cap (value temps are reused, not
//       one per site).
//   [4] R12 (Fu@801): a plaintext literal (Program::string_xor_key = 0, the
//       game_host / VST default) written through its slice in a callee that
//       runs three times: every call sees a fresh copy (979797). The x86
//       tree-walker used to hand out a pointer into the function's rodata,
//       which finalize() seals inside the RX code page (a host SIGBUS).
//   [5] R10 (F143): the LEGACY compile_func path with a pass manager verifies
//       the IR after the ordinary pass run and rejects a pass that corrupts
//       it (no executable), like the checked path.
//   [6] R8 (F87, x86 only): with enable_peephole, SmartImm rewrites only the
//       tree-walker's recorded literal `mov r64, imm64` starts. A local at
//       [rbp-0x47B8] makes `mov [rbp-0x47B8], rax` contain the bytes 48 B8,
//       which the legacy byte scan took for a `mov rax, imm64` and rewrote,
//       corrupting that store and the real `mov rax, 0` after it.
//
// Round 2 (fix2, x86tw):
//   [7] RC1 (K1-LAMBDA-ENV-UAR): a fn whose capturing lambda escapes its
//       frame (sema marks lambda_env_escapes) is a COMPILE ERROR without GC
//       lambda environments; the tree-walker used to emit it and the global
//       lambda later read its captures from a dead frame (x86 returned 4, not
//       42). A lambda kept in its frame still compiles and runs.
//   [8] RC21(d)/(e) (defence in depth below sema): a store through a non-
//       addressable fixed-array base (`(c ? a : b)[1] = 77`, also compound)
//       and `==` on by-value fixed arrays are compile errors. The AST is
//       built by moving sema-typed nodes (sema rejects these shapes in
//       source). Before: the store went to a throwaway temp (20) and `a == b`
//       compared two words (3).
//   [9] RC21(a): the budget charges aggregate copies like thin_lower (1 unit
//       per 8 bytes): 100 iterations of a 4 KB struct copy, and a slice
//       for-each over 4 KB elements, each cost > 51200 units (they used to
//       cost ~1000).
//  [10] RC32: a guard on a LITERAL match arm and on the `_` arm is honoured
//       (`3 if c => 1, _ => 2` with c false -> 2; it returned 1; a false
//       `_` guard runs no arm), in the literal and struct-pattern paths.
//  [11] TC65 (x86 only): a throw with a corrupted catch_depth (-1 or 300)
//       traps cleanly (UnhandledThrow / IllegalInstruction) instead of
//       restoring rsp/rip from catch_bufs[0xFFFFFFFE] / past the array; an
//       over-popped depth is also refused by a try's normal completion.
//
// Round 3 (fix3, emit-only through compile_tree_walker_emit_only, so they
// run on EVERY host, ARM64 included; the bytes are never executed):
//  [12] FX4 (K6): the tree-walker itself refuses an aggregate / struct global
//       when the host wired globals_index + globals_types but no
//       globals_offsets ([1] reaches the tree-walker only on x86 hosts).
//  [13] RV5 (RC41): a bool-returning host operator overload is zero-extended
//       from al at the BinExpr overload call site (movzx eax, al), like a
//       plain bool native; an i64 overload result gets no extra instruction.
//       [13d-g] RV-x86-1 (round 3b): a narrow-int overload result (i32 /
//       u32 / u8 / i16) is sign- / zero-extended per its declared type
//       (movsxd / mov eax,eax / shl+shr / shl+sar), like a CallExpr result.

#include "../src/engine.hpp"
#include "../src/dispatch_table.hpp"
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../src/codegen.hpp"
#include "../src/trap_locs.hpp"
#include "../src/source_map.hpp"
#include "../src/binding_builder.hpp"
#include "../src/globals.hpp"
#include "../src/context.hpp"
#include "../src/ember_pass.hpp"
#include "../src/thin_ir.hpp"
#include "../src/thin_lower.hpp"
#include "../src/lifecycle.hpp"
#ifdef EMBER_HAVE_CONSOLE_NATIVES
#include "../console/core/console_internal.hpp"
#include "../console/core/console_shader.hpp"
#include "../console/core/console_land.hpp"
#include "../src/list_store.hpp"
#endif

#if defined(__x86_64__) && defined(__linux__)
#include <csignal>
#include <cstring>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#include <climits>
#include <cstring>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

using namespace ember;

// Trap stub for the safety cases ([9], [11]): Win64 on Windows, native SysV
// AMD64 on Linux x86-64, AAPCS64 on ARM64.
#if (defined(__x86_64__) || defined(_M_X64)) && !defined(_WIN32) && !defined(__linux__)
#define REPAIR_TRAP_ABI __attribute__((ms_abi))
#else
#define REPAIR_TRAP_ABI
#endif
extern "C" REPAIR_TRAP_ABI void x86tw_repair_trap(context_t* ctx, int reason, const char* detail) {
    if (ctx) {
        ctx->last_trap = static_cast<TrapReason>(reason);
        if (detail) ctx->last_error = detail;
        if (ctx->has_checkpoint) EMBER_LONGJMP(ctx->checkpoint, 1);
    }
    std::abort();
}

static int g_fail = 0;
static void check(bool ok, const char* what, const std::string& detail = "") {
    std::printf("[%s] %s%s%s\n", ok ? "PASS" : "FAIL", what,
                detail.empty() ? "" : " :: ", detail.c_str());
    if (!ok) ++g_fail;
}

namespace {
// IR-corrupting pass for [5]: claims frame slots past the reserved frame
// (next_local_off > frame_size). The emitters do not look at next_local_off,
// so without a verify the function compiles; verify_thin_function_for_codegen
// rejects it ("frame.next_local_off exceeds frame_size").
struct CorruptFrame : EmberPassInfoMixin<CorruptFrame> {
    static constexpr const char* pass_name = "x86tw-repair-corrupt-frame";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager&) {
        f.frame.next_local_off = f.frame.frame_size + 4096;
        return EmberPreserved::none();
    }
};

struct Built {
    bool compiled = false;
    std::string reason;
    bool ran = false;
    int64_t result = 0;
    bool trapped = false;          // safety mode: the trap stub fired
    TrapReason trap = TrapReason::None;
    int64_t budget_used = 0;       // safety mode: budget consumed by main
};

enum class Layout { Typed, LegacyIndexOnly };

struct Options {
    Layout layout = Layout::Typed;
    uint8_t string_key = 0;
    EmberPassManager* pm = nullptr;   // legacy compile_func + IR backend
    bool run = true;
    bool peephole = false;
    // Round 2: use_context_reg + safe_defaults + trap stub + checkpoint.
    bool safety = false;
    int32_t preset_catch_depth = 0;   // safety mode: context_t::catch_depth at entry
    // Applied to the sema-checked program before codegen (AST surgery for
    // shapes sema rejects in source, [8]).
    std::function<void(Program&)> mutate;
};

// Run `entry` under a checkpoint (kept out of build_and_run so no local of
// that frame is live across the setjmp).
static int64_t run_checked(void* entry, context_t* ectx, bool* trapped) {
    *trapped = false;
    ectx->has_checkpoint = true;
    if (EMBER_SETJMP(ectx->checkpoint)) {
        *trapped = true;
        ectx->has_checkpoint = false;
        return 0;
    }
    const int64_t r = ember_call_void(entry, ectx);
    ectx->has_checkpoint = false;
    return r;
}

Built build_and_run(const std::string& src, const Options& o) {
    Built out;
    auto lr = tokenize(src, "<x86tw_repair>");
    if (!lr.ok) { out.reason = "lex: " + lr.error; return out; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { out.reason = "parse: " + pr.error; return out; }
    Program prog = std::move(pr.program);
    std::unordered_map<std::string, int> slots;
    int si = 0;
    for (auto& fn : prog.funcs) { slots[fn.name] = si; fn.slot = si++; }
    NativeTable nt;
    auto layouts = build_struct_layouts(prog);
    prog.string_xor_key = o.string_key;
    auto sr = sema(prog, nt.natives, slots, 0, &nt.overloads, &layouts);
    if (!sr.ok) { out.reason = "sema: " + (sr.errors.empty() ? std::string() : sr.errors[0].msg); return out; }
    if (o.mutate) o.mutate(prog);

    // Globals block.
    static GlobalsBlock gb;
    gb = GlobalsBlock{};
    static std::vector<uint8_t> block;
    std::vector<uint32_t> offs;
    if (o.layout == Layout::LegacyIndexOnly) {
        block.assign(prog.globals.size() * 8, 0);      // count*8, no typed offsets
        uint32_t gi = 0;
        for (auto& g : prog.globals) { gb.index[g.name] = gi++; gb.types[g.name] = g.ty.get(); }
    } else {
        block.assign(4096, 0);                          // no globals used in typed cases
    }
    gb.base = int64_t(reinterpret_cast<uintptr_t>(block.data()));
    g_globals_for_codegen = &gb;
    if (o.layout == Layout::LegacyIndexOnly)
        eval_global_initializers(prog, GlobalInitCtx{block, gb.index, gb.types});

    DispatchTable table(prog.funcs.size());
    CodeGenCtx ctx;
    ctx.globals_base = gb.base;
    ctx.dispatch_base = int64_t(table.base());
    if (o.layout == Layout::LegacyIndexOnly) { ctx.globals_index = &gb.index; ctx.globals_types = &gb.types; }
    ctx.natives = &nt.natives;
    ctx.script_slots = &slots;
    ctx.structs = &layouts;
    ctx.use_context_reg = false;
    if (o.safety) {
        ctx.use_context_reg = true;
        ctx.safe_defaults();
        ctx.trap_stub = reinterpret_cast<void*>(&x86tw_repair_trap);
    }
    if (o.pm) { ctx.pass_manager = o.pm; ctx.enable_ir_backend = true; }
    ctx.enable_peephole = o.peephole;

    std::vector<CompiledFn> fns;
    bool all = true;
    for (auto& fn : prog.funcs) {
        CompiledFn cf;
        if (o.pm) {
            cf = compile_func(fn, ctx);                 // the LEGACY entry point
            if (cf.bytes.empty()) { out.reason = "legacy compile_func returned no code"; all = false; break; }
        } else {
            CompileResult cr = compile_func_checked(fn, ctx);
            if (!cr.ok()) { out.reason = cr.reason; all = false; break; }
            cf = std::move(cr.compiled);
        }
        if (!finalize(cf) || !cf.entry) { out.reason = "finalize failed"; all = false; break; }
        table.set(fn.slot, cf.entry);
        fns.push_back(std::move(cf));
    }
    out.compiled = all;
    if (all && o.run && o.safety) {
        std::unique_ptr<context_t> ectx(new context_t());
        ectx->max_call_depth = 64;
        const int64_t budget0 = int64_t(1) << 40;
        ectx->budget_remaining = budget0;
        ectx->catch_depth = o.preset_catch_depth;
        out.result = run_checked(table.get(slots.at("main")), ectx.get(), &out.trapped);
        out.trap = ectx->last_trap;
        out.budget_used = budget0 - ectx->budget_remaining;
        out.ran = !out.trapped;
    } else if (all && o.run) {
        context_t ectx;
        ectx.max_call_depth = 64;
        ectx.budget_remaining = INT64_MAX;
        ectx.has_checkpoint = false;
        out.result = ember_call_void(table.get(slots.at("main")), &ectx);
        out.ran = true;
    }
    for (auto& f : fns) if (f.exec) free_executable(f.exec);
    g_globals_for_codegen = nullptr;
    return out;
}

std::string repeat(const std::string& s, int n) {
    std::string r;
    for (int i = 0; i < n; ++i) r += s;
    return r;
}

// Emit-only tree-walker compile on ANY host (compile_tree_walker_emit_only,
// round 3): on ARM64 compile_func_checked never reaches the x86 tree-walker,
// so [1] alone left its fail-closed checks untested there. The bytes are
// inspected, never executed. `legacy_globals` wires globals_index +
// globals_types and NO globals_offsets (the hotreload_demo / tick_demo
// shape), with no g_globals_for_codegen fallback either.
struct TwEmit {
    bool all_ok = false;
    std::string err;
    std::unordered_map<std::string, std::vector<uint8_t>> bytes;
};
TwEmit tw_emit_only(const std::string& src, const NativeTable& nt, bool legacy_globals,
                    bool use_context_reg = false) {
    TwEmit out;
    auto lr = tokenize(src, "<x86tw_emit_only>");
    if (!lr.ok) { out.err = "lex: " + lr.error; return out; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { out.err = "parse: " + pr.error; return out; }
    Program prog = std::move(pr.program);
    std::unordered_map<std::string, int> slots;
    int si = 0;
    for (auto& fn : prog.funcs) { slots[fn.name] = si; fn.slot = si++; }
    auto layouts = build_struct_layouts(prog);
    auto sr = sema(prog, nt.natives, slots, 0, &nt.overloads, &layouts);
    if (!sr.ok) { out.err = "sema: " + (sr.errors.empty() ? std::string() : sr.errors[0].msg); return out; }
    GlobalsBlock gb;
    uint32_t gi = 0;
    for (auto& g : prog.globals) { gb.index[g.name] = gi++; gb.types[g.name] = g.ty.get(); }
    g_globals_for_codegen = nullptr;
    CodeGenCtx ctx;
    ctx.globals_base = 0x10000000;    // emit-only: baked, never dereferenced
    ctx.dispatch_base = 0x20000000;
    if (legacy_globals) { ctx.globals_index = &gb.index; ctx.globals_types = &gb.types; }
    ctx.natives = &nt.natives;
    ctx.script_slots = &slots;
    ctx.structs = &layouts;
    ctx.use_context_reg = use_context_reg;
    out.all_ok = true;
    for (auto& fn : prog.funcs) {
        CompiledFn cf;
        std::string err;
        if (!compile_tree_walker_emit_only(fn, ctx, &cf, &err)) {
            if (out.all_ok) out.err = fn.name + ": " + err;
            out.all_ok = false;
            continue;
        }
        out.bytes[fn.name] = std::move(cf.bytes);
    }
    return out;
}
#if defined(__x86_64__) && defined(__linux__)
// Execute the tree-walker's code for a LEAF `main` (no globals, natives,
// string frame copies or calls: the bytes need no fixups) on a Linux x86-64
// host through the Win64 calling convention the tree-walker emits. Returns
// false when the source does not compile or has fixups.
bool tw_exec_leaf(const std::string& src, int64_t& out, std::string& err) {
    auto lr = tokenize(src, "<tw_exec>");
    if (!lr.ok) { err = "lex: " + lr.error; return false; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { err = "parse: " + pr.error; return false; }
    Program prog = std::move(pr.program);
    std::unordered_map<std::string, int> slots;
    int si = 0;
    for (auto& fn : prog.funcs) { slots[fn.name] = si; fn.slot = si++; }
    auto layouts = build_struct_layouts(prog);
    NativeTable nt;
    auto sr = sema(prog, nt.natives, slots, 0, &nt.overloads, &layouts);
    if (!sr.ok) { err = "sema: " + (sr.errors.empty() ? std::string() : sr.errors[0].msg); return false; }
    g_globals_for_codegen = nullptr;
    CodeGenCtx ctx;
    ctx.globals_base = 0x10000000;
    ctx.dispatch_base = 0x20000000;
    ctx.natives = &nt.natives;
    ctx.script_slots = &slots;
    ctx.structs = &layouts;
    ctx.use_context_reg = false;
    for (auto& fn : prog.funcs) {
        if (fn.name != "main") continue;
        CompiledFn cf;
        if (!compile_tree_walker_emit_only(fn, ctx, &cf, &err)) return false;
        if (!cf.abs_fixups.empty() || !cf.native_fixups.empty()) { err = "main has fixups"; return false; }
        size_t total = cf.bytes.size() + cf.rodata.size();
        size_t sz = (total + 4095) & ~size_t(4095);
        void* p = mmap(nullptr, sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) { err = "mmap"; return false; }
        std::memcpy(p, cf.bytes.data(), cf.bytes.size());
        if (!cf.rodata.empty()) std::memcpy(static_cast<char*>(p) + cf.bytes.size(), cf.rodata.data(), cf.rodata.size());
        mprotect(p, sz, PROT_READ | PROT_EXEC);
        typedef int64_t (__attribute__((ms_abi)) *fn_t)(void*, void*, void*, void*);
        out = reinterpret_cast<fn_t>(p)(nullptr, nullptr, nullptr, nullptr);
        munmap(p, sz);
        return true;
    }
    err = "no main";
    return false;
}
// Run the same thing in a forked child: true when it died of SIGILL (ud2, the
// tree-walker's trap).
bool tw_traps_leaf(const std::string& src) {
    fflush(stdout);
    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        int64_t v = 0; std::string e;
        _exit(tw_exec_leaf(src, v, e) ? 0 : 3);
    }
    int st = 0;
    waitpid(pid, &st, 0);
    return WIFSIGNALED(st) && WTERMSIG(st) == SIGILL;
}

// GA-DIAG-04: the tree-walker under --debug (CodeGenCtx::debug_trap_locs) records a
// pc -> line table and emits the capture call, so a bounds trap fills
// context_t::last_trap_loc. A compile without the flag has no table.
context_t g_tw_dbg_ctx;
extern "C" __attribute__((ms_abi)) void tw_dbg_trap(context_t* c, int reason, const char* detail) {
    c->last_trap = TrapReason(reason);
    c->last_error = detail ? detail : "";
    EMBER_LONGJMP(c->checkpoint, 1);
}
__attribute__((noinline)) bool tw_dbg_run(void* entry) {
    g_tw_dbg_ctx.has_checkpoint = true;
    if (EMBER_SETJMP(g_tw_dbg_ctx.checkpoint)) return true;   // trapped
    typedef int64_t (__attribute__((ms_abi)) *fn_t)(void*, void*, void*, void*);
    reinterpret_cast<fn_t>(entry)(nullptr, nullptr, nullptr, nullptr);
    return false;
}
// Returns false with `err` set on a setup failure; `loc` receives last_trap_loc,
// `trap` the reason, `has_table` whether the CompiledFn carried debug_locs.
bool tw_debug_trap_leaf(const std::string& src, bool debug, bool& has_table, bool& trapped,
                        TrapReason& trap, TrapLocation& loc, std::string& err) {
    auto lr = tokenize(src, "tw_case.ember");
    if (!lr.ok) { err = "lex: " + lr.error; return false; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { err = "parse: " + pr.error; return false; }
    Program prog = std::move(pr.program);
    std::unordered_map<std::string, int> slots;
    int si = 0;
    for (auto& fn : prog.funcs) { slots[fn.name] = si; fn.slot = si++; }
    auto layouts = build_struct_layouts(prog);
    NativeTable nt;
    auto sr = sema(prog, nt.natives, slots, 0, &nt.overloads, &layouts);
    if (!sr.ok) { err = "sema"; return false; }
    g_globals_for_codegen = nullptr;
    g_tw_dbg_ctx.last_trap = TrapReason::None;
    g_tw_dbg_ctx.last_trap_loc = TrapLocation();
    CodeGenCtx ctx;
    ctx.globals_base = 0x10000000;
    ctx.dispatch_base = 0x20000000;
    ctx.natives = &nt.natives;
    ctx.script_slots = &slots;
    ctx.structs = &layouts;
    ctx.use_context_reg = false;
    ctx.trap_stub = reinterpret_cast<void*>(&tw_dbg_trap);
    ctx.trap_ctx = &g_tw_dbg_ctx;
    ctx.debug_trap_locs = debug;
    if (debug) {
        auto sm = std::make_shared<SourceMap>();
        sm->files.push_back("tw_case.ember");
        ctx.debug_source_map = sm;
    }
    for (auto& fn : prog.funcs) {
        if (fn.name != "main") continue;
        CompiledFn cf;
        if (!compile_tree_walker_emit_only(fn, ctx, &cf, &err)) return false;
        has_table = cf.debug_locs != nullptr;
        if (!cf.abs_fixups.empty() || !cf.native_fixups.empty()) { err = "main has fixups"; return false; }
        size_t sz = (cf.bytes.size() + 4095) & ~size_t(4095);
        void* p = mmap(nullptr, sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) { err = "mmap"; return false; }
        std::memcpy(p, cf.bytes.data(), cf.bytes.size());
        mprotect(p, sz, PROT_READ | PROT_EXEC);
        if (cf.debug_locs) debug_locs_register(p, cf.bytes.size(), cf.debug_locs);
        trapped = tw_dbg_run(p);
        trap = g_tw_dbg_ctx.last_trap;
        loc = g_tw_dbg_ctx.last_trap_loc;
        if (cf.debug_locs) debug_locs_unregister(p);
        munmap(p, sz);
        return true;
    }
    err = "no main";
    return false;
}
// Win64 tree-walker runner for multi-function scripts with use_context_reg = true
// (needed for `throw` and cross-frame trap backtraces) and optional enable_peephole.
struct TwDbgRun {
    bool ok = false;
    bool has_tables = false;
    bool trapped = false;
    TrapReason trap = TrapReason::None;
    int64_t thrown_value = 0;
    TrapLocation loc;
    std::map<std::string, std::vector<uint8_t>> bytes;
    std::map<std::string, std::vector<DebugLocEntry>> tables;
    std::string err;
};
__attribute__((noinline)) bool tw_dbg_run_ctx(void* entry, context_t* c) {
    c->has_checkpoint = true;
    if (EMBER_SETJMP(c->checkpoint)) { c->has_checkpoint = false; return true; }
    // Win64 callee-saved r14 holds context_t*; align rsp to 16 and reserve 32-byte shadow space.
    void* fn = entry;
    context_t* cp = c;
    __asm__ __volatile__(
        "push %%r14\n\t"
        "push %%r15\n\t"
        "mov %%rsp, %%r15\n\t"
        "and $-16, %%rsp\n\t"
        "sub $32, %%rsp\n\t"
        "mov %%rcx, %%r14\n\t"
        "call *%%rax\n\t"
        "mov %%r15, %%rsp\n\t"
        "pop %%r15\n\t"
        "pop %%r14\n\t"
        : "+a"(fn), "+c"(cp)
        :
        : "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11", "memory", "cc");
    c->has_checkpoint = false;
    return false;
}
TwDbgRun tw_debug_trap_module(const std::string& src, const char* file,
                              bool debug, bool peephole, bool use_ctx_reg) {
    TwDbgRun out;
    auto lr = tokenize(src, file);
    if (!lr.ok) { out.err = "lex: " + lr.error; return out; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { out.err = "parse: " + pr.error; return out; }
    Program prog = std::move(pr.program);
    std::unordered_map<std::string, int> slots;
    int si = 0;
    for (auto& fn : prog.funcs) { slots[fn.name] = si; fn.slot = si++; }
    auto layouts = build_struct_layouts(prog);
    NativeTable nt;
    auto sr = sema(prog, nt.natives, slots, 0, &nt.overloads, &layouts);
    if (!sr.ok) { out.err = "sema: " + (sr.errors.empty() ? std::string() : sr.errors[0].msg); return out; }
    g_globals_for_codegen = nullptr;
    auto ectx = std::make_unique<context_t>();
    ectx->max_call_depth = 64;
    ectx->budget_remaining = int64_t(1) << 40;
    DispatchTable table(prog.funcs.size());
    CodeGenCtx ctx;
    ctx.globals_base = 0x10000000;
    ctx.dispatch_base = int64_t(table.base());
    ctx.natives = &nt.natives;
    ctx.script_slots = &slots;
    ctx.structs = &layouts;
    ctx.use_context_reg = use_ctx_reg;
    ctx.enable_peephole = peephole;
    ctx.trap_stub = reinterpret_cast<void*>(&tw_dbg_trap);
    ctx.trap_ctx = use_ctx_reg ? nullptr : ectx.get();
    ctx.debug_trap_locs = debug;
    if (debug) {
        auto sm = std::make_shared<SourceMap>();
        sm->files.push_back(file);
        ctx.debug_source_map = sm;
    }
    std::vector<CompiledFn> fns;
    fns.reserve(prog.funcs.size());
    auto cleanup = [&]() {
        for (auto& cf : fns) {
            if (cf.debug_locs && cf.entry) debug_locs_unregister(cf.entry);
            if (cf.exec) free_executable(cf.exec);
        }
    };
    out.has_tables = !prog.funcs.empty();
    for (auto& fn : prog.funcs) {
        CompiledFn cf;
        if (!compile_tree_walker_emit_only(fn, ctx, &cf, &out.err)) { cleanup(); return out; }
        out.bytes[fn.name] = cf.bytes;
        if (cf.debug_locs) out.tables[fn.name] = cf.debug_locs->entries;
        else out.has_tables = false;
        if (!finalize(cf) || !cf.entry) { out.err = fn.name + ": finalize failed"; cleanup(); return out; }
        if (cf.debug_locs) debug_locs_register(cf.entry, cf.bytes.size(), cf.debug_locs);
        table.set(fn.slot, cf.entry);
        fns.push_back(std::move(cf));
    }
    auto it = slots.find("main");
    if (it == slots.end()) { out.err = "no main"; cleanup(); return out; }
    out.trapped = use_ctx_reg ? tw_dbg_run_ctx(table.get(it->second), ectx.get())
                              : [&]() { g_tw_dbg_ctx.last_trap = TrapReason::None;
                                        g_tw_dbg_ctx.last_trap_loc = TrapLocation();
                                        return tw_dbg_run(table.get(it->second)); }();
    context_t& res = use_ctx_reg ? *ectx : g_tw_dbg_ctx;
    out.trap = res.last_trap;
    out.thrown_value = res.thrown_value;
    out.loc = res.last_trap_loc;
    cleanup();
    out.ok = true;
    return out;
}
#endif
// The `n` bytes right after the first `add rsp, imm32` (48 81 C4 imm32) that
// follows the baked imm64 `target` (a native's call site), or {} if absent.
std::vector<uint8_t> bytes_after_call_cleanup_n(const std::vector<uint8_t>& b, const void* target,
                                                size_t n) {
    const uint64_t v = uint64_t(reinterpret_cast<uintptr_t>(target));
    for (size_t i = 0; i + 8 <= b.size(); ++i) {
        uint64_t w = 0;
        for (int k = 0; k < 8; ++k) w |= uint64_t(b[i + size_t(k)]) << (8 * k);
        if (w != v) continue;
        for (size_t j = i + 8; j + 7 + n <= b.size(); ++j)
            if (b[j] == 0x48 && b[j + 1] == 0x81 && b[j + 2] == 0xC4)
                return std::vector<uint8_t>(b.begin() + std::ptrdiff_t(j + 7),
                                            b.begin() + std::ptrdiff_t(j + 7 + n));
        return {};
    }
    return {};
}
std::vector<uint8_t> bytes_after_call_cleanup(const std::vector<uint8_t>& b, const void* target) {
    return bytes_after_call_cleanup_n(b, target, 3);
}
// Distinct never-called native targets for [13] (only their addresses are
// baked into the emitted bytes).
int64_t tw_fake_mk_tok(int64_t v) { return v + 11; }
int64_t tw_fake_tok_eq(int64_t a, int64_t b) { return a * 3 == b ? 1 : 0; }
int64_t tw_fake_tok_sub(int64_t a, int64_t b) { return a - b * 5; }
// [13d-g] narrow-int overloads (distinct bodies, so no two share an address).
int64_t tw_fake_ntok_sub_i32(int64_t a, int64_t b) { return a - b * 7; }
int64_t tw_fake_ntok_add_u32(int64_t a, int64_t b) { return a + b * 9; }
int64_t tw_fake_ntok_mul_u8(int64_t a, int64_t b) { return a * b + 13; }
int64_t tw_fake_ntok_div_i16(int64_t a, int64_t b) { return a - b + 17; }
}  // namespace


// ── GA-PERF-07 helpers: the static charge of a lowered function ────────────
// What the ThinIR lowering charges at a function's entry (the BudgetCheck of
// the entry block), how many bytes its CopyBytes instructions move in total,
// and whether every individual BudgetCheck region (from immediately after one
// BudgetCheck along CFG edges until any next BudgetCheck) charges at least
// its reachable CopyBytes / 8.
struct FnCharge {
    std::string name;
    int64_t entry_units = 0;
    int64_t copy_bytes = 0;
    int budget_regions = 0;
    int64_t worst_region_units = 0;
    int64_t worst_region_copy_bytes = 0;
    bool region_undercharged = false;
};
static void check_budget_regions(const ThinFunction& tf, FnCharge& c) {
    const size_t nb = tf.blocks.size();
    std::unordered_map<uint32_t, size_t> id_to_idx;
    id_to_idx.reserve(nb);
    for (size_t i = 0; i < nb; ++i) id_to_idx[tf.blocks[i].id] = i;

    std::vector<std::vector<size_t>> succ(nb), pred(nb);
    std::vector<int64_t> block_copy_before_bc(nb, 0);
    std::vector<uint8_t> block_has_bc(nb, 0);
    for (size_t i = 0; i < nb; ++i) {
        for (const auto& in : tf.blocks[i].instrs) {
            if (in.op == ThinOp::BudgetCheck) { block_has_bc[i] = 1; continue; }
            if (in.op == ThinOp::CopyBytes && !block_has_bc[i])
                block_copy_before_bc[i] += in.meta.len;
        }
        auto add_edge = [&](uint32_t tid) {
            auto it = id_to_idx.find(tid);
            if (it == id_to_idx.end()) return;
            succ[i].push_back(it->second);
            pred[it->second].push_back(i);
        };
        const auto& term = tf.blocks[i].term;
        if (term.kind == TermKind::Jmp) add_edge(term.target);
        else if (term.kind == TermKind::Branch) { add_edge(term.target); add_edge(term.false_target); }
    }

    for (size_t bi = 0; bi < nb; ++bi) {
        const auto& start_bb = tf.blocks[bi];
        for (size_t ii = 0; ii < start_bb.instrs.size(); ++ii) {
            if (start_bb.instrs[ii].op != ThinOp::BudgetCheck) continue;
            const int64_t units = start_bb.instrs[ii].imm.i;
            const bool is_entry = (bi == 0 && ii == 0);
            int64_t after_bc_bytes = 0;
            bool stopped = false;
            for (size_t j = ii + 1; j < start_bb.instrs.size(); ++j) {
                const auto& in = start_bb.instrs[j];
                if (in.op == ThinOp::BudgetCheck) { stopped = true; break; }
                if (in.op == ThinOp::CopyBytes) after_bc_bytes += in.meta.len;
            }
            // Forward reachability from immediately after (bi, ii), stopping at any BudgetCheck.
            std::vector<uint8_t> fwd(nb, 0);
            if (!stopped) {
                std::vector<size_t> work;
                for (size_t s : succ[bi]) if (!fwd[s]) { fwd[s] = 1; work.push_back(s); }
                while (!work.empty()) {
                    size_t k = work.back(); work.pop_back();
                    if (block_has_bc[k]) continue;
                    for (size_t s : succ[k]) if (!fwd[s]) { fwd[s] = 1; work.push_back(s); }
                }
            }
            // For a loop-latch BudgetCheck, only count blocks that can loop back
            // to this BudgetCheck without crossing another BudgetCheck (the exit
            // path after the loop is already covered by the entry / outer check).
            std::vector<uint8_t> bwd(nb, 0);
            if (!is_entry) {
                std::vector<size_t> work;
                for (size_t p : pred[bi]) if (!bwd[p]) { bwd[p] = 1; work.push_back(p); }
                while (!work.empty()) {
                    size_t k = work.back(); work.pop_back();
                    if (block_has_bc[k]) continue;
                    for (size_t p : pred[k]) if (!bwd[p]) { bwd[p] = 1; work.push_back(p); }
                }
            }
            int64_t region_bytes = after_bc_bytes;
            if (!is_entry && fwd[bi]) region_bytes += block_copy_before_bc[bi];
            for (size_t k = 0; k < nb; ++k) {
                if (k == bi || !fwd[k]) continue;
                if (!is_entry && !bwd[k]) continue;
                region_bytes += block_copy_before_bc[k];
            }
            ++c.budget_regions;
            if (units * 8 < region_bytes) {
                if (!c.region_undercharged ||
                    (region_bytes - units * 8) > (c.worst_region_copy_bytes - c.worst_region_units * 8)) {
                    c.worst_region_units = units;
                    c.worst_region_copy_bytes = region_bytes;
                }
                c.region_undercharged = true;
            }
        }
    }
}
static bool lowered_charges(const std::string& src, std::vector<FnCharge>& out,
                            bool is_console_cart = false) {
    auto lr = tokenize(src, "<x86tw_repair>");
    if (!lr.ok) return false;
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) return false;
    Program prog = std::move(pr.program);
    NativeTable nt;
#ifdef EMBER_HAVE_CONSOLE_NATIVES
    if (is_console_cart) {
        console::ShadePrep sprep;
        std::vector<console::ShaderDiag> sd;
        console::shader_prepare(prog, sprep, sd, src);
        if (!sd.empty()) return false;
        console::LandPrep lprep;
        std::string lwhy; uint32_t ll = 0, lc = 0;
        if (!console::land_prepare(prog, lprep, &lwhy, &ll, &lc)) return false;
        console::build_native_table(nt.natives);
        register_list_natives(nt.natives);
        if (sprep.active) console::register_shader_natives(nt.natives);
        if (lprep.active || lprep.far_active || lprep.wake_active) console::register_land_natives(nt.natives);
        for (auto& [name, sig] : nt.natives) sig.weak = console::native_is_overridable(name);
        for (const FuncDecl& fn : prog.funcs)
            if (fn.ns.empty() && console::native_is_overridable(fn.name)) nt.natives.erase(fn.name);
        prog.string_xor_key = 0;
    }
#else
    (void)is_console_cart;
#endif
    std::unordered_map<std::string, int> slots;
    int si = 0;
    for (auto& fn : prog.funcs) { slots[fn.name] = si; fn.slot = si++; }
    auto layouts = build_struct_layouts(prog);
    auto sr = sema(prog, nt.natives, slots, 0, &nt.overloads, &layouts);
    if (!sr.ok) return false;
    // Typed globals as a host wires them, so a script with an array or struct
    // global lowers (the case the place-base charge is about).
    HostGlobalsLayout tgl;
    GlobalsBlock gb;
    std::string lerr;
    if (!compute_host_globals_layout(prog, layouts, tgl, &lerr) ||
        !register_host_globals(prog, tgl, gb, &lerr)) return false;
    gb.base = 0x10000000;                       // baked, never dereferenced
    CodeGenCtx ctx;
    ctx.globals_base = gb.base;
    ctx.globals_index = &gb.index;
    ctx.globals_types = &gb.types;
    ctx.globals_offsets = &gb.offsets;
    ctx.natives = &nt.natives;
    ctx.script_slots = &slots;
    ctx.structs = &layouts;
    ctx.safe_defaults();
    for (auto& fn : prog.funcs) {
        ThinFunction tf;
        try { tf = lower_function(fn, ctx); } catch (...) { return false; }
        FnCharge c; c.name = fn.name;
        if (!tf.blocks.empty())
            for (auto& in : tf.blocks[0].instrs)
                if (in.op == ThinOp::BudgetCheck) c.entry_units += in.imm.i;
        for (auto& b : tf.blocks)
            for (auto& in : b.instrs)
                if (in.op == ThinOp::CopyBytes) c.copy_bytes += in.meta.len;
        check_budget_regions(tf, c);
        out.push_back(c);
    }
    return true;
}
// The entry charge of every function as the TREE-WALKER emits it (emit-only,
// any host): the imm32 of the first `sub r10, imm32` (49 81 EA) of the
// function's code, which is the budget check of emit_budget_check.
static bool tw_entry_units(const std::string& src, const NativeTable& nt,
                           std::map<std::string, int64_t>& out, std::string& err) {
    auto lr = tokenize(src, "<x86tw_units>");
    if (!lr.ok) { err = "lex"; return false; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { err = "parse"; return false; }
    Program prog = std::move(pr.program);
    std::unordered_map<std::string, int> slots;
    int si = 0;
    for (auto& fn : prog.funcs) { slots[fn.name] = si; fn.slot = si++; }
    auto layouts = build_struct_layouts(prog);
    auto sr = sema(prog, nt.natives, slots, 0, &nt.overloads, &layouts);
    if (!sr.ok) { err = "sema: " + (sr.errors.empty() ? std::string() : sr.errors[0].msg); return false; }
    GlobalsBlock gb;
    g_globals_for_codegen = nullptr;
    CodeGenCtx ctx;
    ctx.globals_base = 0x10000000;
    ctx.dispatch_base = 0x20000000;
    ctx.natives = &nt.natives;
    ctx.script_slots = &slots;
    ctx.structs = &layouts;
    ctx.use_context_reg = true;
    ctx.emit_budget_checks = true;
    for (auto& fn : prog.funcs) {
        CompiledFn cf; std::string e;
        if (!compile_tree_walker_emit_only(fn, ctx, &cf, &e)) { err = fn.name + ": " + e; return false; }
        const auto& by = cf.bytes;
        bool found = false;
        for (size_t i = 0; i + 6 < by.size(); ++i)
            if (by[i] == 0x49 && by[i + 1] == 0x81 && by[i + 2] == 0xEA) {
                int32_t v; std::memcpy(&v, &by[i + 3], 4);
                out[fn.name] = v; found = true; break;
            }
        if (!found) { err = fn.name + ": no budget check in the code"; return false; }
    }
    return true;
}
static std::string slurp_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::ostringstream ss; ss << f.rdbuf();
    return ss.str();
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);   // keep the log if a JIT case crashes
    std::printf("=== x86tw_repair_test ===\n");

    // ── [1] K6: legacy count*8 layout ─────────────────────────────────────
    {
        Options o; o.layout = Layout::LegacyIndexOnly;
        Built a = build_and_run(
            "global a : i64[4] = [0, 0, 0, 0];\nglobal b : i64 = 5;\n"
            "fn main() -> i64 { a[1] = 42; return b; }\n", o);
        check(!a.compiled, "[1a] fixed-array global with no typed offsets is a compile error",
              a.compiled ? "compiled (result " + std::to_string(a.result) + ")" : a.reason);
        Built s = build_and_run(
            "struct P { x: i64; y: i64; }\nglobal p : P = P { x: 0, y: 0 };\nglobal q : i64 = 5;\n"
            "fn main() -> i64 { p.y = 42; return q; }\n", o);
        check(!s.compiled, "[1b] struct global with no typed offsets is a compile error",
              s.compiled ? "compiled (result " + std::to_string(s.result) + ")" : s.reason);
        Built sl = build_and_run(
            "global n : i64 = 5;\nglobal s : i64[] = [1, 2, 3];\nglobal m : i64 = 9;\n"
            "fn main() -> i64 { return s[0]; }\n", o);
        check(!sl.compiled, "[1c] slice global with no typed offsets is a compile error",
              sl.compiled ? "compiled (result " + std::to_string(sl.result) + ")" : sl.reason);
        Built oob = build_and_run(
            "global b : i64 = 5;\nglobal a : i64[1024] = a;\n"
            "fn main() -> i64 { let mut i: i64 = 0; while (i < 1024) { a[i] = 7; i = i + 1; } return b; }\n", o);
        check(!oob.compiled, "[1d] last-position array global (writes past a count*8 block) is a compile error",
              oob.compiled ? "compiled" : oob.reason);
        Built ok = build_and_run(
            "global b : i64 = 5;\nglobal c : i64 = 2;\nfn main() -> i64 { return b + c; }\n", o);
        check(ok.compiled && ok.ran && ok.result == 7, "[1e] scalar-only legacy layout still compiles and runs (7)",
              ok.compiled ? std::to_string(ok.result) : ok.reason);
    }

    // ── [2] frame caps ────────────────────────────────────────────────────
    {
        // 16 slice array-literal arguments of 1200 i64 each: every literal's
        // backing lives in this frame for the whole function (the slice may
        // flow back out of the callee), ~150 KB in all - over the 128 KiB
        // cap -> compile error. Before the cap the x86 tree-walker emitted it
        // with the same `sub rsp`, however large (no stack probe).
        std::string elems;
        for (int i = 0; i < 1200; ++i) elems += (i ? ", " : "") + std::to_string(i + 1);
        std::string src =
            "fn first(s: i64[]) -> i64 { return s[0]; }\n"
            "fn main() -> i64 {\n"
            "  let mut t: i64 = 0;\n";
        src += repeat("  t = t + first([" + elems + "]);\n", 16);
        src += "  return t;\n}\n";
        Options o; o.run = false;
        Built b = build_and_run(src, o);
        check(!b.compiled, "[2a] a frame over 128 KiB is a compile error (never a multi-MB sub rsp)",
              b.compiled ? "compiled" : b.reason);

        // Two 20 KB literals in one function: 40 KB of literal copies > 32 KiB.
        std::string lit(20000, 'Q');
        std::string s2 =
            "fn main() -> i64 {\n"
            "  let a: u8[] = \"" + lit + "\";\n"
            "  let b: u8[] = \"" + lit + "\";\n"
            "  return (a[0] as i64) + (b[1] as i64);\n}\n";
        Options o2; o2.run = false; o2.string_key = 0xA5;
        Built b2 = build_and_run(s2, o2);
        check(!b2.compiled, "[2b] > 32 KiB of encrypted-literal frame copies is a compile error",
              b2.compiled ? "compiled" : b2.reason);
        // Plaintext literals are per-frame copies too (R12), so they are
        // charged against the same budget.
        o2.string_key = 0;
        Built b3 = build_and_run(s2, o2);
        check(!b3.compiled, "[2c] > 32 KiB of plaintext-literal frame copies is a compile error",
              b3.compiled ? "compiled" : b3.reason);
#if defined(_WIN32)
        // x86 tree-walker: a call's argument area is live stack too. Five
        // 30 KB struct arguments (150 KB of stash under a 30 KB frame) are
        // refused in the CALLER, not emitted as a 150 KB `sub rsp`.
        const std::string s4 =
            "struct S { a: u8[30000]; k: i64; }\n"
            "fn main() -> i64 { let mut p: S; p.k = 1; return f5(p, p, p, p, p); }\n"
            "fn f5(a: S, b: S, c: S, d: S, e: S) -> i64 { return a.k; }\n";
        Built b4 = build_and_run(s4, o);
        check(!b4.compiled && b4.reason.find("call argument areas") != std::string::npos,
              "[2d] frame + live call argument areas over 128 KiB is a compile error in the caller",
              b4.compiled ? "compiled" : b4.reason);
#endif
    }

    // ── [3] many struct-value sites still fit (temp reuse) ────────────────
    // x86 tree-walker only: thin_lower (ARM64 / x86 IR / WASM) still gives
    // every textual value site its own temp, so this program exceeds its
    // 128 KiB cap there (a clean compile error, reported to the lowering
    // group); the tree-walker reuses the temps.
#if defined(_WIN32)
    {
        std::string src =
            "struct S { a: u8[6000]; k: i64; }\n"
            "fn take(s: S) -> i64 { return s.k; }\n"
            "fn mk(k: i64) -> S { let mut s: S; s.k = k; return s; }\n"
            "fn pick(c: bool, x: S, y: S) -> S { if (c) { return x; } return y; }\n"
            "fn main() -> i64 {\n"
            "  let mut p: S; p.k = 1; let mut q: S; q.k = 2; let mut arr: S[2];\n"
            "  arr[0].k = 3; arr[1].k = 4; let mut t: i64 = 0; let mut i: i64 = 1;\n";
        src += repeat("  t = t + take(p) + take(mk(5)); q = p; arr[i] = q; q = arr[i]; q = pick(true, p, q); t = t + q.k;\n", 30);
        src += "  return t;\n}\n";
        Built b = build_and_run(src, Options{});
        // per line: take(p) = 1, take(mk(5)) = 5, q ends as p (k = 1): 7.
        const int64_t want = 30 * 7;
        check(b.compiled && b.ran && b.result == want,
              "[3] 180 struct-value sites of a 6 KB struct compile and run (pooled temps)",
              b.compiled ? std::to_string(b.result) + " want " + std::to_string(want) : b.reason);
    }
#endif

    // ── [4] plaintext literal is a per-call copy ──────────────────────────
    {
        const char* src =
            "fn lit() -> i64 { let s: u8[] = \"abc\"; let v: i64 = s[0] as i64; s[0] = (v + 1) as u8; return v; }\n"
            "fn main() -> i64 { return lit() * 10000 + lit() * 100 + lit(); }\n";
        Options o; o.string_key = 0;
        Built b = build_and_run(src, o);
        check(b.compiled && b.ran && b.result == 979797,
              "[4] a literal written through its slice is a fresh copy on every call (979797)",
              b.compiled ? std::to_string(b.result) : b.reason);
    }

    // ── [5] legacy compile path verifies after the pass run ───────────────
    {
        const char* src = "fn main() -> i64 { let a: i64 = 40; let b: i64 = 2; return a + b; }\n";
        EmberPassManager good;
        Options og; og.pm = &good;
        Built g = build_and_run(src, og);
        check(g.compiled && g.ran && g.result == 42, "[5a] legacy compile_func + empty pass manager runs (42)",
              g.compiled ? std::to_string(g.result) : g.reason);
        EmberPassManager bad;
        bad.add_pass(CorruptFrame{});
        Options ob; ob.pm = &bad; ob.run = false;
        Built b = build_and_run(src, ob);
        check(!b.compiled, "[5b] legacy compile_func rejects a pass that corrupts the IR",
              b.compiled ? "compiled" : b.reason);
    }

    // ── [6] boundary-aware SmartImm on tree-walker code ──────────────────
#if defined(_WIN32)
    {
        // x lands at [rbp - (16 + 18344)] = [rbp - 0x47B8].
        const char* src =
            "fn main() -> i64 {\n"
            "  let mut pad: u8[18344];\n"
            "  let mut x: i64 = 1;\n"
            "  let mut t: i64 = 3;\n"
            "  x = 7;\n"
            "  t = 0;\n"
            "  return x + t + (pad[0] as i64);\n"
            "}\n";
        Options o; o.peephole = true;
        Built b = build_and_run(src, o);
        check(b.compiled && b.ran && b.result == 7,
              "[6] peephole keeps a store whose disp32 holds 48 B8 and the literal after it (7)",
              b.compiled ? std::to_string(b.result) : b.reason);
    }
#endif

    // ── [7] RC1: escaping lambda env without GC envs ───────────────────────
    {
        const char* esc =
            "global gl: fn(i64) -> i64 = fn(x: i64) -> i64 { return x; };\n"
            "fn plant(c: i64) -> i64 { gl = fn(x: i64) -> i64 { return x + c; }; return 0; }\n"
            "fn smash(a: i64, b: i64, d: i64) -> i64 { let p: i64 = 777; let q: i64 = 888; return a + b + d + p + q; }\n"
            "fn main() -> i64 { plant(40); smash(1, 2, 3); let f = gl; return f(2); }\n";
        Built b = build_and_run(esc, Options{});
        check(!b.compiled && b.reason.find("escapes") != std::string::npos,
              "[7a] a capturing lambda stored in a global is a compile error without GC envs",
              b.compiled ? "compiled (result " + std::to_string(b.result) + ")" : b.reason);
        const char* keep =
            "fn main() -> i64 { let k: i64 = 40; let f = fn(x: i64) -> i64 { return x + k; }; return f(2); }\n";
        Built k = build_and_run(keep, Options{});
        check(k.compiled && k.ran && k.result == 42, "[7b] a lambda kept in its frame still runs (42)",
              k.compiled ? std::to_string(k.result) : k.reason);
    }

    // ── [8] RC21(d)/(e): non-addressable stores, aggregate == ──────────────
    {
        // stmts: [0] a  [1] b  [2] c  [3] let r = (c ? a : b)[1]  [4] a[1] = 77 (or +=)  [5] return
        auto swap_base = [](Program& p) {
            for (auto& fn : p.funcs) {
                if (fn.name != "main") continue;
                auto& st = fn.body.stmts;
                auto* rd = dynamic_cast<LetStmt*>(st[3].get());
                auto* wr = dynamic_cast<ExprStmt*>(st[4].get());
                auto* rix = rd ? dynamic_cast<IndexExpr*>(rd->init.get()) : nullptr;
                auto* as = wr ? dynamic_cast<AssignExpr*>(wr->expr.get()) : nullptr;
                auto* wix = as ? dynamic_cast<IndexExpr*>(as->target.get()) : nullptr;
                if (!rix || !wix) { std::printf("  [8] surgery: unexpected AST shape\n"); return; }
                std::swap(rix->base, wix->base);   // the store now targets (c ? a : b)[1]
            }
        };
        const char* plain =
            "fn main() -> i64 {\n"
            "  let mut a: i64[3] = [10, 20, 30];\n  let mut b: i64[3] = [40, 50, 60];\n"
            "  let c: bool = true;\n  let r: i64 = (c ? a : b)[1];\n"
            "  a[1] = 77;\n  return a[1] + r - r;\n}\n";
        Options o; o.mutate = swap_base;
        Built b = build_and_run(plain, o);
        check(!b.compiled && b.reason.find("not addressable") != std::string::npos,
              "[8a] a store through a ternary fixed-array base is a compile error (never dropped)",
              b.compiled ? "compiled (result " + std::to_string(b.result) + ")" : b.reason);
        const char* comp =
            "fn main() -> i64 {\n"
            "  let mut a: i64[3] = [10, 20, 30];\n  let mut b: i64[3] = [40, 50, 60];\n"
            "  let c: bool = true;\n  let r: i64 = (c ? a : b)[1];\n"
            "  a[1] += 7;\n  return a[1] + r - r;\n}\n";
        Built bc = build_and_run(comp, o);
        check(!bc.compiled && bc.reason.find("not addressable") != std::string::npos,
              "[8b] a compound store through a ternary fixed-array base is a compile error",
              bc.compiled ? "compiled (result " + std::to_string(bc.result) + ")" : bc.reason);
        // == on two fixed arrays: move `a` / `b` (typed i64[2]) into the
        // BinExpr operands, then drop the donor lets.
        const char* eq =
            "fn main() -> i64 {\n"
            "  let a: i64[2] = [1, 2];\n  let b: i64[2] = [1, 3];\n"
            "  let x: i64[2] = a;\n  let y: i64[2] = b;\n"
            "  let e: bool = a[0] == b[0];\n  if (e) { return 3; }\n  return 4;\n}\n";
        Options oe;
        oe.mutate = [](Program& p) {
            for (auto& fn : p.funcs) {
                if (fn.name != "main") continue;
                auto& st = fn.body.stmts;
                auto* lx = dynamic_cast<LetStmt*>(st[2].get());
                auto* ly = dynamic_cast<LetStmt*>(st[3].get());
                auto* le = dynamic_cast<LetStmt*>(st[4].get());
                auto* be = le ? dynamic_cast<BinExpr*>(le->init.get()) : nullptr;
                if (!lx || !ly || !be) { std::printf("  [8c] surgery: unexpected AST shape\n"); return; }
                std::swap(be->lhs, lx->init);
                std::swap(be->rhs, ly->init);
                st.erase(st.begin() + 2, st.begin() + 4);
            }
        };
        Built be = build_and_run(eq, oe);
        check(!be.compiled && be.reason.find("by-value struct or fixed-array") != std::string::npos,
              "[8c] == on by-value fixed arrays is a compile error",
              be.compiled ? "compiled (result " + std::to_string(be.result) + ")" : be.reason);
        // Control: a slice base aliases storage, so the store is real.
        const char* sl =
            "fn s(a: i64[]) -> i64[] { return a; }\n"
            "fn main() -> i64 { let mut a: i64[3] = [10, 20, 30]; s(a[..])[1] = 77; return a[1]; }\n";
        Built bs = build_and_run(sl, Options{});
        check(bs.compiled && bs.ran && bs.result == 77, "[8d] a store through a slice-valued call base lands (77)",
              bs.compiled ? std::to_string(bs.result) : bs.reason);
    }

    // ── [9] RC21(a): aggregate copies are metered ──────────────────────────
    {
        const char* copy =
            "struct S { a: u8[4096]; k: i64; }\n"
            "fn main() -> i64 {\n"
            "  let mut p: S; p.k = 1;\n  let mut q: S;\n  let mut i: i64 = 0;\n"
            "  while (i < 100) { q = p; i = i + 1; }\n  return q.k;\n}\n";
        Options o; o.safety = true;
        Built b = build_and_run(copy, o);
        check(b.compiled && b.ran && b.result == 1 && b.budget_used > 100 * 512,
              "[9a] 100 copies of a 4 KB struct cost > 51200 budget units",
              b.compiled ? "result " + std::to_string(b.result) + " used " + std::to_string(b.budget_used)
                         : b.reason);
        const char* fe =
            "struct S { a: u8[4096]; k: i64; }\n"
            "fn main() -> i64 {\n"
            "  let mut arr: S[4];\n  arr[0].k = 1; arr[1].k = 1; arr[2].k = 1; arr[3].k = 1;\n"
            "  let mut t: i64 = 0;\n  let mut j: i64 = 0;\n"
            "  while (j < 25) { for (x in arr[..]) { t = t + x.k; } j = j + 1; }\n"
            "  return t;\n}\n";
        Built f = build_and_run(fe, o);
        check(f.compiled && f.ran && f.result == 100 && f.budget_used > 100 * 512,
              "[9b] a slice for-each over 4 KB elements charges each element copy",
              f.compiled ? "result " + std::to_string(f.result) + " used " + std::to_string(f.budget_used)
                         : f.reason);
    }


    // ── [9c] GA-PERF-07: an index, a field access or a view of an array is
    // charged for the access, not for the whole array; a ternary used as the
    // base is still charged as a copy. The tree-walker charges the same units
    // as the ThinIR lowering: the entry charge of every function, read out of
    // the tree-walker's code (emit-only, so on every host) and out of the
    // lowering's entry BudgetCheck.
    {
        struct Case { const char* name; const char* src; int64_t lo, hi; };
        const Case cases[] = {
            {"place bases (index, field, view of arrays of 16 KB / 4 KB elements)",
             "struct P { x: i64; y: i64; pad: u8[4000]; }\n"
             "fn main() -> i64 {\n"
             "  let mut a: u8[16000]; a[5] = 1;\n"
             "  let mut ps: P[2]; ps[1].y = 2;\n"
             "  let v = a[..];\n"
             "  return (a[5] as i64) + ps[1].y + v.len;\n}\n", 1, 3100},   // the two locals cost 3000 to declare; each access a few
            {"a ternary as the base of a field access is a copy",
             "struct P { x: i64; pad: u8[8000]; }\n"
             "fn f(c: bool) -> i64 { let mut p: P; let mut q: P; p.x = 1; q.x = 2; return (c ? p : q).x; }\n"
             "fn main() -> i64 { return f(true); }\n", 5000, 1000000},   // 5035 with the copy of the ternary (3 x 1000), 4035 without
        };
        for (const Case& c : cases) {
            NativeTable nt;
            std::map<std::string, int64_t> tw, ir;
            std::string err;
            const bool a = tw_entry_units(c.src, nt, tw, err);
            std::vector<FnCharge> lc;
            const bool b = lowered_charges(c.src, lc);
            for (auto& x : lc) ir[x.name] = x.entry_units;
            int64_t total = 0; for (auto& kv : ir) total += kv.second;
            check(a && b && tw == ir, (std::string("[9c] tree-walker and ThinIR charge the same: ") + c.name).c_str(),
                  a ? "differs or lowering failed" : err);
            check(b && total >= c.lo && total <= c.hi, (std::string("[9c] the charge is in range: ") + c.name).c_str(),
                  "units " + std::to_string(total));
        }
    }

#ifdef EMBER_LANG_FIXTURES
    // ── [9d] GA-PERF-07 guard: the charge must stay at least the copy. For every
    // function of the language suite that compiles here, the units charged at
    // its entry (the lowering's block cost of the whole body) AND in every
    // individual BudgetCheck region (entry and loop latches) are at least the
    // bytes of its reachable CopyBytes instructions divided by 8. This is what
    // stops a loop or ternary that moves much memory for few units: a change
    // that lets a copy go unmetered fails here.
    {
        std::vector<std::string> bad;
        int files = 0, fns = 0, skipped = 0, with_global_aggregate = 0, regions = 0;
        std::vector<std::string> paths;
        for (auto& de : std::filesystem::directory_iterator(EMBER_LANG_FIXTURES)) {
            const std::string fn = de.path().filename().string();
            if (de.path().extension() != ".ember") continue;
            if (fn.rfind("valid_", 0) != 0 && fn.rfind("runtime_", 0) != 0) continue;
            // The scripts that burn the whole compile-time budget on purpose take 0.7 s each (all of [9d] was 8 s
            // here and nine minutes under qemu, past the test's limit); their charges are nothing special.
            if (fn.find("_constexpr_") != std::string::npos) continue;
            paths.push_back(de.path().string());
        }
        std::sort(paths.begin(), paths.end());
        auto record_charges = [&](const std::string& label, const std::vector<FnCharge>& cs) {
            for (auto& c : cs) {
                ++fns;
                regions += c.budget_regions;
                if (c.entry_units * 8 < c.copy_bytes)
                    bad.push_back(label + ":" + c.name + " entry (units " + std::to_string(c.entry_units) +
                                  ", copy bytes " + std::to_string(c.copy_bytes) + ")");
                if (c.region_undercharged)
                    bad.push_back(label + ":" + c.name + " region (units " + std::to_string(c.worst_region_units) +
                                  ", copy bytes " + std::to_string(c.worst_region_copy_bytes) + ")");
            }
        };
        for (auto& path : paths) {
            std::vector<FnCharge> cs;
            const std::string text = slurp_file(path);
            if (!lowered_charges(text, cs)) { ++skipped; continue; }
            ++files;
            if (text.find("global ") != std::string::npos && text.find("[") != std::string::npos) ++with_global_aggregate;
            record_charges(std::filesystem::path(path).filename().string(), cs);
        }
        std::string detail = std::to_string(files) + " scripts checked, " + std::to_string(skipped) +
                             " skipped (front end refuses them or they need natives), " + std::to_string(fns) +
                             " functions, " + std::to_string(regions) + " budget regions";
        std::printf("[9d] %s; %d with a global and an array\n", detail.c_str(), with_global_aggregate);
        for (size_t i = 0; i < bad.size() && i < 8; ++i) detail += "; " + bad[i];
        check(files > 400 && bad.empty(),
              "[9d] every function's entry charge and budget regions cover CopyBytes / 8", detail);

        // Explicit ternary-of-arrays and direct-write aggregate cases (TODO 912).
        const auto ta_path = std::filesystem::path(EMBER_LANG_FIXTURES).parent_path() /
                             "backend_conf" / "imported" / "ternary_arrays.ember";
        std::vector<FnCharge> ta_cs;
        const bool ta_ok = lowered_charges(slurp_file(ta_path.string()), ta_cs);
        bool ta_pick_found = false, ta_pick_ok = false;
        int64_t ta_pick_units = 0, ta_pick_bytes = 0;
        for (const auto& c : ta_cs) {
            if (c.name == "pick") {
                ta_pick_found = true;
                ta_pick_units = c.entry_units;
                ta_pick_bytes = c.copy_bytes;
                ta_pick_ok = c.entry_units * 8 >= c.copy_bytes && !c.region_undercharged && c.copy_bytes == 16384;
            }
        }
        check(ta_ok && ta_pick_found && ta_pick_ok,
              "[9d] ternary_arrays.ember pick makes 2x 8KB copies (16384B) covered by entry and budget region",
              "units " + std::to_string(ta_pick_units) + ", copy bytes " + std::to_string(ta_pick_bytes));

        struct SynCase { const char* name; const char* fn; const char* src; int64_t expect_bytes; };
        const SynCase syn_cases[] = {
            {"let from global array (1 copy)", "f",
             "global ga: i64[1024];\n"
             "fn f(i: i64) -> i64 { let x: i64[1024] = ga; return x[i]; }\n", 8192},
            {"let from ternary of global arrays (2 copies)", "f",
             "global ga: i64[1024]; global gb: i64[1024];\n"
             "fn f(c: bool, i: i64) -> i64 { let x: i64[1024] = c ? ga : gb; return x[i]; }\n", 16384},
            {"nested ternary of global arrays (4 copies)", "f",
             "global ga: i64[1024]; global gb: i64[1024]; global gc: i64[1024]; global gd: i64[1024];\n"
             "fn f(c1: bool, c2: bool, c3: bool, i: i64) -> i64 { return (c1 ? (c2 ? ga : gb) : (c3 ? gc : gd))[i]; }\n", 32768},
            {"loop with ternary-of-arrays base", "f",
             "global ga: i64[1024]; global gb: i64[1024];\n"
             "fn f(n: i64) -> i64 { let mut s: i64 = 0; let mut i: i64 = 0; while (i < n) { s = s + ((i % 2 == 0) ? ga : gb)[i]; i = i + 1; } return s; }\n", 16384},
        };
        for (const auto& sc : syn_cases) {
            std::vector<FnCharge> cs;
            const bool ok = lowered_charges(sc.src, cs);
            bool found = false, good = false;
            std::string info = "compile failed";
            for (const auto& c : cs) {
                if (c.name != sc.fn) continue;
                found = true;
                good = c.entry_units * 8 >= c.copy_bytes && !c.region_undercharged && c.copy_bytes == sc.expect_bytes;
                info = "units " + std::to_string(c.entry_units) + ", copy bytes " + std::to_string(c.copy_bytes) +
                       ", regions " + std::to_string(c.budget_regions) +
                       (c.region_undercharged ? (" (worst region units " + std::to_string(c.worst_region_units) +
                                                 ", bytes " + std::to_string(c.worst_region_copy_bytes) + ")") : "");
            }
            check(ok && found && good, (std::string("[9d] ") + sc.name).c_str(), info);
        }

#ifdef EMBER_HAVE_CONSOLE_NATIVES
        // Representative bundled carts: verify every function's entry charge
        // and every individual BudgetCheck region covers its CopyBytes / 8.
        {
            const char* carts[] = {"homefire.ember", "last_ember.ember", "cairnlight.ember"};
            int c_ok = 0, c_fns = 0, c_regions = 0;
            std::vector<std::string> c_bad;
            for (const char* name : carts) {
                const auto p = std::filesystem::path(EMBER_CONSOLE_CARTS_DIR) / name;
                std::vector<FnCharge> cs;
                if (!lowered_charges(slurp_file(p.string()), cs, /*is_console_cart=*/true)) {
                    c_bad.push_back(std::string(name) + ": failed to lower");
                    continue;
                }
                ++c_ok;
                for (const auto& c : cs) {
                    ++c_fns;
                    c_regions += c.budget_regions;
                    if (c.entry_units * 8 < c.copy_bytes)
                        c_bad.push_back(std::string(name) + ":" + c.name + " entry (units " +
                                        std::to_string(c.entry_units) + ", copy bytes " + std::to_string(c.copy_bytes) + ")");
                    if (c.region_undercharged)
                        c_bad.push_back(std::string(name) + ":" + c.name + " region (units " +
                                        std::to_string(c.worst_region_units) + ", copy bytes " +
                                        std::to_string(c.worst_region_copy_bytes) + ")");
                }
            }
            std::string cdetail = std::to_string(c_ok) + "/3 carts, " + std::to_string(c_fns) +
                                  " functions, " + std::to_string(c_regions) + " budget regions";
            std::printf("[9d] bundled carts: %s\n", cdetail.c_str());
            for (size_t i = 0; i < c_bad.size() && i < 8; ++i) cdetail += "; " + c_bad[i];
            check(c_ok == 3 && c_bad.empty(),
                  "[9d] bundled carts entry charge and budget regions cover CopyBytes / 8", cdetail);
        }
#endif
    }
#endif

    // ── [10] RC32: guards on literal and `_` match arms ────────────────────
    {
        const std::string fns =
            "struct P { a: i64; b: i64; }\n"
            "fn pick(x: i64, c: bool) -> i64 {\n"
            "  match (x) { 3 if c => { return 1; } 3 => { return 5; } _ => { return 2; } }\n"
            "  return 9;\n}\n"
            "fn wild(x: i64, c: bool) -> i64 {\n"
            "  let mut r: i64 = 7;\n  match (x) { 1 => { r = 10; } _ if c => { r = 20; } }\n  return r;\n}\n"
            "fn swild(c: bool) -> i64 {\n"
            "  let p: P = P { a: 1, b: 2 };\n  let mut r: i64 = 3;\n"
            "  match (p) { P { a: 5 } => { r = 4; } _ if c => { r = 6; } }\n  return r;\n}\n";
        // false guards: pick(3,f)=5 pick(3,t)=1 pick(4,t)=2 wild(2,f)=7 swild(f)=3
        Built f = build_and_run(fns +
            "fn main() -> i64 { return pick(3, false) * 100000 + pick(3, true) * 10000 + pick(4, true) * 1000"
            " + wild(2, false) * 10 + swild(false); }\n", Options{});
        check(f.compiled && f.ran && f.result == 512073,
              "[10a] a false guard skips its literal arm; a false `_` guard runs no arm (512073)",
              f.compiled ? std::to_string(f.result) : f.reason);
        // true `_` guards: wild(2,t)=20 swild(t)=6
        Built t = build_and_run(fns + "fn main() -> i64 { return wild(2, true) * 10 + swild(true); }\n", Options{});
        check(t.compiled && t.ran && t.result == 206, "[10b] a true `_` guard runs the default arm (206)",
              t.compiled ? std::to_string(t.result) : t.reason);
    }

#if !defined(__aarch64__) && !defined(_M_ARM64)
    // ── [11] TC65: corrupted catch_depth at a throw ─────────────────────────
    {
        const char* thr = "fn main() -> i64 { throw 5; }\n";
        Options o; o.safety = true; o.preset_catch_depth = -1;
        Built neg = build_and_run(thr, o);
#if defined(_WIN32)
        const bool neg_ok = neg.compiled && neg.trapped && neg.trap == TrapReason::UnhandledThrow;
#else
        const bool neg_ok = neg.compiled && neg.trapped &&
            (neg.trap == TrapReason::UnhandledThrow || neg.trap == TrapReason::IllegalInstruction);
#endif
        check(neg_ok,
              "[11a] throw with catch_depth -1 traps safely (no catch_bufs[-2] restore)",
              neg.compiled ? "trapped " + std::to_string(neg.trapped) + " reason " + std::to_string(int(neg.trap))
                           : neg.reason);
        o.preset_catch_depth = 300;
        Built big = build_and_run(thr, o);
        check(big.compiled && big.trapped && big.trap == TrapReason::IllegalInstruction,
              "[11b] throw with catch_depth 300 (> MAX_CATCH_DEPTH) traps IllegalInstruction",
              big.compiled ? "trapped " + std::to_string(big.trapped) + " reason " + std::to_string(int(big.trap))
                           : big.reason);
        o.preset_catch_depth = 0;
        Built ok = build_and_run(
            "fn main() -> i64 { let mut r: i64 = 0; try { throw 40; } catch (e) { r = e; } return r + 2; }\n", o);
        check(ok.compiled && ok.ran && ok.result == 42, "[11c] a normal throw/catch still works (42)",
              ok.compiled ? std::to_string(ok.result) + (ok.trapped ? " (trapped)" : "") : ok.reason);
        // The new never-below-zero pop guards must not fire on balanced
        // nested try blocks.
        Built nest = build_and_run(
            "fn main() -> i64 { let mut r: i64 = 1; try { try { r = r + 1; } catch (e) { r = 0; } r = r * 21; } catch (e) { r = 0; } return r; }\n", o);
        check(nest.compiled && nest.ran && nest.result == 42, "[11d] nested try pops stay balanced (42)",
              nest.compiled ? std::to_string(nest.result) + (nest.trapped ? " (trapped)" : "") : nest.reason);
    }
#endif

    // ── [12] FX4 / K6 (round 3, emit-only, every host): the TREE-WALKER
    //    refuses an aggregate global when the host wired globals_index +
    //    globals_types but no globals_offsets ([1] reaches the tree-walker
    //    only on x86 hosts). ──
    {
        NativeTable nt;
        TwEmit a = tw_emit_only(
            "global a : i64[4] = [0, 0, 0, 0];\nglobal b : i64 = 5;\n"
            "fn main() -> i64 { a[1] = 42; return b; }\n", nt, true);
        check(!a.all_ok && a.err.find("globals_offsets") != std::string::npos,
              "[12a] tree-walker: fixed-array global with no typed offsets is a compile error", a.err);
        TwEmit s = tw_emit_only(
            "struct P { x: i64; y: i64; }\nglobal p : P = P { x: 0, y: 0 };\nglobal q : i64 = 5;\n"
            "fn main() -> i64 { p.y = 42; return q; }\n", nt, true);
        check(!s.all_ok && s.err.find("globals_offsets") != std::string::npos,
              "[12b] tree-walker: struct global with no typed offsets is a compile error", s.err);
        TwEmit ok = tw_emit_only(
            "global b : i64 = 5;\nglobal c : i64 = 2;\nfn main() -> i64 { return b + c; }\n", nt, true);
        check(ok.all_ok && !ok.bytes["main"].empty(),
              "[12c] tree-walker: a scalar-only legacy layout still compiles", ok.err);
    }

    // ── [13] RV5 / RC41 (round 3, emit-only, every host): a host operator
    //    overload declared `-> bool` defines only al; the BinExpr overload
    //    call site zero-extends it (movzx eax, al: 0F B6 C0) right after the
    //    call frame is released, like a plain bool native. A non-bool
    //    overload result is left untouched (the only new instruction). ──
    {
        BindingBuilder bb;
        bb.add("mk_tok", bind_handle("tok"), {make_prim(Prim::I64)}, (void*)&tw_fake_mk_tok);
        bb.add_overload("tok", int(BinExpr::Op::Eq), make_prim(Prim::Bool), (void*)&tw_fake_tok_eq);
        bb.add_overload("tok", int(BinExpr::Op::Sub), make_prim(Prim::I64), (void*)&tw_fake_tok_sub);
        NativeTable nt = bb.build();
        TwEmit r = tw_emit_only(
            "fn main() -> i64 { let a = mk_tok(1); let b = mk_tok(2);"
            " if (a == b) { return 1; } if (a != b) { return a - b; } return 3; }\n", nt, false);
        check(r.all_ok, "[13a] bool / i64 overload program compiles (tree-walker, emit-only)", r.err);
        const std::vector<uint8_t>& mb = r.bytes["main"];
        const std::vector<uint8_t> eq = bytes_after_call_cleanup(mb, (const void*)&tw_fake_tok_eq);
        check(eq == std::vector<uint8_t>{0x0F, 0xB6, 0xC0},
              "[13b] `a == b` (bool overload): movzx eax, al follows the call's add rsp");
        const std::vector<uint8_t> sub = bytes_after_call_cleanup(mb, (const void*)&tw_fake_tok_sub);
        check(sub.size() == 3 && sub != std::vector<uint8_t>{0x0F, 0xB6, 0xC0},
              "[13c] `a - b` (i64 overload): no normalization is inserted");
    }
    // ── [13d-g] RV-x86-1 (round 3b, emit-only, every host): a host operator
    //    overload declared with a NARROW int return (a C `int32_t` / `uint8_t`
    //    function) defines only eax / al; the BinExpr overload call site
    //    normalizes it per the declared type, exactly like the CallExpr path
    //    (normalize_rax), so `(a - b) < 0` (a 64-bit compare of rax) sees a
    //    sign-extended i32. Each result is used directly in a compare (no
    //    let / cast, which would normalize on their own). ──
    {
        BindingBuilder bb;
        bb.add("mk_ntok", bind_handle("ntok"), {make_prim(Prim::I64)}, (void*)&tw_fake_mk_tok);
        bb.add_overload("ntok", int(BinExpr::Op::Sub), make_prim(Prim::I32), (void*)&tw_fake_ntok_sub_i32);
        bb.add_overload("ntok", int(BinExpr::Op::Add), make_prim(Prim::U32), (void*)&tw_fake_ntok_add_u32);
        bb.add_overload("ntok", int(BinExpr::Op::Mul), make_prim(Prim::U8), (void*)&tw_fake_ntok_mul_u8);
        bb.add_overload("ntok", int(BinExpr::Op::Div), make_prim(Prim::I16), (void*)&tw_fake_ntok_div_i16);
        NativeTable nt = bb.build();
        TwEmit r = tw_emit_only(
            "fn main() -> i64 { let a = mk_ntok(1); let b = mk_ntok(2);"
            " if ((a - b) < 0) { return 1; } if ((a + b) == 5) { return 2; }"
            " if ((a * b) == 255) { return 3; } if ((a / b) < 0) { return 4; } return 5; }\n", nt, false);
        check(r.all_ok, "[13d] i32 / u32 / u8 / i16 overload program compiles (tree-walker, emit-only)", r.err);
        const std::vector<uint8_t>& mb = r.bytes["main"];
        check(bytes_after_call_cleanup_n(mb, (const void*)&tw_fake_ntok_sub_i32, 3) ==
                  std::vector<uint8_t>{0x48, 0x63, 0xC0},
              "[13d] `a - b` (i32 overload): movsxd rax, eax follows the call's add rsp");
        check(bytes_after_call_cleanup_n(mb, (const void*)&tw_fake_ntok_add_u32, 2) ==
                  std::vector<uint8_t>{0x89, 0xC0},
              "[13e] `a + b` (u32 overload): mov eax, eax follows the call's add rsp");
        check(bytes_after_call_cleanup_n(mb, (const void*)&tw_fake_ntok_mul_u8, 8) ==
                  std::vector<uint8_t>{0x48, 0xC1, 0xE0, 0x38, 0x48, 0xC1, 0xE8, 0x38},
              "[13f] `a * b` (u8 overload): shl rax,56; shr rax,56 follows the call's add rsp");
        check(bytes_after_call_cleanup_n(mb, (const void*)&tw_fake_ntok_div_i16, 8) ==
                  std::vector<uint8_t>{0x48, 0xC1, 0xE0, 0x30, 0x48, 0xC1, 0xF8, 0x30},
              "[13g] `a / b` (i16 overload): shl rax,48; sar rax,48 follows the call's add rsp");
    }

    // [14] D7 (emit-only, every host): Win64 inline catch_bufs widened to 10
    // slots (80-byte stride) and TryCatch/Throw save/restore rsi and rdi.
    {
        auto has_seq = [](const std::vector<uint8_t>& b, const std::vector<uint8_t>& p) {
            if (p.empty() || b.size() < p.size()) return false;
            for (size_t i = 0; i + p.size() <= b.size(); ++i)
                if (std::memcmp(b.data() + i, p.data(), p.size()) == 0) return true;
            return false;
        };
        check(context_offsets::catch_buf_stride() == 80 &&
                  sizeof(context_t::catch_bufs[0]) == 80,
              "[14a] context_t::catch_bufs stride is 80 bytes (10 slots)");
        NativeTable nt;
        TwEmit r = tw_emit_only(
            "fn main() -> i64 { let mut x: i64 = 0; try { throw 7; } catch (e) { x = e; } return x; }\n",
            nt, false, true);
        check(r.all_ok, "[14b] try/catch/throw compiles (tree-walker, emit-only)", r.err);
        const std::vector<uint8_t>& mb = r.bytes["main"];
        // imul r8, rax, 80 (4C 69 C0 50 00 00 00)
        check(has_seq(mb, {0x4C, 0x69, 0xC0, 0x50, 0x00, 0x00, 0x00}),
              "[14c] tree-walker TryCatch/Throw indexes catch_bufs with 80-byte stride");
        // mov [r9 + 64], rsi (49 89 B1 40 00 00 00) and mov [r9 + 72], rdi (49 89 B9 48 00 00 00)
        check(has_seq(mb, {0x49, 0x89, 0xB1, 0x40, 0x00, 0x00, 0x00}) &&
                  has_seq(mb, {0x49, 0x89, 0xB9, 0x48, 0x00, 0x00, 0x00}),
              "[14d] tree-walker TryCatch saves rsi ([r9+64]) and rdi ([r9+72])");
        // mov rsi, [r9 + 64] (49 8B B1 40 00 00 00) and mov rdi, [r9 + 72] (49 8B B9 48 00 00 00)
        check(has_seq(mb, {0x49, 0x8B, 0xB1, 0x40, 0x00, 0x00, 0x00}) &&
                  has_seq(mb, {0x49, 0x8B, 0xB9, 0x48, 0x00, 0x00, 0x00}),
              "[14e] tree-walker Throw restores rsi ([r9+64]) and rdi ([r9+72])");
    }

    // [15] GA-LANG-01: the Win64 tree-walker's unwind-pad / throw-site cleanup
    // mirror (the only Linux-local coverage: emit-only, bytes never executed).
    // Every function of the six script-only defer-on-throw fixtures must compile
    // (no unbound label / assertion) to non-empty bytes.
    {
        for (const char* nm : {"same_fn", "cross_frame", "nested", "loop", "defer_throws", "depth"}) {
            std::string path = std::string(EMBER_LANG_FIXTURES) + "/valid_defer_on_throw_" + nm + ".ember";
            FILE* fp = std::fopen(path.c_str(), "rb");
            std::string src;
            if (fp) { char buf[4096]; size_t n; while ((n = std::fread(buf, 1, sizeof buf, fp)) > 0) src.append(buf, n); std::fclose(fp); }
            NativeTable nt;
            TwEmit r = tw_emit_only(src, nt, true, true);
            bool nonempty = !r.bytes.empty();
            for (auto& kv : r.bytes) if (kv.second.empty()) nonempty = false;
            check(!src.empty() && r.all_ok && nonempty,
                  (std::string("[15] tree-walker emits defer-on-throw fixture ") + nm).c_str(), r.err);
        }
    }

    // [16] GA-LANG-04: len(x) / .len on the tree-walker (the Win64 engine for any
    // fn with for-each/match/defer). Emit-only on every host; EXECUTED on
    // Linux x86-64 for leaf mains (the bytes need no fixups).
#ifdef EMBER_LANG_FIXTURES
    {
        auto slurp = [](const std::string& path) {
            std::string src;
            if (FILE* fp = std::fopen(path.c_str(), "rb")) {
                char buf[4096]; size_t n;
                while ((n = std::fread(buf, 1, sizeof buf, fp)) > 0) src.append(buf, n);
                std::fclose(fp);
            }
            return src;
        };
        for (const char* nm : {"slices", "shadowing", "user_fn", "matchdefer"}) {
            std::string src = slurp(std::string(EMBER_LANG_FIXTURES) + "/valid_len_" + nm + ".ember");
            NativeTable nt;
            TwEmit r = tw_emit_only(src, nt, true, true);
            check(!src.empty() && r.all_ok && !r.bytes.empty(),
                  (std::string("[16] tree-walker emits len fixture ") + nm).c_str(), r.err);
        }
#if defined(__x86_64__) && defined(__linux__)
        struct Leaf { const char* name; const char* src; int64_t want; };
        const Leaf leaves[] = {
            {"slice+array+literal",
             "fn main() -> i64 { let a: i64[4] = [1, 2, 3, 4]; let s = a[..];"
             " return len(s) + s.len + len(a) + \"ab\".len; }", 14},
            {"loop bound",
             "fn main() -> i64 { let a: i64[4] = [1, 2, 3, 4]; let s = a[..]; let mut i: i64 = 0;"
             " let mut acc: i64 = 0; while (i < s.len) { acc += s[i]; i += 1; } return acc; }", 10},
            {"method form + const",
             "fn main() -> i64 { let a: i64[5] = [1, 2, 3, 4, 5]; let s = a[..];"
             " return s.len() * 10 + a.len; }", 55},
        };
        for (const Leaf& lf : leaves) {
            int64_t v = -1; std::string e;
            bool ok = tw_exec_leaf(lf.src, v, e);
            char nmb[160];
            std::snprintf(nmb, sizeof nmb, "[16] tree-walker executes len leaf '%s' == %lld (got %lld)",
                          lf.name, (long long)lf.want, (long long)v);
            check(ok && v == lf.want, nmb, e);
        }
        check(tw_traps_leaf("fn main() -> i64 { let a: i64[3] = [1, 2, 3]; let s = a[..]; return s[s.len]; }"),
              "[16] tree-walker traps (SIGILL) on s[s.len]", "");
        {   // GA-DIAG-04: --debug trap location through the tree-walker
            const std::string src =
                "fn main() -> i64 {\n"
                "    let a: i64[3] = [1, 2, 3];\n"
                "    let i: i64 = 5;\n"
                "    return a[i];\n"
                "}\n";
            bool tab = false, trapped = false; TrapReason tr = TrapReason::None;
            TrapLocation loc; std::string e;
            bool ok = tw_debug_trap_leaf(src, true, tab, trapped, tr, loc, e);
            check(ok && tab && trapped && tr == TrapReason::BoundsCheck,
                  "[16] tw --debug: bounds trap fires with a debug table", e);
            check(loc.known && loc.site.fn == "main" && loc.site.file == "tw_case.ember" &&
                  loc.site.line == 4 && loc.site.col == 12,
                  "[16] tw --debug: last_trap_loc is tw_case.ember:4:12 in main",
                  std::to_string(loc.site.line) + ":" + std::to_string(loc.site.col) + " " + loc.site.fn);
            check(loc.operand_count == 2 && loc.operands[0] == 5 && loc.operands[1] == 3,
                  "[16] tw --debug: operands are index 5, length 3", "");
            check(loc.callers.empty(), "[16] tw --debug: leaf main has no callers", "");
            bool tab2 = true, trapped2 = false; TrapReason tr2 = TrapReason::None;
            TrapLocation loc2; std::string e2;
            ok = tw_debug_trap_leaf(src, false, tab2, trapped2, tr2, loc2, e2);
            check(ok && !tab2 && trapped2 && tr2 == TrapReason::BoundsCheck && !loc2.known,
                  "[16] tw release: no debug table and no location", e2);
            // GA-DIAG-04: enable_peephole + debug_trap_locs keeps code offsets and debug tables identical.
            auto same_entries = [](const std::vector<DebugLocEntry>& a,
                                   const std::vector<DebugLocEntry>& b) {
                if (a.size() != b.size()) return false;
                for (size_t i = 0; i < a.size(); ++i)
                    if (a[i].off != b[i].off || a[i].line != b[i].line || a[i].col != b[i].col) return false;
                return true;
            };
            TwDbgRun np = tw_debug_trap_module(src, "tw_case.ember", true, false, true);
            TwDbgRun pp = tw_debug_trap_module(src, "tw_case.ember", true, true, true);
            check(np.ok && pp.ok && np.has_tables && pp.has_tables &&
                  np.bytes["main"] != pp.bytes["main"] &&
                  np.bytes["main"].size() == pp.bytes["main"].size() &&
                  same_entries(np.tables["main"], pp.tables["main"]),
                  "[16] tw --debug + peephole: SmartImm rewrites bytes without shifting offsets or debug_locs",
                  np.ok ? (pp.ok ? "" : pp.err) : np.err);
            check(pp.trapped && pp.trap == TrapReason::BoundsCheck &&
                  pp.loc.known && pp.loc.site.file == "tw_case.ember" &&
                  pp.loc.site.fn == "main" && pp.loc.site.line == 4 && pp.loc.site.col == 12 &&
                  pp.loc.operand_count == 2 && pp.loc.operands[0] == 5 && pp.loc.operands[1] == 3,
                  "[16] tw --debug + peephole: bounds trap keeps exact location and operands", pp.err);
            // GA-DIAG-04: runtime_trap_debugloc_throw.ember on the Win64 tree-walker (use_context_reg=true).
            const std::string tsrc = slurp(std::string(EMBER_LANG_FIXTURES) + "/runtime_trap_debugloc_throw.ember");
            TwDbgRun th0 = tw_debug_trap_module(tsrc, "runtime_trap_debugloc_throw.ember", true, false, true);
            TwDbgRun thp = tw_debug_trap_module(tsrc, "runtime_trap_debugloc_throw.ember", true, true, true);
            TwDbgRun thr = tw_debug_trap_module(tsrc, "runtime_trap_debugloc_throw.ember", false, false, true);
            check(!tsrc.empty() && th0.ok && th0.has_tables && th0.trapped &&
                  th0.trap == TrapReason::UnhandledThrow && th0.thrown_value == 42 &&
                  th0.loc.known && th0.loc.site.file == "runtime_trap_debugloc_throw.ember" &&
                  th0.loc.site.fn == "fail" && th0.loc.site.line == 8 && th0.loc.site.col == 5 &&
                  th0.loc.callers.size() == 1 && th0.loc.callers[0].fn == "main" &&
                  th0.loc.callers[0].file == "runtime_trap_debugloc_throw.ember" &&
                  th0.loc.callers[0].line == 11 && th0.loc.callers[0].col == 18,
                  "[16] tw --debug: runtime_trap_debugloc_throw reports fail:8:5, thrown 42, caller main:11:18",
                  th0.ok ? (th0.loc.site.fn + ":" + std::to_string(th0.loc.site.line) + ":" +
                            std::to_string(th0.loc.site.col) + " callers=" + std::to_string(th0.loc.callers.size()))
                         : th0.err);
            bool th_rewrote = false;
            bool th_same_sz = th0.bytes.size() == thp.bytes.size() && th0.tables.size() == thp.tables.size();
            for (const auto& kv : th0.bytes) {
                auto bi = thp.bytes.find(kv.first);
                if (bi == thp.bytes.end() || bi->second.size() != kv.second.size()) { th_same_sz = false; break; }
                if (bi->second != kv.second) th_rewrote = true;
                auto ti0 = th0.tables.find(kv.first), tip = thp.tables.find(kv.first);
                if (ti0 == th0.tables.end() || tip == thp.tables.end() || !same_entries(ti0->second, tip->second))
                    th_same_sz = false;
            }
            check(thp.ok && th_rewrote && th_same_sz && thp.trapped &&
                  thp.trap == TrapReason::UnhandledThrow && thp.thrown_value == 42 &&
                  thp.loc.known && thp.loc.site.fn == "fail" && thp.loc.site.line == 8 && thp.loc.site.col == 5 &&
                  thp.loc.callers.size() == 1 && thp.loc.callers[0].fn == "main" &&
                  thp.loc.callers[0].line == 11 && thp.loc.callers[0].col == 18,
                  "[16] tw --debug + peephole: runtime_trap_debugloc_throw rewrites bytes with identical tables and report",
                  thp.ok ? "" : thp.err);
            check(thr.ok && !thr.has_tables && thr.trapped && thr.trap == TrapReason::UnhandledThrow &&
                  thr.thrown_value == 42 && !thr.loc.known,
                  "[16] tw release: runtime_trap_debugloc_throw has no debug table and no location", thr.err);
        }
        {
            std::string src = slurp(std::string(EMBER_LANG_FIXTURES) + "/valid_len_matchdefer.ember");
            int64_t want = -1;
            if (src.rfind("// expect:", 0) == 0) want = std::strtoll(src.c_str() + 10, nullptr, 10);
            int64_t v = -2; std::string e;
            bool ok = tw_exec_leaf(src, v, e);
            char nmb[160];
            std::snprintf(nmb, sizeof nmb, "[16] tree-walker executes valid_len_matchdefer == %lld (got %lld)",
                          (long long)want, (long long)v);
            check(ok && v == want, nmb, e);
        }
#endif
    }
#endif

    // [17] GA-LANG-04 part 2: sub-slicing s[a..b] / s[a..] / s[..b] on the
    // tree-walker. Emit-only on every host; EXECUTED on Linux x86-64 for leaf
    // mains.
#ifdef EMBER_LANG_FIXTURES
    {
        auto slurp = [](const std::string& path) {
            std::string src;
            if (FILE* fp = std::fopen(path.c_str(), "rb")) {
                char buf[4096]; size_t n;
                while ((n = std::fread(buf, 1, sizeof buf, fp)) > 0) src.append(buf, n);
                std::fclose(fp);
            }
            return src;
        };
        // (order / escape_ok / const_interplay use global arrays, which this
        // harness cannot wire without typed globals_offsets: not emitted here.)
        for (const char* nm : {"basic", "order_leaf", "const_bounds", "matchdefer",
                               "loop_inrange", "loop_hi_inrange"}) {
            std::string src = slurp(std::string(EMBER_LANG_FIXTURES) + "/valid_subslice_" + nm + ".ember");
            NativeTable nt;
            TwEmit r = tw_emit_only(src, nt, true, true);
            check(!src.empty() && r.all_ok && !r.bytes.empty(),
                  (std::string("[17] tree-walker emits sub-slice fixture ") + nm).c_str(), r.err);
        }
#if defined(__x86_64__) && defined(__linux__)
        struct Leaf { const char* name; const char* src; int64_t want; };
        const Leaf leaves[] = {
            {"slice lo..hi",
             "fn main() -> i64 { let a: i64[6] = [10, 20, 30, 40, 50, 60]; let s = a[..]; let t = s[1..3];"
             " return t.len * 1000 + t[0] + t[1]; }", 2050},
            {"slice lo.. and ..hi",
             "fn main() -> i64 { let a: i64[6] = [10, 20, 30, 40, 50, 60]; let s = a[..]; let t = s[4..]; let u = s[..2];"
             " return t.len * 1000 + u.len * 100 + t[1] + u[1]; }", 2280},
            {"array lo..hi / lo.. / ..hi",
             "fn main() -> i64 { let a: i64[6] = [10, 20, 30, 40, 50, 60]; let x = a[1..3]; let y = a[5..]; let z = a[..1];"
             " return x[1] + y[0] + z[0] + x.len + y.len + z.len; }", 30 + 60 + 10 + 4},
            {"zero-length",
             "fn main() -> i64 { let a: i64[4] = [1, 2, 3, 4]; let s = a[..];"
             " return s[2..2].len + s[s.len..].len + s[..0].len + a[4..].len + a[..0].len; }", 0},
            {"nested sub-slice + write-through",
             "fn main() -> i64 { let mut a: i64[6] = [1, 2, 3, 4, 5, 6]; let s = a[..]; let t = s[1..][2..5];"
             " t[0] = 77; return a[3] + t.len; }", 80},
            {"runtime bounds",
             "fn main() -> i64 { let a: i64[6] = [1, 2, 3, 4, 5, 6]; let s = a[..]; let lo: i64 = 2; let hi: i32 = 5;"
             " let t = s[lo..hi]; return t[0] + t.len; }", 6},
        };
        for (const Leaf& lf : leaves) {
            int64_t v = -1; std::string e;
            bool ok = tw_exec_leaf(lf.src, v, e);
            char nmb[160];
            std::snprintf(nmb, sizeof nmb, "[17] tree-walker executes sub-slice leaf '%s' == %lld (got %lld)",
                          lf.name, (long long)lf.want, (long long)v);
            check(ok && v == lf.want, nmb, e);
        }
        check(tw_traps_leaf("fn main() -> i64 { let a: i64[3] = [1, 2, 3]; let s = a[..]; let h: i64 = 2; return s[1..h + 2].len; }"),
              "[17] tree-walker traps (SIGILL) on hi > len", "");
        check(tw_traps_leaf("fn main() -> i64 { let a: i64[4] = [1, 2, 3, 4]; let lo: i64 = 3; let hi: i64 = 2; return a[lo..hi].len; }"),
              "[17] tree-walker traps (SIGILL) on lo > hi", "");
        check(tw_traps_leaf("fn main() -> i64 { let a: i64[4] = [1, 2, 3, 4]; let s = a[..]; let lo: i64 = 0 - 1; return s[lo..].len; }"),
              "[17] tree-walker traps (SIGILL) on a negative lo", "");
        for (const char* nm : {"order_leaf", "matchdefer"}) {
            std::string src = slurp(std::string(EMBER_LANG_FIXTURES) + "/valid_subslice_" + nm + ".ember");
            int64_t want = -1;
            if (src.rfind("// expect:", 0) == 0) want = std::strtoll(src.c_str() + 10, nullptr, 10);
            int64_t v = -2; std::string e;
            bool ok = tw_exec_leaf(src, v, e);
            char nmb[160];
            std::snprintf(nmb, sizeof nmb, "[17] tree-walker executes valid_subslice_%s == %lld (got %lld)",
                          nm, (long long)want, (long long)v);
            check(ok && v == want, nmb, e);
        }
#endif
    }
#endif

    // [18] GA-LANG-16 item 0: repeat literals `[v; N]` and no-init locals on the tree-walker.
    // Emit-only on every host (fixtures without globals); executed on Linux x86-64 for leaf mains.
#ifdef EMBER_LANG_FIXTURES
    {
        auto slurp = [](const std::string& path) {
            std::string src;
            if (FILE* fp = std::fopen(path.c_str(), "rb")) {
                char buf[4096]; size_t n;
                while ((n = std::fread(buf, 1, sizeof buf, fp)) > 0) src.append(buf, n);
                std::fclose(fp);
            }
            return src;
        };
        for (const char* nm : {"zero_local_loop_reentry", "repeat_loop_reentry", "repeat_matchdefer",
                               "repeat_const_local", "repeat_constexpr_fn"}) {
            std::string src = slurp(std::string(EMBER_LANG_FIXTURES) + "/valid_" + nm + ".ember");
            NativeTable nt;
            TwEmit r = tw_emit_only(src, nt, true, true);
            check(!src.empty() && r.all_ok && !r.bytes.empty(),
                  (std::string("[18] tree-walker emits GA-LANG-16 fixture ") + nm).c_str(), r.err);
        }
#if defined(__x86_64__) && defined(__linux__)
        for (const char* nm : {"zero_local_loop_reentry", "repeat_loop_reentry", "repeat_matchdefer",
                               "repeat_const_local"}) {
            std::string src = slurp(std::string(EMBER_LANG_FIXTURES) + "/valid_" + nm + ".ember");
            int64_t want = -1;
            if (src.rfind("// expect:", 0) == 0) want = std::strtoll(src.c_str() + 10, nullptr, 10);
            int64_t v = -2; std::string e;
            bool ok = tw_exec_leaf(src, v, e);
            char nmb[160];
            std::snprintf(nmb, sizeof nmb, "[18] tree-walker executes valid_%s == %lld (got %lld)",
                          nm, (long long)want, (long long)v);
            check(ok && v == want, nmb, e);
        }
#endif
    }
#endif

    // [19] GA-LANG-14 phase 1: bounded list declarations on the tree-walker (fixtures without globals).
#ifdef EMBER_LANG_FIXTURES
    {
        auto slurp = [](const std::string& path) {
            std::string src;
            if (FILE* fp = std::fopen(path.c_str(), "rb")) {
                char buf[4096]; size_t n;
                while ((n = std::fread(buf, 1, sizeof buf, fp)) > 0) src.append(buf, n);
                std::fclose(fp);
            }
            return src;
        };
        for (const char* nm : {"blist_sizeof", "blist_local_reentry"}) {
            std::string src = slurp(std::string(EMBER_LANG_FIXTURES) + "/valid_" + nm + ".ember");
            NativeTable nt;
            TwEmit r = tw_emit_only(src, nt, true, true);
            check(!src.empty() && r.all_ok && !r.bytes.empty(),
                  (std::string("[19] tree-walker emits bounded-list fixture ") + nm).c_str(), r.err);
        }
#if defined(__x86_64__) && defined(__linux__)
        for (const char* nm : {"blist_sizeof", "blist_local_reentry"}) {
            std::string src = slurp(std::string(EMBER_LANG_FIXTURES) + "/valid_" + nm + ".ember");
            int64_t want = -1;
            if (src.rfind("// expect:", 0) == 0) want = std::strtoll(src.c_str() + 10, nullptr, 10);
            int64_t v = -2; std::string e;
            bool ok = tw_exec_leaf(src, v, e);
            char nmb[160];
            std::snprintf(nmb, sizeof nmb, "[19] tree-walker executes valid_%s == %lld (got %lld)",
                          nm, (long long)want, (long long)v);
            check(ok && v == want, nmb, e);
        }
#endif
    }
#endif

    // [20] GA-LANG-14 phase 1: bounded list element access, views and len / cap on the tree-walker.
#ifdef EMBER_LANG_FIXTURES
    {
        auto slurp = [](const std::string& path) {
            std::string src;
            if (FILE* fp = std::fopen(path.c_str(), "rb")) {
                char buf[4096]; size_t n;
                while ((n = std::fread(buf, 1, sizeof buf, fp)) > 0) src.append(buf, n);
                std::fclose(fp);
            }
            return src;
        };
        for (const char* nm : {"blist_len_user_fn", "blist_index_matchdefer"}) {
            std::string src = slurp(std::string(EMBER_LANG_FIXTURES) + "/valid_" + nm + ".ember");
            NativeTable nt;
            TwEmit r = tw_emit_only(src, nt, true, true);
            check(!src.empty() && r.all_ok && !r.bytes.empty(),
                  (std::string("[20] tree-walker emits bounded-list fixture ") + nm).c_str(), r.err);
        }
#if defined(__x86_64__) && defined(__linux__)
        {
            std::string src = slurp(std::string(EMBER_LANG_FIXTURES) + "/valid_blist_index_matchdefer.ember");
            int64_t v = -2; std::string e;
            bool ok = tw_exec_leaf(src, v, e);
            check(ok && v == 29, "[20] tree-walker executes valid_blist_index_matchdefer == 29", e);
        }
        struct Leaf { const char* name; const char* src; int64_t want; };
        const Leaf leaves[] = {
            {"index read/write",
             "fn main() -> i64 { let mut c: i64[..4] = [10, 20, 30]; c[1] += 5; c[2]++; c[0] = c[2];"
             " return c[0] + c[1] + c[2] + c.len + cap(c); }", 31 + 25 + 31 + 3 + 4},
            {"struct elements",
             "struct P { a: i64; b: i64; } fn main() -> i64 { let mut c: P[..3] = [P { a: 1, b: 2 }, P { a: 3, b: 4 }];"
             " c[1].b += 10; c[0] = c[1]; return c[0].b + c[1].a; }", 14 + 3},
            {"views",
             "fn main() -> i64 { let mut c: i64[..4] = [1, 2, 3]; let s = c[1..c.len]; c[..][0] = 9;"
             " return s.len * 10 + c[0] + len(c[..]); }", 20 + 9 + 3},
            {"view index",
             "fn main() -> i64 { let mut a: i64[8] = [1, 2, 3, 4, 5, 6, 7, 8]; let n: i64 = 5; a[..n][2] = 40;"
             " return a[..n][2] + a[..n][4]; }", 45},
        };
        for (const Leaf& lf : leaves) {
            int64_t v = -1; std::string e;
            bool ok = tw_exec_leaf(lf.src, v, e);
            char nmb[160];
            std::snprintf(nmb, sizeof nmb, "[20] tree-walker executes bounded-list leaf '%s' == %lld (got %lld)",
                          lf.name, (long long)lf.want, (long long)v);
            check(ok && v == lf.want, nmb, e);
        }
        check(tw_traps_leaf("fn main() -> i64 { let c: i64[..4] = [1, 2]; return c[c.len]; }"),
              "[20] tree-walker traps (SIGILL) on c[c.len]", "");
        check(tw_traps_leaf("fn main() -> i64 { let mut c: i64[..4] = [1, 2]; c[2] = 1; return c.len; }"),
              "[20] tree-walker traps (SIGILL) on a write past len", "");
        check(tw_traps_leaf("fn main() -> i64 { let a: i64[8] = [1, 2, 3, 4, 5, 6, 7, 8]; let n: i64 = 9; return a[..n][0]; }"),
              "[20] tree-walker traps (SIGILL) on a view bound past N", "");
#endif
    }
#endif

    // [21] GA-LANG-14 phase 1: bounded list builtins (push / pop / insert / remove / remove_swap / clear)
    // on the tree-walker: leaf execution pins pop's evaluation order and the check-only statements.
#ifdef EMBER_LANG_FIXTURES
    {
        auto slurp = [](const std::string& path) {
            std::string src;
            if (FILE* fp = std::fopen(path.c_str(), "rb")) {
                char buf[4096]; size_t n;
                while ((n = std::fread(buf, 1, sizeof buf, fp)) > 0) src.append(buf, n);
                std::fclose(fp);
            }
            return src;
        };
        for (const char* nm : {"blist_ops_matchdefer", "blist_index_types"}) {
            std::string src = slurp(std::string(EMBER_LANG_FIXTURES) + "/valid_" + nm + ".ember");
            NativeTable nt;
            TwEmit r = tw_emit_only(src, nt, true, true);
            check(!src.empty() && r.all_ok && !r.bytes.empty(),
                  (std::string("[21] tree-walker emits bounded-list fixture ") + nm).c_str(), r.err);
        }
#if defined(__x86_64__) && defined(__linux__)
        {
            std::string src = slurp(std::string(EMBER_LANG_FIXTURES) + "/valid_blist_ops_matchdefer.ember");
            int64_t v = -2; std::string e;
            bool ok = tw_exec_leaf(src, v, e);
            check(ok && v == 86, "[21] tree-walker executes valid_blist_ops_matchdefer == 86", e);
        }
        struct Leaf { const char* name; const char* src; int64_t want; };
        const Leaf leaves[] = {
            {"push",
             "fn main() -> i64 { let mut c: i64[..4]; push(c, 5); c.push(6); return c[0] * 10 + c[1] + c.len; }", 50 + 6 + 2},
            {"pop value and statement",
             "fn main() -> i64 { let mut c: i64[..4] = [1, 2, 3, 4]; let a = pop(c); pop(c); return a * 100 + c.len * 10 + c[1]; }",
             400 + 20 + 2},
            {"pop in arithmetic",
             "fn main() -> i64 { let mut c: i64[..4] = [1, 2, 3, 4]; let mut t: i64 = 0; t += pop(c); t = t * 10 + pop(c); return t + c.len; }",
             43 + 2},
            {"pop order of operands",
             "fn main() -> i64 { let mut c: i64[..4] = [1, 2, 3, 4]; return pop(c) * 10 + pop(c); }", 43},
            {"insert",
             "fn main() -> i64 { let mut c: i64[..4] = [1, 3]; insert(c, 1, 2); insert(c, 3, 4); return c[0] * 1000 + c[1] * 100 + c[2] * 10 + c[3]; }",
             1234},
            {"remove",
             "fn main() -> i64 { let mut c: i64[..4] = [1, 2, 3, 4]; remove(c, 1); c.remove(2); return c[0] * 10 + c[1] + c.len * 100; }",
             200 + 10 + 3},
            {"remove_swap",
             "fn main() -> i64 { let mut c: i64[..4] = [1, 2, 3, 4]; remove_swap(c, 0); return c[0] * 100 + c[1] * 10 + c[2]; }",
             400 + 20 + 3},
            {"clear",
             "fn main() -> i64 { let mut c: i64[..4] = [1, 2, 3, 4]; clear(c); push(c, 9); return c[0] + c.len; }", 10},
            {"struct elements",
             "struct P { a: i64; b: i64; } fn main() -> i64 { let mut c: P[..3]; push(c, P { a: 1, b: 2 }); push(c, P { a: 3, b: 4 });"
             " let q = pop(c); return q.a * 10 + q.b + c.len; }", 30 + 4 + 1},
            // Aggregate elements: the desugar's check-only `items[i];` statements carry no scalar
            // value. The tree-walker emits the place (the bounds check) and loads nothing; before
            // this, every function below failed to compile on Windows ("aggregate value used where a
            // scalar is required").
            {"struct insert / remove / remove_swap / pop statement",
             "struct P { a: i64; b: i64; } fn main() -> i64 { let mut c: P[..4]; push(c, P { a: 1, b: 1 }); push(c, P { a: 3, b: 3 });"
             " insert(c, 1, P { a: 2, b: 2 }); push(c, P { a: 4, b: 4 }); remove(c, 0); remove_swap(c, 0); pop(c);"
             " return c[0].a * 10 + c.len; }", 41},
            {"fixed-array elements",
             "fn main() -> i64 { let mut c: i64[2][..4]; let r: i64[2] = [1, 2]; let s: i64[2] = [3, 4]; push(c, r); push(c, s);"
             " insert(c, 0, s); remove(c, 1); remove_swap(c, 0); pop(c); push(c, r);"
             " return c.len * 100 + c[0][1] * 10 + c[c.len - 1][0]; }", 121},
        };
        for (const Leaf& lf : leaves) {
            int64_t v = -1; std::string e;
            bool ok = tw_exec_leaf(lf.src, v, e);
            char nmb[160];
            std::snprintf(nmb, sizeof nmb, "[21] tree-walker executes list builtin leaf '%s' == %lld (got %lld)",
                          lf.name, (long long)lf.want, (long long)v);
            check(ok && v == lf.want, nmb, e);
        }
        const char* trap_srcs[][2] = {
            {"push full", "fn main() -> i64 { let mut c: i64[..2] = [1, 2]; push(c, 3); return c.len; }"},
            {"pop empty", "fn main() -> i64 { let mut c: i64[..2]; return pop(c); }"},
            {"insert full", "fn main() -> i64 { let mut c: i64[..2] = [1, 2]; insert(c, 0, 3); return c.len; }"},
            {"insert past len", "fn main() -> i64 { let mut c: i64[..4] = [1, 2]; insert(c, 3, 9); return c.len; }"},
            {"remove oob", "fn main() -> i64 { let mut c: i64[..4] = [1, 2]; remove(c, 2); return c.len; }"},
            {"remove empty", "fn main() -> i64 { let mut c: i64[..4]; c.remove(0); return c.len; }"},
            {"remove_swap oob", "fn main() -> i64 { let mut c: i64[..4] = [1, 2]; c.remove_swap(2); return c.len; }"},
            {"remove negative", "fn main() -> i64 { let mut c: i64[..4] = [1, 2]; let z: i32 = 1; let k: i32 = -z; remove(c, k); return c.len; }"},
            {"struct push full", "struct P { a: i64; b: i64; } fn main() -> i64 { let mut c: P[..1]; push(c, P { a: 1, b: 1 }); push(c, P { a: 2, b: 2 }); return c.len; }"},
            {"struct pop statement empty", "struct P { a: i64; b: i64; } fn main() -> i64 { let mut c: P[..2]; pop(c); return c.len; }"},
            {"struct remove_swap oob", "struct P { a: i64; b: i64; } fn main() -> i64 { let mut c: P[..2]; push(c, P { a: 1, b: 1 }); remove_swap(c, 1); return c.len; }"},
            {"fixed-array insert past len", "fn main() -> i64 { let mut c: i64[2][..4]; let r: i64[2] = [1, 2]; push(c, r); insert(c, 2, r); return c.len; }"},
            {"fixed-array remove oob", "fn main() -> i64 { let mut c: i64[2][..4]; let r: i64[2] = [1, 2]; push(c, r); remove(c, 1); return c.len; }"},
        };
        for (auto& ts : trap_srcs)
            check(tw_traps_leaf(ts[1]), (std::string("[21] tree-walker traps (SIGILL) on list builtin: ") + ts[0]).c_str(), "");
#endif
    }
#endif

    // [22] GA-LANG-14 phase 1: for-each over bounded lists and fixed arrays on the tree-walker.
#ifdef EMBER_LANG_FIXTURES
    {
        auto slurp = [](const std::string& path) {
            std::string src;
            if (FILE* fp = std::fopen(path.c_str(), "rb")) {
                char buf[4096]; size_t n;
                while ((n = std::fread(buf, 1, sizeof buf, fp)) > 0) src.append(buf, n);
                std::fclose(fp);
            }
            return src;
        };
        for (const char* nm : {"foreach_matchdefer", "foreach_blist_mutate", "foreach_defer_continue"}) {
            std::string src = slurp(std::string(EMBER_LANG_FIXTURES) + "/valid_" + nm + ".ember");
            NativeTable nt;
            TwEmit r = tw_emit_only(src, nt, true, true);
            check(!src.empty() && r.all_ok && !r.bytes.empty(),
                  (std::string("[22] tree-walker emits for-each fixture ") + nm).c_str(), r.err);
        }
#if defined(__x86_64__) && defined(__linux__)
        {
            std::string src = slurp(std::string(EMBER_LANG_FIXTURES) + "/valid_foreach_matchdefer.ember");
            int64_t v = -2; std::string e;
            bool ok = tw_exec_leaf(src, v, e);
            check(ok && v == 30, "[22] tree-walker executes valid_foreach_matchdefer == 30", e);
        }
        struct Leaf { const char* name; const char* src; int64_t want; };
        const Leaf leaves[] = {
            {"fixed array",
             "fn main() -> i64 { let a: i64[3] = [1, 2, 3]; let mut s: i64 = 0; for (x in a) { if (x == 2) { continue; } s += x * 10; } return s; }",
             10 + 30},
            {"bounded list",
             "fn main() -> i64 { let mut c: i64[..4]; push(c, 4); push(c, 5); let mut s: i64 = 0; for (x in c) { s = s * 10 + x; } return s; }",
             45},
            {"bounded list shrinking bound",
             "fn main() -> i64 { let mut c: i64[..4] = [1, 2, 3]; let mut n: i64 = 0; for (x in c) { pop(c); n += 1; } return n * 10 + c.len; }",
             20 + 1},
            {"resize of a bounded list of structs",   // its length check must not be a struct ternary (Windows runs the CLI on this back end)
             "struct Loot { gold: i64; tag: u8; }\n"
             "fn main() -> i64 { let mut c: Loot[..4]; push(c, Loot { gold: 7, tag: 1 }); resize(c, 3); let a: i64 = c[0].gold * 100 + c[2].gold * 10 + c.len; resize(c, 0); resize(c, 2); return a * 10 + c[0].gold + c.len; }",
             7030 + 2},
            {"walk with index over a bounded list",
             "fn main() -> i64 { let mut c: i64[..4]; push(c, 4); push(c, 5); let mut s: i64 = 0; for (i, x in c) { s = s * 10 + x * (i + 1); } return s; }",
             50},
        };
        for (const Leaf& lf : leaves) {
            int64_t v = -1; std::string e;
            bool ok = tw_exec_leaf(lf.src, v, e);
            char nmb[160];
            std::snprintf(nmb, sizeof nmb, "[22] tree-walker executes for-each leaf '%s' == %lld (got %lld)",
                          lf.name, (long long)lf.want, (long long)v);
            check(ok && v == lf.want, nmb, e);
        }
        check(tw_traps_leaf("fn main() -> i64 { let mut l: i64[..4] = [1, 2]; let mut s: i64 = 0; for (x in l) { clear(l); s += l[0]; } return s; }"),
              "[22] tree-walker traps (SIGILL) on list read after the body cleared it", "");
#endif
    }
#endif

    std::printf("x86tw_repair_test: %s (%d failure%s)\n", g_fail ? "FAIL" : "PASS", g_fail, g_fail == 1 ? "" : "s");
    return g_fail ? 1 : 0;
}
