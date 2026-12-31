#include "codegen.hpp"
#include "checked_arith.hpp"
#include "trap_locs.hpp"  // GA-DIAG-04: FnDebugLocs, debug_trap_capture_fn
#include "x64_numconv_emit.hpp"  // D4: shared float -> int saturating sequence
#include "stmt_walk.hpp"  // walk_if: shared IfStmt traversal for prescan/count passes
#include "engine.hpp"
#include "context.hpp"   // TrapReason (unified trap surface, v0.4)
#include "module_layout.hpp"  // Red 6: ember_resolve_keyed_dispatch (keyed call lowering)
#include "peephole.hpp"  // Stage 1: post-emit peephole pipeline (docs/spec/CODEGEN_OPTIMIZATION_DESIGN.md §4.5)
#include "thin_lower.hpp"  // Stage A c2: AST -> ThinFunction lowering (the IR-backend path)
#include "thin_emit.hpp"   // Stage A c3: ThinFunction -> x86-64 emit (the IR-backend path)
#include "regalloc.hpp"    // Stage 3: linear-scan register allocation (post-pass, pre-emit)
#include "ember_pass.hpp"  // Stage C: EmberPassManager (run IR optimization passes)
#include "thin_ir_ser.hpp"  // Red 5: verify_thin_function_for_codegen (checked compile gate)
#include "safety.hpp"
#include "ast_visitor.hpp"  // AstVisitor + GA-LANG-01 unwind-pad analysis (shared with thin_lower)
#include <cassert>
#include <cmath>
#include <cstring>
#include <algorithm>
#include <array>
#include <functional>
#include <limits>
#include <stdexcept>
#include <unordered_set>

#if defined(_MSC_VER)
#include <intrin.h>
#elif defined(__GNUC__) && (defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86))
#include <cpuid.h>
#endif
#include "ast_cast.hpp"

namespace ember {

// Bit-preserving uint64_t -> int64_t conversion (L-§10-3 portability):
// `int64_t(uint64_t(x))` for an out-of-range x is implementation-defined per
// [conv.integral]. memcpy reinterprets the bit pattern with defined behavior
// and is identical on every two's-complement target (x64/MinGW included).
static int64_t bit_cast_i64(uint64_t u) {
    int64_t i;
    std::memcpy(&i, &u, sizeof(i));
    return i;
}

// Read CPUID.1:EAX (the CPU signature the obfuscation pass keys on).
// x86-only: ARM64 has no CPUID (MIDR_EL1 is kernel-only on Apple Silicon).
// plan_MACOS_ARM64.md Phase 8 routes @obf_keyed through the host key-provider
// abstraction instead of a hardware CPU identity; until then this returns 0 on
// non-x86 so the tree-walker compiles, and @obf_keyed is diagnosed as
// unsupported on arm64 (the ARM64 path uses ThinIR, not this tree-walker).
int64_t current_cpuid_signature() {
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    int regs[4] = {0}; __cpuid(regs, 1); return regs[0];
#elif defined(__GNUC__) && (defined(__x86_64__) || defined(__i386__))
    unsigned a=0,b=0,c=0,d=0;
    if (__get_cpuid(1, &a,&b,&c,&d)) return a;
#endif
    return 0;
}

namespace {

// round up to multiple of 16
inline int32_t round16(int32_t n) { return (n + 15) & ~15; }
static int64_t cost_add(int64_t a, int64_t b);  // saturating (defined with the cost model)

// Float `%` (C fmod / fmodf, the semantics thin_interp, emit_arm64 and
// emit_x64 implement). The tree-walker calls these with the Win64
// convention it emits everywhere; on a non-Windows x86-64 host they are
// declared ms_abi so the call matches.
#if defined(__x86_64__) && !defined(_WIN32)
#define EMBER_TW_WIN64_ABI __attribute__((ms_abi))
#else
#define EMBER_TW_WIN64_ABI
#endif
static double EMBER_TW_WIN64_ABI ember_tw_fmod_f64(double a, double b) { return std::fmod(a, b); }
static float  EMBER_TW_WIN64_ABI ember_tw_fmod_f32(float a, float b)   { return std::fmod(a, b); }


static bool block_contains_try(const Block& b) {
    bool found = false;
    AstVisitor v;
    v.sf = [&](const Stmt& s) { if (ast_as<const TryCatchStmt*>(&s)) found = true; };
    v.block(b);
    return found;
}

struct CG {
    X64Emitter e;
    const CodeGenCtx& ctx;
    const FuncDecl& f;
    int cg_depth = 0;
    static constexpr int MAX_COMPILE_DEPTH = 4000;

    // frame layout: locals + arg temps, all 8-byte slots, rbp-relative
    // rbx_save_offset (Item E): the FIRST reservation made in every
    // function's frame (see compile_func), always -8 - a fixed slot for the
    // unconditional callee-saved rbx save/restore, reserved via the same
    // next_local_off bump every other frame slot uses (NOT a raw push/pop,
    // which would touch rsp and break the 16-byte-aligned frame_size the
    // rest of this file already assumes).
    int32_t rbx_save_offset = 0;
    int32_t next_local_off = 0;          // grows downward (negative offsets)
    int fe_counter = 0;                  // unique suffix for for-each internals
    std::unordered_map<std::string, int32_t> locals;  // name -> offset from rbp
    std::unordered_map<std::string, const Type*> local_types;
    // Compiler-hidden temp frame slots for struct-by-value general-expression
    // args (a struct literal or struct-returning call passed by value) and for
    // a struct-literal `return` value. These have no single source frame
    // address (they're not a bare local), so codegen materializes them into a
    // fresh temp slot (via alloc_local with a synthesized name containing '$',
    // which cannot collide with any user identifier - ember identifiers can't
    // contain '$'), then copies the temp's bytes through the existing
    // hidden-pointer / arg-copy machinery. temp_counter hands out distinct
    // names so two temps in the same fn get distinct slots (alloc_local already
    // mangles by name). compile_func's sum_bytes pass pre-counts the total
    // bytes these temps need so the frame is sized to hold them.
    int32_t temp_counter = 0;
    // Name-binding scope for statements that declare names outside a Block
    // (a for-each loop variable, match-arm struct-pattern captures): the
    // bindings are restored when the scope ends, exactly like exec_block, so
    // a loop variable / capture never shadows an outer binding of the same
    // name after its statement (it used to: `let x = 5; for (x in s) {}
    // return x;` returned the last element on x86 and 5 on ARM64).
    struct NameScope {
        CG& cg;
        std::unordered_map<std::string, int32_t> saved_locals;
        std::unordered_map<std::string, const Type*> saved_types;
        explicit NameScope(CG& c) : cg(c), saved_locals(c.locals), saved_types(c.local_types) {}
        ~NameScope() { cg.locals = std::move(saved_locals); cg.local_types = std::move(saved_types); }
        NameScope(const NameScope&) = delete;
        NameScope& operator=(const NameScope&) = delete;
    };
    int32_t alloc_struct_temp(const Type* t) {
        std::string name = "__tmp$" + std::to_string(temp_counter++);
        return alloc_local(name, t);
    }
    // R1 (F9 follow-up): reusable value temps. A materialize_aggregate value
    // temp, a struct call's private result temp and a call's destination-
    // pointer slot are dead as soon as the consuming copy / call has been
    // emitted, so they go back to a free list and later sites reuse them.
    // Before, every textual site grew the frame by the value's full size, so
    // a short script (1100 struct-arg calls of an 8 KB struct) built a
    // multi-MB frame and the prologue's `sub rsp` ran off the stack. A slot
    // is only handed out again after release_temp, so two LIVE temps never
    // share storage; a temp that is never released (a match subject, a
    // non-place index base) is simply a dedicated slot.
    std::vector<std::pair<int32_t, int32_t>> free_temps;   // {rbp offset, reserved bytes}
    std::unordered_map<int32_t, int32_t> pooled_temp_size; // rbp offset -> reserved bytes
    int32_t acquire_temp(const Type* t) {
        const int32_t need = (local_width_bytes(t, ctx.structs) + 7) & ~7;
        size_t best = free_temps.size();
        for (size_t i = 0; i < free_temps.size(); ++i)
            if (free_temps[i].second >= need &&
                (best == free_temps.size() || free_temps[i].second < free_temps[best].second))
                best = i;
        if (best != free_temps.size()) {
            const int32_t off = free_temps[best].first;
            free_temps.erase(free_temps.begin() + std::ptrdiff_t(best));
            if (gc_active() && gc_map && t) {   // a reused pooled temp now holds this type's GC words: they are roots too (GCV-3)
                std::vector<int32_t> w;
                collect_gc_ref_offsets(t, off, ctx.structs, w);
                for (int32_t o : w) add_gc_ptr_slot(o);
            }
            return off;
        }
        const int32_t off = alloc_local("__pooltmp$" + std::to_string(temp_counter++), t);
        pooled_temp_size[off] = need;
        return off;
    }
    void release_temp(int32_t off) {
        auto it = pooled_temp_size.find(off);
        if (it == pooled_temp_size.end()) cg_fail("internal: release of a non-pooled temp");
        for (const auto& ft : free_temps)
            if (ft.first == off) cg_fail("internal: double release of a pooled temp");
        if (gc_active() && gc_map) {
            const int32_t lo = off, hi = off + it->second;
            bool zeroed = false;
            for (int32_t g : gc_map->offs) {
                if (g >= lo && g < hi) {
                    if (!zeroed) { mov_imm64(Reg::r11, 0); zeroed = true; }
                    e.store_reg_mem(Reg::rbp, g, Reg::r11);
                }
            }
        }
        free_temps.push_back({off, it->second});
    }
    // Chunk c2: compiler-hidden temp frame slots for array-literal backing
    // storage. A slice array literal `let s: i64[] = [1, 2, 3];` needs a
    // separate backing region of `count * elem_size` bytes to hold the
    // elements (the slice local itself is only the 16-byte {ptr,len} pair,
    // whose ptr field points at this backing region). Reuses c1's
    // alloc_local-with-a-synthesized-name temp discipline but with a DISTINCT
    // name prefix (`__arrtmp$`) and a distinct counter so the two temp families
    // never collide (c1's struct temps are `__tmp$N`; these are `__arrtmp$M`).
    // arr_temp_types owns the synthesized fixed-array backing Types so the
    // raw pointers stashed in local_types stay stable for the function's
    // codegen lifetime (mirrors sema's type_store owning synthesized Types).
    // compile_func's count_arr_temps_block pre-counts the total backing bytes
    // so the frame is sized to hold them (mirrors count_struct_temps_block).
    int32_t arr_temp_counter = 0;
    std::vector<std::shared_ptr<Type>> arr_temp_types;
    int32_t alloc_arr_temp(const Type* elem, uint32_t count) {
        std::string name = "__arrtmp$" + std::to_string(arr_temp_counter++);
        auto bt = std::make_shared<Type>(*elem);   // base element type, then wrap as fixed array
        Type t; t.prim = elem->prim; t.array_len = count; t.elem = bt;
        arr_temp_types.push_back(std::make_shared<Type>(std::move(t)));
        return alloc_local(name, arr_temp_types.back().get());
    }
    int32_t arg_temps_base = 0;          // offset of arg-temp area start
    // Chunk c3: compiler-hidden temp frame slots for string-literal inline
    // decryption. When string encryption is on (string_xor_key != 0), a
    // StringLit's plaintext is decrypted INLINE into a stack frame slot at
    // each use site (no __str_decrypt heap native - see the StringLit eval
    // case). The slot is `ceil(baked_len, 8)` bytes (8-aligned to match
    // next_local_off's 8-byte slot discipline) and is reclaimed when the
    // function returns (it's rbp-relative, part of the frame). Reuses c1/c2's
    // alloc_local-with-a-synthesized-name temp discipline with a DISTINCT
    // prefix (`__strtmp$`) and counter so the three temp families never
    // collide. compile_func's count_str_temps_block pre-counts the total
    // backing bytes so the frame is sized to hold them (mirrors the struct/
    // arr temp pre-counts). The Type passed to alloc_local is a fixed array of
    // u8[baked_len] so local_width_bytes reserves the right number of bytes.
    int32_t str_temp_counter = 0;
    std::vector<std::shared_ptr<Type>> str_temp_types;
    // R12 (Fu@801, tree-walker side): does this literal get a per-frame copy?
    // An encrypted literal is always decrypted into its frame buffer. A
    // plaintext (key 0) literal is COPIED into one too: its slice is writable
    // at the language level (`s[0] = x`), and the rodata it would otherwise
    // point at is shared by every call and, once finalized, sits inside the
    // sealed RX code page (a write faulted the host). Only a key-0 literal
    // consumed by the implicit `string` conversion (read once by the native,
    // never visible to the script) keeps the direct rodata pointer.
    static bool string_lit_frame_copy(const StringLit& lit) {
        if (lit.baked_len <= 0) return false;
        if (lit.encrypted && lit.baked_key != 0) return true;
        return !(lit.implicit_to_string && lit.to_string_native_fn);
    }
    // F78 (x86 side): every literal frame copy is charged against the same
    // per-function budget thin_lower uses, so a script cannot build a huge
    // frame out of (default-arg cloned) multi-KB literals.
    int64_t str_temp_bytes = 0;
    int32_t alloc_str_temp(int64_t baked_len) {
        str_temp_bytes += baked_len < 0 ? 0 : baked_len;
        if (baked_len < 0 || str_temp_bytes > MAX_STR_TEMP_BYTES)
            cg_fail("string literals in this function need " + std::to_string(str_temp_bytes) +
                    " bytes of stack copies (limit " + std::to_string(MAX_STR_TEMP_BYTES) +
                    "); use fewer/smaller literals or split the function");
        std::string name = "__strtmp$" + std::to_string(str_temp_counter++);
        auto bt = std::make_shared<Type>(make_prim(Prim::U8));
        Type t; t.prim = Prim::U8; t.array_len = uint32_t(baked_len); t.elem = bt;
        str_temp_types.push_back(std::make_shared<Type>(std::move(t)));
        return alloc_local(name, str_temp_types.back().get());
    }
    // R8 (F87 tree-walker half): X64Emitter::mov_reg_imm64 records the code
    // offset (REX byte) of every LITERAL `mov r64, imm64` in
    // e.imm64_literal_sites (including the emitter's own call_imm64), and
    // compile_tree_walker_ hands that list to the Stage-1 peephole so SmartImm
    // rewrites only at real instruction starts, never at a `48|49 B8..BF`
    // byte pair inside another instruction's displacement / immediate (the
    // legacy byte scan). Relocatable loads (mov_reg_imm64_external, native
    // fixups) are not recorded (and are guarded regions anyway).
    void mov_imm64(Reg dst, int64_t imm) { e.mov_reg_imm64(dst, imm); }
    int32_t frame_size = 0;
    bool makes_calls = false;
    int max_args = 0;
    std::vector<uint8_t> rodata;
    std::string non_serializable_reason;
    // ── Precise GC root scanning (shadow stack) ──────────────────────────
    // Active only when ctx.use_gc_env (the GC heap env backend). The frame
    // reserves a 24-byte GcFrameRecord region (prev/frame_base/map) at
    // gc_rec_off; the prologue links it onto context_t::gc_frame_head, the
    // epilogue unlinks it. gc_map is the compile-time GcFrameMap (the record's
    // `map` field) listing every frame slot holding a GC object pointer; its
    // ADDRESS is baked into the prologue (allocated before the prologue so the
    // address is known), its `offs` are filled during body emission and stable
    // once compile completes. gc_map is moved into the CompiledFn at the end.
    // gc_rec_off / gc_rec_base_off / gc_rec_map_off are the rbp-relative
    // (negative) offsets of the record's three fields.
    std::shared_ptr<gc::GcFrameMap> gc_map;
    std::vector<int32_t> gc_param_home_offs; // GC-ref param home slots unconditionally spilled at entry
    int32_t gc_rec_off = 0;       // record's `prev` field (the record's base addr)
    int32_t gc_rec_base_off = 0;  // record's `frame_base` field
    int32_t gc_rec_map_off = 0;   // record's `map` field
    // Record a frame slot (rbp-relative ABSOLUTE negative offset) that holds a
    // GC object pointer. Called for lambda env_ptr slots + the second word of
    // lambda-valued locals/params + the __env param of a lambda fn. Dedup'd
    // (the same offset may be recorded for the envptr temp + the lambda local
    // that copies it). No-op when precise GC is off (gc_map == nullptr).
    void add_gc_ptr_slot(int32_t off) {
        if (!gc_map) return;
        for (int32_t o : gc_map->offs) if (o == off) return;  // dedup
        gc_map->offs.push_back(off);
    }
    bool gc_active() const { return ctx.use_gc_env; }
    // ---- statement-scoped GC roots (GCV-3) ----
    // Tree-walker parity with thin_lower's stmt_gc_temps / durable_addr(is_gc_root).
    // The tree-walker parks interior addresses and GC pointer values on the native
    // stack (spills, pushes, the call-operand stash), which the precise collector
    // does not scan, and interior pointers are never roots. So the OWNER object /
    // the parked *T value is mirrored into a pooled rbp slot registered with
    // add_gc_ptr_slot, held for the statement and zeroed at its end. The heap is
    // non-moving, so the parked interior address stays valid while the owner is
    // rooted. Emitted only when a collecting sub-expression follows the park
    // (expr_may_collect), so call-free hot paths are unchanged, and only when
    // gc_active() && gc_map (GC-off code is byte-identical).
    //  gc_root_free  - pooled rooted slots (already registered in gc_map)
    //  stmt_gc_roots - slots held by the statements being emitted
    //  gc_hold       - the place being resolved is held across a collecting
    //                  evaluation: emit_place_impl roots each GC owner it derefs
    //                  (propagated only down a ViewExpr base chain; see eval())
    std::vector<int32_t> gc_root_free;
    std::vector<int32_t> gc_root_all;
    std::vector<int32_t> stmt_gc_roots;
    bool gc_hold = false;
    struct HoldScope {
        CG& cg; bool saved;
        HoldScope(CG& c, bool v) : cg(c), saved(c.gc_hold) { c.gc_hold = v; }
        ~HoldScope() { cg.gc_hold = saved; }
    };
    int32_t acquire_gc_root() {
        int32_t off;
        if (!gc_root_free.empty()) { off = gc_root_free.back(); gc_root_free.pop_back(); }
        else { off = alloc_local("__gcroot$" + std::to_string(temp_counter++), &type_i64()); add_gc_ptr_slot(off); gc_root_all.push_back(off); }
        stmt_gc_roots.push_back(off);
        return off;
    }
    int32_t root_reg_slot(Reg r) {
        if (!gc_active() || !gc_map) return 0;
        const int32_t off = acquire_gc_root();
        e.store_reg_mem(Reg::rbp, off, r);
        return off;
    }
    void root_reg(Reg r) { (void)root_reg_slot(r); }
    void flush_stmt_gc_roots(size_t mark, bool release) {
        if (stmt_gc_roots.size() <= mark) return;
        mov_imm64(Reg::r11, 0);
        for (size_t i = mark; i < stmt_gc_roots.size(); ++i) e.store_reg_mem(Reg::rbp, stmt_gc_roots[i], Reg::r11);
        if (!release) return;
        for (size_t i = mark; i < stmt_gc_roots.size(); ++i) gc_root_free.push_back(stmt_gc_roots[i]);
        stmt_gc_roots.resize(mark);
    }
    bool expr_may_collect(const Expr& x) const {
        bool found = false;
        AstVisitor v;
        v.ef = [&](const Expr& n) {
            if (found) return;
            if (auto* c = ast_as<const CallExpr*>(&n)) {
                if (c->elided) return;
                if (c->is_native && ctx.natives && !c->native_binding_name.empty()) {
                    auto it = ctx.natives->find(c->native_binding_name);
                    if (it != ctx.natives->end() && it->second.no_gc) return;
                }
                found = true;
                return;
            }
            if (auto* b = ast_as<const BinExpr*>(&n)) { if (b->is_overload) found = true; return; }
            if (auto* s = ast_as<const StringLit*>(&n)) { if (s->implicit_to_string) found = true; return; }
            if (ast_as<const IntLit*>(&n) || ast_as<const FloatLit*>(&n) || ast_as<const BoolLit*>(&n) ||
                ast_as<const NullLit*>(&n) || ast_as<const Ident*>(&n) || ast_as<const UnaryExpr*>(&n) ||
                ast_as<const CastExpr*>(&n) || ast_as<const TernaryExpr*>(&n) || ast_as<const AssignExpr*>(&n) ||
                ast_as<const IndexExpr*>(&n) || ast_as<const FieldExpr*>(&n) || ast_as<const ViewExpr*>(&n) ||
                ast_as<const DerefExpr*>(&n) || ast_as<const SizeofExpr*>(&n) || ast_as<const OffsetofExpr*>(&n) ||
                ast_as<const EnumAccessExpr*>(&n) || ast_as<const FnHandleExpr*>(&n) ||
                ast_as<const StructLit*>(&n) || ast_as<const ArrayLit*>(&n)) return;
            found = true;   // NewExpr, LambdaExpr, anything unknown
        };
        v.expr(x);
        return found;
    }
    void root_gc_words_at(Reg base, int32_t off, const Type* t) {
        if (!gc_active() || !gc_map || !t) return;
        std::vector<int32_t> w;
        collect_gc_ref_offsets(t, 0, ctx.structs, w);
        for (int32_t o : w) { e.load_reg_mem(Reg::r11, base, off + o); e.store_reg_mem(Reg::rbp, acquire_gc_root(), Reg::r11); }
    }
    // #20 lambda capture map (set when compiling a synthetic lambda fn):
    // capture name -> (byte offset within env, type, by_ref). The env_ptr is
    // the __env param (params[0]), whose frame slot is in `locals["__env"]`.
    // The Ident eval loads a capture as: load env_ptr from [rbp+__env_off],
    // then load the value at [env_ptr + offset]. A by_ref capture's env slot
    // holds a POINTER to the captured variable's storage (not a copy), so the
    // read is a DOUBLE dereference (load ptr from [env_ptr+offset], then load
    // value from [ptr]) and a write stores THROUGH the pointer.
    bool compiling_lambda = false;
    struct CaptureInfo { int32_t offset; const Type* ty; bool by_ref; };
    std::unordered_map<std::string, CaptureInfo> lambda_captures;
    // Tier 3 GC by-ref shared mutable cells: names of locals/params in THIS
    // function whose frame slot holds a GC cell pointer (`cell_ptr`, 8 bytes)
    // instead of the value directly (active only when gc_active()).
    std::unordered_set<std::string> byref_cell_locals;
    int32_t lambda_env_off = 0;  // frame slot offset of the __env param
    struct PendingNative {
        CompiledNativeBinding binding;
        void* target = nullptr; // JIT-only; never serialized
    };
    std::vector<PendingNative> pending_natives;

    // GA-DIAG-04: pc -> (line, col) table, only under --debug
    // (CodeGenCtx::debug_trap_locs); null keeps release output untouched.
    std::shared_ptr<FnDebugLocs> dbg;
    Loc dbg_cur{0, 0};
    // Notes a node's loc on entry and re-notes the enclosing node's loc on exit,
    // so code emitted after a child (e.g. the bounds check after the index) is
    // attributed to the parent, matching ThinIR lowering.
    struct DbgLocScope {
        CG& cg; Loc saved;
        DbgLocScope(CG& c, Loc l) : cg(c), saved(c.dbg_cur) {
            if (cg.dbg && l.line != 0) {
                cg.dbg_cur = l;
                cg.dbg->note(uint32_t(cg.e.code.size()), l.line, l.col);
            }
        }
        ~DbgLocScope() {
            cg.dbg_cur = saved;
            if (cg.dbg) cg.dbg->note(uint32_t(cg.e.code.size()), saved.line, saved.col);
        }
        DbgLocScope(const DbgLocScope&) = delete;
        DbgLocScope& operator=(const DbgLocScope&) = delete;
    };
    // Bounds-check / div / overflow / slice-range operands for the capture call.
    struct TrapOps {
        Reg idx; bool len_imm; Reg len; int64_t len_v;
        TrapOpMode mode = TrapOpMode::Pair;
        Reg op2 = Reg::rax;
    };

    CG(const CodeGenCtx& c, const FuncDecl& fn) : ctx(c), f(fn) {
        enable_local_regalloc = c.enable_local_regalloc;
        if (c.debug_trap_locs) {
            dbg = std::make_shared<FnDebugLocs>();
            dbg->fn = fn.ns.empty() ? fn.name : fn.ns + "::" + fn.name;
            dbg->smap = c.debug_source_map;
        }
    }

    void emit_native(Reg dst, void* ptr, const std::string& name,
                     const Type* ret, const std::vector<Type>* params,
                     const char* feature) {
        if (name.empty() || !ret || !params) {
            if (non_serializable_reason.empty()) non_serializable_reason = std::string(feature) + " has no complete symbolic NativeSig binding";
            mov_imm64(dst, int64_t(ptr));
            return;
        }
        e.mov_reg_native(dst, name);
        PendingNative pending;
        pending.binding.code_offset = e.native_fixups().back().code_offset;
        pending.binding.name = name;
        pending.binding.ret = *ret;
        pending.binding.params = *params;
        pending.target = ptr;
        pending_natives.push_back(std::move(pending));
    }
    const NativeSig* native_named(const std::string& name) const {
        if (!ctx.natives || name.empty()) return nullptr;
        auto it = ctx.natives->find(name);
        return it == ctx.natives->end() ? nullptr : &it->second;
    }
    uint32_t append_rodata(const uint8_t* data, size_t size) {
        uint32_t off = uint32_t(rodata.size());
        rodata.insert(rodata.end(), data, data + size);
        return off;
    }

    // F32 (defence in depth, mirrors sema's is_registered_struct): a
    // by-value script struct type is always prim=Void; an opaque native
    // handle (`string`, `vec3`, ...) is prim=I64 with a struct_name. Classify
    // by BOTH, so a handle never takes the by-value struct convention, size
    // or field layout whatever struct names a script declares. Every struct
    // classification in this file goes through this one predicate.
    static bool is_struct_value_type(const Type* t, const StructLayoutTable* structs) {
        return t && structs && t->prim == Prim::Void && !t->is_slice && !t->is_lambda &&
               t->array_len == 0 && !t->struct_name.empty() && structs->count(t->struct_name) != 0;
    }
    // Script-ABI by-value aggregate: a registered struct or a fixed array T[N].
    // Native calls (CallNative) continue to use is_struct_value_type strictly.
    static bool is_by_value_agg_type(const Type* t, const StructLayoutTable* structs) {
        return is_struct_value_type(t, structs) || (t && t->array_len > 0 && !t->is_slice && !t->is_lambda);
    }
    // Exact byte width of an Ember-layout value. Struct fields are tightly
    // packed and fixed arrays recurse through their element type, so neither
    // may fall back to the scalar default merely because it is nested.
    static int32_t value_bytes(const Type* t, const StructLayoutTable* structs) {
        if (!t) return 8;
        if (t->is_slice) return 16;
        if (t->is_lambda) return 16;            // {fn_slot, env_ptr} (#20)
        if (t->array_len > 0)
            return int32_t(t->array_len) * value_bytes(t->elem.get(), structs);
        if (is_struct_value_type(t, structs)) {
            auto it = structs->find(t->struct_name);
            if (it != structs->end()) return it->second.size;
        }
        switch (t->prim) {
        case Prim::Bool: case Prim::I8: case Prim::U8: return 1;
        case Prim::I16: case Prim::U16: return 2;
        case Prim::I32: case Prim::U32: case Prim::F32: return 4;
        default: return 8; // I64/U64/F64 and opaque handle types
        }
    }

    // Local scalar slots remain word-sized; aggregates use their exact,
    // recursively computed Ember extent.
    static int32_t local_width_bytes(const Type* t, const StructLayoutTable* structs) {
        if (t && (t->is_slice || t->is_lambda || t->array_len > 0 ||
                  is_struct_value_type(t, structs)))
            return value_bytes(t, structs);
        return 8;
    }

    // number of 8-byte "words" a call-site operand (or param) occupies in
    // ember's private calling convention: 1 for a scalar/float/handle, 2 for
    // a slice ({ptr,len}), ceil(size/8) for a registered struct passed by
    // value (sema restricts such an argument to a bare local Ident - see
    // check_struct_arg_shape - so codegen always has a source address to
    // copy the words from, never an arbitrary expression to evaluate).
    static int32_t words_for_type(const Type* t, const StructLayoutTable* structs) {
        if (t && t->is_slice) return 2;
        if (t && t->is_lambda) return 2;        // {fn_slot, env_ptr} (#20)
        if (is_by_value_agg_type(t, structs)) {
            return (value_bytes(t, structs) + 7) / 8;
        }
        return 1;
    }

    // Copy exactly `total_bytes` from [src_base+src_off] to [dst_base+dst_off]
    // via rax, in 8/4/2/1-byte chunks (never a blind "N full 8-byte words"
    // copy). Used for every struct-by-value memory-to-memory copy (call-site
    // argument stashing, struct-returning-call forwarding, return-value
    // writes). A struct's byte size is frequently NOT a multiple of 8 (e.g.
    // Mixed: i64+f32+u8+bool = 14 bytes; words_for_type rounds that up to 2
    // words = 16 bytes for register/stack-slot PLACEMENT purposes only). A
    // naive word-granularity copy reads/writes up to 7 bytes past the
    // struct's true extent on both ends. Confirmed harmful in practice: when
    // such a struct is a function's first local or param, that overrun lands
    // on the function's own saved rbp, corrupting it - the callee's epilogue
    // then pops a bad frame pointer, so every rbp-relative access after the
    // corrupted call returns (in the caller) goes to the wrong address, only
    // crashing well after the actual corruption happened.
    void copy_bytes(Reg dst_base, int32_t dst_off, Reg src_base, int32_t src_off, int32_t total_bytes) {
        int32_t done = 0;
        while (done < total_bytes) {
            int32_t remaining = total_bytes - done;
            int chunk = remaining >= 8 ? 8 : remaining >= 4 ? 4 : remaining >= 2 ? 2 : 1;
            e.load_elem_to_rax(src_base, src_off + done, chunk, false);
            e.store_rax_elem(dst_base, dst_off + done, chunk);
            done += chunk;
        }
    }
    // Dynamic byte copy: r9 = dst, r10 = src, r8 = byte count (0..MAX).
    // Uses only rax, r8, r9, r10 (preserves rbp, rsp, r14 and callee-saved regs).
    void emit_copy_dyn_bytes() {
        Label loop8 = e.alloc_label(), loop1 = e.alloc_label(), done = e.alloc_label();
        e.bind(loop8);
        e.cmp_reg_imm32(Reg::r8, 8);
        e.jcc(Cond::b, loop1);
        e.load_reg_mem(Reg::rax, Reg::r10, 0);
        e.store_reg_mem(Reg::r9, 0, Reg::rax);
        e.add_reg_imm32(Reg::r10, 8);
        e.add_reg_imm32(Reg::r9, 8);
        e.sub_reg_imm32(Reg::r8, 8);
        e.jmp(loop8);
        e.bind(loop1);
        e.cmp_reg_imm32(Reg::r8, 0);
        e.jcc(Cond::e, done);
        e.load_elem_to_rax(Reg::r10, 0, 1, false);
        e.store_rax_elem(Reg::r9, 0, 1);
        e.add_reg_imm32(Reg::r10, 1);
        e.add_reg_imm32(Reg::r9, 1);
        e.sub_reg_imm32(Reg::r8, 1);
        e.jmp(loop1);
        e.bind(done);
    }
    int32_t alloc_raw_bytes(int32_t bytes) {
        int32_t width = (bytes + 7) & ~7;
        if (width <= 0) width = 8;
        if (int64_t(next_local_off) + int64_t(width) + 64 > MAX_FRAME_BYTES)
            cg_fail("stack frame exceeds the " + std::to_string(MAX_FRAME_BYTES) +
                    "-byte limit for one function (locals + compiler temporaries); split the function");
        next_local_off += width;
        return -next_local_off;
    }
    bool is_payload_enum_ty(const Type* t) const {
        return t && is_registered_struct_ty(t) &&
               ctx.structs->at(t->struct_name).is_payload_enum;
    }
    // Write rax's low `nbytes` to [base+off], chunked - used when a struct
    // word's value is already in rax (e.g. moved out of an arg register)
    // rather than sourced from memory, so copy_bytes' load side doesn't fit.
    // store_rax_elem always writes rax's LOW `chunk` bytes, so after each
    // chunk (except the last) rax must be shifted right to bring the next
    // unwritten bytes down to the low end - clobbers rax (fine: every call
    // site reloads it fresh before use).
    void store_rax_bytes(Reg base, int32_t off, int32_t nbytes) {
        int32_t done = 0;
        while (done < nbytes) {
            int chunk = nbytes - done >= 4 ? 4 : nbytes - done >= 2 ? 2 : 1;
            e.store_rax_elem(base, off + done, chunk);
            done += chunk;
            if (done < nbytes) e.shr_reg_imm8(Reg::rax, uint8_t(chunk * 8));
        }
    }

    // Runtime array/slice bounds check (Part 1 of the bounds-checking work -
    // see IndexExpr's load path and AssignExpr's IndexExpr-target store path
    // below, both of which call this). `idx_reg` holds the already-evaluated
    // index (a full 64-bit value, sign-extended per this codegen's normal
    // int convention). `len_reg` overload compares against a runtime length
    // already sitting in a register (a slice's rdx, per the ABI comments
    // throughout this file); the imm overload compares against a compile-
    // time-known length (a fixed array's N).
    //
    // Comparison strategy: a single UNSIGNED compare (`jb`, "jump if
    // idx < len as unsigned" to the in-bounds continuation) catches BOTH a
    // too-large index AND a negative one in one shot - a negative int64
    // index reinterpreted as unsigned is enormous (e.g. -1 ->
    // 0xFFFFFFFFFFFFFFFF), so it's always >= any real length without
    // needing a separate `idx < 0` check.
    //
    // On failure: trap via `ud2` (raises #UD -> EXCEPTION_ILLEGAL_
    // INSTRUCTION), NOT the semantically-closer EXCEPTION_ARRAY_BOUNDS_
    // EXCEEDED. This needs explaining:
    //
    // x86's `BOUND` instruction (opcode 0x62) is the one hardware
    // instruction that raises #BR/EXCEPTION_ARRAY_BOUNDS_EXCEEDED directly -
    // but it is NOT encodable at all in 64-bit long mode (that opcode byte
    // was repurposed as a VEX-prefix escape for AVX), so there is no
    // hardware instruction this JIT can emit that raises that code.
    //
    // The alternative - a host-provided native (codegen calls a host
    // function by absolute address) that calls Win32 RaiseException(EXCEPTION_ARRAY_BOUNDS_EXCEEDED, ...) - was
    // tried first and empirically confirmed UNRELIABLE from this JIT:
    // RaiseException's dispatch goes through the real Windows SEH machinery
    // (RtlDispatchException / stack unwinding), which expects every frame on
    // the call stack to have registered .pdata/.xdata unwind metadata; this
    // JIT's code has none (it's raw bytes in an exec-memory page, never
    // registered with RtlAddFunctionTable). In testing, calling that native
    // from JIT'd code intermittently hard-crashed the WHOLE PROCESS instead
    // of being caught by ScriptCrashVeh's VEH - reproducibly flipping from
    // "works" to "process-terminating crash that bypasses the guard
    // entirely" based on incidental, unrelated frame-size/stack-layout
    // changes elsewhere in the same function (verified directly: adding an
    // unrelated unused local elsewhere in the same script was enough to flip
    // the outcome). That's strictly worse than the thing this whole task is
    // trying to fix (an uncaught crash), so it was abandoned.
    //
    // `ud2` has none of these problems: it's a pure CPU decode-time trap
    // (#UD) with no memory access, no register requirements, no stack
    // alignment requirements, and no dependency on unwind metadata for
    // dispatch - the OS's hardware-exception delivery path (the SAME path
    // EXCEPTION_ACCESS_VIOLATION/EXCEPTION_INT_DIVIDE_BY_ZERO already use
    // successfully from this exact JIT, per the pre-existing div-by-zero
    // trap) doesn't need to unwind anything to deliver a first-chance
    // exception to the VEH. It's also already a codebase-proven pattern
    // (emit_cpuid_gate's trap, above) and already a handled/caught code in
    // ScriptCrashVeh (EXCEPTION_ILLEGAL_INSTRUCTION). The user-visible
    // result is a graceful "RUNTIME: illegal instruction" trap rather than
    // "RUNTIME: array bounds exceeded" - a less specific description, but a
    // script-crashing bounds violation either way, with the process staying
    // alive exactly as required.
    void emit_bounds_check_reg(Reg idx_reg, Reg len_reg, bool report_ops = true, const TrapOps* override_ops = nullptr) {
        e.cmp_reg_reg(idx_reg, len_reg); // sets flags from idx-len
        Label ok = e.alloc_label();
        e.jcc(Cond::b, ok); // idx < len (unsigned) -> in bounds, continue
        { TrapOps o{idx_reg, false, len_reg, 0};
          emit_trap(int(TrapReason::BoundsCheck), "bounds check: index out of range",
                    override_ops ? override_ops : (report_ops ? &o : nullptr)); }
        e.bind(ok);
    }
    // Same idea, but against a compile-time-known length (a fixed array's N).
    void emit_bounds_check_imm(Reg idx_reg, int64_t len) {
        // cmp_reg_imm32 sign-extends its imm32, but the branch below reads
        // the unsigned Cond::b relation over the raw bit patterns - same
        // reasoning as the register overload above: a fixed array's length
        // is always a small non-negative value that fits in imm32 (array
        // sizes are bounded by frame layout arithmetic elsewhere in this
        // file), so idx (unsigned) >= len is exactly "out of range,
        // including negative idx".
        e.cmp_reg_imm32(idx_reg, int32_t(len));
        Label ok = e.alloc_label();
        e.jcc(Cond::b, ok);
        { TrapOps o{idx_reg, true, Reg::rax, len};
          emit_trap(int(TrapReason::BoundsCheck), "bounds check: index out of range", &o); }
        e.bind(ok);
    }

    // --- v0.4 unified trap surface (docs/spec/SAFETY_AND_SANDBOX.md §2-§4, REDSHELL V7) ---
    // Emit a trap call. If ctx.trap_stub is set, calls it via Win64 ABI:
    //   rcx = ctx.trap_ctx (context_t*), edx = reason (TrapReason), r8 = detail (const char*)
    // The stub longjmps to the checkpoint (never returns). If trap_stub is null,
    // falls back to ud2 (pre-v0.4 behavior — backward compatible, process death
    // unless the host installed a VEH). `detail` is baked as a rodata imm64
    // (a string literal's address) or null.
    //
    // Caller must preserve rax/any live value-register across this: traps never
    // return when a stub is set (longjmp), so live values are irrelevant; when
    // the stub is null the ud2 kills the process, also irrelevant. So we can
    // freely clobber rax/rcx/rdx/r8 here.
    void emit_trap(int reason_ord, const char* detail, const TrapOps* ops = nullptr) {
        if (ctx.trap_stub) {
            if (non_serializable_reason.empty())
                non_serializable_reason = "trap stub/context/detail pointers require a host runtime binding";
            // Emitter invariant: rsp must be 16-byte aligned immediately
            // before every Win64 call.  Reserve exactly the mandatory 32-byte
            // shadow space plus only the padding required by the tracked
            // parity (normally 0; 8 while a temporary value is pushed).
            const int32_t frame_need = (ops && trap_op_mode_is_ex(ops->mode)) ? 48 : 32;
            const int32_t call_frame = e.win64_call_frame_size(frame_need);
            e.sub_reg_imm32(Reg::rsp, call_frame);
            // GA-DIAG-04: under --debug, record the trap site (and operands)
            // before the unchanged stub sequence below.
            if (dbg) {
                const bool is_ex = ops && trap_op_mode_is_ex(ops->mode);
                const void* cap = is_ex
                    ? debug_trap_capture_ex_fn(TrapCaptureAbi::Win64)
                    : debug_trap_capture_fn(TrapCaptureAbi::Win64, ops != nullptr);
                if (cap) {
                    if (ops) {
                        auto staging = [](Reg r) { return r == Reg::r10 || r == Reg::r11; };
                        if (staging(ops->idx) || (!ops->len_imm && ops->mode != TrapOpMode::Single && staging(ops->len)) ||
                            (ops->mode == TrapOpMode::Triple && staging(ops->op2)))
                            throw std::logic_error("emit_trap: trap operand lives in a capture staging register");
                        if (ops->mode == TrapOpMode::Triple) e.store_reg_mem(Reg::rsp, 32, ops->op2);
                        e.mov_reg_reg(Reg::r10, ops->idx);
                        if (ops->mode == TrapOpMode::Single) mov_imm64(Reg::r11, 0);
                        else if (ops->len_imm)               mov_imm64(Reg::r11, ops->len_v);
                        else                                 e.mov_reg_reg(Reg::r11, ops->len);
                        if (is_ex) {
                            if (ops->mode != TrapOpMode::Triple) { mov_imm64(Reg::rax, 0); e.store_reg_mem(Reg::rsp, 32, Reg::rax); }
                            mov_imm64(Reg::rax, int64_t(ops->mode));
                            e.store_reg_mem(Reg::rsp, 40, Reg::rax);
                        }
                    }
                    if (ctx.use_context_reg) e.mov_reg_reg(Reg::rcx, Reg::r14);
                    else                     mov_imm64(Reg::rcx, int64_t(ctx.trap_ctx));
                    e.mov_reg_reg(Reg::rdx, Reg::rbp);
                    if (ops) { e.mov_reg_reg(Reg::r8, Reg::r10); e.mov_reg_reg(Reg::r9, Reg::r11); }
                    mov_imm64(Reg::rax, int64_t(reinterpret_cast<uintptr_t>(cap)));
                    e.require_win64_call_alignment();
                    e.call_reg(Reg::rax);
                }
            }
            // rcx = context_t* (the trap stub's first arg). B1: from r14 (the per-call
            // context register) when use_context_reg; else the baked imm64 ptr.
            if (ctx.use_context_reg) e.mov_reg_reg(Reg::rcx, Reg::r14);
            else                     mov_imm64(Reg::rcx, int64_t(ctx.trap_ctx));
            mov_imm64(Reg::rdx, int64_t(reason_ord));
            mov_imm64(Reg::r8,  int64_t(reinterpret_cast<uintptr_t>(detail)));
            mov_imm64(Reg::rax, int64_t(ctx.trap_stub));
            e.require_win64_call_alignment();
            e.call_reg(Reg::rax);
            // F163: the stub must never return (context.hpp TrapStub
            // contract). If a faulty host stub does return, fail CLOSED with
            // ud2 (#UD) instead of falling through into the guarded access
            // (an unchecked OOB store / unbounded loop / wild call). Mirrors
            // the ARM64 emitter's `udf` after the stub call.
            e.byte(0x0F); e.byte(0x0B);  // ud2
            // Dead bytes, kept only so the emitter's LINEAR rsp-parity tracker
            // stays balanced for the code that follows the trap block.
            e.add_reg_imm32(Reg::rsp, call_frame);
        } else {
            e.byte(0x0F); e.byte(0x0B); // ud2 (raises #UD, pre-v0.4 trap)
        }
    }

    // v0.4/M4 instruction budget (docs/spec/SAFETY_AND_SANDBOX.md §3). Emitted at
    // function entry and preserved at loop back-edges, gated by
    // ctx.emit_budget_checks + ctx.budget_ptr. Zero emitted when off.
    //   load budget; require budget > 0 and budget > body_cost
    //   subtract/store on the sufficient path; otherwise trap
    // This pre-check form cannot wrap a negative counter positive.
    // body_cost is a coarse recursive statement count (the spec's "how much
    // work happened" proxy — not cycle-accurate). A bare block floors at 1.
    // x64 `sub r/m64, imm32` sign-extends its immediate, so never cast a large
    // legal estimator result directly: clamp to the largest positive imm32.
    void emit_budget_check(int64_t body_cost, const char* detail) {
        if (!ctx.emit_budget_checks || body_cost <= 0) return;
        const int32_t encoded_cost = body_cost > std::numeric_limits<int32_t>::max()
            ? std::numeric_limits<int32_t>::max() : int32_t(body_cost);
        if (!ctx.use_context_reg && !ctx.budget_ptr) return;  // baked mode needs a ptr
        if (!ctx.use_context_reg && non_serializable_reason.empty())
            non_serializable_reason = "instruction-budget storage is process-local";
        // A plain signed sub can wrap INT64_MIN..INT64_MAX and make an
        // exhausted negative budget appear positive. Compare first, then
        // subtract only on the sufficient-budget path. `budget > cost` keeps
        // the documented strict-positive post-charge rule (budget == cost
        // traps rather than continuing at zero).
        if (ctx.use_context_reg) {
            e.load_reg_mem(Reg::r10, Reg::r14, context_offsets::budget());
        } else {
            mov_imm64(Reg::r11, int64_t(ctx.budget_ptr));
            e.load_reg_mem(Reg::r10, Reg::r11, 0);
        }
        e.cmp_reg_imm32(Reg::r10, 0);
        Label cont = e.alloc_label();
        Label trap = e.alloc_label();
        e.jcc(Cond::le, trap);
        e.cmp_reg_imm32(Reg::r10, encoded_cost);
        e.jcc(Cond::be, trap);              // unsigned <= after positivity check
        e.sub_reg_imm32(Reg::r10, encoded_cost);
        if (ctx.use_context_reg)
            e.store_reg_mem(Reg::r14, context_offsets::budget(), Reg::r10);
        else
            e.store_reg_mem(Reg::r11, 0, Reg::r10);
        e.jmp(cont);
        e.bind(trap);
        emit_trap(int(TrapReason::BudgetExceeded), detail);
        e.bind(cont);
    }

    // Reach-aware recursive function/block cost: counts statements PLUS the
    // emitted work they reach (expression nodes, native-call setup + arg
    // marshalling, aggregate byte copies, switch compares, for init/step).
    // Trusted native body execution time is intentionally OUTSIDE the unit
    // (a single nap() under budget is intended, not a counter-example) - only
    // the JIT call-site setup is charged. Floors at 1 and saturates at the
    // positive imm32 consumed by emit_budget_check (never wrap negative).
    int64_t block_cost(const Block& b);
    // R5 (F109/F77 parity): the back-edge charge of a while / do-while / for
    // latch - body + (1 + cond) + step - identical to
    // ThinLowerer::loop_latch_cost, so both backends meter a loop the same.
    int64_t loop_latch_cost(const Block& body, const Expr* cond, const Expr* step) {
        int64_t n = block_cost(body);
        if (cond) n = cost_add(n, cost_add(1, expr_cost(*cond)));
        if (step) n = cost_add(n, expr_cost(*step));
        return n;
    }
    int64_t stmt_cost(const Stmt& s);
    // RC21(a) (budget mirror of ThinLowerer): expr_cost charges every by-value
    // struct / fixed-array typed node its copy size on top of the node cost
    // (expr_cost_node); a slice for-each charges the per-iteration element
    // copy (foreach_elem_cost).
    int64_t expr_cost(const Expr& e);
    int64_t expr_cost_node(const Expr& e);
    int64_t base_cost(const Expr& b);   // GA-PERF-07, see CG::base_cost
    int64_t foreach_elem_cost(const ForEachStmt& fe);

    // v0.4/M4 combined call-depth guard (docs/spec/SAFETY_AND_SANDBOX.md §4). Emitted
    // for every script-issued script or native call. Native re-entry therefore
    // remains nested while the earlier native invocation is active.
    // Zero emitted when off. Pairs with emit_depth_leave() after the call.
    //   load depth/max; require depth >= 0 and depth < max-1
    //   increment/store only on the valid path; otherwise trap
    //   <the call>
    //   ... emit_depth_leave() after the call returns: dec dword [rax]
    void emit_depth_check() {
        if (!ctx.emit_depth_checks) return;
        if (!ctx.use_context_reg && !ctx.depth_ptr) return;
        if (!ctx.use_context_reg && non_serializable_reason.empty())
            non_serializable_reason = "call-depth storage is process-local";
        // Compare before incrementing so a corrupted INT32_MAX depth cannot
        // wrap negative and bypass the signed limit check. Require current
        // depth < max-1, equivalent to the historical ++depth < max rule.
        if (ctx.use_context_reg) {
            e.load_reg_mem32(Reg::r10, Reg::r14, context_offsets::depth());
            e.load_reg_mem32(Reg::rax, Reg::r14, context_offsets::max_depth());
        } else {
            mov_imm64(Reg::r11, int64_t(ctx.depth_ptr));
            e.load_reg_mem32(Reg::r10, Reg::r11, 0);
            mov_imm64(Reg::rax, int64_t(ctx.max_call_depth));
        }
        e.sub_reg_imm32(Reg::rax, 1);
        e.cmp_reg_imm32(Reg::r10, 0);
        Label ok = e.alloc_label();
        Label trap = e.alloc_label();
        e.jcc(Cond::l, trap);               // corrupted negative depth
        e.cmp_reg_reg(Reg::r10, Reg::rax);
        e.jcc(Cond::l, ok);
        e.jmp(trap);
        e.bind(ok);
        e.add_reg_imm32(Reg::r10, 1);
        if (ctx.use_context_reg)
            e.store_reg_mem32(Reg::r14, context_offsets::depth(), Reg::r10);
        else
            e.store_reg_mem32(Reg::r11, 0, Reg::r10);
        Label after = e.alloc_label();
        e.jmp(after);
        e.bind(trap);
        emit_trap(int(TrapReason::StackOverflow), "stack overflow: call depth exceeded");
        e.bind(after);
    }
    void emit_depth_leave() {
        if (!ctx.emit_depth_checks) return;
        if (!ctx.use_context_reg && !ctx.depth_ptr) return;
        if (ctx.use_context_reg) {
            // After the call, rax HOLDS THE RESULT — must not clobber it. r14 is
            // the callee-saved context reg (preserved across the call), use it.
            // dec r/m = FF /1 (modrm.reg=1). rm=r14(low3=6, REX.B). modrm(10,001,110)=0x8E.
            e.byte(0x41); e.byte(0xFF); e.byte(0x8E); e.imm32(context_offsets::depth());
        } else {
            // Use r10 (caller-saved scratch, not a return/arg reg) for the ptr load.
            mov_imm64(Reg::r10, int64_t(ctx.depth_ptr));
            // F132: FF /1 with REX.B only (41 FF 0A) = dec DWORD ptr [r10].
            // REX.W (49) would make it a qword RMW that borrows into the
            // adjacent int32 max_call_depth (or past a standalone int32).
            e.byte(0x41); e.byte(0xFF); e.byte(0x0A);  // dec dword ptr [r10]
        }
    }
    // All script-issued native paths use this wrapper, including ordinary
    // calls, hidden-pointer struct returns, overloads, and string helpers.
    // The check precedes target materialization because baked-pointer depth
    // checks use rax as scratch; leave preserves integer and SSE returns.
    void emit_counted_native_call(void* ptr, const std::string& name,
                                  const Type* ret, const std::vector<Type>* params,
                                  const char* feature) {
        emit_depth_check();
        emit_native(Reg::rax, ptr, name, ret, params, feature);
        e.require_win64_call_alignment();   // F73: never call a native misaligned
        e.call_reg(Reg::rax);
        emit_depth_leave();
    }
    // F73: every call-frame reservation is sized from the emitter's tracked
    // rsp parity (padding lands at the TOP of the reservation, so rsp-relative
    // stash / shadow / outgoing offsets are unchanged) and every call asserts
    // the Win64 16-byte invariant. A push or 8-byte temporary live across the
    // call therefore no longer misaligns the callee (or its whole subtree).
    int32_t call_frame(int32_t min_bytes) const { return e.win64_call_frame_size(min_bytes); }
    void aligned_call_reg(Reg r) { e.require_win64_call_alignment(); e.call_reg(r); }
    void aligned_call_mem(Reg b, int32_t d) { e.require_win64_call_alignment(); e.call_mem(b, d); }
    // Fail-closed internal compile error: compile_impl_ turns the exception
    // into a structured compile failure (empty CompiledFn), never a silently
    // wrong executable.
    [[noreturn]] static void cg_fail(const std::string& why) {
        throw std::runtime_error("x86 tree-walker: " + why);
    }
    void emit_counted_named_native(void* ptr, const std::string& name, const char* feature) {
        const NativeSig* sig = native_named(name);
        emit_counted_native_call(ptr, name, sig ? &sig->ret : nullptr,
                                 sig ? &sig->params : nullptr, feature);
    }

    // v1.0 Tier 2 REDSHELL guard #6 (docs/planning/plan_FUNCTION_REFS.md §5.2): validate that
    // the i64 in rax is a registered script-fn slot before it's used as a
    // dispatch-table index. Two checks, both before any arg-stash clobber of
    // rcx/rdx/r8/r9 (the guard runs BEFORE the stash; rcx + r11 are its scratch):
    //   1. Range: cmp rax, slot_count; jae .trap  (unsigned — a negative handle
    //      reinterprets as huge and fails range, same one-shot trick as bounds check).
    //   2. Bit test: bt [allowlist + (handle>>3)], (handle&7); jnc .trap  — only
    //      slots whose bit is set pass.
    // .trap is bound BEFORE emit_trap so the fall-through (valid handle) reaches
    // the dispatch, matching emit_cpuid_gate's pattern. rax SURVIVES (scratch is
    // rcx + r11 only). F179: when NO allowlist is configured (fn_slot_count /
    // fn_allowlist_base 0) nothing is emitted and the indirect call that
    // follows is UNGUARDED (fail-open); hosts compiling untrusted code must
    // set fn_allowlist_base / fn_slot_count (CodeGenCtx, build_fn_allowlist).
    // allow_cross=false (F74): the lambda-call path. A lambda slot word is
    // only ever produced by a same-module LambdaExpr, so a bit-63 value there
    // is always a type confusion; it must hit the intra range check and trap
    // rather than skip to a dispatch that has no cross-module validation.
    void emit_call_target_guard(bool allow_cross = true) {
        // F179: no allowlist configured -> the indirect call is emitted
        // UNGUARDED (fail-open). See the comment above.
        if (ctx.fn_slot_count <= 0 || ctx.fn_allowlist_base == 0) return;
        if (non_serializable_reason.empty())
            non_serializable_reason = "function-reference allowlist storage is process-local";
        Label trap = e.alloc_label();
        // v1.0 Tier 2 cross-module handles: if the per-module records table is
        // configured, a handle with bit 63 set is a cross-module handle — it is
        // NOT validated here (this is the INTRA-module allowlist). The cross-
        // module validation + dispatch happens at the call site
        // (emit_cross_module_indirect_dispatch, below) which reads the target
        // module's own allowlist from the records table. Skip the intra range /
        // bit checks for a cross-module handle so a valid `&mod::fn` (a huge
        // value with bit 63 set) does not wrongly fail THIS module's range check.
        // When the records table is NOT configured (cross-module handles
        // unsupported), no bit-63 test is emitted — a cross-module handle (huge)
        // fails the intra range check below and traps, which is correct (no
        // valid cross-module handles exist in a module that did not wire the
        // records table). `bt rax, 63` sets CF=bit63; jc (Cond::b) -> cross.
        const bool cross_aware = allow_cross && (ctx.module_handle_records_base != 0);
        Label cross_skip;  // cross handle jumps past the intra guard body to here
        if (cross_aware) {
            cross_skip = e.alloc_label();
            // bt rax, 63: REX.W 0F BA /4 ib. rm=rax(0), reg=4(/4), mod=11, imm8=63.
            //   modrm = (11<<6)|(4<<3)|0 = 0xE0. REX = 0x48 (W only).
            e.byte(0x48); e.byte(0x0F); e.byte(0xBA); e.byte(0xE0); e.byte(0x3F);  // bt rax, 63
            e.jcc(Cond::b, cross_skip);  // bit 63 set -> cross: skip the intra guard
        }
        // 1. Range: cmp rax, slot_count; jae .trap (unsigned). cmp r64,imm32: REX.W 81 /7.
        e.byte(0x48); e.byte(0x81); e.byte(0xF8); e.imm32(int32_t(ctx.fn_slot_count));  // cmp rax, imm32
        e.jcc(Cond::ae, trap);                 // unsigned >= -> out of range -> trap
        // 2. Bit test. r11 = allowlist_base (raw imm64); rcx = handle>>3 (byte offset);
        //    r11 += rcx; rcx = handle & 7 (bit index); bt [r11], rcx; jnc .trap.
        mov_imm64(Reg::r11, ctx.fn_allowlist_base);
        e.mov_reg_reg(Reg::rcx, Reg::rax);     // rcx = handle (preserve rax)
        // shr rcx, 3: REX.W C1 /5 rcx, 3
        e.byte(0x48); e.byte(0xC1); e.byte(0xE9); e.byte(0x03);  // shr rcx, 3
        // add r11, rcx: REX.W 01 /r (add r/m, r), mod=11 reg=rcx rm=r11 (REX.B)
        e.byte(0x49); e.byte(0x01); e.byte(0xCB);  // add r11, rcx  (rm=r11 low3=3 +REX.B; reg=rcx low3=1) -> modrm 11_001_011=0xCB
        e.mov_reg_reg(Reg::rcx, Reg::rax);     // rcx = handle again (bit index)
        e.byte(0x48); e.byte(0x83); e.byte(0xE1); e.byte(0x07);  // and rcx, 7 (REX.W 83 /4 imm8)
        // F133: byte-granular test. A memory-form `bt qword [r11], rcx` reads
        // 8 bytes, i.e. up to 7 bytes past the exactly-sized (ceil(n/8))
        // allowlist allocation. Load ONLY the addressed byte, then test the
        // bit in a register (register-form BT never touches memory; it is
        // BT, never BTS, so the allowlist is not mutated).
        //   movzx r11d, byte [r11]: 0F B6 /r, reg=r11d (REX.R), rm=[r11]
        //     (REX.B), mod=00 -> modrm 00_011_011 = 0x1B, REX = 0x45.
        //   bt r11d, ecx: 0F A3 /r, reg=ecx(1), rm=r11d (REX.B) mod=11 ->
        //     modrm 11_001_011 = 0xCB, REX = 0x41.
        e.byte(0x45); e.byte(0x0F); e.byte(0xB6); e.byte(0x1B);  // movzx r11d, byte [r11]
        e.byte(0x41); e.byte(0x0F); e.byte(0xA3); e.byte(0xCB);  // bt r11d, ecx; CF = tested bit
        e.jcc(Cond::ae, trap);                 // bit clear (CF=0) -> not a registered fn -> trap
        // fall through: rax still = handle (guard used rcx + r11 only)
        Label after = e.alloc_label();
        e.jmp(after);                            // skip the trap block on the valid path
        e.bind(trap);
        emit_trap(int(TrapReason::BadCallTarget),
                  "call-target provenance: handle is not a registered function");
        e.bind(after);
        if (cross_aware)
            e.bind(cross_skip);  // cross handle's skip target lands here (past the intra guard)
    }

    // v0.5 cross-module call (docs/MODULES.md §3). The kind-2 sequence: one registry
    // hop then the same indirect call as intra-module. `mod_id` and `slot` are
    // baked as displacements; only `registry_base` is a reloc (kind 2, filled
    // with ctx.registry_base at JIT time / patched at .em load). If the call
    // Red 6 (plan_IMPLICIT_ENVIRONMENTAL_KEYED_DISPATCH.md §9.4, §14.3):
    // emit the keyed same-module call resolution. Resolves a logical slot to
    // a non-null physical entry via ember_resolve_keyed_dispatch(record,
    // logical_slot, r15) and leaves the entry in r11, ready for `call r11`.
    // The resolver call needs 32 bytes of Win64 shadow space; a fresh sub
    // rsp,32 / add rsp,32 allocates it below the arg stash.
    void emit_keyed_resolve(uint32_t logical_slot, bool logical_slot_in_rax) {
        const ModuleDispatchRecord* rec = ctx.keyed_dispatch->module_record;
        const int32_t rf = call_frame(32);
        e.sub_reg_imm32(Reg::rsp, rf);
        mov_imm64(Reg::rcx, int64_t(reinterpret_cast<uintptr_t>(rec)));
        if (logical_slot_in_rax) {
            e.mov_reg_reg(Reg::rdx, Reg::rax);
        } else {
            e.byte(0x48); e.byte(0xC7); e.byte(0xC2); e.imm32(int32_t(logical_slot));  // mov rdx, imm32
        }
        e.mov_reg_reg(Reg::r8, Reg::r15);
        mov_imm64(Reg::r11, int64_t(reinterpret_cast<uintptr_t>(
            &ember_resolve_keyed_dispatch)));
        aligned_call_reg(Reg::r11);
        e.add_reg_imm32(Reg::rsp, rf);
        e.cmp_reg_imm32(Reg::rax, 0);
        Label trap = e.alloc_label(), after = e.alloc_label();
        e.jcc(Cond::e, trap);
        e.mov_reg_reg(Reg::r11, Reg::rax);
        e.jmp(after);
        e.bind(trap);
        emit_trap(int(TrapReason::BadCallTarget),
                  "keyed dispatch: resolver returned null (malformed record or bad logical slot)");
        e.bind(after);
        if (non_serializable_reason.empty())
            non_serializable_reason = "keyed dispatch resolution requires process-local module record";
    }

    // Red 7 (plan_IMPLICIT_ENVIRONMENTAL_KEYED_DISPATCH.md §9.7): emit the
    // keyed cross-module call resolution. A keyed caller resolves the TARGET's
    // current ModuleDispatchRecord generation at call time by loading
    // [dispatch_records_base + mod_id*8] (acquire-load), then calls
    // ember_resolve_keyed_dispatch(rec, target_logical_slot, r15) using the
    // caller's transient r15. The target's domain salt + the caller's r15
    // produce the target-specific physical resolution. The entry lands in r11,
    // ready for `call r11` after arg placement. The resolver call needs 32
    // bytes of Win64 shadow space; a fresh sub rsp,32 / add rsp,32 allocates
    // it. This is emitted BEFORE arg placement (the resolver clobbers
    // rcx/rdx/r8), mirroring the same-module keyed resolve.
    //
    // No handle/reloc/import/export contains a resolved physical index: the
    // call site carries (mod_id, logical_slot) identity + the caller's r15;
    // the physical index is derived at call time from the target's CURRENT
    // record + the transient route word. A wrong route word routes within the
    // target's same-ABI domain (alternate real or padding), never an OOB read.
    void emit_keyed_cross_module_resolve(uint32_t mod_id, uint32_t logical_slot) {
        // Load the target's current ModuleDispatchRecord* (acquire-load from
        // the registry's dispatch_records_ array). mov r11, imm64(base);
        // mov rcx, [r11 + mod_id*8].
        mov_imm64(Reg::r11, ctx.module_dispatch_records_base);
        e.load_reg_mem(Reg::rcx, Reg::r11, int32_t(mod_id) * 8);
        // Resolve: ember_resolve_keyed_dispatch(rcx=rec, rdx=logical_slot, r8=r15).
        const int32_t rf = call_frame(32);
        e.sub_reg_imm32(Reg::rsp, rf);
        // rcx already holds the record pointer (the first arg).
        e.byte(0x48); e.byte(0xC7); e.byte(0xC2); e.imm32(int32_t(logical_slot));  // mov rdx, imm32
        e.mov_reg_reg(Reg::r8, Reg::r15);
        mov_imm64(Reg::r11, int64_t(reinterpret_cast<uintptr_t>(
            &ember_resolve_keyed_dispatch)));
        aligned_call_reg(Reg::r11);
        e.add_reg_imm32(Reg::rsp, rf);
        // Null check → trap (a malformed record or bad logical slot).
        e.cmp_reg_imm32(Reg::rax, 0);
        Label trap = e.alloc_label(), after = e.alloc_label();
        e.jcc(Cond::e, trap);
        e.mov_reg_reg(Reg::r11, Reg::rax);  // r11 = resolved entry
        e.jmp(after);
        e.bind(trap);
        emit_trap(int(TrapReason::BadCallTarget),
                  "keyed cross-module dispatch: resolver returned null (malformed target record or bad logical slot)");
        e.bind(after);
        if (non_serializable_reason.empty())
            non_serializable_reason = "keyed cross-module dispatch requires process-local module dispatch records";
    }

    // Red 7 (§9.7): emit the keyed INDIRECT resolve for a keyed caller. A
    // keyed caller's indirect call (`h(args)` where h is a fn-typed variable)
    // may hold either an INTRA-module handle (a bare logical slot, bit 63
    // clear) or a CROSS-module handle ((1<<63)|(module_id<<32)|slot, bit 63
    // set). This is emitted BEFORE arg placement (the resolver clobbers
    // rcx/rdx/r8), so the entry lands in r11 and survives arg placement.
    //
    // Runtime branch on bit 63 of the handle (loaded from [rsp+stash_size]):
    //   - bit 63 clear (intra): resolve via the SAME-module record
    //     (ctx.keyed_dispatch->module_record) with the handle as the logical
    //     slot (the allowlist guard already validated it).
    //   - bit 63 set (cross): extract module_id + logical_slot, load the
    //     TARGET's current dispatch record from [dispatch_records_base +
    //     mod_id*8] (acquire), resolve via ember_resolve_keyed_dispatch with
    //     the caller's r15. A legacy identity target (null record) falls back
    //     to the raw-table index [entries_base + mod_id*8] then [r11+slot*8]
    //     (the keyed caller has r15 but does not use it for the identity
    //     target).
    //
    // No handle contains a resolved physical index: the handle is
    // (module_id, logical_slot) identity; the physical index is derived at
    // call time from the target's CURRENT record + the transient route word.
    void emit_keyed_indirect_resolve(int32_t stash_size) {
        // Load the handle from [rsp+stash_size] into rax.
        e.load_reg_mem(Reg::rax, Reg::rsp, stash_size);
        // Branch on bit 63 (cross-module flag).
        Label cross = e.alloc_label(), after = e.alloc_label();
        Label intra_resolve = e.alloc_label();
        // bt rax, 63: REX.W 0F BA /4 ib (rm=rax, reg=4, imm8=63)
        e.byte(0x48); e.byte(0x0F); e.byte(0xBA); e.byte(0xE0); e.byte(0x3F);
        e.jcc(Cond::b, cross);  // bit 63 set -> cross-module path
        // ---- intra: same-module keyed resolve (rax = logical slot) ----
        e.bind(intra_resolve);
        emit_keyed_resolve(0, /*logical_slot_in_rax=*/true);
        e.jmp(after);
        // ---- cross: extract module_id + slot, load target record, resolve ----
        e.bind(cross);
        {
            // r11 = slot = handle & 0xFFFFFFFF (zero-extend low 32).
            e.mov_reg_reg(Reg::r11, Reg::rax);          // mov r11, rax
            e.byte(0x45); e.byte(0x89); e.byte(0xDB);   // mov r11d, r11d -> r11 = slot
            // rdx = logical_slot for the resolver (mov rdx, r11).
            e.mov_reg_reg(Reg::rdx, Reg::r11);           // rdx = slot (will be arg2 to resolver)
            // rax = module_id = (handle >> 32) & 0x7FFFFFFF.
            e.shr_reg_imm8(Reg::rax, 32);                // shr rax, 32
            e.byte(0x48); e.byte(0x25); e.imm32(int32_t(0x7FFFFFFF));  // and rax, 0x7FFFFFFF
            // F129/F184: the intra guard deliberately skipped this bit-63
            // handle, so validate it HERE before any table is indexed by it.
            // mod_id must name a registered module (same bound the legacy
            // emit_cross_module_indirect_dispatch enforces) — otherwise the
            // record load below reads past dispatch_records_.
            Label xtrap = e.alloc_label();
            e.cmp_reg_imm32(Reg::rax, int32_t(ctx.module_handle_records_count));
            e.jcc(Cond::ae, xtrap);                      // mod_id >= count -> trap
            // rcx = [dispatch_records_base + module_id*8] (target record).
            // mov r10, dispatch_records_base; mov rcx, [r10 + rax*8].
            mov_imm64(Reg::r10, ctx.module_dispatch_records_base);
            // lea rcx, [r10 + rax*8] then mov rcx, [rcx]. Use: shl rax,3; add r10,rax; mov rcx,[r10].
            e.byte(0x48); e.byte(0xC1); e.byte(0xE0); e.byte(0x03);  // shl rax, 3
            e.add_reg_reg(Reg::r10, Reg::rax);           // r10 = dispatch_records_base + mod_id*8
            e.load_reg_mem(Reg::rcx, Reg::r10, 0);       // rcx = target record (acquire-load)
            // If the target record is null (identity target), fall back to the
            // raw-table index: r11 = [entries_base + mod_id*8]; r11 = [r11 + slot*8].
            // The keyed caller has r15 but does not use it for the identity target.
            Label keyed_path = e.alloc_label(), id_path = e.alloc_label();
            e.cmp_reg_imm32(Reg::rcx, 0);
            e.jcc(Cond::e, id_path);  // null record -> identity raw-table dispatch
            // keyed target: resolve via ember_resolve_keyed_dispatch(rec=rcx, slot=rdx, r15=r8).
            // (The resolver bounds the logical slot against the record.)
            e.bind(keyed_path);
            const int32_t rf = call_frame(32);
            e.sub_reg_imm32(Reg::rsp, rf);
            // rcx already = rec; rdx already = slot.
            e.mov_reg_reg(Reg::r8, Reg::r15);            // r8 = route word
            mov_imm64(Reg::rax, int64_t(reinterpret_cast<uintptr_t>(
                &ember_resolve_keyed_dispatch)));
            aligned_call_reg(Reg::rax);
            e.add_reg_imm32(Reg::rsp, rf);
            e.cmp_reg_imm32(Reg::rax, 0);
            Label ktrap = e.alloc_label();
            e.jcc(Cond::e, ktrap);
            e.mov_reg_reg(Reg::r11, Reg::rax);           // r11 = resolved entry
            e.jmp(after);
            e.bind(ktrap);
            emit_trap(int(TrapReason::BadCallTarget),
                      "keyed cross-module handle: resolver returned null (malformed target record or bad logical slot)");
            // identity target (null keyed record): F129/F184 — do NOT hop the
            // raw registry by an unvalidated (mod_id, slot). Route through the
            // SAME validated sequence the legacy path uses
            // (emit_cross_module_indirect_dispatch: mod_id < records_count,
            // slot < record.slot_count, allowlist bit, dispatch via the
            // record's own table). It needs rax = handle and leaves r11 =
            // entry; it uses rax/rcx/r10/r11 only, all free here because this
            // resolve runs BEFORE argument registers are placed.
            e.bind(id_path);
            e.load_reg_mem(Reg::rax, Reg::rsp, stash_size);  // reload handle
            emit_cross_module_indirect_dispatch();
            e.jmp(after);
            e.bind(xtrap);
            emit_trap(int(TrapReason::BadCallTarget),
                      "keyed cross-module handle: module id out of range");
        }
        e.bind(after);
        if (non_serializable_reason.empty())
            non_serializable_reason = "keyed indirect dispatch requires process-local module record + dispatch records";
    }

    // was unresolved at sema (the module/fn not yet registered), emit a trap
    // stub call instead — the call traps gracefully until a relink resolves it
    // (docs/MODULES.md §5 step 3). Args are already stashed by the caller; this only
    // replaces the final `call [r11+slot*8]` with the registry-hop + call.
    //
    // Red 7 (§9.7): a LEGACY caller (no keyed_dispatch / no r15 route word)
    // linking to a KEYED target is rejected here at code-generation time. A
    // legacy caller has no runtime-key contract, so it cannot resolve a keyed
    // target's permuted physical table; emitting the legacy registry-hop
    // (`mov r11,[registry+mod_id*8]; mov r11,[r11+slot*8]`) would index a keyed
    // physical table as if it were logical (slot i → physical i is wrong for a
    // permuted table). The emit produces a trap (BadCallTarget) instead — the
    // call site never dispatches into a keyed physical table as if it were
    // logical. The caller is legacy iff ctx.keyed_dispatch == null; the target
    // is keyed iff c.cross_module_target_mode == 1 (DispatchMode::Keyed).
    void emit_cross_module_call(const CallExpr& c) {
        if (c.cross_module_unresolved) {
            // deferred trap (module/fn not registered yet). Args are stashed;
            // the trap longjmps (never returns) so the stashed args + the sub
            // rsp,total are harmless. rax=trap_ctx, etc. handled by emit_trap.
            emit_trap(int(TrapReason::None), "cross-module call unresolved: module or function not registered");
            return;
        }
        // Red 7: reject a legacy caller linking to a keyed target. A legacy
        // caller (ctx.keyed_dispatch == null) has no r15 route word and cannot
        // resolve a keyed target's permuted physical table. The target is
        // keyed iff c.cross_module_target_mode == 1 (DispatchMode::Keyed).
        if (!ctx.keyed_dispatch && c.cross_module_target_mode == 1) {
            emit_trap(int(TrapReason::BadCallTarget),
                      "cross-module call rejected: legacy caller cannot call keyed target (no runtime-key contract)");
            if (non_serializable_reason.empty())
                non_serializable_reason = "legacy-to-keyed cross-module call rejected at codegen";
            return;
        }
        // mov r11, [registry_base + mod_id*8]  ; r11 = target module's DispatchTable base
        e.mov_reg_imm64_external(Reg::r11, AbsFixup::ModuleRegistryBase);  // kind-2 reloc
        e.load_reg_mem(Reg::r11, Reg::r11, int32_t(c.cross_module_id) * 8);  // registry hop
        // mov r11, [r11 + slot*8]  ; r11 = callee's entry address
        e.load_reg_mem(Reg::r11, Reg::r11, int32_t(c.cross_module_slot) * 8);
        aligned_call_reg(Reg::r11);
    }

    // v1.0 Tier 2 cross-module indirect dispatch (`&mod::fn` called via handle).
    // Called from the indirect-call dispatch path when the runtime handle has
    // bit 63 set (a cross-module handle). rax = the handle on entry:
    //   handle = (1<<63) | (module_id << 32) | slot
    // This validates the handle against the TARGET module's allowlist (looked up
    // from the per-module handle-records table by module_id) and leaves r11 = the
    // callee's entry address, so the caller's `call r11` dispatches via the
    // target module's dispatch table. A forged handle (out-of-range module_id,
    // out-of-range slot, or an unregistered slot) traps via BadCallTarget
    // (longjmp to the checkpoint), NOT a raw call-of-garbage crash — the same
    // REDSHELL #6 invariant as the intra-module guard, lifted cross-module.
    //
    // Register allocation (args already in rcx/rdx/r8/r9 + stack — none may be
    // clobbered; only rax/r10/r11 are free at the dispatch point):
    //   r11 = slot (extracted, kept for the final lea+load)
    //   r10 = record_ptr (handle_records_base + module_id*24; kept for field loads)
    //   rax = scratch (mod_id -> slot_count -> allowlist_base -> dispatch_base)
    void emit_cross_module_indirect_dispatch() {
        Label trap = e.alloc_label();
        // r11 = slot = handle & 0xFFFFFFFF (low 32 bits). NB: `and r64, imm32`
        // (81 /4 id) SIGN-EXTENDS the imm32 to 64 bits, so `and r11, 0xFFFFFFFF`
        // would AND with 0xFFFFFFFFFFFFFFFF (a no-op). Instead zero-extend the
        // low 32 bits with `mov r11d, r11d` (a 32-bit reg move clears the high
        // 32 bits of r11) — the canonical "mask to low 32" idiom.
        e.mov_reg_reg(Reg::r11, Reg::rax);                 // mov r11, rax  (49 89 C3)
        // mov r11d, r11d: 32-bit mov r/m32, r32 (89 /r, no REX.W) zero-extends
        //   the low 32 bits into r11 (clears bits 32-63). rm=r11d(B ext, low3=3),
        //   reg=r11d(R ext, low3=3); REX = 0x45 (R=1 + B=1, no W); modrm = 0xDB.
        //   (REX 0x44 would have B=0 -> rm=ebx, clobbering rbx; 0x45 is correct.)
        e.byte(0x45); e.byte(0x89); e.byte(0xDB);          // mov r11d, r11d  -> r11 = slot
        // rax = module_id = (handle >> 32) & 0x7FFFFFFF  (strip the cross-module flag, now bit 31)
        e.shr_reg_imm8(Reg::rax, 32);                      // shr rax, 32  (48 C1 E8 20)
        // and rax, 0x7FFFFFFF: the accumulator form REX.W 25 id (no modrm)
        e.byte(0x48); e.byte(0x25); e.imm32(int32_t(0x7FFFFFFF));
        // Range-check module_id < records_count (unsigned). cmp rax, imm32: REX.W 81 /7 id
        e.cmp_reg_imm32(Reg::rax, int32_t(ctx.module_handle_records_count));
        e.jcc(Cond::ae, trap);                             // mod_id >= count -> out of range -> trap
        // r10 = handle_records_base + module_id * 24 (record_ptr)
        mov_imm64(Reg::r10, ctx.module_handle_records_base);   // mov r10, records_base (49 BA ..)
        // imul rax, rax, 24: three-operand REX.W 69 /r id. reg=rm=rax(0) -> modrm 11_000_000=0xC0, REX=0x48
        e.byte(0x48); e.byte(0x69); e.byte(0xC0); e.imm32(24);
        e.add_reg_reg(Reg::r10, Reg::rax);                 // add r10, rax  (49 01 C2)  -> r10 = record_ptr
        // Validate slot < slot_count = [record_ptr + 16]
        e.load_reg_mem(Reg::rax, Reg::r10, 16);            // mov rax, [r10+16]  (rax = slot_count)
        e.cmp_reg_reg(Reg::r11, Reg::rax);                 // cmp r11, rax      (slot vs slot_count)
        e.jcc(Cond::ae, trap);                             // slot >= slot_count -> trap
        // Validate the allowlist bit (F133: byte-granular). A memory-form
        // `bt qword [rax], r11` reads the whole qword at base + 8*(slot/64),
        // over-reading an allowlist whose length is not a multiple of 8.
        // Load exactly byte (slot>>3) and test bit (slot&7) in a register.
        // Scratch: rax + rcx (callers run this BEFORE argument registers are
        // placed, so rcx is free); r10 (record_ptr) and r11 (slot) survive.
        e.load_reg_mem(Reg::rax, Reg::r10, 8);             // mov rax, [r10+8]  (rax = allowlist_base)
        e.mov_reg_reg(Reg::rcx, Reg::r11);                 // rcx = slot
        e.shr_reg_imm8(Reg::rcx, 3);                       // rcx = slot >> 3 (byte index)
        e.add_reg_reg(Reg::rax, Reg::rcx);                 // rax = &allowlist[slot>>3]
        e.byte(0x0F); e.byte(0xB6); e.byte(0x00);          // movzx eax, byte [rax]
        e.byte(0x44); e.byte(0x89); e.byte(0xD9);          // mov ecx, r11d
        e.byte(0x83); e.byte(0xE1); e.byte(0x07);          // and ecx, 7
        e.byte(0x0F); e.byte(0xA3); e.byte(0xC8);          // bt eax, ecx (register form; BT not BTS)
        e.jcc(Cond::ae, trap);                             // CF=0 (bit clear) -> not registered -> trap
        // Dispatch: dispatch_base = [record_ptr + 0]; r11 = [dispatch_base + slot*8]
        e.load_reg_mem(Reg::rax, Reg::r10, 0);             // mov rax, [r10]    (rax = dispatch_base)
        e.lea_reg_mem_sib(Reg::r11, Reg::rax, Reg::r11, 3);// lea r11, [rax + r11*8]  (dispatch_base + slot*8)
        e.load_reg_mem(Reg::r11, Reg::r11, 0);             // mov r11, [r11]    (callee entry)
        // (fall through: caller emits `call r11`)
        Label after = e.alloc_label();
        e.jmp(after);
        e.bind(trap);
        emit_trap(int(TrapReason::BadCallTarget),
                  "cross-module call-target provenance: handle is not a registered function in the target module");
        e.bind(after);
    }

    // F9: frame slots are handed out monotonically during emission and the
    // prologue's `sub rsp, imm32` is back-patched from the final high-water
    // mark (see compile_tree_walker_), so a slot can never land below rsp.
    // R1/R6 (F78 x86 side): the cap is the SAME 128 KiB runtime ceiling
    // thin_lower applies to every lowered frame (MAX_LOWERED_FRAME_BYTES).
    // Sema's 32 KiB budget only counts named locals; compiler temps come on
    // top. The prologue has no stack probe, and the coroutine / thread
    // call-depth budgets (kFrameBoundBytes = 132 KiB) assume no script frame
    // is larger, so a bigger frame is a compile error, never emitted.
    static constexpr int32_t MAX_FRAME_BYTES = 128 * 1024;
    // F78: per-function stack bytes for string-literal frame copies, the
    // same budget thin_lower charges (MAX_STR_DECRYPT_BYTES).
    static constexpr int64_t MAX_STR_TEMP_BYTES = int64_t(32) * 1024;
    int32_t alloc_local(const std::string& n, const Type* t, bool zero_inline = true) {
        int32_t width = local_width_bytes(t, ctx.structs);
        if (width < 0 || int64_t(next_local_off) + int64_t(width) + 64 > MAX_FRAME_BYTES)
            cg_fail("stack frame exceeds the " + std::to_string(MAX_FRAME_BYTES) +
                    "-byte limit for one function (locals + compiler temporaries); split the function");
        // Keep every slot 8-byte aligned (a 3-byte struct local must not make
        // the next 8-byte slot straddle).
        width = (width + 7) & ~7;
        next_local_off += width;
        int32_t off = -next_local_off;
        locals[n] = off;
        local_types[n] = t;
        // Precise GC: record every GC-pointer byte offset inside this local
        // (`*T`, `lambda` env_ptr, and recursively through structs/arrays) and
        // zero-initialize each slot so an early collect never sees stale stack
        // bytes. Uses only r11 (preserves rax/rdx and all incoming arg regs).
        // Entry param home slots pass zero_inline=false because the param spill
        // overwrites every byte immediately before any safepoint.
        if (gc_active() && t) {
            std::vector<int32_t> gc_offs;
            collect_gc_ref_offsets(t, off, ctx.structs, gc_offs);
            if (!gc_offs.empty()) {
                if (zero_inline) mov_imm64(Reg::r11, 0);
                for (int32_t go : gc_offs) {
                    add_gc_ptr_slot(go);
                    if (zero_inline) e.store_reg_mem(Reg::rbp, go, Reg::r11);
                }
            }
        }
        return off;
    }

    // find max arg count + whether any calls (pre-pass over the function body)
    void prescan_block(const Block& b) {
        safety::DepthGuard guard(cg_depth, MAX_COMPILE_DEPTH, "codegen::prescan_block");
        for (auto& s : b.stmts) prescan_stmt(*s);
    }
    void prescan_stmt(const Stmt& s) {
        safety::DepthGuard guard(cg_depth, MAX_COMPILE_DEPTH, "codegen::prescan_stmt");
        // static_assert is fully resolved at sema (true -> elided, false /
        // non-const -> compile error) and produces NO runtime code; every
        // statement walker skips it. Mirrors how an elided assert_eq_* call
        // (c->elided) emits nothing — but as a dedicated Stmt node rather
        // than a flag on a CallExpr.
        if (ast_as<const StaticAssertStmt*>(&s)) return;
        if (auto* ls = ast_as<const LetStmt*>(&s)) { if (ls->init) prescan_expr(*ls->init); return; }
        if (auto* es = ast_as<const ExprStmt*>(&s)) { prescan_expr(*es->expr); return; }
        if (auto* rs = ast_as<const ReturnStmt*>(&s)) { if (rs->value) prescan_expr(*rs->value); return; }
        if (auto* ds = ast_as<const DeferStmt*>(&s)) { prescan_expr(*ds->expr); return; }
        if (auto* dl = ast_as<const DeleteStmt*>(&s)) { makes_calls = true; max_args = std::max(max_args, 1); if (dl->expr) prescan_expr(*dl->expr); return; }
        if (auto* is = ast_as<const IfStmt*>(&s)) {
            walk_if(*is, [&](const Expr& e){ prescan_expr(e); }, [&](const Block& b){ prescan_block(b); });
            return;
        }
        if (auto* ws = ast_as<const WhileStmt*>(&s)) { prescan_expr(*ws->cond); prescan_block(ws->body); return; }
        if (auto* ds = ast_as<const DoWhileStmt*>(&s)) { prescan_block(ds->body); prescan_expr(*ds->cond); return; }
        if (auto* fe = ast_as<const ForEachStmt*>(&s)) { prescan_expr(*fe->iter); prescan_block(fe->body); return; }
        if (auto* fs = ast_as<const ForStmt*>(&s)) {
            if (fs->init) prescan_stmt(*fs->init);
            if (fs->cond) prescan_expr(*fs->cond);
            if (fs->step) prescan_expr(*fs->step);
            prescan_block(fs->body); return;
        }
        if (auto* bs = ast_as<const BlockStmt*>(&s)) { prescan_block(bs->block); return; }
        if (auto* sw = ast_as<const SwitchStmt*>(&s)) {
            prescan_expr(*sw->subject);
            for (auto& c : sw->cases) prescan_block(c.body);
            return;
        }
        if (auto* ms = ast_as<const MatchStmt*>(&s)) {
            prescan_expr(*ms->subject);
            for (auto& arm : ms->arms) prescan_block(arm.body);
            return;
        }
        // Tier 4: recurse into try/catch bodies; prescan the throw expr.
        if (auto* tc = ast_as<const TryCatchStmt*>(&s)) {
            prescan_block(tc->try_body);
            for (const auto& cc : tc->catches) prescan_block(cc.body);
            return;
        }
        if (auto* th = ast_as<const ThrowStmt*>(&s)) {
            if (th->value) prescan_expr(*th->value);
            return;
        }
        // #21 coroutine yield: the yield value may contain calls (max_args /
        // makes_calls must see them) — recurse like ThrowStmt. yield itself
        // is lowered to a native call (__ember_coro_yield), so it makes calls.
        if (auto* ys = ast_as<const YieldStmt*>(&s)) {
            makes_calls = true;            // the __ember_coro_yield native call
            max_args = std::max(max_args, 1);  // 1 i64 arg
            if (ys->value) prescan_expr(*ys->value);
            return;
        }
    }
    void prescan_expr(const Expr& ex) {
        safety::DepthGuard guard(cg_depth, MAX_COMPILE_DEPTH, "codegen::prescan_expr");
        if (auto* c = ast_as<const CallExpr*>(&ex)) {
            makes_calls = true;
            max_args = std::max(max_args, int(c->args.size()));
            for (auto& a : c->args) prescan_expr(*a);
            return;
        }
        if (auto* b = ast_as<const BinExpr*>(&ex)) { prescan_expr(*b->lhs); prescan_expr(*b->rhs); return; }
        if (auto* u = ast_as<const UnaryExpr*>(&ex)) { prescan_expr(*u->operand); return; }
        if (auto* c = ast_as<const CastExpr*>(&ex)) { prescan_expr(*c->operand); return; }
        if (auto* t = ast_as<const TernaryExpr*>(&ex)) { prescan_expr(*t->cond); prescan_expr(*t->then_e); prescan_expr(*t->else_e); return; }
        if (auto* a = ast_as<const AssignExpr*>(&ex)) { prescan_expr(*a->value); if (a->target) prescan_expr(*a->target); return; }
        if (auto* ne = ast_as<const NewExpr*>(&ex)) {
            makes_calls = true;
            max_args = std::max(max_args, 2);
            for (auto& kv : ne->fields) if (kv.second) prescan_expr(*kv.second);
            for (auto& a : ne->args) if (a) prescan_expr(*a);
            return;
        }
        if (auto* d = ast_as<const DerefExpr*>(&ex)) { if (d->operand) prescan_expr(*d->operand); return; }
    }

    // Pre-count the total frame bytes needed for compiler-hidden struct temp
    // slots (see temp_counter / alloc_struct_temp). Two sources: (1) a
    // `return <StructLit>;` in a struct-by-pointer-returning function (the
    // ReturnStmt struct-by-pointer path materializes the literal into a temp
    // before copying through the hidden pointer), and (2) a struct-by-value
    // call argument that is itself a StructLit or a struct-returning CallExpr
    // (the CallExpr arg-stash materializes it into a temp before copying into
    // the arg slot). A bare-Ident struct arg needs no temp (it already has a
    // frame address). Temps are short-lived (materialize -> copy -> done) but
    // are reserved as full frame slots for simplicity, so the SUM of all temp
    // bytes across the function is a safe (over-)reservation. ex.ty is set by
    // sema before compile_func runs, so the struct size is resolvable here via
    // value_bytes(ex.ty, ctx.structs).
    void count_struct_temps_block(const Block& b, int32_t& total) {
        safety::DepthGuard guard(cg_depth, MAX_COMPILE_DEPTH, "codegen::count_struct_temps_block");
        for (auto& s : b.stmts) count_struct_temps_stmt(*s, total);
    }
    void count_struct_temps_stmt(const Stmt& s, int32_t& total) {
        safety::DepthGuard guard(cg_depth, MAX_COMPILE_DEPTH, "codegen::count_struct_temps_stmt");
        if (ast_as<const StaticAssertStmt*>(&s)) return;
        if (auto* ls = ast_as<const LetStmt*>(&s)) { if (ls->init) count_struct_temps_expr(*ls->init, total); return; }
        if (auto* es = ast_as<const ExprStmt*>(&s)) { count_struct_temps_expr(*es->expr, total); return; }
        if (auto* rs = ast_as<const ReturnStmt*>(&s)) {
            if (rs->value && returns_struct_by_ptr()) {
                // Only a StructLit return value needs a temp; the Ident and
                // forwarding-call branches copy directly / forward the hidden
                // pointer with no temp.
                if ((ast_as<const StructLit*>(rs->value.get()) || ast_as<const ArrayLit*>(rs->value.get())) &&
                    rs->value->ty && is_by_value_agg_type(rs->value->ty, ctx.structs))
                    total += value_bytes(rs->value->ty, ctx.structs);
            }
            if (rs->value) count_struct_temps_expr(*rs->value, total);
            return;
        }
        if (auto* ds = ast_as<const DeferStmt*>(&s)) { count_struct_temps_expr(*ds->expr, total); return; }
        if (auto* is = ast_as<const IfStmt*>(&s)) {
            walk_if(*is, [&](const Expr& e){ count_struct_temps_expr(e, total); }, [&](const Block& b){ count_struct_temps_block(b, total); });
            return;
        }
        if (auto* ws = ast_as<const WhileStmt*>(&s)) { count_struct_temps_expr(*ws->cond, total); count_struct_temps_block(ws->body, total); return; }
        if (auto* ds = ast_as<const DoWhileStmt*>(&s)) { count_struct_temps_block(ds->body, total); count_struct_temps_expr(*ds->cond, total); return; }
        if (auto* fe = ast_as<const ForEachStmt*>(&s)) { count_struct_temps_expr(*fe->iter, total); count_struct_temps_block(fe->body, total); return; }
        if (auto* fs = ast_as<const ForStmt*>(&s)) {
            if (fs->init) count_struct_temps_stmt(*fs->init, total);
            if (fs->cond) count_struct_temps_expr(*fs->cond, total);
            if (fs->step) count_struct_temps_expr(*fs->step, total);
            count_struct_temps_block(fs->body, total); return;
        }
        if (auto* bs = ast_as<const BlockStmt*>(&s)) { count_struct_temps_block(bs->block, total); return; }
        if (auto* sw = ast_as<const SwitchStmt*>(&s)) {
            count_struct_temps_expr(*sw->subject, total);
            for (auto& c : sw->cases) count_struct_temps_block(c.body, total);
            return;
        }
        // Tier 4: recurse into try/catch bodies for struct-temp counting.
        if (auto* tc = ast_as<const TryCatchStmt*>(&s)) {
            count_struct_temps_block(tc->try_body, total);
            for (const auto& cc : tc->catches) count_struct_temps_block(cc.body, total);
            return;
        }
        if (auto* th = ast_as<const ThrowStmt*>(&s)) {
            if (th->value) count_struct_temps_expr(*th->value, total);
            return;
        }
        if (auto* ys = ast_as<const YieldStmt*>(&s)) {
            if (ys->value) count_struct_temps_expr(*ys->value, total);
            return;
        }
        if (auto* dl = ast_as<const DeleteStmt*>(&s)) {
            if (dl->expr) count_struct_temps_expr(*dl->expr, total);
            return;
        }
    }
    bool is_registered_struct_ty(const Type* t) const {
        return is_struct_value_type(t, ctx.structs);
    }
    bool is_by_value_agg_ty(const Type* t) const {
        return is_by_value_agg_type(t, ctx.structs);
    }
    void count_struct_temps_expr(const Expr& ex, int32_t& total) {
        safety::DepthGuard guard(cg_depth, MAX_COMPILE_DEPTH, "codegen::count_struct_temps_expr");
        if (auto* c = ast_as<const CallExpr*>(&ex)) {
            if (c->receiver) count_struct_temps_expr(*c->receiver, total);
            for (auto& a : c->args) {
                // A by-value aggregate arg that is NOT a bare Ident needs a temp.
                // StructLit, ArrayLit, and aggregate-returning CallExpr all
                // resolve to the aggregate type and are not Idents -> temp.
                if (a->ty && is_by_value_agg_ty(a->ty) &&
                    !ast_as<const Ident*>(a.get()))
                    total += value_bytes(a->ty, ctx.structs);
                count_struct_temps_expr(*a, total);
            }
            return;
        }
        if (auto* b = ast_as<const BinExpr*>(&ex)) { count_struct_temps_expr(*b->lhs, total); count_struct_temps_expr(*b->rhs, total); return; }
        if (auto* u = ast_as<const UnaryExpr*>(&ex)) { count_struct_temps_expr(*u->operand, total); return; }
        if (auto* c = ast_as<const CastExpr*>(&ex)) { count_struct_temps_expr(*c->operand, total); return; }
        if (auto* t = ast_as<const TernaryExpr*>(&ex)) { count_struct_temps_expr(*t->cond, total); count_struct_temps_expr(*t->then_e, total); count_struct_temps_expr(*t->else_e, total); return; }
        if (auto* a = ast_as<const AssignExpr*>(&ex)) { if (a->target) count_struct_temps_expr(*a->target, total); count_struct_temps_expr(*a->value, total); return; }
        if (auto* ix = ast_as<const IndexExpr*>(&ex)) { count_struct_temps_expr(*ix->base, total); count_struct_temps_expr(*ix->index, total); return; }
        if (auto* fx = ast_as<const FieldExpr*>(&ex)) { count_struct_temps_expr(*fx->base, total); return; }
        if (auto* v = ast_as<const ViewExpr*>(&ex)) { count_struct_temps_expr(*v->base, total); if (v->lo) count_struct_temps_expr(*v->lo, total); if (v->hi) count_struct_temps_expr(*v->hi, total); return; }
        if (auto* sl = ast_as<const StructLit*>(&ex)) { for (auto& kv : sl->fields) count_struct_temps_expr(*kv.second, total); return; }
        if (auto* al = ast_as<const ArrayLit*>(&ex)) { for (auto& el : al->elements) count_struct_temps_expr(*el, total); return; }
        if (auto* ne = ast_as<const NewExpr*>(&ex)) {
            total += 8;  // 8-byte rooted GC slot for the newly allocated object
            for (auto& kv : ne->fields) if (kv.second) count_struct_temps_expr(*kv.second, total);
            for (auto& a : ne->args) if (a) count_struct_temps_expr(*a, total);
            return;
        }
        if (auto* d = ast_as<const DerefExpr*>(&ex)) {
            if (d->operand) count_struct_temps_expr(*d->operand, total);
            return;
        }
        // #20: a LambdaExpr allocs a __envtmp$N frame temp of env_size bytes
        // (rounded up to 8). Count it so the frame is sized to hold the env.
        // GC path (use_gc_env): the env itself lives on the GC heap; the frame
        // only needs an 8-byte slot to hold the env_ptr returned by
        // __ember_gc_alloc_env, so count 8 (not env_size).
        if (auto* le = ast_as<const LambdaExpr*>(&ex)) {
            if (le->env_size > 0)
                total += ctx.use_gc_env ? 8 : int32_t((le->env_size + 7) & ~7);
            return;
        }
        // a nested lambda's body is a separate fn (not in this fn's frame);
        // FnHandleExpr/EnumAccessExpr/IntLit/etc: no temps.
    }

    // Chunk c2: pre-count the total frame bytes needed for array-literal
    // backing storage (see arr_temp_counter / alloc_arr_temp). A SLICE array
    // literal `let s: i64[] = [1,2,3];` (and a slice literal used as a call
    // arg or a return value) needs a separate backing region of
    // count*elem_size bytes to hold the elements; the slice local/arg/return
    // itself is only the 16-byte {ptr,len} pair whose ptr points at the
    // backing. A FIXED-ARRAY array literal `let a: i64[3] = [1,2,3];` does NOT
    // need a separate backing temp (its elements go directly into the fixed-
    // array local's own frame slot, already counted by sum_bytes via
    // local_width_bytes(ls->init->ty)). So this pass adds backing bytes ONLY
    // for slice-typed ArrayLits. ex.ty is set by sema before compile_func runs,
    // so the slice-ness and element size are resolvable here. Counting the SUM
    // is a safe over-reservation (backings are short-lived but reserved as
    // full frame slots, mirroring struct temps).
    void count_arr_temps_block(const Block& b, int32_t& total) {
        safety::DepthGuard guard(cg_depth, MAX_COMPILE_DEPTH, "codegen::count_arr_temps_block");
        for (auto& s : b.stmts) count_arr_temps_stmt(*s, total);
    }
    void count_arr_temps_stmt(const Stmt& s, int32_t& total) {
        safety::DepthGuard guard(cg_depth, MAX_COMPILE_DEPTH, "codegen::count_arr_temps_stmt");
        if (ast_as<const StaticAssertStmt*>(&s)) return;
        if (auto* ls = ast_as<const LetStmt*>(&s)) { if (ls->init) count_arr_temps_expr(*ls->init, total); return; }
        if (auto* es = ast_as<const ExprStmt*>(&s)) { count_arr_temps_expr(*es->expr, total); return; }
        if (auto* rs = ast_as<const ReturnStmt*>(&s)) { if (rs->value) count_arr_temps_expr(*rs->value, total); return; }
        if (auto* ds = ast_as<const DeferStmt*>(&s)) { count_arr_temps_expr(*ds->expr, total); return; }
        if (auto* dl = ast_as<const DeleteStmt*>(&s)) { if (dl->expr) count_arr_temps_expr(*dl->expr, total); return; }
        if (auto* is = ast_as<const IfStmt*>(&s)) {
            walk_if(*is, [&](const Expr& e){ count_arr_temps_expr(e, total); }, [&](const Block& b){ count_arr_temps_block(b, total); });
            return;
        }
        if (auto* ws = ast_as<const WhileStmt*>(&s)) { count_arr_temps_expr(*ws->cond, total); count_arr_temps_block(ws->body, total); return; }
        if (auto* ds = ast_as<const DoWhileStmt*>(&s)) { count_arr_temps_block(ds->body, total); count_arr_temps_expr(*ds->cond, total); return; }
        if (auto* fe = ast_as<const ForEachStmt*>(&s)) { count_arr_temps_expr(*fe->iter, total); count_arr_temps_block(fe->body, total); return; }
        if (auto* fs = ast_as<const ForStmt*>(&s)) {
            if (fs->init) count_arr_temps_stmt(*fs->init, total);
            if (fs->cond) count_arr_temps_expr(*fs->cond, total);
            if (fs->step) count_arr_temps_expr(*fs->step, total);
            count_arr_temps_block(fs->body, total); return;
        }
        if (auto* bs = ast_as<const BlockStmt*>(&s)) { count_arr_temps_block(bs->block, total); return; }
        if (auto* sw = ast_as<const SwitchStmt*>(&s)) {
            count_arr_temps_expr(*sw->subject, total);
            for (auto& c : sw->cases) count_arr_temps_block(c.body, total);
            return;
        }
        // Tier 4: recurse into try/catch bodies for array-temp counting.
        if (auto* tc = ast_as<const TryCatchStmt*>(&s)) {
            count_arr_temps_block(tc->try_body, total);
            for (const auto& cc : tc->catches) count_arr_temps_block(cc.body, total);
            return;
        }
        if (auto* th = ast_as<const ThrowStmt*>(&s)) {
            if (th->value) count_arr_temps_expr(*th->value, total);
            return;
        }
        if (auto* ys = ast_as<const YieldStmt*>(&s)) {
            if (ys->value) count_arr_temps_expr(*ys->value, total);
            return;
        }
    }
    void count_arr_temps_expr(const Expr& ex, int32_t& total) {
        safety::DepthGuard guard(cg_depth, MAX_COMPILE_DEPTH, "codegen::count_arr_temps_expr");
        if (auto* al = ast_as<const ArrayLit*>(&ex)) {
            // A slice-typed ArrayLit needs a backing temp (count*elem_size bytes);
            // a fixed-array ArrayLit does not (its elements go into its own
            // local slot). Recurse into elements too (a nested slice ArrayLit
            // inside an element expr would need its own backing).
            if (al->ty && al->ty->is_slice && al->ty->elem) {
                total += int32_t(al->elements.size()) * value_bytes(al->ty->elem.get(), ctx.structs);
            }
            for (auto& el : al->elements) count_arr_temps_expr(*el, total);
            return;
        }
        if (auto* c = ast_as<const CallExpr*>(&ex)) {
            if (c->receiver) count_arr_temps_expr(*c->receiver, total);
            for (auto& a : c->args) count_arr_temps_expr(*a, total);
            return;
        }
        if (auto* b = ast_as<const BinExpr*>(&ex)) { count_arr_temps_expr(*b->lhs, total); count_arr_temps_expr(*b->rhs, total); return; }
        if (auto* u = ast_as<const UnaryExpr*>(&ex)) { count_arr_temps_expr(*u->operand, total); return; }
        if (auto* c = ast_as<const CastExpr*>(&ex)) { count_arr_temps_expr(*c->operand, total); return; }
        if (auto* t = ast_as<const TernaryExpr*>(&ex)) { count_arr_temps_expr(*t->cond, total); count_arr_temps_expr(*t->then_e, total); count_arr_temps_expr(*t->else_e, total); return; }
        if (auto* a = ast_as<const AssignExpr*>(&ex)) { if (a->target) count_arr_temps_expr(*a->target, total); count_arr_temps_expr(*a->value, total); return; }
        if (auto* ix = ast_as<const IndexExpr*>(&ex)) { count_arr_temps_expr(*ix->base, total); count_arr_temps_expr(*ix->index, total); return; }
        if (auto* fx = ast_as<const FieldExpr*>(&ex)) { count_arr_temps_expr(*fx->base, total); return; }
        if (auto* v = ast_as<const ViewExpr*>(&ex)) { count_arr_temps_expr(*v->base, total); if (v->lo) count_arr_temps_expr(*v->lo, total); if (v->hi) count_arr_temps_expr(*v->hi, total); return; }
        if (auto* sl = ast_as<const StructLit*>(&ex)) { for (auto& kv : sl->fields) count_arr_temps_expr(*kv.second, total); return; }
    }

    // Chunk c3: pre-count the total frame bytes needed for string-literal inline
    // decryption temps (see str_temp_counter / alloc_str_temp). Every encrypted
    // StringLit (encrypted && baked_key != 0) needs a backing region of
    // baked_len bytes (8-aligned via alloc_local's local_width_bytes slot
    // discipline) to hold its inline-decrypted plaintext for the expression's
    // lifetime. The slot is rbp-relative and reclaimed at frame teardown, so the
    // plaintext is transient - it lives only on the stack for the expression.
    // Mirrors count_struct_temps_block / count_arr_temps_block. Counting the SUM
    // is a safe over-reservation (temps are short-lived but reserved as full
    // frame slots). baked_len is int64_t but in-tree literals are <256 bytes;
    // cast to int32_t for the total as everywhere else.
    void count_str_temps_block(const Block& b, int32_t& total) {
        safety::DepthGuard guard(cg_depth, MAX_COMPILE_DEPTH, "codegen::count_str_temps_block");
        for (auto& s : b.stmts) count_str_temps_stmt(*s, total);
    }
    void count_str_temps_stmt(const Stmt& s, int32_t& total) {
        safety::DepthGuard guard(cg_depth, MAX_COMPILE_DEPTH, "codegen::count_str_temps_stmt");
        if (ast_as<const StaticAssertStmt*>(&s)) return;
        if (auto* ls = ast_as<const LetStmt*>(&s)) { if (ls->init) count_str_temps_expr(*ls->init, total); return; }
        if (auto* es = ast_as<const ExprStmt*>(&s)) { count_str_temps_expr(*es->expr, total); return; }
        if (auto* rs = ast_as<const ReturnStmt*>(&s)) { if (rs->value) count_str_temps_expr(*rs->value, total); return; }
        if (auto* ds = ast_as<const DeferStmt*>(&s)) { count_str_temps_expr(*ds->expr, total); return; }
        if (auto* is = ast_as<const IfStmt*>(&s)) {
            walk_if(*is, [&](const Expr& e){ count_str_temps_expr(e, total); }, [&](const Block& b){ count_str_temps_block(b, total); });
            return;
        }
        if (auto* ws = ast_as<const WhileStmt*>(&s)) { count_str_temps_expr(*ws->cond, total); count_str_temps_block(ws->body, total); return; }
        if (auto* ds = ast_as<const DoWhileStmt*>(&s)) { count_str_temps_block(ds->body, total); count_str_temps_expr(*ds->cond, total); return; }
        if (auto* fe = ast_as<const ForEachStmt*>(&s)) { count_str_temps_expr(*fe->iter, total); count_str_temps_block(fe->body, total); return; }
        if (auto* fs = ast_as<const ForStmt*>(&s)) {
            if (fs->init) count_str_temps_stmt(*fs->init, total);
            if (fs->cond) count_str_temps_expr(*fs->cond, total);
            if (fs->step) count_str_temps_expr(*fs->step, total);
            count_str_temps_block(fs->body, total); return;
        }
        if (auto* bs = ast_as<const BlockStmt*>(&s)) { count_str_temps_block(bs->block, total); return; }
        if (auto* sw = ast_as<const SwitchStmt*>(&s)) {
            count_str_temps_expr(*sw->subject, total);
            for (auto& c : sw->cases) count_str_temps_block(c.body, total);
            return;
        }
        // Tier 4: recurse into try/catch bodies for string-temp counting.
        if (auto* tc = ast_as<const TryCatchStmt*>(&s)) {
            count_str_temps_block(tc->try_body, total);
            for (const auto& cc : tc->catches) count_str_temps_block(cc.body, total);
            return;
        }
        if (auto* th = ast_as<const ThrowStmt*>(&s)) {
            if (th->value) count_str_temps_expr(*th->value, total);
            return;
        }
        if (auto* ys = ast_as<const YieldStmt*>(&s)) {
            if (ys->value) count_str_temps_expr(*ys->value, total);
            return;
        }
    }
    void count_str_temps_expr(const Expr& ex, int32_t& total) {
        safety::DepthGuard guard(cg_depth, MAX_COMPILE_DEPTH, "codegen::count_str_temps_expr");
        if (auto* lit = ast_as<const StringLit*>(&ex)) {
            if (string_lit_frame_copy(*lit))
                total += int32_t(std::min<int64_t>(lit->baked_len, MAX_STR_TEMP_BYTES));
            return;   // a StringLit has no sub-expressions
        }
        if (auto* c = ast_as<const CallExpr*>(&ex)) {
            if (c->receiver) count_str_temps_expr(*c->receiver, total);
            for (auto& a : c->args) count_str_temps_expr(*a, total);
            return;
        }
        if (auto* b = ast_as<const BinExpr*>(&ex)) { count_str_temps_expr(*b->lhs, total); count_str_temps_expr(*b->rhs, total); return; }
        if (auto* u = ast_as<const UnaryExpr*>(&ex)) { count_str_temps_expr(*u->operand, total); return; }
        if (auto* c = ast_as<const CastExpr*>(&ex)) { count_str_temps_expr(*c->operand, total); return; }
        if (auto* t = ast_as<const TernaryExpr*>(&ex)) { count_str_temps_expr(*t->cond, total); count_str_temps_expr(*t->then_e, total); count_str_temps_expr(*t->else_e, total); return; }
        if (auto* a = ast_as<const AssignExpr*>(&ex)) { if (a->target) count_str_temps_expr(*a->target, total); count_str_temps_expr(*a->value, total); return; }
        if (auto* ix = ast_as<const IndexExpr*>(&ex)) { count_str_temps_expr(*ix->base, total); count_str_temps_expr(*ix->index, total); return; }
        if (auto* fx = ast_as<const FieldExpr*>(&ex)) { count_str_temps_expr(*fx->base, total); return; }
        if (auto* v = ast_as<const ViewExpr*>(&ex)) { count_str_temps_expr(*v->base, total); if (v->lo) count_str_temps_expr(*v->lo, total); if (v->hi) count_str_temps_expr(*v->hi, total); return; }
        if (auto* sl = ast_as<const StructLit*>(&ex)) { for (auto& kv : sl->fields) count_str_temps_expr(*kv.second, total); return; }
        if (auto* al = ast_as<const ArrayLit*>(&ex)) { for (auto& el : al->elements) count_str_temps_expr(*el, total); return; }
    }

    // Item E ("hot local pinning") candidate selection: a purely syntactic,
    // static pre-pass over ONE loop's body (not the whole function - loops
    // are pinned independently, one at a time), counting textual references
    // (reads AND writes) to each name. Same recursive dynamic_cast walking
    // idiom as prescan_block/prescan_stmt/prescan_expr above, just counting
    // instead of tallying call-argument counts.
    void count_pin_refs_block(const Block& b, std::unordered_map<std::string,int>& counts) {
        safety::DepthGuard guard(cg_depth, MAX_COMPILE_DEPTH, "codegen::count_pin_refs_block");
        for (auto& s : b.stmts) count_pin_refs_stmt(*s, counts);
    }
    void count_pin_refs_stmt(const Stmt& s, std::unordered_map<std::string,int>& counts) {
        safety::DepthGuard guard(cg_depth, MAX_COMPILE_DEPTH, "codegen::count_pin_refs_stmt");
        if (ast_as<const StaticAssertStmt*>(&s)) return;
        if (auto* ls = ast_as<const LetStmt*>(&s)) { if (ls->init) count_pin_refs_expr(*ls->init, counts); return; }
        if (auto* es = ast_as<const ExprStmt*>(&s)) { count_pin_refs_expr(*es->expr, counts); return; }
        if (auto* rs = ast_as<const ReturnStmt*>(&s)) { if (rs->value) count_pin_refs_expr(*rs->value, counts); return; }
        if (auto* ds = ast_as<const DeferStmt*>(&s)) { count_pin_refs_expr(*ds->expr, counts); return; }
        if (auto* is = ast_as<const IfStmt*>(&s)) {
            walk_if(*is, [&](const Expr& e){ count_pin_refs_expr(e, counts); }, [&](const Block& b){ count_pin_refs_block(b, counts); });
            return;
        }
        if (auto* ws = ast_as<const WhileStmt*>(&s)) { count_pin_refs_expr(*ws->cond, counts); count_pin_refs_block(ws->body, counts); return; }
        if (auto* ds = ast_as<const DoWhileStmt*>(&s)) { count_pin_refs_block(ds->body, counts); count_pin_refs_expr(*ds->cond, counts); return; }
        if (auto* fe = ast_as<const ForEachStmt*>(&s)) { count_pin_refs_expr(*fe->iter, counts); count_pin_refs_block(fe->body, counts); return; }
        if (auto* fs = ast_as<const ForStmt*>(&s)) {
            if (fs->init) count_pin_refs_stmt(*fs->init, counts);
            if (fs->cond) count_pin_refs_expr(*fs->cond, counts);
            if (fs->step) count_pin_refs_expr(*fs->step, counts);
            count_pin_refs_block(fs->body, counts); return;
        }
        if (auto* bs = ast_as<const BlockStmt*>(&s)) { count_pin_refs_block(bs->block, counts); return; }
        if (auto* sw = ast_as<const SwitchStmt*>(&s)) {
            count_pin_refs_expr(*sw->subject, counts);
            for (auto& c : sw->cases) count_pin_refs_block(c.body, counts);
            return;
        }
        // Tier 4: recurse into try/catch bodies for pin-ref counting.
        if (auto* tc = ast_as<const TryCatchStmt*>(&s)) {
            count_pin_refs_block(tc->try_body, counts);
            for (const auto& cc : tc->catches) count_pin_refs_block(cc.body, counts);
            return;
        }
        if (auto* th = ast_as<const ThrowStmt*>(&s)) {
            if (th->value) count_pin_refs_expr(*th->value, counts);
            return;
        }
        if (auto* ys = ast_as<const YieldStmt*>(&s)) {
            if (ys->value) count_pin_refs_expr(*ys->value, counts);
            return;
        }
    }
    void count_pin_refs_expr(const Expr& ex, std::unordered_map<std::string,int>& counts) {
        safety::DepthGuard guard(cg_depth, MAX_COMPILE_DEPTH, "codegen::count_pin_refs_expr");
        if (auto* id = ast_as<const Ident*>(&ex)) { counts[id->name]++; return; }
        if (auto* c = ast_as<const CallExpr*>(&ex)) {
            if (c->receiver) count_pin_refs_expr(*c->receiver, counts);
            for (auto& a : c->args) count_pin_refs_expr(*a, counts);
            return;
        }
        if (auto* b = ast_as<const BinExpr*>(&ex)) { count_pin_refs_expr(*b->lhs, counts); count_pin_refs_expr(*b->rhs, counts); return; }
        if (auto* u = ast_as<const UnaryExpr*>(&ex)) { count_pin_refs_expr(*u->operand, counts); return; }
        if (auto* c = ast_as<const CastExpr*>(&ex)) { count_pin_refs_expr(*c->operand, counts); return; }
        if (auto* t = ast_as<const TernaryExpr*>(&ex)) {
            count_pin_refs_expr(*t->cond, counts); count_pin_refs_expr(*t->then_e, counts); count_pin_refs_expr(*t->else_e, counts);
            return;
        }
        if (auto* a = ast_as<const AssignExpr*>(&ex)) {
            if (a->target) count_pin_refs_expr(*a->target, counts);
            count_pin_refs_expr(*a->value, counts);
            return;
        }
        if (auto* ix = ast_as<const IndexExpr*>(&ex)) { count_pin_refs_expr(*ix->base, counts); count_pin_refs_expr(*ix->index, counts); return; }
        if (auto* fx = ast_as<const FieldExpr*>(&ex)) { count_pin_refs_expr(*fx->base, counts); return; }
        if (auto* v = ast_as<const ViewExpr*>(&ex)) { count_pin_refs_expr(*v->base, counts); if (v->lo) count_pin_refs_expr(*v->lo, counts); if (v->hi) count_pin_refs_expr(*v->hi, counts); return; }
    }
    // Eligible = a plain scalar local (not slice/array/struct - provably
    // never address-taken under ember's semantics, no escape analysis
    // needed), declared in an OUTER scope (already present in `locals` at
    // the point the loop is reached - a function param, an enclosing `let`,
    // or the ForStmt's own init clause; never a local declared fresh INSIDE
    // the loop body, which is re-initialized every iteration and gains
    // nothing from pinning), referenced at least twice textually within the
    // loop body (N=2 - the smallest threshold where pinning can't lose:
    // below that, the pin-entry load itself costs more than it saves).
    // Returns the single highest-count candidate, or nullopt if none
    // qualify (a tie is broken arbitrarily but deterministically for a
    // given input - which exact candidate wins a tie has no correctness
    // impact, since every candidate considered here is independently safe
    // to pin). v1 pins exactly one register per loop - the simplest correct
    // increment given zero prior register allocation exists.
    // Names captured BY REFERENCE by any lambda created in this function: a
    // write through the env pointer bypasses a pinned register, so such a
    // name is never pinnable (F33). Computed once, lazily.
    bool byref_names_ready = false;
    std::unordered_set<std::string> byref_captured_names;
    void ensure_byref_names() {
        if (byref_names_ready) return;
        byref_names_ready = true;
        AstVisitor v;
        v.ef = [&](const Expr& x) {
            if (auto* le = ast_as<const LambdaExpr*>(&x)) {
                for (size_t i = 0; i < le->captures.size(); ++i)
                    if (i < le->capture_by_ref.size() && le->capture_by_ref[i])
                        byref_captured_names.insert(le->captures[i]);
                for (auto& n : le->ref_capture_names) byref_captured_names.insert(n);
            }
        };
        v.block(f.body);
    }
    // A single-GP-word scalar that is safe to hold in rbx (F33): plain
    // integer / bool / fn handle (8-byte slot). Never a two-word lambda or
    // slice, an aggregate, or a float (xmm convention).
    static bool pinnable_type(const Type* t) {
        if (!t || t->is_slice || t->is_lambda || t->is_gc_ref || t->array_len > 0 || !t->struct_name.empty()) return false;
        return t->is_int() || t->is_bool() || t->is_fn_handle;
    }
    std::optional<std::string> find_pin_candidate(const Block& loop_body) {
        // F33: a try/catch inside the loop restores rbx from its setjmp buffer
        // (the value at try entry) on a throw, leaving the pin stale. Don't
        // pin such loops at all.
        if (block_contains_try(loop_body)) return std::nullopt;
        // GA-LANG-01: an unwind pad is a handler too (same stale-rbx hazard).
        if (block_installs_unwind_pad(loop_body)) return std::nullopt;
        ensure_byref_names();
        std::unordered_map<std::string,int> counts;
        count_pin_refs_block(loop_body, counts);
        std::string best; int best_count = 0;
        for (auto& kv : counts) {
            if (kv.second < 2) continue; // Task 2's N=2 floor
            auto lit = locals.find(kv.first);
            if (lit == locals.end()) continue; // not an outer-scope local at all (e.g. a global, or unresolved)
            auto tit = local_types.find(kv.first);
            if (tit == local_types.end() || !tit->second) continue;
            const Type* t = tit->second;
            // F33: allow-list only single-GP-word scalars. The pin fast paths
            // in eval()'s Ident case and AssignExpr's Ident-target case move
            // ONE GP register; a 16-byte lambda {slot, env_ptr} pinned here
            // left rdx stale as the env pointer (script-controlled read).
            if (!pinnable_type(t)) continue;
            if (byref_captured_names.count(kv.first)) continue;
            // lambda captures of a lambda body live in the env, not a slot
            if (compiling_lambda && lambda_captures.count(kv.first)) continue;
            if (kv.second > best_count) { best = kv.first; best_count = kv.second; }
        }
        if (best_count == 0) return std::nullopt;
        return best;
    }

    static int int_bits(const Type* t) {
        if (!t) return 64;
        switch (t->prim) {
        case Prim::I8: case Prim::U8: return 8;
        case Prim::I16: case Prim::U16: return 16;
        case Prim::I32: case Prim::U32: return 32;
        default: return 64;
        }
    }
    void normalize_rax(const Type* t) {
        // RC41 (K3-N2 tree-walker side): a plain bool is one byte; its
        // canonical register form is 0/1 zero-extended from al. A bool read
        // as a wider word (a capture slot, a packed bool field copied with
        // its neighbours, a native returning only al) must not let the upper
        // bytes turn `false` into "nonzero". movzx eax, al (0F B6 C0) also
        // clears bits 32..63.
        if (t && t->is_bool() && !t->is_fn_handle) {
            e.byte(0x0F); e.byte(0xB6); e.byte(0xC0);   // movzx eax, al
            return;
        }
        if (!t || !t->is_int() || t->is_fn_handle || !t->struct_name.empty()) return;
        int bits = int_bits(t);
        if (bits == 64) return;
        if (bits == 32) {
            if (t->is_uint()) { e.byte(0x89); e.byte(0xC0); } // mov eax,eax
            else { e.byte(0x48); e.byte(0x63); e.byte(0xC0); } // movsxd rax,eax
            return;
        }
        e.byte(0x48); e.byte(0xC1); e.byte(t->is_uint() ? 0xE0 : 0xE0); e.byte(uint8_t(64-bits));
        e.byte(0x48); e.byte(0xC1); e.byte(t->is_uint() ? 0xE8 : 0xF8); e.byte(uint8_t(64-bits));
    }
    // D3: signed division is checked at the operand width `bits`: sign-extend both
    // operands first (rax = dividend, rcx = divisor), then MIN_w / -1 and
    // MIN_w % -1 trap DivOverflow. Mirrors thin_emit.cpp emit_integer_divmod.
    static int div_bits(const Type* t) {
        return (t && t->is_int() && !t->is_fn_handle && t->struct_name.empty()) ? int_bits(t) : 64;
    }
    // D2 (--debug): is `t` a plain signed int whose + - * neg ++ -- are checked?
    bool chk_signed(const Type* t) const { return ctx.checked_arith && t && t->is_checked_signed(); }
    // D2: checked signed add/sub/mul at `bits`. rax = lhs, rcx = rhs. Leaves the
    // exact (64-bit) result in rax; the caller's normalize_rax is then a no-op
    // for an in-range value. Traps IntegerOverflow otherwise. Uses rax/rcx/r11.
    void emit_checked_binop(BinExpr::Op op, int bits) {
        auto sx = [&](bool is_rcx) {
            if (bits >= 64) return;
            if (bits == 32) { e.byte(0x48); e.byte(0x63); e.byte(is_rcx ? 0xC9 : 0xC0); return; }
            e.byte(0x48); e.byte(0xC1); e.byte(is_rcx ? 0xE1 : 0xE0); e.byte(uint8_t(64 - bits));
            e.byte(0x48); e.byte(0xC1); e.byte(is_rcx ? 0xF9 : 0xF8); e.byte(uint8_t(64 - bits));
        };
        sx(false); sx(true);
        if (dbg) e.mov_reg_reg(Reg::r9, Reg::rax);   // preserve lhs for trap operands
        switch (op) {
            case BinExpr::Op::Sub: e.sub_reg_reg(Reg::rax, Reg::rcx); break;
            case BinExpr::Op::Mul: e.imul_reg_reg(Reg::rax, Reg::rcx); break;
            default:               e.add_reg_reg(Reg::rax, Reg::rcx); break;
        }
        Label ok = e.alloc_label();
        if (bits >= 64) {
            e.jcc(Cond::no, ok);
        } else {
            e.mov_reg_reg(Reg::r11, Reg::rax);
            e.byte(0x49); e.byte(0xC1); e.byte(0xE3); e.byte(uint8_t(64 - bits));  // shl r11, 64-bits
            e.byte(0x49); e.byte(0xC1); e.byte(0xFB); e.byte(uint8_t(64 - bits));  // sar r11, 64-bits
            e.cmp_reg_reg(Reg::r11, Reg::rax);
            e.jcc(Cond::e, ok);
        }
        { const TrapOps oops{Reg::r9, false, Reg::rcx, 0, TrapOpMode::Pair};
          emit_trap(int(TrapReason::IntegerOverflow), "signed integer overflow", &oops); }
        e.bind(ok);
    }
    // D2: checked signed negate of rax at `bits` (traps on MIN_w).
    void emit_checked_neg(int bits) {
        if (bits < 64) {
            if (bits == 32) { e.byte(0x48); e.byte(0x63); e.byte(0xC0); }
            else { e.byte(0x48); e.byte(0xC1); e.byte(0xE0); e.byte(uint8_t(64 - bits));
                   e.byte(0x48); e.byte(0xC1); e.byte(0xF8); e.byte(uint8_t(64 - bits)); }
        }
        Label ok = e.alloc_label();
        mov_imm64(Reg::r11, bits >= 64 ? INT64_MIN : -(int64_t(1) << (bits - 1)));
        e.cmp_reg_reg(Reg::rax, Reg::r11);
        e.jcc(Cond::ne, ok);
        { const TrapOps nops{Reg::rax, true, Reg::rax, 0, TrapOpMode::Single};
          emit_trap(int(TrapReason::IntegerOverflow), "signed integer overflow", &nops); }
        e.bind(ok);
        e.byte(0x48); e.byte(0xF7); e.byte(0xD8);   // neg rax
    }
    void emit_integer_divmod(bool want_mod, bool is_unsigned, int bits = 64) {
        if (!is_unsigned && bits < 64) {
            if (bits == 32) {
                e.byte(0x48); e.byte(0x63); e.byte(0xC0);    // movsxd rax,eax
                e.byte(0x48); e.byte(0x63); e.byte(0xC9);    // movsxd rcx,ecx
            } else {
                e.byte(0x48); e.byte(0xC1); e.byte(0xE0); e.byte(uint8_t(64 - bits));  // shl rax
                e.byte(0x48); e.byte(0xC1); e.byte(0xF8); e.byte(uint8_t(64 - bits));  // sar rax
                e.byte(0x48); e.byte(0xC1); e.byte(0xE1); e.byte(uint8_t(64 - bits));  // shl rcx
                e.byte(0x48); e.byte(0xC1); e.byte(0xF9); e.byte(uint8_t(64 - bits));  // sar rcx
            }
        }
        Label nonzero = e.alloc_label();
        e.cmp_reg_imm32(Reg::rcx, 0); e.jcc(Cond::ne, nonzero);
        { const TrapOps zops{Reg::rax, true, Reg::rcx, 0, is_unsigned ? TrapOpMode::PairUnsigned : TrapOpMode::Pair};
          emit_trap(int(TrapReason::DivByZero), "integer division by zero", &zops); }
        e.bind(nonzero);
        if (!is_unsigned) {
            Label safe = e.alloc_label(), overflow = e.alloc_label();
            e.cmp_reg_imm32(Reg::rcx, -1); e.jcc(Cond::ne, safe);
            mov_imm64(Reg::r10, bits >= 64 ? INT64_MIN : -(int64_t(1) << (bits - 1)));
            e.cmp_reg_reg(Reg::rax, Reg::r10); e.jcc(Cond::e, overflow);
            e.jmp(safe); e.bind(overflow);
            { const TrapOps oops{Reg::rax, true, Reg::rcx, -1};
              emit_trap(int(TrapReason::DivOverflow), "signed division overflow", &oops); }
            e.bind(safe);
            e.byte(0x48); e.byte(0x99);              // cqo
            e.byte(0x48); e.byte(0xF7); e.byte(0xF9); // idiv rcx
        } else {
            e.byte(0x48); e.byte(0x31); e.byte(0xD2); // xor rdx,rdx
            e.byte(0x48); e.byte(0xF7); e.byte(0xF1); // div rcx
        }
        if (want_mod) e.mov_reg_reg(Reg::rax, Reg::rdx);
    }

    // --- expression evaluation: int/bool result in rax, float in xmm0 ---
    void eval(const Expr& ex);

    bool local_value_offset(const Expr& ex, int32_t& off, const Type*& ty) const {
        if (auto* id = ast_as<const Ident*>(&ex)) {
            auto it = locals.find(id->name);
            if (it == locals.end()) return false;
            off = it->second;
            auto tt = local_types.find(id->name);
            ty = tt == local_types.end() ? ex.ty : tt->second;
            return true;
        }
        if (auto* fl = ast_as<const FieldExpr*>(&ex)) {
            const Type* base_ty = nullptr;
            if (!local_value_offset(*fl->base, off, base_ty) || !ctx.structs ||
                !is_struct_value_type(base_ty, ctx.structs)) return false;
            auto sit = ctx.structs->find(base_ty->struct_name);
            if (sit == ctx.structs->end()) return false;
            auto fit = sit->second.fields.find(fl->field);
            if (fit == sit->second.fields.end()) return false;
            off += fit->second.offset;
            ty = fit->second.ty;
            return true;
        }
        return false;
    }

    // Materialize a value directly into Ember-layout memory. Aggregates never
    // acquire a fake scalar-register representation: nested literals recurse,
    // and existing aggregate locals are copied by their exact packed extent.
    void store_value_to_memory(const Expr& value, const Type* t, Reg dst, int32_t off) {
        if (is_struct_value_type(t, ctx.structs)) {
            const StructLayout& layout = ctx.structs->at(t->struct_name);
            if (auto* lit = ast_as<const StructLit*>(&value)) {
                if (layout.is_payload_enum) {
                    // GA-LANG-13: zero entire tagged union, write tag at +0, store payload fields.
                    mov_imm64(Reg::rax, 0);
                    for (int32_t k = 0; k < layout.size; ) {
                        const int32_t rem = layout.size - k;
                        const int32_t c = rem >= 8 ? 8 : rem >= 4 ? 4 : rem >= 2 ? 2 : 1;
                        e.store_rax_elem(dst, off + k, c);
                        k += c;
                    }
                    const PayloadVariantLayout* vl = layout.find_variant(lit->type_name);
                    if (!vl) cg_fail("unknown payload enum variant '" + lit->type_name + "'");
                    mov_imm64(Reg::rax, vl->tag);
                    e.store_rax_elem(dst, off, layout.tag_size);
                    for (const auto& kv : lit->fields) {
                        const PayloadVariantFieldLayout* vf = vl->find_field(kv.first);
                        if (vf)
                            store_value_to_memory(*kv.second, vf->ty, dst,
                                                  off + layout.payload_off + vf->rel_offset);
                    }
                    return;
                }
                // GA-LANG-17: zero padding bytes for aligned (@layout(c) / host) structs
                // so padding is deterministic and never leaks stale stack bytes.
                if (layout.alignment > 1) {
                    mov_imm64(Reg::rax, 0);
                    for (int32_t k = 0; k < layout.size; ) {
                        const int32_t rem = layout.size - k;
                        const int32_t c = rem >= 8 ? 8 : rem >= 4 ? 4 : rem >= 2 ? 2 : 1;
                        e.store_rax_elem(dst, off + k, c);
                        k += c;
                    }
                }
                for (const auto& kv : lit->fields) {
                    auto fit = layout.fields.find(kv.first);
                    if (fit != layout.fields.end())
                        store_value_to_memory(*kv.second, fit->second.ty, dst,
                                              off + fit->second.offset);
                }
                return;
            }
            int32_t src_off = 0; const Type* src_ty = nullptr;
            if (local_value_offset(value, src_off, src_ty)) {
                copy_bytes(dst, off, Reg::rbp, src_off, layout.size);
                return;
            }
            // K3: any other struct-valued source (global, element, nested
            // field, struct-returning call) is written by its exact size -
            // never silently skipped. Every caller hands a FRESH destination
            // (a let slot not yet bound, a literal's backing, a value temp),
            // so the value is materialized straight into it (R1: no extra
            // per-site temp).
            if (dst != Reg::rbp) cg_fail("aggregate field store into a non-frame destination");
            materialize_into(value, t, off);
            return;
        }
        if (t && t->array_len > 0) {
            int32_t src_off = 0; const Type* src_ty = nullptr;
            if (local_value_offset(value, src_off, src_ty)) {
                copy_bytes(dst, off, Reg::rbp, src_off, value_bytes(t, ctx.structs));
                return;
            }
            if (dst != Reg::rbp) cg_fail("aggregate element store into a non-frame destination");
            materialize_into(value, t, off);
            return;
        }
        eval(value);
        if (t && (t->is_slice || t->is_lambda)) {
            e.store_reg_mem(dst, off, Reg::rax);
            e.store_reg_mem(dst, off + 8, Reg::rdx);
        } else if (t && t->prim == Prim::F64) e.movsd_mem_xmm(dst, off, Xmm::xmm0);
        else if (t && t->prim == Prim::F32) e.movss_mem_xmm(dst, off, Xmm::xmm0);
        else {
            const int32_t w = value_bytes(t, ctx.structs);
            if (w != 1 && w != 2 && w != 4 && w != 8) cg_fail("scalar of unsupported width");
            normalize_rax(t);
            e.store_rax_elem(dst, off, w);
        }
    }

    // load a value (int or float) from a stack slot [rbp + off]
    void load_slot(int32_t off, const Type* t) {
        if (t->prim == Prim::F64) e.movsd_xmm_mem(Xmm::xmm0, Reg::rbp, off);
        else if (t->is_float()) e.movss_xmm_mem(Xmm::xmm0, Reg::rbp, off);
        else { e.load_reg_mem(Reg::rax, Reg::rbp, off); normalize_rax(t); }
    }
    // store rax (int) or xmm0 (float) to a stack slot [rbp + off]
    void store_slot(int32_t off, const Type* t) {
        if (t->prim == Prim::F64) e.movsd_mem_xmm(Reg::rbp, off, Xmm::xmm0);
        else if (t->is_float()) e.movss_mem_xmm(Reg::rbp, off, Xmm::xmm0);
        else { normalize_rax(t); // mov [rbp+off], rax  -> REX.W 89 /r mod=10 reg=rax rm=rbp
            e.byte(0x48); e.byte(0x89);
            e.byte(0x85 | 0); // mod=10, reg=0(rax), rm=5(rbp) -> 10 000 101 = 0x85
            // actually modrm(0b10, rax=0, rbp=5) = (2<<6)|(0<<3)|5 = 0x85. correct.
            // but we already emitted 0x85 above; need disp32
            e.imm32(off);
        }
    }
    // Actually the above hand-encoded store is fragile; use a helper via emitter.
    // (Replaced below by a proper emitter method call.)

    // ── Precise GC: shadow-stack frame-record maintenance ───────────────
    // The prologue links a GcFrameRecord (living in this frame's reserved
    // 24-byte region at gc_rec_off) onto context_t::gc_frame_head; the
    // epilogue unlinks it (restores the head to the record's `prev`). The
    // collector (ext_gc's trace callback) walks the chain from the head and
    // reports each frame's mapped GC-pointer slots. Emitted only when
    // gc_active() (use_gc_env). The head is addressed via [r14 + off] when
    // use_context_reg, else via the baked gc_frame_head_ptr (a void** pointing
    // at &ctx.gc_frame_head). Safe across try/catch (the catch longjmp restores
    // rsp/rbp to the catching frame, which re-runs no prologue, but its record
    // is already linked; an abandoned frame's record stays linked only until a
    // host trap longjmp, which reset_for_call() clears).
    // ── Precise GC: write barrier emission ───────────────────────────────
    // Emit a call to the c1 write barrier (__ember_gc_write_barrier) recording
    // that `owner` (a GC-managed object, e.g. a lambda env) now references
    // `child`. Called by generated code whenever it stores a GC child into a
    // GC-managed object. The barrier is a no-op on the current non-generational
    // collector for null/non-live pairs (the c1 contract), so it is SAFE to
    // call unconditionally from these store sites even when the stored value is
    // a scalar (the barrier ignores it). Emitted only when gc_active()
    // (use_gc_env) AND the barrier native is registered; otherwise no bytes
    // (byte-identical to the pre-barrier path, so the default-off / GC-disabled
    // path is zero-cost). Caller contract: on entry rcx = owner (the GC object
    // ptr), rax = child (the just-stored value); both are volatile and free
    // after this (the capture loop reloads them next iteration). Stack is
    // 16-aligned at entry (frame base); the sub rsp,32 shadow keeps it so.
    void emit_gc_write_barrier_call() {
        if (!gc_active()) return;
        const NativeSig* bsig = native_named("__ember_gc_write_barrier");
        if (!bsig || !bsig->fn_ptr) return;  // native not registered -> no barrier
        // Win64 i64(i64,i64): owner in rcx (already there), child in rdx.
        e.mov_reg_reg(Reg::rdx, Reg::rax);   // arg 1 = child (the stored value)
        // arg 0 = owner already in rcx (the env base). sub rsp,32 shadow space
        // (keeps rsp%16==0 before the call). call + add rsp,32.
        const int32_t bf = call_frame(32);
        e.sub_reg_imm32(Reg::rsp, bf);
        // Load the fn ptr via the symbolic native fixup (relocatable + .em-safe).
        e.mov_reg_native(Reg::rax, "__ember_gc_write_barrier");
        PendingNative pending;
        pending.binding.code_offset = e.native_fixups().back().code_offset;
        pending.binding.name = "__ember_gc_write_barrier";
        pending.binding.ret = bsig->ret;
        pending.binding.params = bsig->params;
        pending.target = bsig->fn_ptr;
        pending_natives.push_back(std::move(pending));
        aligned_call_reg(Reg::rax);
        e.add_reg_imm32(Reg::rsp, bf);
    }

    // Tier 3 GC: check that a GC heap pointer in `ptr_reg` is non-null AND not
    // explicitly deleted (`*(uint32_t*)(ptr - 8) == 0`). Preserves `ptr_reg`;
    // clobbers r10 only.
    void emit_gc_deref_check(Reg ptr_reg) {
        Label non_null = e.alloc_label();
        Label live_ok = e.alloc_label();
        e.cmp_reg_imm32(ptr_reg, 0);
        e.jcc(Cond::ne, non_null);
        emit_trap(int(TrapReason::NullDeref), "null pointer dereference");
        e.bind(non_null);
        const bool is_rax = (ptr_reg == Reg::rax);
        if (is_rax) e.mov_reg_reg(Reg::r10, Reg::rax);
        e.load_elem_to_rax(is_rax ? Reg::r10 : ptr_reg, -8, 4, false);
        e.cmp_reg_imm32(Reg::rax, 0);
        e.jcc(Cond::e, live_ok);
        emit_trap(int(TrapReason::NullDeref), "use-after-free: access to deleted heap object");
        e.bind(live_ok);
        if (is_rax) e.mov_reg_reg(Reg::rax, Reg::r10);
    }

    // Tier 3 GC: allocate `size` bytes on the GcHeap with exact `ref_offs`.
    void emit_gc_alloc_obj(int64_t size, const std::vector<uint32_t>& ref_offs) {
        bool fits_mask = true;
        uint64_t mask = 0;
        for (uint32_t off : ref_offs) {
            if ((off & 7u) != 0 || (off / 8u) >= 64u) { fits_mask = false; break; }
            mask |= (1ull << (off / 8u));
        }
        if (fits_mask) {
            const NativeSig* sig = native_named("__ember_gc_alloc_obj");
            if (sig && sig->fn_ptr) {
                const int32_t af = call_frame(32);
                e.sub_reg_imm32(Reg::rsp, af);
                mov_imm64(Reg::rcx, size);
                mov_imm64(Reg::rdx, int64_t(mask));
                emit_counted_named_native(sig->fn_ptr, "__ember_gc_alloc_obj", "gc object alloc");
                e.add_reg_imm32(Reg::rsp, af);
                Label ok = e.alloc_label();
                e.cmp_reg_imm32(Reg::rax, 0);
                e.jcc(Cond::ne, ok);
                emit_trap(int(TrapReason::OutOfMemory), "gc heap quota exceeded");
                e.bind(ok);
                return;
            }
        } else {
            const NativeSig* sb = native_named("__ember_gc_ref_begin");
            const NativeSig* sa = native_named("__ember_gc_ref_add");
            const NativeSig* ss = native_named("__ember_gc_alloc_staged");
            if (sb && sb->fn_ptr && sa && sa->fn_ptr && ss && ss->fn_ptr) {
                const int32_t af = call_frame(32);
                e.sub_reg_imm32(Reg::rsp, af);
                emit_counted_named_native(sb->fn_ptr, "__ember_gc_ref_begin", "gc ref begin");
                for (uint32_t off : ref_offs) {
                    mov_imm64(Reg::rcx, int64_t(off));
                    emit_counted_named_native(sa->fn_ptr, "__ember_gc_ref_add", "gc ref add");
                }
                mov_imm64(Reg::rcx, size);
                emit_counted_named_native(ss->fn_ptr, "__ember_gc_alloc_staged", "gc staged alloc");
                e.add_reg_imm32(Reg::rsp, af);
                Label ok = e.alloc_label();
                e.cmp_reg_imm32(Reg::rax, 0);
                e.jcc(Cond::ne, ok);
                emit_trap(int(TrapReason::OutOfMemory), "gc heap quota exceeded");
                e.bind(ok);
                return;
            }
        }
        emit_trap(int(TrapReason::IllegalInstruction),
                  "gc object allocation requires the gc extension to be registered");
    }

    // Tier 3 GC: call `__ember_gc_delete_obj(ptr)` with ptr in rcx.
    void emit_gc_delete_obj() {
        const NativeSig* sig = native_named("__ember_gc_delete_obj");
        if (sig && sig->fn_ptr) {
            const int32_t af = call_frame(32);
            e.sub_reg_imm32(Reg::rsp, af);
            emit_counted_named_native(sig->fn_ptr, "__ember_gc_delete_obj", "gc object delete");
            e.add_reg_imm32(Reg::rsp, af);
        } else {
            emit_trap(int(TrapReason::IllegalInstruction),
                      "gc delete requires the gc extension to be registered");
        }
    }

    void emit_gc_frame_record_prologue() {
        if (!gc_active() || !gc_map) return;
        // record.prev = current head
        emit_load_gc_head(Reg::rax);
        e.store_reg_mem(Reg::rbp, gc_rec_off, Reg::rax);
        // record.frame_base = rbp
        e.store_reg_mem(Reg::rbp, gc_rec_base_off, Reg::rbp);
        // record.map = &gc_map (baked imm64; process-local, stable for fn life)
        mov_imm64(Reg::rax, reinterpret_cast<int64_t>(gc_map.get()));
        e.store_reg_mem(Reg::rbp, gc_rec_map_off, Reg::rax);
        // new head = &record (lea rbp + gc_rec_off)
        e.mov_reg_reg(Reg::rax, Reg::rbp);
        e.add_reg_imm32(Reg::rax, gc_rec_off);
        emit_store_gc_head(Reg::rax);
    }
    void emit_gc_frame_record_epilogue() {
        if (!gc_active() || !gc_map) return;
        // head = record.prev (unlink this frame). CRITICAL: do NOT clobber rax
        // (it holds the i64 return value at every ReturnStmt + fallthrough exit).
        // Use r11 as the scratch (volatile, not the return reg, not rbx/rbp). The
        // unlink loads record.prev into r11, then stores r11 into the head.
        e.load_reg_mem(Reg::r11, Reg::rbp, gc_rec_off);
        emit_store_gc_head(Reg::r11);
    }
    // Load context_t::gc_frame_head into `dst`. use_context_reg reads
    // [r14 + off]; else reads the baked [*gc_frame_head_ptr] (a mov r,[imm64]).
    void emit_load_gc_head(Reg dst) {
        if (ctx.use_context_reg) {
            e.load_reg_mem(dst, Reg::r14, context_offsets::gc_frame_head());
        } else {
            // mov dst, imm64(&gc_frame_head); mov dst, [dst]
            mov_imm64(dst, reinterpret_cast<int64_t>(ctx.gc_frame_head_ptr));
            e.load_reg_mem(dst, dst, 0);
        }
    }
    // Store `src` into context_t::gc_frame_head. Uses r11 as the address
    // scratch in baked mode (r11 is volatile + free in BOTH the prologue (no
    // value live yet) and the epilogue (rax holds the i64 return value there
    // and MUST NOT be clobbered)); if src == r11, falls back to r10. This keeps
    // the return value in rax safe at every exit.
    void emit_store_gc_head(Reg src) {
        if (ctx.use_context_reg) {
            e.store_reg_mem(Reg::r14, context_offsets::gc_frame_head(), src);
        } else {
            Reg scratch = (src == Reg::r11) ? Reg::r10 : Reg::r11;
            mov_imm64(scratch, reinterpret_cast<int64_t>(ctx.gc_frame_head_ptr));
            e.store_reg_mem(scratch, 0, src);
        }
    }

    void emit_epilogue() {
        // Precise GC: unlink this frame's record BEFORE tearing down the frame
        // (the record lives in this frame, so it must be unlinked while rbp
        // still points at it). Runs at the single shared exit path so every
        // normal return (every ReturnStmt + implicit fallthrough) is covered.
        emit_gc_frame_record_epilogue();
        // Unconditional rbx restore (Item E, register-pinning prerequisite):
        // every function saves rbx to a reserved frame slot in its prologue
        // regardless of whether it personally uses the hot-local pin, so rbx
        // preservation is an ember-internal ABI invariant independent of any
        // callee's own implementation - exactly like a real Win64
        // callee-saved register. Without this, a script-to-script call has
        // no guarantee a caller's pinned rbx value survives the callee's own
        // (possibly conflicting) use of the same register. Restored via a
        // plain load from the reserved slot (NOT pop) while the frame is
        // still live, before rsp/rbp are torn down - this is the single
        // shared exit path (every ReturnStmt and the implicit fallthrough
        // all call this), so one edit here covers every exit uniformly.
        e.load_reg_mem(Reg::rbx, Reg::rbp, rbx_save_offset);
        // (Stage 1 local regalloc uses volatile r10 — no callee-saved restore here.)
        // F73: emitted as raw bytes so the emitter's LINEAR rsp-parity tracker
        // is NOT moved: an early `return` is followed by sibling code that
        // runs at the statement-level parity, and the tracked mov/pop would
        // leave it at 8 for everything emitted after the return (making
        // every later parity-aware call frame misaligned).
        e.byte(0x48); e.byte(0x89); e.byte(0xEC);   // mov rsp, rbp
        e.byte(0x5D);                               // pop rbp
        e.ret();
    }

    // loop context for break/continue (docs/spec/CODEGEN_SPEC.md). v0.x codegen had these
    // as silent no-ops (fall-through bug surfaced by the spectator_list port).
    // is_switch: a switch pushes a frame too (so `break` can exit it via the
    // same mechanism) but `continue` must skip past it to the nearest real
    // loop - switch is a break-only construct, not a loop.
    struct LoopCtx {
        Label cont;
        Label brk;
        bool is_switch = false;
        size_t cleanup_depth = 0; // lexical cleanup scopes retained by this transfer
        int32_t catch_depth = 0;  // active try handlers retained by this transfer
    };
    std::vector<LoopCtx> loops;
    // Lexical count of try bodies currently being emitted. A return, or a
    // break/continue that exits a try, must pop those runtime handlers before
    // transferring control or context_t retains a checkpoint into a dead frame.
    int32_t active_try_depth = 0;

    // RC32 (ThinLowerer::emit_match_default parity): the default dispatch
    // after a match's compare chain. Sema allows at most one `_` arm; it is
    // tried after every pattern arm. A guarded `_` runs only when its guard is
    // true; otherwise no arm runs (the guard used to be ignored).
    void emit_match_default(const MatchStmt& ms, int wildcard_idx,
                            const std::vector<Label>& arm_labels, Label end_label) {
        if (wildcard_idx < 0) { e.jmp(end_label); return; }
        const MatchArm& wa = ms.arms[size_t(wildcard_idx)];
        if (!wa.guard) { e.jmp(arm_labels[size_t(wildcard_idx)]); return; }
        eval(*wa.guard);
        e.cmp_reg_imm32(Reg::rax, 0);
        e.jcc(Cond::e, end_label);                   // guard false -> no arm
        e.jmp(arm_labels[size_t(wildcard_idx)]);
    }
    void emit_catch_unwind_to(int32_t retained_depth) {
        const int32_t pops = active_try_depth - retained_depth;
        if (pops <= 0 || !ctx.use_context_reg) return;
        e.load_reg_mem32(Reg::r10, Reg::r14, context_offsets::catch_depth());
        // Over-pop guard (r10 only: rax/xmm0 may hold a return value): a
        // depth in [0, pops) traps instead of being driven negative. Scope:
        // catch_depth is loaded ZERO-extended and compared unsigned, so an
        // ALREADY-negative depth (e.g. -1 = 0xFFFFFFFF) passes this guard
        // and is decremented further. That is not a memory hazard: every
        // site that indexes catch_bufs with the depth bounds it itself (try
        // entry: unsigned depth < MAX_CATCH_DEPTH; throw: signed depth > 0
        // and unsigned depth <= MAX_CATCH_DEPTH), so a negative depth only
        // ever reaches a trap.
        Label pop_ok = e.alloc_label();
        e.cmp_reg_imm32(Reg::r10, pops);
        e.jcc(Cond::ae, pop_ok);                         // unsigned: depth >= pops
        emit_trap(int(TrapReason::IllegalInstruction),
                  "corrupt catch stack: try/catch pop below depth 0");
        e.bind(pop_ok);
        e.sub_reg_imm32(Reg::r10, pops);
        e.store_reg_mem32(Reg::r14, context_offsets::catch_depth(), Reg::r10);
    }

    // Item E ("hot local pinning"): at most one pin active at a time,
    // scoped to a single loop's duration (entered/cleared around a
    // WhileStmt/ForStmt's body exactly like `loops.push_back`/`pop_back`
    // above). The register is fixed fleet-wide (rbx - see Step 0's
    // unconditional prologue/epilogue save/restore, the ABI-style contract
    // that makes pinning safe across script-to-script calls). While active,
    // eval()'s Ident case and AssignExpr's Ident-target case fast-path
    // reads/writes of the matching name through the register instead of
    // reloading from [rbp+off] - but the stack slot stays the always-synced
    // backing store (write-through on every write), so nothing outside
    // those two fast paths needs to know pinning exists at all.
    struct PinState { std::string name; int32_t offset; Reg reg; };
    std::optional<PinState> active_pin;
    // The pin applies only to the SAME variable it was taken for: an inner
    // `let` that shadows the pinned name inside the loop gets its own slot and
    // must not read/write the outer variable's register (F33 hardening).
    bool pin_matches(const std::string& name) const {
        if (!active_pin || active_pin->name != name) return false;
        if (compiling_lambda && lambda_captures.count(name) && !locals.count(name)) return false;
        auto it = locals.find(name);
        if (it == locals.end() || it->second != active_pin->offset) return false;
        auto tt = local_types.find(name);
        return tt != local_types.end() && pinnable_type(tt->second);
    }

    // enable_local_regalloc mirrors ctx.enable_local_regalloc, captured once in
    // the CG ctor so the BinExpr eval path reads a cheap member instead of
    // threading ctx through every eval recursion.
    bool enable_local_regalloc = false;
    // r10_holding_lhs: true while the volatile scratch r10 holds a BinExpr LHS
    // across an RHS eval that contains NO r10-clobbering operation. r10 is volatile
    // (no prologue save/restore needed -> ZERO tax on any function, unlike a
    // callee-saved holding register which would need per-function save/restore
    // and can net WORSE on call-heavy code where the tax exceeds the per-BinExpr
    // win). A RHS that clobbers r10 falls back to the push/pop path (the stack).
    // A NESTED BinExpr whose r10 is already claimed also falls back (a single
    // holding register can't nest). Cleared after the op.
    bool r10_holding_lhs = false;
    // Does `ex` transitively contain anything that CLOBBERS r10? The regalloc's
    // r10 holding path is only safe when the RHS leaves r10 untouched. r10 is
    // clobbered by: (a) a CallExpr (r10 is volatile); (b) a SIGNED Div/Mod
    // (emit_integer_divmod's signed overflow check does `mov r10, INT64_MIN`);
    // (c) a global struct/array/slice access (the IndexExpr/FieldExpr global
    // base path does `mov r10, GlobalsBase` + copy_bytes through r10). A scalar
    // global read, a local-array/slice index, and arithmetic other than signed
    // div/mod are all r10-safe. Conservative: if in doubt, return true (fallback
    // to push/pop) — correctness over the micro-win.
    bool expr_clobbers_r10(const Expr& ex) const {
        // F194: ALLOW-list. Only node kinds whose eval is known to leave r10
        // untouched return false; anything else (including any future node
        // kind that emits a call) defaults to "clobbers" so the regalloc
        // holding path falls back to the stack.
        if (ast_as<const IntLit*>(&ex) || ast_as<const BoolLit*>(&ex) ||
            ast_as<const FloatLit*>(&ex) || ast_as<const FnHandleExpr*>(&ex) ||
            ast_as<const SizeofExpr*>(&ex) || ast_as<const OffsetofExpr*>(&ex))
            return false;
        if (ast_as<const Ident*>(&ex)) return false;   // rax/rdx/rcx/r11 only
        if (auto* lit = ast_as<const StringLit*>(&ex)) {
            // A literal copied into its frame buffer (decrypt, or the plain
            // key-0 copy) goes through r10/r11; implicit conversion to
            // `string` is a native call.
            return string_lit_frame_copy(*lit) ||
                   (lit->implicit_to_string && lit->to_string_native_fn);
        }
        if (auto* b = ast_as<const BinExpr*>(&ex)) {
            // An operator overload is a native call (r10 is volatile, and the
            // depth check itself writes r10).
            if (b->is_overload) return true;
            // A signed Div/Mod clobbers r10 (emit_integer_divmod's INT64_MIN check).
            // An unsigned Div/Mod does not (xor rdx; div). is_uint is on the LHS type.
            if ((b->op == BinExpr::Op::Div || b->op == BinExpr::Op::Mod) &&
                !(b->lhs->ty && b->lhs->ty->is_uint())) return true;
            return expr_clobbers_r10(*b->lhs) || expr_clobbers_r10(*b->rhs);
        }
        if (auto* u = ast_as<const UnaryExpr*>(&ex)) return expr_clobbers_r10(*u->operand);
        if (auto* c = ast_as<const CastExpr*>(&ex)) return expr_clobbers_r10(*c->operand);
        if (auto* t = ast_as<const TernaryExpr*>(&ex)) return expr_clobbers_r10(*t->cond) || expr_clobbers_r10(*t->then_e) || expr_clobbers_r10(*t->else_e);
        if (auto* fx = ast_as<const FieldExpr*>(&ex)) {
            // A field of a plain Ident/FieldExpr chain is a static rbp- or
            // GlobalsBase(r11)-relative load. Anything with an index or a
            // computed base may hold a slice base in r10/r9.
            const Expr* root = fx->base.get();
            while (auto* inner = ast_as<const FieldExpr*>(root)) root = inner->base.get();
            return ast_as<const Ident*>(root) == nullptr;
        }
        if (auto* v = ast_as<const ViewExpr*>(&ex)) {
            if (v->lo || v->hi) return true;   // sub-slice: bounds may hold calls/spills
            const Expr* root = v->base.get();
            while (auto* inner = ast_as<const FieldExpr*>(root)) root = inner->base.get();
            return ast_as<const Ident*>(root) == nullptr;
        }
        // CallExpr, IndexExpr (slice base held in r10/r9), AssignExpr (store
        // paths use r9/r10/r11), LambdaExpr (GC env alloc is a native call),
        // StructLit/ArrayLit (materialization), and anything unknown.
        return true;
    }

    // --- lexical defer cleanup scopes ---
    // Every lexical Block pushes one cleanup scope while it is emitted. A
    // textual defer site owns a frame flag plus the local binding environment
    // visible at its declaration. The flag is reset whenever the owning block
    // is entered, set when the statement is reached, and cleared immediately
    // before its expression runs. This makes loop-body sites per-iteration and
    // prevents a conditional cleanup edge followed by fallthrough from firing
    // the same activation twice.
    struct DeferSite {
        const DeferStmt* stmt = nullptr;
        int32_t flag_offset = 0;
        std::unordered_map<std::string, int32_t> locals_at_decl;
        std::unordered_map<std::string, const Type*> types_at_decl;
        bool lowered = false;   // the DeferStmt itself has been written (locals_at_decl captured)
    };
    struct CleanupScope {
        std::vector<size_t> reached_sites;
        std::vector<int32_t> gc_slots;
        const DeferStmt* pad_stmt = nullptr;  // GA-LANG-01 unwind pad install point
        bool repush = false;
        bool pad_installed = false;
        Label pad_label{0};
    };
    std::vector<DeferSite> defer_sites;
    std::unordered_map<const DeferStmt*, size_t> defer_site_indices;
    std::vector<CleanupScope> cleanup_scopes;

    void emit_defer_site(size_t index) {
        DeferSite& site = defer_sites[index];
        e.load_reg_mem(Reg::rax, Reg::rbp, site.flag_offset);
        e.cmp_reg_imm32(Reg::rax, 0);
        Label skip = e.alloc_label();
        e.jcc(Cond::e, skip);
        // Clear first: this activation executes at most once even when another
        // generated edge later reaches the same cleanup code.
        mov_imm64(Reg::rax, 0);
        e.store_reg_mem(Reg::rbp, site.flag_offset, Reg::rax);
        auto saved_locals = locals;
        auto saved_types = local_types;
        auto saved_pin = active_pin;
        active_pin.reset();
        locals = site.locals_at_decl;
        local_types = site.types_at_decl;
        eval(*site.stmt->expr);
        locals = std::move(saved_locals);
        local_types = std::move(saved_types);
        if (saved_pin) e.load_reg_mem(saved_pin->reg, Reg::rbp, saved_pin->offset);
        active_pin = std::move(saved_pin);
        e.bind(skip);
    }
    void emit_cleanup_scope(size_t index) {
        const auto& reached = cleanup_scopes[index].reached_sites;
        for (auto it = reached.rbegin(); it != reached.rend(); ++it)
            if (defer_sites[*it].lowered) emit_defer_site(*it);   // a defer that stands below this exit has not run, and its names do not exist yet
        if (gc_active() && !cleanup_scopes[index].gc_slots.empty()) {
            mov_imm64(Reg::r11, 0);
            for (int32_t off : cleanup_scopes[index].gc_slots)
                e.store_reg_mem(Reg::rbp, off, Reg::r11);
        }
    }
    void emit_cleanups_to(size_t retained_depth) {
        for (size_t n = cleanup_scopes.size(); n > retained_depth; --n)
            emit_cleanup_scope(n - 1);
    }
    // ---- GA-LANG-01: unwind pads + throw-site cleanup (mirrors ThinLowerer) ----
    std::vector<size_t> handler_marks;   // cleanup_scopes.size() at each in-function handler
    int32_t unwind_off = 0;
    int32_t unwind_tag_off = 0;
    int32_t unwind_payload_off = 0;
    int32_t unwind_slot() {
        if (unwind_off == 0) {
            auto sl = locals; auto st = local_types;
            unwind_off = alloc_local("__unwind$", &type_i64());
            locals = std::move(sl); local_types = std::move(st);
        }
        return unwind_off;
    }
    int32_t unwind_tag_slot() {
        if (unwind_tag_off == 0) {
            auto sl = locals; auto st = local_types;
            unwind_tag_off = alloc_local("__unwind_tag$", &type_i64());
            locals = std::move(sl); local_types = std::move(st);
        }
        return unwind_tag_off;
    }
    int32_t unwind_payload_slot() {
        if (unwind_payload_off == 0) {
            unwind_payload_off = alloc_raw_bytes(8 + context_t::MAX_THROWN_PAYLOAD_BYTES);
        }
        return unwind_payload_off;
    }
    void emit_save_thrown_payload(int32_t dst_off) {
        e.load_reg_mem32(Reg::r8, Reg::r14, context_offsets::thrown_payload_len());
        e.cmp_reg_imm32(Reg::r8, context_t::MAX_THROWN_PAYLOAD_BYTES);
        Label pl_ok = e.alloc_label();
        e.jcc(Cond::be, pl_ok);
        emit_trap(int(TrapReason::IllegalInstruction),
                  "corrupt thrown payload length at catch entry");
        e.bind(pl_ok);
        e.store_reg_mem(Reg::rbp, dst_off, Reg::r8);
        e.lea_reg_mem_disp(Reg::r9, Reg::rbp, dst_off + 8);
        e.lea_reg_mem_disp(Reg::r10, Reg::r14, context_offsets::thrown_payload());
        emit_copy_dyn_bytes();
    }
    bool scopes_have_sites_from(size_t mark) const {
        for (size_t i = mark; i < cleanup_scopes.size(); ++i)
            if (!cleanup_scopes[i].reached_sites.empty()) return true;
        return false;
    }
    // Inline setjmp: push a catch handler whose landing is `catch_label`.
    void emit_try_push(Label catch_label) {
        // --- inline setjmp: save state into catch_bufs[catch_depth] ---
        // r8 = &catch_bufs[catch_depth] = r14 + catch_bufs_off + catch_depth*64
        int32_t cd_off = context_offsets::catch_depth();
        int32_t cb_off = context_offsets::catch_bufs();
        int32_t csd_off = context_offsets::catch_saved_depths();
        // rax = catch_depth (current, before increment). Reject a full or
        // corrupted catch stack before using it as an array index.
        e.load_reg_mem32(Reg::rax, Reg::r14, cd_off);
        e.cmp_reg_imm32(Reg::rax, context_t::MAX_CATCH_DEPTH);
        Label catch_depth_ok = e.alloc_label();
        e.jcc(Cond::b, catch_depth_ok);                    // unsigned depth < MAX
        emit_trap(int(TrapReason::StackOverflow),
                  "try/catch nesting exceeded MAX_CATCH_DEPTH");
        e.bind(catch_depth_ok);
        // r8 = rax * catch_buf_stride (80 bytes = 10 slots, D7)
        e.imul_reg_imm32(Reg::r8, Reg::rax, context_offsets::catch_buf_stride());
        // r8 = r14 + catch_bufs_off + r8
        e.mov_reg_reg(Reg::r9, Reg::r14);                  // r9 = r14 (ctx)
        e.add_reg_imm32(Reg::r9, cb_off);                  // r9 = &catch_bufs[0]
        e.add_reg_reg(Reg::r9, Reg::r8);                   // r9 = &catch_bufs[depth]
        // save Win64 callee-saved regs + rbp into the buffer:
        // [0]=rbx [1]=rbp [2]=r12 [3]=r13 [4]=r14 [5]=r15 [6]=rsp [7]=rip
        // [8]=rsi [9]=rdi
        e.store_reg_mem(Reg::r9, 0,  Reg::rbx);            // [r9+0] = rbx
        e.store_reg_mem(Reg::r9, 8,  Reg::rbp);            // [r9+8] = rbp
        e.store_reg_mem(Reg::r9, 16, Reg::r12);           // [r9+16] = r12
        e.store_reg_mem(Reg::r9, 24, Reg::r13);           // [r9+24] = r13
        e.store_reg_mem(Reg::r9, 32, Reg::r14);           // [r9+32] = r14
        e.store_reg_mem(Reg::r9, 40, Reg::r15);           // [r9+40] = r15
        e.store_reg_mem(Reg::r9, 48, Reg::rsp);           // [r9+48] = rsp
        // save catch-entry rip: lea rax, [rip + catch_label]; store [r9+56]
        e.lea_reg_rip(Reg::rax, catch_label);              // rax = &catch_label
        e.store_reg_mem(Reg::r9, 56, Reg::rax);           // [r9+56] = catch_entry_rip
        e.store_reg_mem(Reg::r9, 64, Reg::rsi);           // [r9+64] = rsi (D7)
        e.store_reg_mem(Reg::r9, 72, Reg::rdi);           // [r9+72] = rdi (D7)
        // save call_depth into catch_saved_call_depths[catch_depth]
        // r10 = catch_depth (reload — rax was clobbered by lea); r10 is volatile
        e.load_reg_mem32(Reg::r10, Reg::r14, cd_off);     // r10d = catch_depth
        // r11 = &catch_saved_call_depths[0] + r10*4
        e.mov_reg_reg(Reg::r11, Reg::r14);
        e.add_reg_imm32(Reg::r11, csd_off);
        e.imul_reg_imm32(Reg::r11, Reg::r10, 4);           // r11 = catch_depth*4 (clobbers old r11)
        // r11 = r14 + csd_off + catch_depth*4
        e.mov_reg_reg(Reg::rax, Reg::r14);
        e.add_reg_imm32(Reg::rax, csd_off);
        e.add_reg_reg(Reg::rax, Reg::r11);
        // Store exactly one int32_t. The generic load/store helpers are qword
        // operations: using them here would read {call_depth,max_call_depth}
        // together and overwrite two adjacent saved-depth entries (and index
        // 255 would write four bytes past the array).
        e.load_reg_mem32(Reg::r11, Reg::r14, context_offsets::depth()); // r11d = call_depth
        e.store_reg_mem32(Reg::rax, 0, Reg::r11);
        // increment catch_depth
        e.add_reg_imm32(Reg::r10, 1);                      // r10 = catch_depth + 1
        e.store_reg_mem32(Reg::r14, cd_off, Reg::r10);     // [r14+cd_off] = catch_depth+1

    }
    // Normal-completion pop of the innermost handler.
    void emit_try_pop() {
        int32_t cd_off = context_offsets::catch_depth();
        e.load_reg_mem32(Reg::rax, Reg::r14, cd_off);     // eax = catch_depth
        // Over-pop guard (thin_emit CatchCleanup parity): popping depth 0
        // would leave catch_depth = -1 for the next try / throw, so depth 0
        // traps. Scope: the depth is loaded ZERO-extended and compared
        // unsigned, so this rejects ONLY depth 0; an already-negative depth
        // (0xFFFFFFFF...) passes and is decremented again. That is bounded
        // elsewhere, not here: try entry indexes catch_bufs only for an
        // unsigned depth < MAX_CATCH_DEPTH, and a throw only for a signed
        // depth > 0 that is also <= MAX_CATCH_DEPTH, so a negative depth
        // reaches a trap, never an out-of-range catch_bufs slot.
        {
            Label pop_ok = e.alloc_label();
            e.cmp_reg_imm32(Reg::rax, 1);
            e.jcc(Cond::ae, pop_ok);
            emit_trap(int(TrapReason::IllegalInstruction),
                      "corrupt catch stack: try/catch pop below depth 0");
            e.bind(pop_ok);
        }
        e.sub_reg_imm32(Reg::rax, 1);                      // rax = catch_depth - 1
        e.store_reg_mem32(Reg::r14, cd_off, Reg::rax);     // catch_depth--
    }
    void emit_catch_landing_gc_restore() {
        if (gc_active() && gc_map) {
            e.mov_reg_reg(Reg::rax, Reg::rbp);
            e.add_reg_imm32(Reg::rax, gc_rec_off);
            emit_store_gc_head(Reg::rax);
        }
    }
    // rax = thrown value (r10 = type tag if has_tag_in_r10, else 0): store
    // both (+ optional payload bytes), then longjmp to the innermost handler or trap.
    // payload_src_off == 0: no payload (sets thrown_payload_len = 0).
    // payload_src_off != 0 && payload_len > 0: static payload of payload_len bytes.
    // payload_src_off != 0 && payload_len == 0: dynamic SavedThrownPayload at payload_src_off.
    void emit_throw_rax(bool has_tag_in_r10 = false,
                        int32_t payload_src_off = 0, int32_t payload_len = -1) {
        if (!has_tag_in_r10) mov_imm64(Reg::r10, 0);
        e.store_reg_mem(Reg::r14, context_offsets::thrown_type_id(), Reg::r10);
        // store the thrown value in context_t::thrown_value
        e.store_reg_mem(Reg::r14, context_offsets::thrown_value(), Reg::rax);
        if (payload_src_off != 0 && payload_len > 0) {
            if (payload_len > context_t::MAX_THROWN_PAYLOAD_BYTES)
                cg_fail("thrown payload exceeds MAX_THROWN_PAYLOAD_BYTES");
            mov_imm64(Reg::rax, payload_len);
            e.store_reg_mem32(Reg::r14, context_offsets::thrown_payload_len(), Reg::rax);
            copy_bytes(Reg::r14, context_offsets::thrown_payload(), Reg::rbp, payload_src_off, payload_len);
        } else if (payload_src_off != 0 && payload_len == 0) {
            e.load_reg_mem(Reg::r8, Reg::rbp, payload_src_off);
            e.cmp_reg_imm32(Reg::r8, context_t::MAX_THROWN_PAYLOAD_BYTES);
            Label pl_ok = e.alloc_label();
            e.jcc(Cond::be, pl_ok);
            emit_trap(int(TrapReason::IllegalInstruction),
                      "corrupt saved thrown payload length at rethrow");
            e.bind(pl_ok);
            e.store_reg_mem32(Reg::r14, context_offsets::thrown_payload_len(), Reg::r8);
            e.lea_reg_mem_disp(Reg::r9, Reg::r14, context_offsets::thrown_payload());
            e.lea_reg_mem_disp(Reg::r10, Reg::rbp, payload_src_off + 8);
            emit_copy_dyn_bytes();
        } else {
            e.xor_eax_eax();
            e.store_reg_mem32(Reg::r14, context_offsets::thrown_payload_len(), Reg::rax);
        }
        // check catch_depth: if 0, no handler -> trap (UnhandledThrow)
        e.load_reg_mem32(Reg::rax, Reg::r14, context_offsets::catch_depth());
        // TC65 / F180 (defence in depth): catch_depth is an int32_t, loaded
        // zero-extended. A depth <= 0 as a SIGNED int32 (0, or a corrupted
        // negative value such as -1 after an over-pop) has no handler; a
        // positive depth above MAX_CATCH_DEPTH is a corrupted stack. Either
        // way catch_bufs / catch_saved_call_depths are never indexed with it
        // (they would restore rsp/rbp/rip from outside context_t).
        e.byte(0x83); e.byte(0xF8); e.byte(0x00);       // cmp eax, 0 (32-bit, signed)
        Label no_handler = e.alloc_label();
        e.jcc(Cond::le, no_handler);
        Label depth_ok = e.alloc_label();
        e.cmp_reg_imm32(Reg::rax, context_t::MAX_CATCH_DEPTH);
        e.jcc(Cond::be, depth_ok);                       // 1 <= depth <= MAX (unsigned)
        emit_trap(int(TrapReason::IllegalInstruction),
                  "corrupt catch stack: catch depth out of range at throw");
        e.bind(depth_ok);
        // --- has a handler: longjmp to catch_bufs[catch_depth-1] ---
        // rax = catch_depth - 1 (the handler index)
        e.sub_reg_imm32(Reg::rax, 1);                      // rax = catch_depth - 1
        e.store_reg_mem32(Reg::r14, context_offsets::catch_depth(), Reg::rax); // catch_depth--
        // restore call_depth from catch_saved_call_depths[rax]
        // r11 = r14 + catch_saved_depths_off + rax*4
        e.mov_reg_reg(Reg::r11, Reg::r14);
        e.add_reg_imm32(Reg::r11, context_offsets::catch_saved_depths());
        e.imul_reg_imm32(Reg::r9, Reg::rax, 4);            // r9 = (catch_depth-1)*4
        e.add_reg_reg(Reg::r11, Reg::r9);                  // r11 = &catch_saved_call_depths[cd-1]
        // Restore exactly call_depth (int32_t). A qword store would also
        // replace adjacent max_call_depth with the next saved array element.
        e.load_reg_mem32(Reg::r9, Reg::r11, 0);           // r9d = saved call_depth
        e.store_reg_mem32(Reg::r14, context_offsets::depth(), Reg::r9); // call_depth = saved
        // r8 = &catch_bufs[catch_depth-1] = r14 + catch_bufs_off + rax*stride
        e.imul_reg_imm32(Reg::r8, Reg::rax, context_offsets::catch_buf_stride());
        e.mov_reg_reg(Reg::r9, Reg::r14);
        e.add_reg_imm32(Reg::r9, context_offsets::catch_bufs());
        e.add_reg_reg(Reg::r9, Reg::r8);                  // r9 = &catch_bufs[cd-1]
        // load the saved catch-entry rip into rax (before restoring regs)
        e.load_reg_mem(Reg::rax, Reg::r9, 56);            // rax = saved rip
        // restore Win64 callee-saved registers from the buffer
        e.load_reg_mem(Reg::rbx, Reg::r9, 0);             // rbx = saved
        e.load_reg_mem(Reg::rbp, Reg::r9, 8);             // rbp = saved
        e.load_reg_mem(Reg::r12, Reg::r9, 16);            // r12 = saved
        e.load_reg_mem(Reg::r13, Reg::r9, 24);            // r13 = saved
        e.load_reg_mem(Reg::r14, Reg::r9, 32);            // r14 = saved (same ctx ptr)
        e.load_reg_mem(Reg::r15, Reg::r9, 40);            // r15 = saved
        e.load_reg_mem(Reg::rsi, Reg::r9, 64);            // rsi = saved (D7)
        e.load_reg_mem(Reg::rdi, Reg::r9, 72);            // rdi = saved (D7)
        // restore rsp LAST (this switches to the catching frame's stack)
        e.load_reg_mem(Reg::rsp, Reg::r9, 48);            // rsp = saved
        // jump to the catch-entry rip (rax was loaded before the reg restores)
        e.jmp_reg(Reg::rax);
        // --- no handler: trap (unhandled throw -> host checkpoint) ---
        e.bind(no_handler);
        emit_trap(int(TrapReason::UnhandledThrow), "unhandled throw (no enclosing try/catch)");
    }
    bool has_active_cleanups() const {
        for (const auto& scope : cleanup_scopes)
            if (!scope.reached_sites.empty()) return true;
        return false;
    }

    // --- struct-by-value return (hidden pointer) ---
    // A function whose declared return type is a registered struct gets an
    // implicit extra parameter at word 0: the address the caller wants the
    // struct written to. compile_func's prologue spills it here (before the
    // real params, which shift to start at word 1) instead of into the
    // named-local `locals` map (it isn't a script-visible variable).
    int32_t struct_ret_ptr_offset = 0;
    bool returns_struct_by_ptr() const {
        return is_by_value_agg_type(f.ret.get(), ctx.structs);
    }
    // Evaluate a struct-returning CallExpr, forwarding `dest` (already loaded
    // into rax by the caller - a fresh local's / temp's address via LEA, a
    // global's address, or this function's own incoming hidden pointer for a
    // `return f(...);` forward) as the call's destination. The address is
    // parked in a frame slot (the call's own argument evaluation clobbers
    // every volatile register) and emit_call places it: word 0 for script /
    // fn-handle / lambda callees, the Win64 hidden pointer (or a post-call
    // RAX store for a 1/2/4/8-byte aggregate) for natives.
    // xmm1 = dividend (lhs), xmm0 = divisor (rhs) -> xmm0 = fmod(lhs, rhs).
    void emit_fmod(bool f64) {
        if (f64) { e.movsd_xmm_xmm(Xmm::xmm2, Xmm::xmm0); e.movsd_xmm_xmm(Xmm::xmm0, Xmm::xmm1); e.movsd_xmm_xmm(Xmm::xmm1, Xmm::xmm2); }
        else     { e.movss_xmm_xmm(Xmm::xmm2, Xmm::xmm0); e.movss_xmm_xmm(Xmm::xmm0, Xmm::xmm1); e.movss_xmm_xmm(Xmm::xmm1, Xmm::xmm2); }
        const int32_t fr = call_frame(32);
        e.sub_reg_imm32(Reg::rsp, fr);
        mov_imm64(Reg::rax, f64 ? int64_t(reinterpret_cast<uintptr_t>(&ember_tw_fmod_f64))
                                      : int64_t(reinterpret_cast<uintptr_t>(&ember_tw_fmod_f32)));
        aligned_call_reg(Reg::rax);
        e.add_reg_imm32(Reg::rsp, fr);
        if (non_serializable_reason.empty())
            non_serializable_reason = "float % calls a process-local fmod helper";
    }
    void eval_struct_returning_call(const CallExpr& c) {
        // The destination-pointer slot is read only inside emit_call, so it
        // is a pooled temp released right after the call (R1).
        const int32_t ps = acquire_temp(&type_i64());
        e.store_reg_mem(Reg::rbp, ps, Reg::rax);
        emit_call(c, ps);
        release_temp(ps);
    }
    int32_t alloc_ptr_slot() {
        return alloc_local("__sret$" + std::to_string(temp_counter++), &type_i64());
    }

    // ── Unified call emission (x86 tree-walker) ──────────────────────────
    // One implementation for every call shape: direct script, cross-module,
    // fn-handle (indirect), lambda, and native — with or without a struct
    // result. Fixes, relative to the former three hand-copied paths:
    //   * F24: struct-returning fn-handle / lambda calls get the hidden
    //     destination word (word 0; lambda env at word 1) in EVERY position,
    //     and the target is evaluated + guarded (never `call [base-8]`).
    //   * F25: the fn-handle scratch lives in the first shadow qword, so
    //     outgoing words 4+ sit exactly where every callee reads them
    //     ([caller_rsp + n*8 + 32 + (w-4)*8]).
    //   * F34: natives use a real Win64 frame: shadow [rsp,+32), stack args at
    //     [rsp+32+(p-4)*8], and the argument stash ABOVE both, so by-reference
    //     aggregate copies are never clobbered by the native's home-space
    //     spills; aggregates whose size is not 1/2/4/8 are passed by
    //     reference; each physical slot reads its OWN logical word; a struct
    //     result uses the hidden pointer (or RAX for a 1/2/4/8-byte result).
    //   * F73: frames are sized from the tracked rsp parity and every call
    //     asserts 16-byte alignment.
    //   * F74: lambda slots are guarded without the cross-module skip.
    //   * the dispatch target is resolved into r11 BEFORE argument registers
    //     are loaded, so the validators may use rcx freely (F133).
    // sret_slot != 0: [rbp+sret_slot] holds the destination address of a
    // registered-struct result.
    struct CallOperand { const Expr* e; const Type* ty; int32_t slot0; int words; bool is_struct; };
    int64_t live_call_bytes = 0;      // emit_call areas currently pushed (nested argument evaluation)
    int64_t max_live_call_bytes = 0;  // deepest such stack in this function
    void emit_call(const CallExpr& c, int32_t sret_slot) {
        const bool sret = sret_slot != 0;
        int32_t sret_size = 0;
        if (sret) {
            if (!is_by_value_agg_ty(c.ty)) cg_fail("struct-result call with a non-struct type");
            sret_size = value_bytes(c.ty, ctx.structs);
        } else if (is_by_value_agg_ty(c.ty)) {
            cg_fail("struct-returning call emitted without a destination");
        }
        const bool native_rax_ret = sret && c.is_native && is_registered_struct_ty(c.ty) &&
            (sret_size == 1 || sret_size == 2 || sret_size == 4 || sret_size == 8);
        const bool hidden = sret && !native_rax_ret;
        const bool is_script_direct = !c.is_native && !c.is_lambda_call && !c.is_indirect && c.module_alias.empty();
        if (is_script_direct && c.script_slot < 0)
            cg_fail("call to '" + c.name + "' has no resolved dispatch slot");
        if (c.is_lambda_call && !c.lambda_target) cg_fail("lambda call without a target");
        if (c.is_indirect && !c.indirect_target) cg_fail("indirect call without a target");

        // ---- logical word layout ----
        std::vector<CallOperand> ops;
        int32_t next_slot = 0;
        int32_t hidden_word = -1, env_word = -1;
        if (hidden) hidden_word = next_slot++;
        if (c.is_lambda_call) env_word = next_slot++;
        auto add_operand = [&](const Expr* oe) {
            const Type* t = oe->ty;
            int w = words_for_type(t, ctx.structs);
            bool is_struct = is_by_value_agg_ty(t);
            if (c.is_native && t && t->array_len > 0) cg_fail("fixed-array value passed as a native call argument");
            ops.push_back({oe, t, next_slot, w, is_struct});
            next_slot += w;
        };
        if (c.receiver) add_operand(c.receiver.get());
        for (auto& a : c.args) add_operand(a.get());
        const int n = next_slot;
        const int32_t stash_size = n * 8;

        // ---- native physical slot mapping (Win64) ----
        struct PhysSlot { int logical_word; bool is_struct_ptr; };
        std::vector<PhysSlot> phys;
        if (c.is_native) {
            if (hidden) phys.push_back({hidden_word, false});
            for (auto& op : ops) {
                if (op.is_struct) {
                    const int32_t sz = value_bytes(op.ty, ctx.structs);
                    // Win64: only 1/2/4/8-byte aggregates travel in a register;
                    // every other size is passed as a pointer to a caller copy.
                    if (sz == 1 || sz == 2 || sz == 4 || sz == 8) phys.push_back({op.slot0, false});
                    else phys.push_back({op.slot0, true});
                } else {
                    for (int w = 0; w < op.words; ++w) phys.push_back({op.slot0 + w, false});
                }
            }
        }
        const int n_phys = int(phys.size());

        // ---- frame ----
        int32_t S0 = 0;          // stash base within the call frame
        int32_t total = 0;
        if (c.is_native) {
            S0 = 32 + std::max(0, n_phys - 4) * 8;
            total = call_frame(S0 + stash_size);
        } else {
            total = call_frame(stash_size + 32 + std::max(0, n - 4) * 8);
        }
        const int32_t scratch_off = stash_size;  // script calls: first shadow qword

        // ---- target evaluation (before the frame: may contain calls) ----
        std::vector<bool> later_collects(ops.size() + 1, false);
        for (size_t i = ops.size(); i-- > 0;) later_collects[i] = later_collects[i + 1] || expr_may_collect(*ops[i].e);
        if (c.is_lambda_call) {
            eval(*c.lambda_target);               // rax = slot, rdx = env_ptr
            if (later_collects[0]) root_reg(Reg::rdx);
        } else if (c.is_indirect) {
            eval(*c.indirect_target);             // rax = handle
            emit_call_target_guard(/*allow_cross=*/true);
        }
        e.sub_reg_imm32(Reg::rsp, total);
        // R1/R6: this call area stays live while the remaining operands are
        // evaluated, and nested calls inside them push their own on top; the
        // deepest such stack is charged with the frame against the 128 KiB
        // per-function cap (thin_lower counts its argument areas inside the
        // frame the same way).
        live_call_bytes += total;
        max_live_call_bytes = std::max(max_live_call_bytes, live_call_bytes);
        if (c.is_lambda_call) {
            e.store_reg_mem(Reg::rsp, env_word * 8, Reg::rdx);      // env_ptr word
            e.store_reg_mem(Reg::rsp, scratch_off, Reg::rax);       // slot scratch
        } else if (c.is_indirect) {
            e.store_reg_mem(Reg::rsp, scratch_off, Reg::rax);       // handle scratch
        }
        if (hidden) {
            e.load_reg_mem(Reg::r11, Reg::rbp, sret_slot);
            e.store_reg_mem(Reg::rsp, S0 + hidden_word * 8, Reg::r11);
        }
        // ---- evaluate + stash every operand ----
        for (size_t oi = 0; oi < ops.size(); ++oi) {
            auto& op = ops[oi];
            const int32_t off = S0 + op.slot0 * 8;
            if (op.is_struct) {
                stash_agg_arg(op.e, op.ty, off, value_bytes(op.ty, ctx.structs));
                if (later_collects[oi + 1]) root_gc_words_at(Reg::rsp, off, op.ty);
            } else {
                eval(*op.e);
                if (op.words == 2) {
                    e.store_reg_mem(Reg::rsp, off, Reg::rax);
                    e.store_reg_mem(Reg::rsp, off + 8, Reg::rdx);
                } else if (op.ty && op.ty->is_float()) {
                    if (op.ty->prim == Prim::F64) e.movsd_mem_xmm(Reg::rsp, off, Xmm::xmm0);
                    else e.movss_mem_xmm(Reg::rsp, off, Xmm::xmm0);
                } else {
                    e.store_reg_mem(Reg::rsp, off, Reg::rax);
                }
                if (later_collects[oi + 1] && !(op.ty && op.ty->is_float())) root_gc_words_at(Reg::rsp, off, op.ty);
            }
        }
        std::vector<bool> word_is_float(size_t(n), false), word_is_f64(size_t(n), false);
        for (auto& op : ops)
            if (op.words == 1 && !op.is_struct && op.ty && op.ty->is_float()) {
                word_is_float[size_t(op.slot0)] = true;
                word_is_f64[size_t(op.slot0)] = op.ty->prim == Prim::F64;
            }

        // ---- resolve the dispatch target into r11 (BEFORE arg registers) ----
        const bool keyed_same_module =
            ctx.keyed_dispatch && ctx.keyed_dispatch->module_record &&
            !c.is_native && c.module_alias.empty();
        const bool keyed_cross_module =
            ctx.keyed_dispatch && !c.is_native && !c.module_alias.empty() &&
            !c.cross_module_unresolved && c.cross_module_target_mode == 1 &&
            ctx.module_dispatch_records_base != 0;
        bool target_in_r11 = false;
        if (c.is_native) {
            // emit_counted_named_native does the depth check + call below.
        } else if (c.is_lambda_call) {
            emit_depth_check();
            e.load_reg_mem(Reg::rax, Reg::rsp, scratch_off);        // slot
            emit_call_target_guard(/*allow_cross=*/false);
            if (keyed_same_module) {
                emit_keyed_resolve(0, /*logical_slot_in_rax=*/true);
            } else {
                e.mov_reg_imm64_external(Reg::r11, AbsFixup::DispatchTableBase);
                e.lea_reg_mem_sib(Reg::r11, Reg::r11, Reg::rax, 3);
                e.load_reg_mem(Reg::r11, Reg::r11, 0);
            }
            target_in_r11 = true;
            if (non_serializable_reason.empty())
                non_serializable_reason = "lambda call requires process-local allowlist storage";
        } else if (!c.module_alias.empty()) {
            emit_depth_check();
            if (keyed_cross_module) {
                emit_keyed_cross_module_resolve(uint32_t(c.cross_module_id),
                                                uint32_t(c.cross_module_slot));
                target_in_r11 = true;
            }
        } else if (c.is_indirect) {
            if (non_serializable_reason.empty())
                non_serializable_reason = "function-reference call requires process-local allowlist storage";
            emit_depth_check();
            if (keyed_same_module) {
                if (ctx.module_dispatch_records_base != 0 && ctx.module_handle_records_base != 0) {
                    emit_keyed_indirect_resolve(scratch_off);
                } else {
                    e.load_reg_mem(Reg::rax, Reg::rsp, scratch_off);
                    emit_keyed_resolve(0, /*logical_slot_in_rax=*/true);
                }
            } else {
                e.load_reg_mem(Reg::rax, Reg::rsp, scratch_off);    // handle (validated)
                if (ctx.module_handle_records_base != 0) {
                    Label cross = e.alloc_label(), after = e.alloc_label();
                    e.byte(0x48); e.byte(0x0F); e.byte(0xBA); e.byte(0xE0); e.byte(0x3F);  // bt rax, 63
                    e.jcc(Cond::b, cross);
                    e.mov_reg_imm64_external(Reg::r11, AbsFixup::DispatchTableBase);
                    e.lea_reg_mem_sib(Reg::r11, Reg::r11, Reg::rax, 3);
                    e.load_reg_mem(Reg::r11, Reg::r11, 0);
                    e.jmp(after);
                    e.bind(cross);
                    emit_cross_module_indirect_dispatch();          // validates; r11 = entry
                    e.bind(after);
                } else {
                    e.mov_reg_imm64_external(Reg::r11, AbsFixup::DispatchTableBase);
                    e.lea_reg_mem_sib(Reg::r11, Reg::r11, Reg::rax, 3);
                    e.load_reg_mem(Reg::r11, Reg::r11, 0);
                }
            }
            target_in_r11 = true;
        } else {
            emit_depth_check();
            if (keyed_same_module) {
                emit_keyed_resolve(uint32_t(c.script_slot), /*logical_slot_in_rax=*/false);
                target_in_r11 = true;
            }
        }

        // ---- place arguments ----
        static const Reg int_regs[4] = {Reg::rcx, Reg::rdx, Reg::r8, Reg::r9};
        static const Xmm flt_regs[4] = {Xmm::xmm0, Xmm::xmm1, Xmm::xmm2, Xmm::xmm3};
        if (c.is_native) {
            for (int p = 0; p < n_phys && p < 4; ++p) {
                const auto& ps = phys[size_t(p)];
                const int32_t src = S0 + ps.logical_word * 8;
                if (ps.is_struct_ptr) {
                    e.lea_reg_mem_disp(int_regs[p], Reg::rsp, src);
                } else if (word_is_float[size_t(ps.logical_word)]) {
                    if (word_is_f64[size_t(ps.logical_word)]) e.movsd_xmm_mem(flt_regs[p], Reg::rsp, src);
                    else e.movss_xmm_mem(flt_regs[p], Reg::rsp, src);
                } else {
                    e.load_reg_mem(int_regs[p], Reg::rsp, src);
                }
            }
            for (int p = 4; p < n_phys; ++p) {
                const auto& ps = phys[size_t(p)];
                const int32_t src = S0 + ps.logical_word * 8;
                const int32_t dst = 32 + (p - 4) * 8;
                if (ps.is_struct_ptr) e.lea_reg_mem_disp(Reg::rax, Reg::rsp, src);
                else e.load_reg_mem(Reg::rax, Reg::rsp, src);
                e.store_reg_mem(Reg::rsp, dst, Reg::rax);
            }
        } else {
            for (int w = 0; w < n && w < 4; ++w) {
                const int32_t off = w * 8;
                if (word_is_float[size_t(w)]) {
                    if (word_is_f64[size_t(w)]) e.movsd_xmm_mem(flt_regs[w], Reg::rsp, off);
                    else e.movss_xmm_mem(flt_regs[w], Reg::rsp, off);
                } else {
                    e.load_reg_mem(int_regs[w], Reg::rsp, off);
                }
            }
            for (int w = 4; w < n; ++w) {
                e.load_reg_mem(Reg::rax, Reg::rsp, w * 8);
                e.store_reg_mem(Reg::rsp, stash_size + 32 + (w - 4) * 8, Reg::rax);
            }
        }

        // ---- call ----
        if (c.is_native) {
            emit_counted_named_native(c.native_fn, c.native_binding_name, "native call");
        } else if (target_in_r11) {
            aligned_call_reg(Reg::r11);
            emit_depth_leave();
        } else if (!c.module_alias.empty()) {
            emit_cross_module_call(c);
            emit_depth_leave();
        } else {
            e.mov_reg_imm64_external(Reg::r11, AbsFixup::DispatchTableBase);
            aligned_call_mem(Reg::r11, int32_t(c.script_slot) * 8);
            emit_depth_leave();
        }
        if (native_rax_ret) {
            // Win64: a 1/2/4/8-byte aggregate comes back in RAX.
            e.load_reg_mem(Reg::r11, Reg::rbp, sret_slot);
            e.store_rax_elem(Reg::r11, 0, sret_size);
        }
        e.add_reg_imm32(Reg::rsp, total);
        live_call_bytes -= total;
        // A narrow int / bool result is normalized at the call site: a native
        // returning bool defines only al (RC41), an i32 only eax.
        if (!sret && c.ty && (c.ty->is_int() || c.ty->is_bool())) normalize_rax(c.ty);
    }

    // Stash a struct-by-value call argument into the call's arg-stash region
    // at [rsp+off]. Shapes: a StructLit (materialized into a temp), a
    // struct-returning call (written through a temp), or any addressable
    // place (local / global / field / element, copied by its exact extent).
    // The stash copy is exactly layout.size bytes (copy_bytes), never a
    // rounded-up word count.
    void stash_agg_arg(const Expr* arg_e, const Type* ty, int32_t off, int32_t agg_bytes) {
        // R1: an addressable local / global / field chain (no emitted code)
        // is copied straight into the stash - no frame temp at all. Argument
        // order is unchanged: the copy happens at this operand's turn.
        Place sp;
        if (static_place(*arg_e, sp) && sp.ty && is_by_value_agg_ty(sp.ty) &&
            value_bytes(sp.ty, ctx.structs) == agg_bytes) {
            Reg b = place_base(sp);
            copy_bytes(Reg::rsp, off, b, sp.disp, agg_bytes);
            return;
        }
        const int32_t tmp = materialize_aggregate(*arg_e, ty);
        copy_bytes(Reg::rsp, off, Reg::rbp, tmp, agg_bytes);
        release_temp(tmp);
    }

    // ── Places: addressable storage for Ident / FieldExpr / IndexExpr ─────
    // A Place is `base + disp` where base is rbp (a frame slot), the module's
    // globals block (materialized into r11 on use), or r11 (a computed
    // address). `top_global_slice` marks a TOP-LEVEL slice global, whose word
    // 0 is stored relative to globals_base (K2); slice words embedded in an
    // aggregate (a field / element) are absolute and never rebased.
    struct Place {
        enum Kind { Rbp, Globals, R11 } kind = Rbp;
        int32_t disp = 0;
        const Type* ty = nullptr;
        bool top_global_slice = false;
        // Owning GC heap object base (when gc_active() and this place lives
        // inside a GC-managed object via *T deref/field or a by-ref cell).
        // If gc_owner_slot != 0, that rooted rbp slot holds the exact object
        // base; else if gc_owner_is_r11, r11 still holds it (no fixed-array
        // index shifted r11). Used by AssignExpr's write barrier.
        bool gc_owner_is_r11 = false;
        int32_t gc_owner_slot = 0;
    };
    bool resolve_global(const std::string& name, int32_t& goff, const Type*& gt) const {
        const auto* gidx = ctx.globals_index ? ctx.globals_index : (g_globals_for_codegen ? &g_globals_for_codegen->index : nullptr);
        const auto* goffsets = ctx.globals_offsets ? ctx.globals_offsets : (g_globals_for_codegen ? &g_globals_for_codegen->offsets : nullptr);
        const auto* gtypes = ctx.globals_types ? ctx.globals_types : (g_globals_for_codegen ? &g_globals_for_codegen->types : nullptr);
        if (!gidx || !gtypes) return false;
        auto tit = gtypes->find(name);
        gt = (tit != gtypes->end()) ? tit->second : nullptr;
        bool found = false;
        if (goffsets) { auto oit = goffsets->find(name); if (oit != goffsets->end()) { goff = int32_t(oit->second); found = true; } }
        if (!found) {
            auto gi = gidx->find(name);
            if (gi != gidx->end()) {
                // R3 / K6 (F57/F92 tree-walker side): the legacy `index*8`
                // layout (a host that sized the block as count*8 and wired no
                // typed globals_offsets) is only sound for a one-word global.
                // An aggregate / slice / lambda global laid out that way
                // overlaps its neighbours and, when last, runs past the host
                // block (bounds checks use the DECLARED length), so refuse to
                // compile it - the same rule as thin_lower's resolve_global.
                // A global with no recorded type is not word-sized either.
                if (!is_word_sized_global_type(gt))
                    cg_fail("global '" + name + "' is an aggregate/slice/lambda but the host "
                            "wired no typed globals_offsets (no index*8 fallback for it)");
                goff = int32_t(gi->second) * 8; found = true;
            }
        }
        return found;
    }
    // A global whose value fits one 8-byte word (mirrors thin_lower): not a
    // slice/lambda pair, fixed array or registered by-value struct; opaque
    // handles like `string` and fn handles are words.
    bool is_word_sized_global_type(const Type* t) const {
        return t && !t->is_slice && !t->is_lambda && t->array_len == 0 &&
               !is_registered_struct_ty(t) && !t->is_void() &&
               value_bytes(t, ctx.structs) <= 8;
    }
    bool is_capture_name(const std::string& n) const {
        return compiling_lambda && lambda_captures.count(n) && !locals.count(n);
    }
    // RC21(d): is `ex` an assignment target backed by real storage? An Ident
    // is (local, global or capture - its own store path); a field of
    // addressable storage is; an element of a SLICE always is (the slice
    // aliases its backing, whatever expression produced it); an element of a
    // fixed array only when the array itself is addressable. Anything else
    // (a ternary / call / cast / assignment value) is an rvalue that
    // emit_place would materialize into a temp, dropping the store.
    static bool store_target_addressable(const Expr& ex) {
        if (ast_as<const Ident*>(&ex)) return true;
        if (ast_as<const DerefExpr*>(&ex)) return true;
        if (auto* fl = ast_as<const FieldExpr*>(&ex)) {
            if (fl->base && fl->base->ty && fl->base->ty->is_gc_ref) return true;
            return fl->base && store_target_addressable(*fl->base);
        }
        if (auto* ix = ast_as<const IndexExpr*>(&ex)) {
            if (!ix->base) return false;
            if (ix->base->ty && ix->base->ty->is_slice) return true;
            return store_target_addressable(*ix->base);
        }
        return false;
    }
    // Static place: an Ident / FieldExpr chain that needs NO emitted code.
    bool static_place(const Expr& ex, Place& p) const {
        if (auto* id = ast_as<const Ident*>(&ex)) {
            if (is_capture_name(id->name)) return false;
            auto it = locals.find(id->name);
            if (it != locals.end()) {
                if (gc_active() && byref_cell_locals.count(id->name)) return false;
                auto tt = local_types.find(id->name);
                p = Place{}; p.kind = Place::Rbp; p.disp = it->second;
                p.ty = tt != local_types.end() ? tt->second : ex.ty;
                return true;
            }
            int32_t goff = 0; const Type* gt = nullptr;
            if (!resolve_global(id->name, goff, gt)) return false;
            p = Place{}; p.kind = Place::Globals; p.disp = goff; p.ty = gt ? gt : ex.ty;
            p.top_global_slice = p.ty && p.ty->is_slice;
            return true;
        }
        if (auto* fl = ast_as<const FieldExpr*>(&ex)) {
            if (fl->base && fl->base->ty && fl->base->ty->is_gc_ref) return false;
            Place bp;
            if (!static_place(*fl->base, bp)) return false;
            return apply_field(bp, fl->field, p);
        }
        return false;
    }
    bool apply_field(const Place& bp, const std::string& field, Place& p) const {
        if (!is_registered_struct_ty(bp.ty)) return false;
        const StructLayout& layout = ctx.structs->at(bp.ty->struct_name);
        auto fit = layout.fields.find(field);
        if (fit == layout.fields.end()) return false;
        p = bp;
        p.disp = bp.disp + fit->second.offset;
        p.ty = fit->second.ty;
        p.top_global_slice = false;   // an embedded slice word is absolute (K2)
        return true;
    }
    // Materialize `p`'s base register: returns rbp or r11 (loading r11 with
    // the globals base for a Globals place).
    Reg place_base(const Place& p) {
        if (p.kind == Place::Rbp) return Reg::rbp;
        if (p.kind == Place::Globals) e.mov_reg_imm64_external(Reg::r11, AbsFixup::GlobalsBase);
        return Reg::r11;
    }
    // An index expression that cannot disturb r9/r10/r11 (and has no side
    // effects): it may be evaluated while a slice base sits in r10/r9.
    static bool index_is_leaf(const Expr& ix) {
        if (ast_as<const IntLit*>(&ix) || ast_as<const BoolLit*>(&ix) ||
            ast_as<const SizeofExpr*>(&ix) || ast_as<const OffsetofExpr*>(&ix))
            return true;
        if (ast_as<const Ident*>(&ix)) return true;   // rax (+r11 for a global scalar)
        if (auto* c = ast_as<const CastExpr*>(&ix)) return index_is_leaf(*c->operand);
        return false;
    }
    // Load a slice/lambda VALUE held at place `p` into rax (word 0) / rdx
    // (word 1); a top-level slice global's relative word 0 is rebased.
    void load_two_words(const Place& p) {
        Reg b = place_base(p);
        e.load_reg_mem(Reg::rax, b, p.disp);
        e.load_reg_mem(Reg::rdx, b, p.disp + 8);
        if (p.top_global_slice) {
            if (b != Reg::r11) e.mov_reg_imm64_external(Reg::r11, AbsFixup::GlobalsBase);
            e.add_reg_reg(Reg::rax, Reg::r11);
        }
    }
    // Emit code that computes the address of a place expression. On success
    // the address is place_base(p) + p.disp (r11 holds it for kind R11).
    // F8: a slice's {ptr,len} or an array base held in a register is NEVER
    // left live in a volatile register across a non-leaf index expression
    // (a nested index, a call, a signed div/mod would replace it); it is
    // parked in a 16-byte stack temporary and reloaded after the index. The
    // base is loaded BEFORE the index is evaluated (thin_lower's order).
    bool emit_place(const Expr& ex, Place& p, bool track_gc_owner = false) {
        // A shape that is rejected AFTER some of its code was emitted must
        // not let the caller fall back to re-evaluating it (double side
        // effects); that can only be an internal inconsistency -> fail.
        DbgLocScope dbg_scope(*this, ex.loc);
        const size_t before = e.code.size();
        if (emit_place_impl(ex, p, track_gc_owner)) return true;
        if (e.code.size() != before) cg_fail("place expression rejected after partial emission");
        return false;
    }
    bool emit_place_impl(const Expr& ex, Place& p, bool track_gc_owner = false) {
        if (static_place(ex, p)) return true;
        const bool hold = gc_hold;
        if (auto* id = ast_as<const Ident*>(&ex)) {
            if (gc_active() && byref_cell_locals.count(id->name)) {
                auto it = locals.find(id->name);
                if (it != locals.end()) {
                    e.load_reg_mem(Reg::r11, Reg::rbp, it->second);
                    p = Place{}; p.kind = Place::R11; p.disp = 0; p.ty = local_types[id->name];
                    p.gc_owner_slot = it->second;
                    return true;
                }
            }
            return false;
        }
        if (auto* d = ast_as<const DerefExpr*>(&ex)) {
            eval(*d->operand);
            emit_gc_deref_check(Reg::rax);
            const int32_t owner_slot = hold ? root_reg_slot(Reg::rax) : 0;
            e.mov_reg_reg(Reg::r11, Reg::rax);
            p = Place{}; p.kind = Place::R11; p.disp = 0; p.ty = d->ty;
            p.gc_owner_slot = owner_slot;
            p.gc_owner_is_r11 = (owner_slot == 0) && gc_active();
            return true;
        }
        if (auto* fl = ast_as<const FieldExpr*>(&ex)) {
            if (fl->is_len) return false;   // `.len` is a value, never a place
            Place bp;
            if (fl->base && fl->base->ty && fl->base->ty->is_gc_ref) {
                eval(*fl->base);
                emit_gc_deref_check(Reg::rax);
                const int32_t owner_slot = hold ? root_reg_slot(Reg::rax) : 0;
                e.mov_reg_reg(Reg::r11, Reg::rax);
                bp = Place{}; bp.kind = Place::R11; bp.disp = 0; bp.ty = fl->base->ty->elem.get();
                bp.gc_owner_slot = owner_slot;
                bp.gc_owner_is_r11 = (owner_slot == 0) && gc_active();
                return apply_field(bp, fl->field, p);
            }
            if (auto* call = ast_as<const CallExpr*>(fl->base.get())) {
                // `f(..).field`: give the struct result a real home first.
                if (!is_registered_struct_ty(call->ty)) return false;
                const int32_t tmp = alloc_struct_temp(call->ty);
                e.lea_reg_mem_disp(Reg::rax, Reg::rbp, tmp);
                eval_struct_returning_call(*call);
                bp = Place{}; bp.kind = Place::Rbp; bp.disp = tmp; bp.ty = call->ty;
            } else if (!emit_place(*fl->base, bp, track_gc_owner)) {
                // R2: a struct VALUE that is not a place (`(c ? p : q).x`,
                // a same-type cast): materialize it into a kept frame temp.
                if (!is_registered_struct_ty(fl->base->ty)) return false;
                const int32_t tmp = materialize_aggregate(*fl->base, fl->base->ty);
                bp = Place{}; bp.kind = Place::Rbp; bp.disp = tmp; bp.ty = fl->base->ty;
            }
            return apply_field(bp, fl->field, p);
        }
        auto* ix = ast_as<const IndexExpr*>(&ex);
        if (!ix) return false;
        const Type* bt = ix->base->ty;
        if (!bt || !bt->elem || !(bt->is_slice || bt->array_len > 0)) return false;
        const Type* elem = bt->elem.get();
        const int32_t width = value_bytes(elem, ctx.structs);
        if (bt->is_slice) {
            // slice value -> rax (ptr) / rdx (len)
            Place bp;
            {
            HoldScope hs(*this, hold || expr_may_collect(*ix->index));
            if (emit_place(*ix->base, bp)) {
                if (!bp.ty || !bp.ty->is_slice) return false;
                load_two_words(bp);
            } else {
                eval(*ix->base);                       // any slice-valued expression
            }
            }
            if (index_is_leaf(*ix->index)) {
                e.mov_reg_reg(Reg::r10, Reg::rax);     // ptr
                e.mov_reg_reg(Reg::r9, Reg::rdx);      // len
                eval(*ix->index);                      // rax = index (leaf: r9/r10 intact)
            } else {
                e.sub_reg_imm32(Reg::rsp, 16);
                e.store_reg_mem(Reg::rsp, 0, Reg::rax);
                e.store_reg_mem(Reg::rsp, 8, Reg::rdx);
                eval(*ix->index);                      // rax = index (may clobber anything)
                e.load_reg_mem(Reg::r10, Reg::rsp, 0);
                e.load_reg_mem(Reg::r9, Reg::rsp, 8);
                e.add_reg_imm32(Reg::rsp, 16);
            }
            e.mov_reg_reg(Reg::rcx, Reg::rax);
            emit_bounds_check_reg(Reg::rcx, Reg::r9);  // idx (unsigned) < len
            if (width > 1) {
                mov_imm64(Reg::rcx, int64_t(width));
                e.imul_reg_reg(Reg::rax, Reg::rcx);
            }
            e.mov_reg_reg(Reg::r11, Reg::r10);
            e.add_reg_reg(Reg::r11, Reg::rax);         // r11 = element address
            p = Place{}; p.kind = Place::R11; p.disp = 0; p.ty = elem;
            return true;
        }
        // fixed array
        Place bp;
        HoldScope hs_fixed(*this, hold || expr_may_collect(*ix->index));
        if (!emit_place(*ix->base, bp, track_gc_owner)) {
            // R2: a fixed-array VALUE that is not a place (`(c ? a : b)[i]`,
            // a same-type cast): materialize it once into a frame temp and
            // index the temp (thin_lower does the same). The temp is kept
            // for the function (never released): the element place may be
            // consumed by a view after this returns.
            if (!is_aggregate_ty(ix->base->ty) || ix->base->ty->array_len == 0) return false;
            const int32_t tmp = materialize_aggregate(*ix->base, ix->base->ty);
            bp = Place{}; bp.kind = Place::Rbp; bp.disp = tmp; bp.ty = ix->base->ty;
        }
        gc_hold = hold;
        if (!bp.ty || bp.ty->array_len == 0) return false;
        // Preserve the owning GC object base before shifting r11 by idx*width.
        // When hold was true, FieldExpr/DerefExpr already rooted it in gc_owner_slot.
        if (track_gc_owner && gc_active() && gc_map &&
            bp.gc_owner_is_r11 && bp.gc_owner_slot == 0) {
            bp.gc_owner_slot = acquire_gc_root();
            e.store_reg_mem(Reg::rbp, bp.gc_owner_slot, Reg::r11);
            bp.gc_owner_is_r11 = false;
        }
        const bool spill = (bp.kind == Place::R11);
        if (spill) {
            e.sub_reg_imm32(Reg::rsp, 16);
            e.store_reg_mem(Reg::rsp, 0, Reg::r11);
        }
        eval(*ix->index);                              // rax = index
        // F6 (defence in depth): sema's index_is_const fold runs at i64 width,
        // but a narrow-typed constant (typed-enum arithmetic, a constexpr i8
        // call) wraps at runtime. The check is skipped only for a plain
        // 64-bit IntLit whose value is provably in range - exactly the value
        // `mov rax, imm64` loads.
        bool index_proven = false;
        if (ix->index_is_const) {
            if (auto* il = ast_as<const IntLit*>(ix->index.get())) {
                const bool wide = !il->ty || (value_bytes(il->ty, ctx.structs) == 8 &&
                                              !il->ty->is_float());
                index_proven = wide && il->v >= 0 && uint64_t(il->v) < uint64_t(bp.ty->array_len);
            }
        }
        if (!index_proven) {
            e.mov_reg_reg(Reg::rcx, Reg::rax);
            emit_bounds_check_imm(Reg::rcx, int64_t(bp.ty->array_len));
        }
        if (width > 1) {
            mov_imm64(Reg::rcx, int64_t(width));
            e.imul_reg_reg(Reg::rax, Reg::rcx);
        }
        if (spill) {
            e.load_reg_mem(Reg::r11, Reg::rsp, 0);
            e.add_reg_imm32(Reg::rsp, 16);
        } else if (bp.kind == Place::Rbp) {
            e.mov_reg_reg(Reg::r11, Reg::rbp);
        } else {
            e.mov_reg_imm64_external(Reg::r11, AbsFixup::GlobalsBase);
        }
        e.add_reg_reg(Reg::r11, Reg::rax);
        p = Place{}; p.kind = Place::R11; p.disp = bp.disp; p.ty = elem;
        p.gc_owner_slot = bp.gc_owner_slot;
        p.gc_owner_is_r11 = false;
        return true;
    }
    static bool is_signed_prim(const Type* t) {
        return t && (t->prim == Prim::I8 || t->prim == Prim::I16 ||
                     t->prim == Prim::I32 || t->prim == Prim::I64);
    }
    bool is_aggregate_ty(const Type* t) const {
        return t && !t->is_slice && !t->is_lambda && (t->array_len > 0 || is_registered_struct_ty(t));
    }
    // rvalue load of a scalar / slice / lambda from a place.
    void load_place_value(const Place& p) {
        const Type* t = p.ty;
        if (!t) cg_fail("place without a type");
        if (t->is_slice || t->is_lambda) { load_two_words(p); return; }
        if (is_aggregate_ty(t)) cg_fail("aggregate value used where a scalar is required");
        Reg b = place_base(p);
        if (t->prim == Prim::F64) { e.movsd_xmm_mem(Xmm::xmm0, b, p.disp); return; }
        if (t->prim == Prim::F32) { e.movss_xmm_mem(Xmm::xmm0, b, p.disp); return; }
        const int32_t w = value_bytes(t, ctx.structs);
        if (w != 1 && w != 2 && w != 4 && w != 8) cg_fail("scalar of unsupported width");
        e.load_elem_to_rax(b, p.disp, w, is_signed_prim(t));
    }
    // Store the value in rax / rdx / xmm0 to a place at its EXACT width (K3:
    // a narrow field or element is written with a 1/2/4-byte store, never 8).
    void store_place_value(const Place& p) {
        const Type* t = p.ty;
        if (!t) cg_fail("place without a type");
        if (is_aggregate_ty(t)) cg_fail("aggregate store through the scalar path");
        Reg b = place_base(p);
        if (t->is_slice || t->is_lambda) {
            if (p.top_global_slice) {
                // F63/K2: a top-level slice global stores word 0 relative to
                // globals_base; every read adds it back.
                if (b != Reg::r11) { e.mov_reg_imm64_external(Reg::r11, AbsFixup::GlobalsBase); b = Reg::r11; }
                e.sub_reg_reg(Reg::rax, Reg::r11);
                e.store_reg_mem(b, p.disp, Reg::rax);
                e.store_reg_mem(b, p.disp + 8, Reg::rdx);
                // The assignment's VALUE stays the absolute slice
                // (`c = b = a`, `let s = (b = a)`): add the base back.
                e.add_reg_reg(Reg::rax, Reg::r11);
                return;
            }
            e.store_reg_mem(b, p.disp, Reg::rax);
            e.store_reg_mem(b, p.disp + 8, Reg::rdx);
            return;
        }
        if (t->prim == Prim::F64) { e.movsd_mem_xmm(b, p.disp, Xmm::xmm0); return; }
        if (t->prim == Prim::F32) { e.movss_mem_xmm(b, p.disp, Xmm::xmm0); return; }
        const int32_t w = value_bytes(t, ctx.structs);
        if (w != 1 && w != 2 && w != 4 && w != 8) cg_fail("scalar of unsupported width");
        normalize_rax(t);
        e.store_rax_elem(b, p.disp, w);
    }
    // Materialize an aggregate (struct / fixed-array) VALUE into a fresh
    // frame temp and return the temp's rbp offset. Copies are always the
    // value's exact byte size (K3), and the source is fully evaluated before
    // any destination address is computed.
    // The temp comes from the reusable pool (R1): the caller release_temp()s
    // it once the consuming copy has been emitted (or keeps it for good).
    int32_t materialize_aggregate(const Expr& v, const Type* t) {
        if (!is_aggregate_ty(t)) cg_fail("materialize of a non-aggregate");
        const int32_t tmp = acquire_temp(t);
        materialize_into(v, t, tmp);
        return tmp;
    }
    // Write aggregate value `v` (type t) into the frame bytes at [rbp+dst].
    void materialize_into(const Expr& v, const Type* t, int32_t dst) {
        if (!is_aggregate_ty(t)) cg_fail("materialize of a non-aggregate");
        const int32_t size = value_bytes(t, ctx.structs);
        if (auto* cast = ast_as<const CastExpr*>(&v)) {
            if (cast->operand && cast->operand->ty && cast->operand->ty->same(*t)) {
                materialize_into(*cast->operand, t, dst);
                return;
            }
            cg_fail("unsupported aggregate cast");
        }
        if (auto* te = ast_as<const TernaryExpr*>(&v)) {
            Label else_l = e.alloc_label(), end_l = e.alloc_label();
            eval(*te->cond);
            e.cmp_reg_imm32(Reg::rax, 0);
            e.jcc(Cond::e, else_l);
            materialize_into(*te->then_e, t, dst);
            e.jmp(end_l);
            e.bind(else_l);
            materialize_into(*te->else_e, t, dst);
            e.bind(end_l);
            return;
        }
        if (auto* sl = ast_as<const StructLit*>(&v)) {
            if (!is_registered_struct_ty(t)) cg_fail("struct literal for a non-struct type");
            store_value_to_memory(*sl, t, Reg::rbp, dst);
            return;
        }
        if (auto* al = ast_as<const ArrayLit*>(&v)) {
            if (al->repeat) cg_fail("internal: repeat array literal reached lowering");
            if (t->array_len == 0 || !t->elem) cg_fail("array literal for a non-array type");
            const Type* et = t->elem.get();
            const int32_t es = value_bytes(et, ctx.structs);
            for (size_t i = 0; i < al->elements.size(); ++i)
                store_value_to_memory(*al->elements[i], et, Reg::rbp, dst + int32_t(i) * es);
            return;
        }
        if (auto* call = ast_as<const CallExpr*>(&v)) {
            if (!is_by_value_agg_ty(call->ty)) cg_fail("aggregate call result of unsupported type");
            // The callee writes through the hidden pointer; never point it
            // straight at a live variable another argument may still read,
            // so the result lands in a private temp first.
            const int32_t ctmp = acquire_temp(call->ty);
            e.lea_reg_mem_disp(Reg::rax, Reg::rbp, ctmp);
            eval_struct_returning_call(*call);
            copy_bytes(Reg::rbp, dst, Reg::rbp, ctmp, size);
            release_temp(ctmp);
            return;
        }
        Place sp;
        if (emit_place(v, sp)) {
            if (!sp.ty || value_bytes(sp.ty, ctx.structs) != size) cg_fail("aggregate copy size mismatch");
            Reg b = place_base(sp);
            copy_bytes(Reg::rbp, dst, b, sp.disp, size);
            return;
        }
        cg_fail("unsupported aggregate value expression");
    }

    // --- obfuscation helpers (docs/spec/CODEGEN_SPEC.md Section obf) ---
    ObfOptions obf;

    // CPUID-keyed entry gate:
    // push rbx; mov rax,1; cpuid; cmp eax,<key>; jne trap; pop rbx.
    // trap = ud2 (0F 0B). Runs after the prologue (rsp already frame-set).
    void emit_cpuid_gate() {
        if (!obf.keyed) return;
        e.push(Reg::rbx);                       // rbx clobbered by cpuid
        mov_imm64(Reg::rax, 1);           // cpuid leaf 1
        // cpuid: 0F A2
        e.byte(0x0F); e.byte(0xA2);
        // Restore rbx before branching so both successors have the same stack
        // parity. pop does not alter CPUID's EAX result or flags (the compare
        // follows it), and a keyed-gate trap must not leave emitter tracking
        // dependent on the unrelated success edge.
        e.pop(Reg::rbx);
        // cmp eax, imm32: use the 32-bit CPUID signature (no REX, 81 /7 id).
        e.byte(0x81); e.byte(0xF8); e.imm32(int32_t(obf.cpuid_key));
        Label ok = e.alloc_label();
        e.jcc(Cond::e, ok);
        // v0.4: route through the trap stub (longjmp to checkpoint) instead of
        // ud2 -> recoverable, not process death (REDSHELL V7).
        emit_trap(int(TrapReason::IllegalInstruction), "@obf_keyed: CPUID gate mismatch");
        e.bind(ok);
    }

    // --- MBA (Mixed Boolean-Arithmetic) substitution helpers ---
    // Each replaces the obvious instruction with an algebraically-equivalent
    // sequence (no occurrence of the original opcode). Operands are held in
    // dst=lhs (rax) and src=rhs (rcx); rdx is a scratch that the BinExpr path
    // never keeps live across the eval, so it's free to clobber.
    //
    // Identities used (see docs/spec/CODEGEN_SPEC.md Section obf MBA pass):
    //   add: x + y  =  x - (-y)         -> mov rdx,y; neg rdx; sub x,rdx
    //   sub: x - y  =  x + (-y)         -> mov rdx,y; neg rdx; add x,rdx
    //   xor: x ^ y  =  (x|y) & ~(x&y)  -> or rax,rcx; andn-style via not+and
    //   and: x & y  =  ~(~x | ~y)     -> not x; not y; or x,y; not x
    //   or:  x | y  =  ~(~x & ~y)    -> not x; not y; and x,y; not x
    //
    // All five are bit-exact on i64 two's-complement (proven by obf_test).
    void emit_add_mba(Reg dst, Reg src) {
        e.mov_reg_reg(Reg::rdx, src);
        // neg rdx: REX.W F7 /3 (mod=11, reg=3, rm=rdx=2) -> 48 F7 DA
        e.byte(0x48); e.byte(0xF7); e.byte(0xDA);
        e.sub_reg_reg(dst, Reg::rdx);           // x - (-y) = x + y
    }
    void emit_sub_mba(Reg dst, Reg src) {
        e.mov_reg_reg(Reg::rdx, src);
        e.byte(0x48); e.byte(0xF7); e.byte(0xDA); // neg rdx
        e.add_reg_reg(dst, Reg::rdx);           // x + (-y) = x - y
    }
    // x ^ y = (x | y) & ~(x & y). Uses rdx to hold (x & y), then ~(rdx), then
    // (x | y) & ~rdx via andn (BMI1 0xF2 /r) if available; to stay baseline
    // x86-64 (no BMI1 requirement) we expand andn as: not rdx; and dst, rdx.
    // Sequence (no `xor` opcode):
    //   mov rdx, rax      ; rdx = x
    //   and rdx, rcx      ; rdx = x & y
    //   not rdx           ; rdx = ~(x & y)
    //   or  rax, rcx      ; rax = x | y
    //   and rax, rdx      ; rax = (x|y) & ~(x&y) = x ^ y
    void emit_xor_mba(Reg dst, Reg src) {
        e.mov_reg_reg(Reg::rdx, dst);
        // and rdx, src: REX.W 21 /r (mod=11, reg=src, rm=rdx)
        e.byte(rex_byte(Reg::rdx, src)); e.byte(0x21); e.byte(modrm3(src, Reg::rdx));
        // not rdx: 48 F7 D2 (rm=rdx=2)
        e.byte(0x48); e.byte(0xF7); e.byte(0xD2);
        // or dst, src
        emit_or_raw(dst, src);
        // and dst, rdx
        e.byte(rex_byte(dst, Reg::rdx)); e.byte(0x21); e.byte(modrm3(Reg::rdx, dst));
    }
    // x & y = ~(~x | ~y): not x; not y; or x,y; not x  (no `and` opcode)
    void emit_and_mba(Reg dst, Reg src) {
        emit_not_reg(dst);                       // ~x
        emit_not_reg(src);                        // ~y
        emit_or_raw(dst, src);                    // ~x | ~y
        emit_not_reg(dst);                        // ~(~x | ~y) = x & y
    }
    // x | y = ~(~x & ~y): not x; not y; and x,y; not x  (no `or` opcode)
    void emit_or_mba(Reg dst, Reg src) {
        emit_not_reg(dst);                        // ~x
        emit_not_reg(src);                        // ~y
        emit_and_raw(dst, src);                   // ~x & ~y
        emit_not_reg(dst);                        // ~(~x & ~y) = x | y
    }
    // --- low-level byte helpers for the MBA paths (no dependency on a
    // particular emitter method existing for and/or/not on every reg) ---
    // REX.W byte for a reg/reg instruction (W=1, R=reg-ext-of-reg2, B=reg-ext-of-rm).
    static uint8_t rex_byte(Reg reg, Reg rm) {
        return X64Emitter::rex(true,
            X64Emitter::is_extended(reg), false, X64Emitter::is_extended(rm));
    }
    static uint8_t modrm3(Reg reg, Reg rm) { return X64Emitter::modrm(0b11, reg, rm); }
    // and dst, src: REX.W 21 /r (mod=11, reg=src, rm=dst)
    void emit_and_raw(Reg dst, Reg src) {
        e.byte(rex_byte(src, dst)); e.byte(0x21); e.byte(modrm3(src, dst));
    }
    // or dst, src: REX.W 09 /r (mod=11, reg=src, rm=dst)
    void emit_or_raw(Reg dst, Reg src) {
        e.byte(rex_byte(src, dst)); e.byte(0x09); e.byte(modrm3(src, dst));
    }
    // not r: REX.W F7 /2 (mod=11, reg=2, rm=r)
    void emit_not_reg(Reg r) {
        e.byte(X64Emitter::rex(true, false, false, X64Emitter::is_extended(r)));
        e.byte(0xF7); e.byte(X64Emitter::modrm(0b11, Reg(2), r));
    }

    // Dispatch an MBA transform for an integer binary op. Returns true if
    // the op was handled by MBA (caller must NOT then emit the plain form).
    bool emit_mba_binop(BinExpr::Op op, Reg dst, Reg src) {
        switch (op) {
        case BinExpr::Op::Add: emit_add_mba(dst, src); return true;
        case BinExpr::Op::Sub: emit_sub_mba(dst, src); return true;
        case BinExpr::Op::Xor: emit_xor_mba(dst, src); return true;
        case BinExpr::Op::And: emit_and_mba(dst, src); return true;
        case BinExpr::Op::Or:  emit_or_mba(dst, src);  return true;
        default: return false;  // Mul/Div/Mod/Shift/Cmp: no MBA variant (yet)
        }
    }

    // Opaque predicate + junk. Four always-true patterns, picked round-robin
    // by the current code offset so a function with several opaque sites
    // doesn't emit identical bytes each time (static-analysis noise is the
    // point). Each branches over a small junk sled so the junk is statically
    // reachable but dynamically never executed.
    void emit_opaque_junk() {
        if (!obf.opaque) return;
        unsigned variant = (e.code.size() / 8) & 3;   // varies across sites
        Label over = e.alloc_label();
        switch (variant) {
        case 0: {
            // mov r10, 1; test r10, r10; jnz over  (r10 != 0 always)
            mov_imm64(Reg::r10, 1);
            // test r10, r10: REX.WR 85 /r -> 4C 85 D2
            e.byte(0x4C); e.byte(0x85); e.byte(0xD2);
            e.jcc(Cond::ne, over);
            break;
        }
        case 1: {
            // mov r10, 7; imul r10, r10; cmp r10, 49; jne over  (7*7==49)
            mov_imm64(Reg::r10, 7);
            e.imul_reg_reg(Reg::r10, Reg::r10);
            e.cmp_reg_imm32(Reg::r10, 49);
            e.jcc(Cond::ne, over);
            break;
        }
        case 2: {
            // mov r10, 0x5555555555555555; not r10; test r10,r10; jnz over
            // (~0x555..) is all the flipped bits -> nonzero, always taken.
            mov_imm64(Reg::r10, int64_t(0x5555555555555555ULL));
            // not r10: REX.WR F7 /2 (rm=r10=10 -> needs REX.B) -> 49 F7 D2
            e.byte(0x49); e.byte(0xF7); e.byte(0xD2);
            // test r10, r10: 4C 85 D2
            e.byte(0x4C); e.byte(0x85); e.byte(0xD2);
            e.jcc(Cond::ne, over);
            break;
        }
        default: {
            // case 3: read the return address off the stack (a value that is
            // always nonzero on any real call) and compare to 0.
            // mov r10, [rsp]; cmp r10, 0; jne over
            // mov r10, [rsp]: REX.WR 8B /r mod=00 reg=r10 rm=rsp(4) -> SIB
            //   REX.WR (4C), 8B, modrm(00, r10, rsp=4)=0x14, SIB(0,none=4,rsp=4)=0x24
            e.byte(0x4C); e.byte(0x8B); e.byte(0x14); e.byte(0x24);
            e.cmp_reg_imm32(Reg::r10, 0);
            e.jcc(Cond::ne, over);
            break;
        }
        }
        // junk sled (statically reachable, dynamically never executed).
        // Mix nops + a dead xchg so the bytes aren't a clean nop pattern.
        e.nop(); e.nop();
        // xchg rax, rax (66 48 90 = the 3-byte canonical nop, harmless)
        e.byte(0x66); e.byte(0x48); e.byte(0x90);
        e.nop();
        // (unreachable at runtime, present for static-analysis noise)
        e.bind(over);
    }

    void exec_block(const Block& b);
    void exec_stmt(const Stmt& s);
    void exec_stmt_body(const Stmt& s);
    void eval_flushed(const Expr& x) { const size_t m = stmt_gc_roots.size(); eval(x); flush_stmt_gc_roots(m, true); }
};

// proper store rax -> [rbp + disp32]
void store_rax_to_rbp(CG& cg, int32_t off) {
    // REX.W 89 /r  mod=10 reg=rax(0) rm=rbp(5) -> 48 89 85 <disp32>
    cg.e.byte(0x48); cg.e.byte(0x89); cg.e.byte(0x85); cg.e.imm32(off);
}
// store xmm0 -> [rbp + disp32]
void store_xmm0_to_rbp(CG& cg, int32_t off, const Type* t = nullptr) {
    if (t && t->prim == Prim::F64) cg.e.movsd_mem_xmm(Reg::rbp, off, Xmm::xmm0);
    else cg.e.movss_mem_xmm(Reg::rbp, off, Xmm::xmm0);
}
// load [rbp + disp32] -> rax
void load_rbp_to_rax(CG& cg, int32_t off) {
    // REX.W 8B /r mod=10 reg=rax(0) rm=rbp(5) -> 48 8B 85 <disp32>
    cg.e.byte(0x48); cg.e.byte(0x8B); cg.e.byte(0x85); cg.e.imm32(off);
}
// (Global loads/stores go through the Place helpers in CG: load_place_value /
// store_place_value, which use the relocatable GlobalsBase imm64 in r11 and the
// value's exact width.)

void CG::eval(const Expr& ex) {
    DbgLocScope dbg_scope(*this, ex.loc);
    safety::DepthGuard guard(cg_depth, MAX_COMPILE_DEPTH, "codegen::eval");
    HoldScope eval_hold(*this, ast_as<const ViewExpr*>(&ex) ? gc_hold : false);
    if (auto* lit = ast_as<const IntLit*>(&ex)) {
        mov_imm64(Reg::rax, lit->v);
        return;
    }
    if (ast_as<const NullLit*>(&ex)) { mov_imm64(Reg::rax, 0); return; }
    if (auto* d = ast_as<const DerefExpr*>(&ex)) {
        Place p;
        if (emit_place(*d, p)) { load_place_value(p); return; }
        cg_fail("cannot dereference expression");
    }
    if (auto* ne = ast_as<const NewExpr*>(&ex)) {
        const Type* aty = ne->alloc_ty.get();
        int32_t obj_size = value_bytes(aty, ctx.structs);
        if (obj_size < 1) obj_size = 8;
        std::vector<int32_t> raw_offs;
        collect_gc_ref_offsets(aty, 0, ctx.structs, raw_offs);
        std::vector<uint32_t> ref_offs;
        ref_offs.reserve(raw_offs.size());
        for (int32_t o : raw_offs) if (o >= 0) ref_offs.push_back(uint32_t(o));

        // Reserve a rooted GC slot BEFORE allocating so the object (and all
        // already-stored fields) stay rooted if a nested `new` triggers collect.
        // Pool via gc_root_free when precise GC is active so repeated `new`s
        // reuse the same rooted slot and catch landings clear it on throw.
        const bool pooled_obj_root = gc_active() && gc_map;
        int32_t obj_off;
        if (pooled_obj_root && !gc_root_free.empty()) {
            obj_off = gc_root_free.back();
            gc_root_free.pop_back();
        } else {
            std::string slot_name = "__newobj$" + std::to_string(temp_counter++);
            obj_off = alloc_local(slot_name, &type_i64());
            add_gc_ptr_slot(obj_off);
            if (pooled_obj_root) gc_root_all.push_back(obj_off);
        }
        mov_imm64(Reg::rax, 0);
        e.store_reg_mem(Reg::rbp, obj_off, Reg::rax);

        emit_gc_alloc_obj(int64_t(obj_size), ref_offs);
        e.store_reg_mem(Reg::rbp, obj_off, Reg::rax);

        auto store_field_into_obj = [&](const Expr& val, const Type* ft, int32_t foff) {
            if (is_aggregate_ty(ft)) {
                int32_t tmp = materialize_aggregate(val, ft);
                e.load_reg_mem(Reg::r11, Reg::rbp, obj_off);
                copy_bytes(Reg::r11, foff, Reg::rbp, tmp, value_bytes(ft, ctx.structs));
                release_temp(tmp);
                return;
            }
            eval(val);
            e.load_reg_mem(Reg::r11, Reg::rbp, obj_off);
            if (ft && (ft->is_slice || ft->is_lambda)) {
                e.store_reg_mem(Reg::r11, foff, Reg::rax);
                e.store_reg_mem(Reg::r11, foff + 8, Reg::rdx);
                if (ft->is_lambda) {
                    e.mov_reg_reg(Reg::rcx, Reg::r11);
                    e.mov_reg_reg(Reg::rax, Reg::rdx);
                    emit_gc_write_barrier_call();
                }
            } else if (ft && ft->prim == Prim::F64) {
                e.movsd_mem_xmm(Reg::r11, foff, Xmm::xmm0);
            } else if (ft && ft->prim == Prim::F32) {
                e.movss_mem_xmm(Reg::r11, foff, Xmm::xmm0);
            } else {
                const int32_t w = value_bytes(ft, ctx.structs);
                normalize_rax(ft);
                e.store_rax_elem(Reg::r11, foff, w);
                if (ft && ft->is_gc_ref) {
                    e.mov_reg_reg(Reg::rcx, Reg::r11);
                    emit_gc_write_barrier_call();
                }
            }
        };

        if (is_registered_struct_ty(aty)) {
            const StructLayout& layout = ctx.structs->at(aty->struct_name);
            if (ne->is_braced) {
                for (const auto& kv : ne->fields) {
                    auto fit = layout.fields.find(kv.first);
                    if (fit != layout.fields.end() && kv.second)
                        store_field_into_obj(*kv.second, fit->second.ty, fit->second.offset);
                }
            } else if (!ne->args.empty()) {
                for (size_t idx = 0; idx < ne->args.size() && idx < layout.field_names.size(); ++idx) {
                    const auto& fld = layout.fields.at(layout.field_names[idx]);
                    if (ne->args[idx]) store_field_into_obj(*ne->args[idx], fld.ty, fld.offset);
                }
            }
        } else if (!ne->args.empty() && ne->args[0]) {
            store_field_into_obj(*ne->args[0], aty, 0);
        }
        e.load_reg_mem(Reg::rax, Reg::rbp, obj_off);
        mov_imm64(Reg::r11, 0);
        e.store_reg_mem(Reg::rbp, obj_off, Reg::r11);
        if (pooled_obj_root) gc_root_free.push_back(obj_off);
        return;
    }
    // #20 lambda expression: materialize the env (a frame temp holding the
    // captured values copied from the enclosing scope) + emit the 16-byte
    // lambda value {slot, env_ptr} as rax=slot, rdx=env_ptr (the slice ABI).
    if (auto* le = ast_as<const LambdaExpr*>(&ex)) {
        // Materialize the env + emit the 16-byte lambda value {slot, env_ptr}
        // as rax=slot, rdx=env_ptr (the slice ABI). Two env backends:
        //   * stack (default): a compiler-hidden frame temp of env_size bytes
        //     at [rbp+env_off]; env_ptr = lea [rbp+env_off]. v1 limitation: the
        //     lambda must not outlive this frame (the env_ptr is a stack addr).
        //   * GC heap (ctx.use_gc_env): __ember_gc_alloc_env(env_size) returns a
        //     heap env ptr pinned by ext_gc; captures copy into [ptr+offset];
        //     env_ptr = the heap ptr (so the lambda CAN outlive this frame).
        const bool gc_env = ctx.use_gc_env && le->env_size > 0;
        int32_t env_off = 0;      // stack path: env bytes at [rbp+env_off]
        int32_t envptr_off = 0;   // gc path: 8-byte slot holding the heap env ptr
        if (gc_env) {
            // Reserve an 8-byte frame slot to hold the heap env ptr returned by
            // __ember_gc_alloc_env (the env itself lives on the GC heap, so the
            // frame only needs to hold the pointer, not env_size bytes).
            std::string name = "__envptr$" + std::to_string(temp_counter++);
            envptr_off = alloc_local(name, &type_i64());
            // Precise GC: envptr_off holds the heap env pointer (a GC object\n            // pointer) for this lambda's whole frame lifetime. Record it so the\n            // collector marks it as a root while the frame is live.
            add_gc_ptr_slot(envptr_off);
            mov_imm64(Reg::rax, 0);
            e.store_reg_mem(Reg::rbp, envptr_off, Reg::rax);
            if (!le->env_ref_offsets.empty()) {
                emit_gc_alloc_obj(int64_t(le->env_size), le->env_ref_offsets);
            } else {
                const NativeSig* gsig = native_named("__ember_gc_alloc_env");
                if (gsig && gsig->fn_ptr) {
                    const int32_t af = call_frame(32);
                    e.sub_reg_imm32(Reg::rsp, af);
                    mov_imm64(Reg::rcx, int64_t(le->env_size));
                    emit_counted_named_native(gsig->fn_ptr, "__ember_gc_alloc_env",
                                              "gc lambda env alloc");
                    e.add_reg_imm32(Reg::rsp, af);
                } else {
                    emit_trap(int(TrapReason::IllegalInstruction),
                              "gc env alloc requires the gc extension to be registered");
                }
            }
            // rax = heap env ptr. Spill it to the frame slot immediately (any
            // further capture load clobbers volatile regs).
            e.store_reg_mem(Reg::rbp, envptr_off, Reg::rax);
            // copy each capture from its enclosing scope into [envptr + offset]
            for (size_t i = 0; i < le->captures.size(); ++i) {
                int32_t coff = le->capture_offsets[i];
                const std::string& cname = le->captures[i];
                const Type* ct = le->capture_types[i].get();
                auto cit = locals.find(cname);
                if (cit == locals.end()) {
                    // #20 nested-lambda transitive capture: the value lives in
                    // THIS lambda's env (one of its own captures). Load it from
                    // [enclosing_env_ptr + cap_env_off] (the enclosing env_ptr
                    // is in [rbp + lambda_env_off]) and store it into the new
                    // heap env at [new_env_ptr + coff].
                    auto lcit = compiling_lambda ? lambda_captures.find(cname)
                                                 : lambda_captures.end();
                    if (lcit != lambda_captures.end()) {
                        int32_t cap_env_off = lcit->second.offset;
                        bool outer_by_ref = lcit->second.by_ref;
                        bool inner_by_ref = i < le->capture_by_ref.size() && le->capture_by_ref[i];
                        // new env ptr -> rcx (the store base)
                        e.load_reg_mem(Reg::rcx, Reg::rbp, envptr_off);
                        // enclosing env ptr -> rax
                        e.load_reg_mem(Reg::rax, Reg::rbp, lambda_env_off);
                        // #20 by-ref transitive capture. The enclosing env slot
                        // at cap_env_off holds either a VALUE (outer by-value)
                        // or a POINTER (outer by-ref). The new env slot at coff
                        // should hold a POINTER (inner by-ref) or a VALUE (inner
                        // by-value). Four combinations:
                        //   inner-ref  + outer-ref : copy the POINTER (1 deref)
                        //   inner-ref  + outer-val : degrade — store the value
                        //     (the original's storage isn't reachable through a
                        //     by-value outer capture; v1 degrades inner to
                        //     by-value rather than pointing into the outer env)
                        //   inner-val  + outer-ref : store the VALUE (2 derefs)
                        //   inner-val  + outer-val : store the VALUE (1 deref)
                        // Floats are only meaningful for the VALUE cases (a
                        // pointer is always an i64); a by-ref float capture is
                        // degraded to by-value here too (the inner reads the
                        // float value, not a pointer).
                        bool store_ptr = inner_by_ref && outer_by_ref;
                        if (store_ptr) {
                            // load the pointer from [rax + cap_env_off] -> rax
                            e.load_reg_mem(Reg::rax, Reg::rax, cap_env_off);
                            e.store_rax_elem(Reg::rcx, coff, 8);
                            emit_gc_write_barrier_call();
                        } else if (outer_by_ref) {
                            // load ptr from [rax + cap_env_off], then value at [ptr]
                            e.load_reg_mem(Reg::rax, Reg::rax, cap_env_off);
                            if (ct && ct->is_float()) {
                                if (ct->prim == Prim::F64) e.movsd_xmm_mem(Xmm::xmm0, Reg::rax, 0);
                                else e.movss_xmm_mem(Xmm::xmm0, Reg::rax, 0);
                                if (ct->prim == Prim::F64) e.movsd_mem_xmm(Reg::rcx, coff, Xmm::xmm0);
                                else e.movss_mem_xmm(Reg::rcx, coff, Xmm::xmm0);
                            } else {
                                e.load_reg_mem(Reg::rax, Reg::rax, 0);
                                normalize_rax(ct);
                                e.store_rax_elem(Reg::rcx, coff, 8);
                            }
                        } else {
                            // outer by-value: load the value from [rax + cap_env_off]
                            if (ct && ct->is_float()) {
                                if (ct->prim == Prim::F64) e.movsd_xmm_mem(Xmm::xmm0, Reg::rax, cap_env_off);
                                else e.movss_xmm_mem(Xmm::xmm0, Reg::rax, cap_env_off);
                                if (ct->prim == Prim::F64) e.movsd_mem_xmm(Reg::rcx, coff, Xmm::xmm0);
                                else e.movss_mem_xmm(Reg::rcx, coff, Xmm::xmm0);
                            } else {
                                e.load_reg_mem(Reg::rax, Reg::rax, cap_env_off);
                                normalize_rax(ct);
                                e.store_rax_elem(Reg::rcx, coff, 8);
                            }
                        }
                        continue;
                    }
                    // unresolvable capture: zero-fill the heap env slot.
                    e.load_reg_mem(Reg::rcx, Reg::rbp, envptr_off);
                    mov_imm64(Reg::rax, 0);
                    e.store_rax_elem(Reg::rcx, coff, 8);
                    continue;
                }
                // capture is an enclosing-scope local: load value into rax
                // (int) / xmm0 (float), then store to [envptr + coff] (envptr
                // reloaded into rcx as the store base; rcx is volatile and not
                // clobbered by the value load, which uses rax/xmm0 + rbp).
                // #20 by-ref: instead of copying the VALUE, store the ADDRESS of
                // the frame slot (lea rbp + off) — the env slot holds a POINTER
                // to the variable's storage, so post-capture mutations are
                // visible + body writes mutate the original. The pointer is an
                // i64 regardless of the capture's scalar type.
                const bool by_ref = i < le->capture_by_ref.size() && le->capture_by_ref[i];
                const bool is_cell = gc_active() && byref_cell_locals.count(cname) > 0;
                if (by_ref) {
                    e.load_reg_mem(Reg::rcx, Reg::rbp, envptr_off);
                    if (is_cell) {
                        // GC shared mutable cell: copy the heap cell_ptr directly!
                        e.load_reg_mem(Reg::rax, Reg::rbp, cit->second);
                    } else {
                        e.mov_reg_reg(Reg::rax, Reg::rbp);
                        e.add_reg_imm32(Reg::rax, cit->second);
                    }
                    e.store_rax_elem(Reg::rcx, coff, 8);
                    if (is_cell) emit_gc_write_barrier_call();
                } else if (ct && ct->is_float()) {
                    if (is_cell) {
                        e.load_reg_mem(Reg::rax, Reg::rbp, cit->second);
                        if (ct->prim == Prim::F64) e.movsd_xmm_mem(Xmm::xmm0, Reg::rax, 0);
                        else e.movss_xmm_mem(Xmm::xmm0, Reg::rax, 0);
                    } else {
                        if (ct->prim == Prim::F64) e.movsd_xmm_mem(Xmm::xmm0, Reg::rbp, cit->second);
                        else e.movss_xmm_mem(Xmm::xmm0, Reg::rbp, cit->second);
                    }
                    e.load_reg_mem(Reg::rcx, Reg::rbp, envptr_off);
                    if (ct->prim == Prim::F64) e.movsd_mem_xmm(Reg::rcx, coff, Xmm::xmm0);
                    else { e.movss_mem_xmm(Reg::rcx, coff, Xmm::xmm0); }
                } else {
                    if (is_cell) {
                        e.load_reg_mem(Reg::rax, Reg::rbp, cit->second);
                        e.load_reg_mem(Reg::rax, Reg::rax, 0);
                    } else {
                        e.load_reg_mem(Reg::rax, Reg::rbp, cit->second);
                    }
                    normalize_rax(ct);
                    e.load_reg_mem(Reg::rcx, Reg::rbp, envptr_off);
                    e.store_rax_elem(Reg::rcx, coff, 8);
                    emit_gc_write_barrier_call();
                }
            }
        } else if (le->env_size > 0) {
            // ---- stack-env backend (default; unchanged) ----
            // alloc a frame temp sized to env_size (rounded up to a local slot)
            std::string name = "__envtmp$" + std::to_string(temp_counter++);
            // use a fixed-array-of-u8 backing type to reserve env_size bytes
            auto bt = std::make_shared<Type>(make_prim(Prim::U8));
            Type t; t.prim = Prim::U8; t.array_len = uint32_t((le->env_size + 7) & ~7); t.elem = bt;
            arr_temp_types.push_back(std::make_shared<Type>(std::move(t)));
            env_off = alloc_local(name, arr_temp_types.back().get());
            // copy each capture from its enclosing-scope local into the env
            for (size_t i = 0; i < le->captures.size(); ++i) {
                int32_t dst = env_off + le->capture_offsets[i];
                // the capture is an Ident in the enclosing scope; load it into
                // rax (int) or xmm0 (float) + store to env. v1: scalars only.
                const std::string& cname = le->captures[i];
                const Type* ct = le->capture_types[i].get();
                auto cit = locals.find(cname);
                if (cit == locals.end()) {
                    // #20 nested-lambda transitive capture: if this fn is itself
                    // a lambda + cname is one of ITS captures, the value lives
                    // in THIS lambda's env (not a frame slot). Load it from
                    // [env_ptr + offset] (env_ptr = [rbp + lambda_env_off]) and
                    // copy it into the nested lambda's env. This is how a nested
                    // lambda reaches a grandparent-scope var: the enclosing
                    // lambda captured it, and the nested lambda re-captures it
                    // from the enclosing lambda's env (the enclosing frame
                    // cannot access the grandparent frame directly).
                    auto lcit = compiling_lambda ? lambda_captures.find(cname)
                                                 : lambda_captures.end();
                    if (lcit != lambda_captures.end()) {
                        int32_t cap_env_off = lcit->second.offset;
                        bool outer_by_ref = lcit->second.by_ref;
                        bool inner_by_ref = i < le->capture_by_ref.size() && le->capture_by_ref[i];
                        // load env_ptr from [rbp + lambda_env_off] into rax
                        e.load_reg_mem(Reg::rax, Reg::rbp, lambda_env_off);
                        // #20 by-ref transitive capture (stack env). Same 4-way
                        // logic as the GC path, but the destination is the stack
                        // env slot at [rbp + dst]. See the GC-path block for the
                        // full by-ref/outer/inner matrix explanation.
                        bool store_ptr = inner_by_ref && outer_by_ref && !(ct && ct->is_float());
                        if (store_ptr) {
                            e.load_reg_mem(Reg::rax, Reg::rax, cap_env_off);
                            e.store_rax_elem(Reg::rbp, dst, 8);
                        } else if (outer_by_ref) {
                            e.load_reg_mem(Reg::rax, Reg::rax, cap_env_off);
                            if (ct && ct->is_float()) {
                                if (ct->prim == Prim::F64)
                                    e.movsd_xmm_mem(Xmm::xmm0, Reg::rax, 0);
                                else
                                    e.movss_xmm_mem(Xmm::xmm0, Reg::rax, 0);
                                if (ct->prim == Prim::F64)
                                    e.movsd_mem_xmm(Reg::rbp, dst, Xmm::xmm0);
                                else
                                    e.movss_mem_xmm(Reg::rbp, dst, Xmm::xmm0);
                            } else {
                                e.load_reg_mem(Reg::rax, Reg::rax, 0);
                                normalize_rax(ct);
                                e.store_rax_elem(Reg::rbp, dst, 8);
                            }
                        } else {
                            if (ct && ct->is_float()) {
                                if (ct->prim == Prim::F64)
                                    e.movsd_xmm_mem(Xmm::xmm0, Reg::rax, cap_env_off);
                                else
                                    e.movss_xmm_mem(Xmm::xmm0, Reg::rax, cap_env_off);
                                if (ct->prim == Prim::F64)
                                    e.movsd_mem_xmm(Reg::rbp, dst, Xmm::xmm0);
                                else
                                    e.movss_mem_xmm(Reg::rbp, dst, Xmm::xmm0);
                            } else {
                                e.load_reg_mem(Reg::rax, Reg::rax, cap_env_off);
                                normalize_rax(ct);
                                e.store_rax_elem(Reg::rbp, dst, 8);
                            }
                        }
                        continue;
                    }
                    // capture is a global (shouldn't happen for v1 — globals
                    // aren't captured) or unresolvable; zero-fill the slot.
                    mov_imm64(Reg::rax, 0);
                    e.store_rax_elem(Reg::rbp, dst, 8);
                    continue;
                }
                // #20 by-ref (stack env): store the ADDRESS of the frame slot
                // (lea rbp + off) into the env slot — the env holds a POINTER
                // to the variable's storage. Same as the GC path; the pointer is
                // an i64 regardless of scalar type.
                const bool by_ref = i < le->capture_by_ref.size() && le->capture_by_ref[i];
                if (by_ref) {
                    e.mov_reg_reg(Reg::rax, Reg::rbp);
                    e.add_reg_imm32(Reg::rax, cit->second);
                    e.store_rax_elem(Reg::rbp, dst, 8);
                } else if (ct && ct->is_float()) {
                    if (ct->prim == Prim::F64) e.movsd_xmm_mem(Xmm::xmm0, Reg::rbp, cit->second);
                    else e.movss_xmm_mem(Xmm::xmm0, Reg::rbp, cit->second);
                    // store xmm0 to env slot (as an 8-byte slot — f64 fills it;
                    // f32 zero-extends via movsd of a zeroed reg is overkill,
                    // just store the low 4 bytes + zero the upper 4)
                    if (ct->prim == Prim::F64) e.movsd_mem_xmm(Reg::rbp, dst, Xmm::xmm0);
                    else { e.movss_mem_xmm(Reg::rbp, dst, Xmm::xmm0); }
                } else {
                    e.load_reg_mem(Reg::rax, Reg::rbp, cit->second);
                    normalize_rax(ct);
                    e.store_rax_elem(Reg::rbp, dst, 8);
                }
            }
        }
        // rax = slot (the synthetic fn's dispatch slot)
        mov_imm64(Reg::rax, int64_t(le->slot));
        // rdx = env_ptr. GC heap path: load the heap ptr from its frame slot.
        // Stack path: lea [rbp + env_off]. 0 if no env.
        if (gc_env) {
            e.load_reg_mem(Reg::rdx, Reg::rbp, envptr_off);
        } else if (le->env_size > 0) {
            // lea rdx, [rbp + env_off]  (env_off is negative)
            e.mov_reg_reg(Reg::rdx, Reg::rbp);
            e.add_reg_imm32(Reg::rdx, env_off);
        } else {
            mov_imm64(Reg::rdx, 0);
        }
        if (non_serializable_reason.empty())
            non_serializable_reason = gc_env
                ? "lambda env is a GC heap allocation (process-local pin)"
                : "lambda env is a stack-frame-local allocation";
        return;
    }
    if (auto* lit = ast_as<const FloatLit*>(&ex)) {
        if (ex.ty && ex.ty->prim == Prim::F64) {
            uint64_t bits; std::memcpy(&bits, &lit->v, 8);
            mov_imm64(Reg::rax, int64_t(bits));
            e.byte(0x66); e.byte(0x48); e.byte(0x0F); e.byte(0x6E); e.byte(0xC0); // movq xmm0,rax
        } else {
            float fv = float(lit->v); uint32_t bits; std::memcpy(&bits, &fv, 4);
            mov_imm64(Reg::rax, int64_t(int32_t(bits)));
            e.byte(0x66); e.byte(0x0F); e.byte(0x6E); e.byte(0xC0); // movd xmm0,eax
        }
        return;
    }
    if (auto* lit = ast_as<const BoolLit*>(&ex)) {
        mov_imm64(Reg::rax, lit->v ? 1 : 0);
        return;
    }
    if (auto* id = ast_as<const Ident*>(&ex)) {
        // #20 lambda capture: if compiling a lambda fn + this name is a
        // capture, load env_ptr from the __env param's frame slot, then load
        // the value at [env_ptr + offset]. v1: captures are scalars (int or
        // float), 8 bytes each.
        // F28 (defence in depth): a body local / param that shadows a
        // captured name wins - `locals` (scope-restored per block) is checked
        // first, exactly like the write path and static_place.
        if (is_capture_name(id->name)) {
            auto cit = lambda_captures.find(id->name);
            if (cit != lambda_captures.end()) {
                int32_t env_off = cit->second.offset;
                const Type* ct = cit->second.ty;
                bool by_ref = cit->second.by_ref;
                // v1 captures are single-word scalars; never hand back a
                // half-loaded slice/lambda/aggregate (stale rdx = length).
                if (ct && (ct->is_slice || ct->is_lambda || is_aggregate_ty(ct)))
                    cg_fail("multi-word lambda capture read");
                // load env_ptr from [rbp + lambda_env_off] into rax
                e.load_reg_mem(Reg::rax, Reg::rbp, lambda_env_off);
                // #20 by-ref: the env slot holds a POINTER to the captured
                // variable's storage, so load the pointer from [rax + env_off]
                // and THEN load the value from [ptr] (double dereference).
                // by-value: the env slot holds the value directly (single deref).
                if (by_ref) {
                    e.load_reg_mem(Reg::rax, Reg::rax, env_off);  // rax = ptr to storage
                    if (ct && ct->is_float()) {
                        if (ct->prim == Prim::F64) e.movsd_xmm_mem(Xmm::xmm0, Reg::rax, 0);
                        else e.movss_xmm_mem(Xmm::xmm0, Reg::rax, 0);
                    } else {
                        e.load_reg_mem(Reg::rax, Reg::rax, 0);
                        normalize_rax(ct);
                    }
                } else {
                    // load the value at [rax + env_off]
                    if (ct && ct->is_float()) {
                        if (ct->prim == Prim::F64) e.movsd_xmm_mem(Xmm::xmm0, Reg::rax, env_off);
                        else e.movss_xmm_mem(Xmm::xmm0, Reg::rax, env_off);
                    } else {
                        e.load_reg_mem(Reg::rax, Reg::rax, env_off);
                        normalize_rax(ct);
                    }
                }
                return;
            }
        }
        // Item E ("hot local pinning") fast path: if this name is the
        // currently-active pin, read straight from its register instead of
        // reloading from [rbp+off] - strictly cheaper, and always safe
        // regardless of the pinned local's actual current value, since the
        // stack slot is kept write-through synced (Task 4) so the register
        // and memory never disagree. Only ever set for eligible scalars
        // (find_pin_candidate's filter), so no is_slice/is_float branching
        // is needed here - a plain reg-reg move into rax matches the
        // convention every other scalar read already uses below.
        if (pin_matches(id->name)) {
            e.mov_reg_reg(Reg::rax, active_pin->reg);
            return;
        }
        // local?
        auto it = locals.find(id->name);
        if (it != locals.end()) {
            const Type* t = local_types[id->name];
            if (gc_active() && byref_cell_locals.count(id->name)) {
                e.load_reg_mem(Reg::rax, Reg::rbp, it->second);
                if (t->prim == Prim::F64) e.movsd_xmm_mem(Xmm::xmm0, Reg::rax, 0);
                else if (t->is_float()) e.movss_xmm_mem(Xmm::xmm0, Reg::rax, 0);
                else { e.load_reg_mem(Reg::rax, Reg::rax, 0); normalize_rax(t); }
                return;
            }
            if (t->is_slice || t->is_lambda) {
                // slice/lambda ABI: rax=word0 ([off]), rdx=word1 ([off+8]) -
                // the two-register convention CallExpr/LetStmt/AssignExpr share.
                // For a slice: {ptr, len}. For a lambda (#20): {slot, env_ptr}.
                e.load_reg_mem(Reg::rax, Reg::rbp, it->second);
                e.load_reg_mem(Reg::rdx, Reg::rbp, it->second + 8);
            } else if (t->prim == Prim::F64) { e.movsd_xmm_mem(Xmm::xmm0, Reg::rbp, it->second); }
            else if (t->is_float()) { e.movss_xmm_mem(Xmm::xmm0, Reg::rbp, it->second); }
            else { load_rbp_to_rax(*this, it->second); normalize_rax(t); }
            return;
        }
        // global: Place-based load at the global's exact width (a trailing
        // narrow global is never over-read past the block). A top-level slice
        // global's word 0 is block-relative and is rebased (K2); a lambda
        // global's env_ptr is absolute.
        {
            Place p;
            if (static_place(*id, p)) {
                if (p.ty && is_aggregate_ty(p.ty)) cg_fail("aggregate global used as a scalar value");
                load_place_value(p);
            }
        }
        return;
    }
    if (auto* b = ast_as<const BinExpr*>(&ex)) {
        // operator-overload dispatch: sema stamped this BinExpr as a native call
        // (e.g. vec3 + vec3 -> vec3_add). Emit a call with lhs as arg[0], rhs as arg[1].
        if (b->is_overload && b->overload->fn && b->lhs->ty && b->lhs->ty->is_slice && b->rhs->ty && b->rhs->ty->is_slice) {
            // two texts (u8[] == u8[]): each is a pointer and a length, so the native takes four words. They wait above the shadow
            // space (32 bytes, the callee's) while the other side is worked out.
            const int32_t of = call_frame(64);
            e.sub_reg_imm32(Reg::rsp, of);
            eval(*b->lhs);   // rax the pointer, rdx the length
            e.store_reg_mem(Reg::rsp, 32, Reg::rax);
            e.store_reg_mem(Reg::rsp, 40, Reg::rdx);
            eval(*b->rhs);
            e.store_reg_mem(Reg::rsp, 48, Reg::rax);
            e.store_reg_mem(Reg::rsp, 56, Reg::rdx);
            e.load_reg_mem(Reg::rcx, Reg::rsp, 32);
            e.load_reg_mem(Reg::rdx, Reg::rsp, 40);
            e.load_reg_mem(Reg::r8, Reg::rsp, 48);
            e.load_reg_mem(Reg::r9, Reg::rsp, 56);
            emit_counted_native_call(b->overload->fn, b->overload->name, &b->overload->ret, &b->overload->params, "operator overload");
            e.add_reg_imm32(Reg::rsp, of);
            if (b->overload->ret.is_bool() || b->overload->ret.is_int()) normalize_rax(&b->overload->ret);
            return;
        }
        if (b->is_overload && b->overload->fn) {
            // Two argument slots plus Win64 shadow space (parity-aware, F73).
            const int32_t of = call_frame(48);
            e.sub_reg_imm32(Reg::rsp, of);
            // eval lhs -> rax; mov [rsp+0], rax
            eval(*b->lhs);
            e.byte(0x48); e.byte(0x89); e.byte(0x84); e.byte(0x24); e.imm32(0);
            // eval rhs -> rax; mov [rsp+8], rax
            eval(*b->rhs);
            e.byte(0x48); e.byte(0x89); e.byte(0x84); e.byte(0x24); e.imm32(8);
            // mov rcx, [rsp+0]; mov rdx, [rsp+8]
            e.byte(0x48); e.byte(0x8B); e.byte(0x0C); e.byte(0x24);
            e.byte(0x48); e.byte(0x8B); e.byte(0x54); e.byte(0x24); e.byte(0x08);
            // call overload_fn
            emit_counted_native_call(b->overload->fn, b->overload->name,
                                     &b->overload->ret, &b->overload->params,
                                     "operator overload");
            e.add_reg_imm32(Reg::rsp, of);
            // RC41 / RV5 / RV-x86-1: a host overload declared `-> bool` (a
            // C/C++ `bool` function) defines only al, and one declared with a
            // narrow int return (i8/i16/i32/u8/u16/u32) only al / ax / eax
            // (a Win64 `int32_t` -1 leaves rax = 0x00000000FFFFFFFF).
            // Normalize at the call site exactly like the CallExpr path, so
            // garbage in the upper bits cannot turn a false `a == b` into
            // true or a negative `(a - b) < 0` into false (conditions and
            // compares use all of rax). normalize_rax emits nothing for an
            // i64 / handle (struct_name) / fn-handle result.
            if (b->overload->ret.is_bool() || b->overload->ret.is_int()) normalize_rax(&b->overload->ret);
            return;
        }
        // RC21(e) (thin_lower R4 parity): a by-value struct / fixed array has
        // no register form; the compare/arith paths below would compare
        // whatever word eval() left in rax (an address or the first 8 bytes),
        // so `a == b` on two arrays "worked" with a meaningless answer.
        // Comparing / combining aggregates is not supported: fail closed.
        if (is_aggregate_ty(b->lhs->ty) || is_aggregate_ty(b->rhs->ty))
            cg_fail("comparison/arithmetic on by-value struct or fixed-array values is not supported");
        const Type* lt = b->lhs->ty;
        // is_cmp is computed before the fold so the fold early return can use
        // it (H-§10-1): a folded integer result is normalized to the target
        // width exactly as the runtime path is at the end of this function,
        // so a folded i32 reaches the ABI boundary sign-normalized instead of
        // zero-extended. The fold only reads li->v/ri->v/b->op, never is_cmp.
        bool is_cmp = (b->op>=BinExpr::Op::Eq && b->op<=BinExpr::Op::Ge);
        // constant folding (7.1): both operands are literals - compute at
        // compile time instead of emitting a runtime sequence. Deliberately
        // narrow: Div/Mod on integer literals are excluded (a literal-zero
        // divisor would need to either fold to a bogus value or replicate
        // the runtime path's hardware trap - not worth the complexity for
        // an optimization that must be semantically invisible either way).
        // Comparisons/logical ops are excluded too (more surface area for a
        // stretch goal that only needs to prove the concept).
        if (auto* li = ast_as<const IntLit*>(b->lhs.get())) {
            if (auto* ri = ast_as<const IntLit*>(b->rhs.get())) {
                bool folded = true;
                int64_t result = 0;
                // Add/Sub/Mul/Shl go through uint64_t first then bit_cast_i64
                // (L-§10-3): script-level integer overflow is expected to wrap
                // (edge_cases2.ember already exercises this at the runtime-add
                // level, where it's just a hardware `add` - no UB), but
                // `int64_t + int64_t` overflow is undefined in the C++ that's
                // doing the folding here. Unsigned overflow is well-defined
                // (wraps mod 2^64) and produces the identical bit pattern, so
                // computing in uint64_t and bit-casting (NOT an
                // implementation-defined `int64_t(uint64_t(...))` conversion)
                // keeps the fold's result identical to the runtime path's
                // while removing both the UB and the portability hazard from
                // the *host* computation.
                switch (b->op) {
                case BinExpr::Op::Add: result = bit_cast_i64(uint64_t(li->v) + uint64_t(ri->v)); break;
                case BinExpr::Op::Sub: result = bit_cast_i64(uint64_t(li->v) - uint64_t(ri->v)); break;
                case BinExpr::Op::Mul: result = bit_cast_i64(uint64_t(li->v) * uint64_t(ri->v)); break;
                case BinExpr::Op::And: result = li->v & ri->v; break;
                case BinExpr::Op::Or:  result = li->v | ri->v; break;
                case BinExpr::Op::Xor: result = li->v ^ ri->v; break;
                // x86 shl/sar mask the shift count to 0-63 for a 64-bit
                // operand; replicate that so folded and unfolded code agree.
                // Shl is the unsigned left shift (no sign behavior) bit_cast
                // back; Shr is an arithmetic right shift implemented as an
                // unsigned shift plus an explicit sign fill (L-§10-3): a
                // signed `int64_t >> count` of a negative value is
                // implementation-defined per [expr.shift], so we compute it
                // from the unsigned bit pattern and OR in the sign bits
                // ourselves, which is defined behavior and matches x64 sar.
                case BinExpr::Op::Shl: result = bit_cast_i64(uint64_t(li->v) << (ri->v & 63)); break;
                case BinExpr::Op::Shr: {
                    int sh = int(ri->v & 63);
                    uint64_t ur = uint64_t(li->v) >> sh;
                    if (sh != 0 && li->v < 0) ur |= ~((1ULL << (64 - sh)) - 1);
                    result = bit_cast_i64(ur);
                    break;
                }
                default: folded = false; break;
                }
                // H-§10-1: normalize the folded immediate to the target width
                // BEFORE returning, exactly as the runtime integer path does
                // at the end of this function. Without this a folded i32
                // (e.g. an enum i32 value shifted into the sign bit) reaches the
                // ABI boundary zero-extended instead of sign-normalized.
                // D2: an overflowing signed literal op is not folded under --debug;
                // the run-time checked op traps.
                if (folded && chk_signed(lt) &&
                    (b->op == BinExpr::Op::Add || b->op == BinExpr::Op::Sub || b->op == BinExpr::Op::Mul) &&
                    checked::signed_overflows(
                        b->op == BinExpr::Op::Add ? checked::Op::Add
                        : b->op == BinExpr::Op::Sub ? checked::Op::Sub : checked::Op::Mul,
                        li->v, ri->v, int_bits(lt)))
                    folded = false;
                if (folded) { mov_imm64(Reg::rax, result); if (!is_cmp) normalize_rax(lt); return; }
            }
        }
        // Float expressions deliberately use the normal typed SSE path below;
        // avoiding a second constant implementation keeps f32/f64 width exact.
        bool is_logical = (b->op==BinExpr::Op::LAnd||b->op==BinExpr::Op::LOr);
        bool is_float = lt && lt->is_float();

        if (is_logical) {
            // short-circuit: eval lhs; test; jz (for &&) -> false; eval rhs; test
            Label false_l = e.alloc_label(), end_l = e.alloc_label();
            eval(*b->lhs); e.cmp_reg_imm32(Reg::rax, 0);
            if (b->op == BinExpr::Op::LAnd) e.jcc(Cond::e, false_l);
            else e.jcc(Cond::ne, end_l); // LOr: if lhs true, result true
            eval(*b->rhs); e.cmp_reg_imm32(Reg::rax, 0);
            e.jcc(Cond::ne, end_l); // rhs true -> 1
            e.bind(false_l);
            mov_imm64(Reg::rax, 0);
            e.bind(end_l);
            // normalize: rax = (rax != 0) ? 1 : 0
            e.cmp_reg_imm32(Reg::rax, 0);
            Label done = e.alloc_label();
            mov_imm64(Reg::rax, 0); e.jcc(Cond::e, done);
            mov_imm64(Reg::rax, 1); e.bind(done);
            return;
        }

        if (is_float) {
            bool f64 = lt->prim == Prim::F64;
            eval(*b->lhs); e.sub_reg_imm32(Reg::rsp, 8);
            if (f64) e.movsd_mem_xmm(Reg::rsp, 0, Xmm::xmm0); else e.movss_mem_xmm(Reg::rsp, 0, Xmm::xmm0);
            eval(*b->rhs);
            if (f64) e.movsd_xmm_mem(Xmm::xmm1, Reg::rsp, 0); else e.movss_xmm_mem(Xmm::xmm1, Reg::rsp, 0);
            e.add_reg_imm32(Reg::rsp, 8);
            switch (b->op) {
            case BinExpr::Op::Add: if(f64)e.addsd_xmm(Xmm::xmm0,Xmm::xmm1);else e.addss_xmm(Xmm::xmm0,Xmm::xmm1); break;
            case BinExpr::Op::Mul: if(f64)e.mulsd_xmm(Xmm::xmm0,Xmm::xmm1);else e.mulss_xmm(Xmm::xmm0,Xmm::xmm1); break;
            case BinExpr::Op::Sub: if(f64){e.subsd_xmm(Xmm::xmm1,Xmm::xmm0);e.movsd_xmm_xmm(Xmm::xmm0,Xmm::xmm1);}else{e.subss_xmm(Xmm::xmm1,Xmm::xmm0);e.movss_xmm_xmm(Xmm::xmm0,Xmm::xmm1);} break;
            case BinExpr::Op::Div: if(f64){e.divsd_xmm(Xmm::xmm1,Xmm::xmm0);e.movsd_xmm_xmm(Xmm::xmm0,Xmm::xmm1);}else{e.divss_xmm(Xmm::xmm1,Xmm::xmm0);e.movss_xmm_xmm(Xmm::xmm0,Xmm::xmm1);} break;
            case BinExpr::Op::Mod: emit_fmod(f64); break;   // xmm0 = fmod(lhs, rhs)
            case BinExpr::Op::Eq: case BinExpr::Op::Neq:
            case BinExpr::Op::Lt: case BinExpr::Op::Le:
            case BinExpr::Op::Gt: case BinExpr::Op::Ge: {
                // F131: IEEE-correct unordered (NaN) handling. ucomis sets
                // ZF=PF=CF=1 when either operand is NaN, so a bare
                // sete/setb/setbe would make NaN compare ==, < and <=, and
                // setne would make NaN != NaN false. Here xmm1 = lhs,
                // xmm0 = rhs.
                //   Eq : ucomis lhs,rhs; sete al; setnp cl; and al,cl
                //   Neq: ucomis lhs,rhs; setne al; setp cl; or al,cl
                //   Lt : ucomis rhs,lhs; seta  (CF=0&ZF=0 -> false on NaN)
                //   Le : ucomis rhs,lhs; setae (CF=0      -> false on NaN)
                //   Gt : ucomis lhs,rhs; seta ; Ge: ucomis lhs,rhs; setae
                const bool swap = (b->op == BinExpr::Op::Lt || b->op == BinExpr::Op::Le);
                if (swap) { if (f64) e.ucomisd_xmm(Xmm::xmm0, Xmm::xmm1); else e.ucomiss_xmm(Xmm::xmm0, Xmm::xmm1); }
                else      { if (f64) e.ucomisd_xmm(Xmm::xmm1, Xmm::xmm0); else e.ucomiss_xmm(Xmm::xmm1, Xmm::xmm0); }
                switch (b->op) {
                case BinExpr::Op::Eq:
                    e.byte(0x0F); e.byte(0x94); e.byte(0xC0);   // sete al
                    e.byte(0x0F); e.byte(0x9B); e.byte(0xC1);   // setnp cl
                    e.byte(0x20); e.byte(0xC8);                 // and al, cl
                    break;
                case BinExpr::Op::Neq:
                    e.byte(0x0F); e.byte(0x95); e.byte(0xC0);   // setne al
                    e.byte(0x0F); e.byte(0x9A); e.byte(0xC1);   // setp cl
                    e.byte(0x08); e.byte(0xC8);                 // or al, cl
                    break;
                case BinExpr::Op::Lt: case BinExpr::Op::Gt:
                    e.byte(0x0F); e.byte(0x97); e.byte(0xC0);   // seta al
                    break;
                default: // Le, Ge
                    e.byte(0x0F); e.byte(0x93); e.byte(0xC0);   // setae al
                    break;
                }
                e.byte(0x48); e.byte(0x0F); e.byte(0xB6); e.byte(0xC0); // movzx rax, al
                break;
            }
            default: break;
            }
            return;
        }
        // Integer path:
        if (!is_float) {
            eval(*b->lhs);
            // Stage 1 local regalloc (design W1): keep lhs in a register across
            // the RHS eval instead of `push rax; ...; pop rax`. Use the VOLATILE
            // scratch r10 (NOT a callee-saved register) so there is NO prologue
            // save/restore tax on any function — zero overhead when the RHS
            // happens to contain a call (that case falls back to push/pop below).
            //
            // The win applies to the no-call-in-RHS case (loop bodies, simple
            // arithmetic — the loop_overhead `s+i` and the arithmetic parts of
            // every path). r10 is free by default: MBA uses rdx, the call-target
            // guard + dispatch use r11, opaque junk (off by default) is the only
            // other r10 user and it runs in the OP (after the holding reg is
            // restored), not during the RHS eval.
            //
            // Two fallbacks to the pre-Stage-1 push/pop path (correctness):
            //   (1) the RHS clobbers r10 — a CallExpr (r10 volatile), a SIGNED
            //       Div/Mod (emit_integer_divmod's INT64_MIN check uses r10), or a
            //       global aggregate access (the global-base load uses r10). The
            //       stack must hold lhs across those;
            //   (2) r10 is already holding a nested BinExpr's lhs — a single
            //       holding register can't nest, so the inner one uses the stack.
            // r10_holding_lhs is cleared after the op, so it is free for the next
            // statement's outermost r10-safe BinExpr.
            bool used_r10 = false;
            bool rhs_clobbers = expr_clobbers_r10(*b->rhs);
            if (enable_local_regalloc && !r10_holding_lhs && !rhs_clobbers &&
                !(obf.mba || obf.opaque)) {
                e.mov_reg_reg(Reg::r10, Reg::rax);   // r10 = lhs (no stack spill)
                r10_holding_lhs = true;
                used_r10 = true;
            } else {
                e.push(Reg::rax);                    // lhs spills to stack (pre-Stage-1)
                if (b->lhs->ty && b->lhs->ty->is_gc_ref && expr_may_collect(*b->rhs)) root_reg(Reg::rax);
            }
            eval(*b->rhs);
            e.mov_reg_reg(Reg::rcx, Reg::rax);       // rcx = rhs
            if (used_r10) {
                e.mov_reg_reg(Reg::rax, Reg::r10);   // rax = lhs (no stack reload)
                r10_holding_lhs = false;
            } else {
                e.pop(Reg::rax);                     // rax = lhs (pre-Stage-1)
            }
            const bool chk_b = chk_signed(lt) &&
                (b->op == BinExpr::Op::Add || b->op == BinExpr::Op::Sub || b->op == BinExpr::Op::Mul);
            if (chk_b) {
                emit_checked_binop(b->op, int_bits(lt));
                normalize_rax(lt);
                return;
            }
            switch (b->op) {
            case BinExpr::Op::Add:
            case BinExpr::Op::Sub:
            case BinExpr::Op::Xor:
            case BinExpr::Op::And:
            case BinExpr::Op::Or:
                if (obf.mba && emit_mba_binop(b->op, Reg::rax, Reg::rcx)) {
                    // MBA transform emitted; no plain form.
                } else {
                    switch (b->op) {
                    case BinExpr::Op::Add: e.add_reg_reg(Reg::rax, Reg::rcx); break;
                    case BinExpr::Op::Sub: e.sub_reg_reg(Reg::rax, Reg::rcx); break;
                    case BinExpr::Op::Xor: e.byte(0x48); e.byte(0x31); e.byte(0xC8); break; // xor rax,rcx
                    case BinExpr::Op::And: e.byte(0x48); e.byte(0x21); e.byte(0xC8); break; // and rax,rcx
                    case BinExpr::Op::Or:  e.byte(0x48); e.byte(0x09); e.byte(0xC8); break; // or rax,rcx
                    default: break;
                    }
                }
                break;
            case BinExpr::Op::Mul: e.imul_reg_reg(Reg::rax, Reg::rcx); break;
            case BinExpr::Op::Div: emit_integer_divmod(false, lt && lt->is_uint(), div_bits(lt)); break;
            case BinExpr::Op::Mod: emit_integer_divmod(true, lt && lt->is_uint(), div_bits(lt)); break;
            case BinExpr::Op::Shl: e.byte(0x48); e.byte(0xD3); e.byte(0xE0); break; // shl rax,cl
            case BinExpr::Op::Shr: e.byte(0x48); e.byte(0xD3); e.byte((lt&&lt->is_uint())?0xE8:0xF8); break;
            case BinExpr::Op::Eq: case BinExpr::Op::Neq:
            case BinExpr::Op::Lt: case BinExpr::Op::Le:
            case BinExpr::Op::Gt: case BinExpr::Op::Ge: {
                e.cmp_reg_reg(Reg::rax, Reg::rcx); // cmp lhs(rax), rhs(rcx)
                uint8_t cc = 0;
                switch (b->op) {
                case BinExpr::Op::Eq: cc = 0x4; break;  // sete
                case BinExpr::Op::Neq: cc = 0x5; break; // setne
                case BinExpr::Op::Lt: cc = (lt&&lt->is_uint()) ? 0x2 : 0xC; break;
                case BinExpr::Op::Le: cc = (lt&&lt->is_uint()) ? 0x6 : 0xE; break;
                case BinExpr::Op::Gt: cc = (lt&&lt->is_uint()) ? 0x7 : 0xF; break;
                case BinExpr::Op::Ge: cc = (lt&&lt->is_uint()) ? 0x3 : 0xD; break;
                default: break;
                }
                // setcc al: 0F 9x /0 (mod=11, reg=0, rm=al=0) -> 0F 9x C0
                e.byte(0x0F); e.byte(0x90 | cc); e.byte(0xC0);
                // movzx rax, al: 48 0F B6 C0
                e.byte(0x48); e.byte(0x0F); e.byte(0xB6); e.byte(0xC0);
                break;
            }
            default: break;
            }
            if (!is_cmp) normalize_rax(lt);
            return;
        }
        // F172: the former unreachable f32-only "float path (clean)" copy
        // (with the same NaN bug) was deleted; the is_float block above is the
        // single float binop/compare emission site.
        return;
    }
    // v1.0 Tier 2 (docs/planning/plan_FUNCTION_REFS.md §4.2): `&fn_name` is a compile-time
    // reification — sema baked the slot as an i64 literal. Emit mov rax, imm64(slot).
    // The first-class-ness is at the CALL site (handle(args)), not here: this is
    // just a constant load. (The advisor flagged making sure this eval case exists
    // for the `&fib(42)` direct-call-without-let form.)
    //
    // v1.0 Tier 2 cross-module handles (`&mod::fn`): sema stamped cross_module_id
    // + cross_module_slot from the linked-module export table. Bake the handle as
    // `(1<<63)|(module_id<<32)|slot` — bit 63 is the cross-module flag (an
    // intra-module handle is a bare slot, never bit 63 set, so the spaces never
    // collide). The call-target guard tests bit 63 to route cross-module handles
    // to the records-table validation + cross-module dispatch.
    if (auto* h = ast_as<const FnHandleExpr*>(&ex)) {
        if (h->is_cross_module) {
            uint64_t handle = (uint64_t(1) << 63)
                            | (uint64_t(h->cross_module_id) << 32)
                            | uint64_t(uint32_t(h->cross_module_slot));
            mov_imm64(Reg::rax, int64_t(handle));
            if (non_serializable_reason.empty())
                non_serializable_reason = "cross-module function handle requires process-local module-records storage";
            return;
        }
        mov_imm64(Reg::rax, int64_t(h->slot));
        return;
    }
    if (auto* u = ast_as<const UnaryExpr*>(&ex)) {
        eval(*u->operand);
        if (u->op == UnaryExpr::Op::Not) {
            // rax = (rax == 0) ? 1 : 0
            e.cmp_reg_imm32(Reg::rax, 0);
            e.byte(0x0F); e.byte(0x94); e.byte(0xC0); // sete al
            e.byte(0x48); e.byte(0x0F); e.byte(0xB6); e.byte(0xC0); // movzx rax,al
        } else if (u->op == UnaryExpr::Op::Neg) {
            if (u->operand->ty && u->operand->ty->is_float()) {
                if (u->operand->ty->prim == Prim::F64) {
                    mov_imm64(Reg::rax, INT64_MIN);
                    e.byte(0x66); e.byte(0x48); e.byte(0x0F); e.byte(0x6E); e.byte(0xC8); // movq xmm1,rax
                    e.byte(0x66); e.byte(0x0F); e.byte(0x57); e.byte(0xC1); // xorpd
                } else {
                    e.byte(0xB8); e.imm32(int32_t(0x80000000));
                    e.byte(0x66); e.byte(0x0F); e.byte(0x6E); e.byte(0xC8);
                    e.byte(0x0F); e.byte(0x57); e.byte(0xC1);
                }
            } else if (chk_signed(u->operand->ty) && !ast_as<const IntLit*>(u->operand.get())) {
                emit_checked_neg(int_bits(u->operand->ty));
            } else {
                // neg rax: REX.W F7 /3 -> 48 F7 D8
                e.byte(0x48); e.byte(0xF7); e.byte(0xD8);
                // the 64-bit result must be cut back to the operand's type
                // (-5 as u8 is 251, -(-128) as i8 is -128)
                normalize_rax(u->operand->ty);
            }
        } else { // BitNot
            // not rax: REX.W F7 /2 -> 48 F7 D0
            e.byte(0x48); e.byte(0xF7); e.byte(0xD0);
            normalize_rax(u->operand->ty);   // ~(63 as u8) is 192, not 0xFF..C0
        }
        return;
    }
    if (auto* c = ast_as<const CastExpr*>(&ex)) {
        eval(*c->operand);
        const Type* from = c->operand->ty;
        const Type* to = c->to.get();
        const bool plain_from_int = from && from->is_int() && !from->is_fn_handle && from->struct_name.empty();
        const bool plain_to_int = to && to->is_int() && !to->is_fn_handle && to->struct_name.empty();
        const bool by_value_aggregate = from && (from->array_len > 0 ||
            is_struct_value_type(from, ctx.structs));

        if (c->enum_check && plain_from_int && to && !to->enum_name.empty()) {
            // `n as E`: the number against the ranges of E's values, a trap when none holds (the
            // ThinIR lowering does the same with compare and branch).
            const int bits = int_bits(from);
            const bool uns = from->is_uint();
            normalize_rax(from);
            Label ok = e.alloc_label();
            // compare rax with a constant: an immediate when it fits (a sign-extended imm32 is right for a signed compare and
            // for a non-negative unsigned one), else through r11
            auto cmp_k = [&](int64_t k) {
                if (k >= INT32_MIN && k <= INT32_MAX && (!uns || k >= 0)) e.cmp_reg_imm32(Reg::rax, int32_t(k));
                else { mov_imm64(Reg::r11, k); e.cmp_reg_reg(Reg::rax, Reg::r11); }
            };
            for (auto r : enum_cast_test_ranges(c->enum_ranges, bits, uns, to->prim == Prim::U64)) {
                const int64_t lo = r.first, hi = r.second;
                Label next = e.alloc_label();
                cmp_k(lo); e.jcc(uns ? Cond::b : Cond::l, next);
                cmp_k(hi); e.jcc(uns ? Cond::be : Cond::le, ok);
                e.bind(next);
            }
            emit_trap(int(TrapReason::BoundsCheck), trap_text_of(intern_trap_text(c->enum_trap)).c_str());
            e.bind(ok);
            normalize_rax(to);
            return;
        }
        if (from && to && from->same(*to) && !by_value_aggregate) {
            return; // same-type scalar, slice, or nominal handle
        }
        if (plain_from_int && plain_to_int) {
            normalize_rax(to); return;
        }
        if (from && to && from->is_float() && to->is_float()) {
            if (from->prim == Prim::F32 && to->prim == Prim::F64)
                { e.byte(0xF3); e.byte(0x0F); e.byte(0x5A); e.byte(0xC0); } // cvtss2sd
            else if (from->prim == Prim::F64 && to->prim == Prim::F32)
                { e.byte(0xF2); e.byte(0x0F); e.byte(0x5A); e.byte(0xC0); } // cvtsd2ss
            return;
        }
        if (plain_from_int && to && to->is_float()) {
            normalize_rax(from);
            x64conv::emit_i2f(e, from->is_uint() && int_bits(from) == 64, to->prim == Prim::F64);
            return;
        }
        if (from && from->is_float() && plain_to_int) {
            // D4: saturating at the target width, signed and unsigned; the same
            // shared sequence as the ThinIR emitter (x64_numconv_emit.hpp).
            x64conv::emit_f2i_sat(e, from->prim == Prim::F64, int_bits(to), to->is_uint());
            return;
        }

        // Sema's explicit cast matrix makes this unreachable.  Keep a hard
        // generated-code failure rather than ever treating unknown casts as
        // representation-preserving bitcasts.
        assert(false && "invalid cast reached codegen");
        emit_trap(int(TrapReason::IllegalInstruction), "internal: invalid cast reached codegen");
        return;
    }
    if (auto* t = ast_as<const TernaryExpr*>(&ex)) {
        eval(*t->cond);
        e.cmp_reg_imm32(Reg::rax, 0);
        Label else_l = e.alloc_label(), end_l = e.alloc_label();
        e.jcc(Cond::e, else_l);
        eval(*t->then_e);
        e.jmp(end_l);
        e.bind(else_l);
        eval(*t->else_e);
        e.bind(end_l);
        return;
    }
    if (auto* a = ast_as<const AssignExpr*>(&ex)) {
        const Type* tt = a->target->ty;
        // RC21(d) / R6 parity: a store (plain, compound, ++/--) must land in
        // real storage. emit_place materializes a by-value struct / fixed-
        // array RVALUE base (`(c ? a : b)[1] = v`, `(c ? p : q).x += 1`, a
        // same-type cast) into a throwaway temp for READS; a store through
        // it would be silently dropped. Refuse it (thin_lower fails the same
        // shapes); slice bases alias storage and stay legal.
        if (!store_target_addressable(*a->target))
            cg_fail("unsupported assignment target shape (not addressable storage)");
        // K3: aggregate (struct / fixed-array) assignment copies the value's
        // exact byte size; the source is materialized before the destination
        // address is computed (never the 8-byte scalar path, never dropped).
        if (!a->compound && is_aggregate_ty(tt)) {
            if (auto* call = ast_as<const CallExpr*>(a->value.get())) {
                Place sp;
                if (is_by_value_agg_ty(call->ty) && static_place(*a->target, sp)) {
                    // struct-returning call into a plain local/global: the
                    // callee writes straight through the hidden pointer.
                    Reg b = place_base(sp);
                    e.lea_reg_mem_disp(Reg::rax, b, sp.disp);
                    eval_struct_returning_call(*call);
                    return;
                }
            }
            const int32_t asz = value_bytes(tt, ctx.structs);
            Place vsp, tsp;
            if (static_place(*a->value, vsp) && static_place(*a->target, tsp)) {
                // R1: place-to-place copy with no code in either operand. Two
                // places of the same aggregate type are identical or disjoint,
                // so a direct chunked copy is exact (no frame temp).
                if (!vsp.ty || value_bytes(vsp.ty, ctx.structs) != asz)
                    cg_fail("aggregate copy size mismatch");
                Reg sb = place_base(vsp);
                Reg db = place_base(tsp);
                copy_bytes(db, tsp.disp, sb, vsp.disp, asz);
                return;
            }
            const int32_t tmp = materialize_aggregate(*a->value, tt);
            Place p;
            if (!emit_place(*a->target, p)) cg_fail("unsupported aggregate assignment target");
            Reg b = place_base(p);
            copy_bytes(b, p.disp, Reg::rbp, tmp, asz);
            release_temp(tmp);
            return;
        }
        // F79 (compound-once): a non-Ident compound / ++ / -- target's
        // address is computed ONCE - any index, and any call inside it, runs
        // a single time - parked in a frame slot, and reused for both the
        // read and the write (matches the IR lowering).
        Place cplace; int32_t cplace_slot = 0; bool cplace_ready = false;
        auto reload_cplace = [&]() {
            if (cplace.kind == Place::R11) e.load_reg_mem(Reg::r11, Reg::rbp, cplace_slot);
        };
        if (a->compound && !ast_as<const Ident*>(a->target.get())) {
            bool okp;
            { HoldScope chs(*this, expr_may_collect(*a->value)); okp = emit_place(*a->target, cplace); }
            if (!okp) cg_fail("unsupported compound-assignment target");
            if (cplace.kind == Place::R11) {
                cplace_slot = alloc_ptr_slot();
                e.store_reg_mem(Reg::rbp, cplace_slot, Reg::r11);
            }
            cplace_ready = true;
        }
        auto load_target = [&]() {
            if (cplace_ready) { reload_cplace(); load_place_value(cplace); }
            else eval(*a->target);
        };
        if (a->compound) {
            if (tt && tt->is_float()) {
                bool f64 = tt->prim == Prim::F64;
                load_target(); e.sub_reg_imm32(Reg::rsp, 8);
                if(f64)e.movsd_mem_xmm(Reg::rsp,0,Xmm::xmm0);else e.movss_mem_xmm(Reg::rsp,0,Xmm::xmm0);
                eval(*a->value);
                if(f64)e.movsd_xmm_mem(Xmm::xmm1,Reg::rsp,0);else e.movss_xmm_mem(Xmm::xmm1,Reg::rsp,0);
                e.add_reg_imm32(Reg::rsp,8);
                switch (*a->compound) {
                case BinExpr::Op::Add: if(f64)e.addsd_xmm(Xmm::xmm0,Xmm::xmm1);else e.addss_xmm(Xmm::xmm0,Xmm::xmm1); break;
                case BinExpr::Op::Mul: if(f64)e.mulsd_xmm(Xmm::xmm0,Xmm::xmm1);else e.mulss_xmm(Xmm::xmm0,Xmm::xmm1); break;
                case BinExpr::Op::Sub: if(f64){e.subsd_xmm(Xmm::xmm1,Xmm::xmm0);e.movsd_xmm_xmm(Xmm::xmm0,Xmm::xmm1);}else{e.subss_xmm(Xmm::xmm1,Xmm::xmm0);e.movss_xmm_xmm(Xmm::xmm0,Xmm::xmm1);} break;
                case BinExpr::Op::Div: if(f64){e.divsd_xmm(Xmm::xmm1,Xmm::xmm0);e.movsd_xmm_xmm(Xmm::xmm0,Xmm::xmm1);}else{e.divss_xmm(Xmm::xmm1,Xmm::xmm0);e.movss_xmm_xmm(Xmm::xmm0,Xmm::xmm1);} break;
                case BinExpr::Op::Mod: emit_fmod(f64); break;
                default: break;
                }
            } else {
                // load target, op with value, store back (integer path)
                load_target();                 // rax = current target value
                e.push(Reg::rax);
                eval(*a->value);               // rax = rhs
                e.mov_reg_reg(Reg::rcx, Reg::rax);
                e.pop(Reg::rax);               // rax = lhs (current)
                if (chk_signed(tt) && (*a->compound == BinExpr::Op::Add ||
                                       *a->compound == BinExpr::Op::Sub ||
                                       *a->compound == BinExpr::Op::Mul)) {
                    emit_checked_binop(*a->compound, int_bits(tt));   // checked before the store
                    normalize_rax(tt);
                } else
                switch (*a->compound) {
                case BinExpr::Op::Add:
                case BinExpr::Op::Sub:
                case BinExpr::Op::Xor:
                case BinExpr::Op::And:
                case BinExpr::Op::Or:
                    if (obf.mba && emit_mba_binop(*a->compound, Reg::rax, Reg::rcx)) {
                        // MBA transform emitted; no plain form.
                    } else {
                        switch (*a->compound) {
                        case BinExpr::Op::Add: e.add_reg_reg(Reg::rax, Reg::rcx); break;
                        case BinExpr::Op::Sub: e.sub_reg_reg(Reg::rax, Reg::rcx); break;
                        case BinExpr::Op::Xor: e.byte(0x48); e.byte(0x31); e.byte(0xC8); break;
                        case BinExpr::Op::And: e.byte(0x48); e.byte(0x21); e.byte(0xC8); break;
                        case BinExpr::Op::Or:  e.byte(0x48); e.byte(0x09); e.byte(0xC8); break;
                        default: break;
                        }
                    }
                    break;
                case BinExpr::Op::Mul: e.imul_reg_reg(Reg::rax, Reg::rcx); break;
                case BinExpr::Op::Div: emit_integer_divmod(false, tt && tt->is_uint(), div_bits(tt)); break;
                case BinExpr::Op::Mod: emit_integer_divmod(true, tt && tt->is_uint(), div_bits(tt)); break;
                case BinExpr::Op::Shl: e.byte(0x48); e.byte(0xD3); e.byte(0xE0); break;
                case BinExpr::Op::Shr: e.byte(0x48); e.byte(0xD3); e.byte((tt&&tt->is_uint())?0xE8:0xF8); break;
                default: break;
                }
                normalize_rax(tt);
            }
        } else {
            eval(*a->value);
        }
        // Postfix forms return the pre-update value.  The parser's minimal
        // flag is only produced for ++/--, whose target is evaluated once.
        if (a->postfix) {
            if (a->target->ty && a->target->ty->is_float()) {
                bool f64=a->target->ty->prim==Prim::F64;
                if(f64)e.movsd_xmm_xmm(Xmm::xmm2,Xmm::xmm0);else e.movss_xmm_xmm(Xmm::xmm2,Xmm::xmm0);
            } else {
                e.push(Reg::rax); // updated value survives address/store lowering
            }
        }
        // store rax (or xmm0, or rax/rdx for a two-word value) to target
        bool stored = false;
        if (cplace_ready) {
            reload_cplace();
            store_place_value(cplace);
            stored = true;
        } else if (auto* id = ast_as<Ident*>(a->target.get())) {
            // #20 lambda capture write: if this name is a capture (lives in the
            // env, not a frame slot), store through the env. by-ref: the env
            // slot holds a POINTER to the captured storage, so load the ptr then
            // store the value through it (mutates the original). by-value: store
            // into the env slot directly (a by-value capture is const at sema, so
            // this path is only reached for a by-ref capture; the by-value case
            // is defensive). The value is in rax (int) / xmm0 (float).
            if (is_capture_name(id->name)) {
                auto cit = lambda_captures.find(id->name);
                int32_t env_off = cit->second.offset;
                const Type* ct = cit->second.ty;
                bool by_ref = cit->second.by_ref;
                if (ct && (ct->is_slice || ct->is_lambda || is_aggregate_ty(ct)))
                    cg_fail("multi-word lambda capture store");
                if (by_ref) {
                    if (ct && ct->is_float()) {
                        e.load_reg_mem(Reg::rax, Reg::rbp, lambda_env_off);
                        e.load_reg_mem(Reg::rax, Reg::rax, env_off);  // rax = ptr
                        if (ct->prim == Prim::F64) e.movsd_mem_xmm(Reg::rax, 0, Xmm::xmm0);
                        else e.movss_mem_xmm(Reg::rax, 0, Xmm::xmm0);
                    } else {
                        // r9 = env_ptr; r9 = ptr (from env slot); store rax through r9
                        e.load_reg_mem(Reg::r9, Reg::rbp, lambda_env_off);
                        e.load_reg_mem(Reg::r9, Reg::r9, env_off);
                        normalize_rax(ct);
                        e.store_rax_elem(Reg::r9, 0, 8);
                    }
                } else {
                    e.load_reg_mem(Reg::r9, Reg::rbp, lambda_env_off);
                    if (ct && ct->is_float()) {
                        if (ct->prim == Prim::F64) e.movsd_mem_xmm(Reg::r9, env_off, Xmm::xmm0);
                        else e.movss_mem_xmm(Reg::r9, env_off, Xmm::xmm0);
                    } else {
                        normalize_rax(ct);
                        e.store_rax_elem(Reg::r9, env_off, 8);
                    }
                }
                stored = true;
            } else {
                auto it = locals.find(id->name);
                if (it != locals.end()) {
                    const Type* t = local_types[id->name];
                    if (gc_active() && byref_cell_locals.count(id->name)) {
                        e.load_reg_mem(Reg::r9, Reg::rbp, it->second);
                        if (t->prim == Prim::F64) e.movsd_mem_xmm(Reg::r9, 0, Xmm::xmm0);
                        else if (t->is_float()) e.movss_mem_xmm(Reg::r9, 0, Xmm::xmm0);
                        else {
                            normalize_rax(t);
                            e.store_rax_elem(Reg::r9, 0, 8);
                            if (t->is_gc_ref) {
                                e.sub_reg_imm32(Reg::rsp, 16);
                                e.store_reg_mem(Reg::rsp, 0, Reg::rax);
                                e.mov_reg_reg(Reg::rcx, Reg::r9);
                                emit_gc_write_barrier_call();
                                e.load_reg_mem(Reg::rax, Reg::rsp, 0);
                                e.add_reg_imm32(Reg::rsp, 16);
                            }
                        }
                        stored = true;
                    } else if (t->is_slice || t->is_lambda) {
                        e.store_reg_mem(Reg::rbp, it->second, Reg::rax);
                        e.store_reg_mem(Reg::rbp, it->second + 8, Reg::rdx);
                    } else if (t->is_float()) store_xmm0_to_rbp(*this, it->second, t);
                    else {
                        // Item E ("hot local pinning") write-through: keep the
                        // pinned register in sync too, IN ADDITION to the
                        // always-synced stack slot (never instead of it).
                        normalize_rax(t);
                        if (pin_matches(id->name))
                            e.mov_reg_reg(active_pin->reg, Reg::rax);
                        store_rax_to_rbp(*this, it->second);
                    }
                    stored = true;
                }
            }
        }
        if (!stored) {
            // global Ident, field, element: one Place-based store at the
            // target's exact width (K3), with the top-level slice-global
            // relative encoding (F63/K2) applied in store_place_value.
            Place p;
            if (static_place(*a->target, p)) {
                store_place_value(p);
            } else {
                // The address computation (an index, a call in an index, a
                // struct-returning base) clobbers every volatile register:
                // park the value in a 16-byte stack temporary across it.
                const bool fl = tt && tt->is_float();
                const bool two = tt && (tt->is_slice || tt->is_lambda);
                const bool want_barrier = gc_active() && tt && (tt->is_gc_ref || tt->is_lambda);
                e.sub_reg_imm32(Reg::rsp, 16);
                if (fl) { if (tt->prim == Prim::F64) e.movsd_mem_xmm(Reg::rsp, 0, Xmm::xmm0); else e.movss_mem_xmm(Reg::rsp, 0, Xmm::xmm0); }
                else { e.store_reg_mem(Reg::rsp, 0, Reg::rax); if (two) e.store_reg_mem(Reg::rsp, 8, Reg::rdx); }
                if (!fl && expr_may_collect(*a->target)) root_gc_words_at(Reg::rsp, 0, tt);
                if (!emit_place(*a->target, p, want_barrier)) cg_fail("unsupported assignment target");
                if (fl) { if (tt->prim == Prim::F64) e.movsd_xmm_mem(Xmm::xmm0, Reg::rsp, 0); else e.movss_xmm_mem(Xmm::xmm0, Reg::rsp, 0); }
                else { e.load_reg_mem(Reg::rax, Reg::rsp, 0); if (two) e.load_reg_mem(Reg::rdx, Reg::rsp, 8); }
                e.add_reg_imm32(Reg::rsp, 16);
                store_place_value(p);
                // Tier 3 GC write barrier when storing a GC ref / lambda into a heap object.
                // Pass the owning GC object base (never the shifted interior r11 address).
                if (want_barrier && p.kind == Place::R11 &&
                    (p.gc_owner_is_r11 || p.gc_owner_slot != 0)) {
                    e.sub_reg_imm32(Reg::rsp, 16);
                    e.store_reg_mem(Reg::rsp, 0, Reg::rax);
                    if (tt->is_lambda) e.store_reg_mem(Reg::rsp, 8, Reg::rdx);
                    if (p.gc_owner_slot != 0)
                        e.load_reg_mem(Reg::rcx, Reg::rbp, p.gc_owner_slot);
                    else
                        e.mov_reg_reg(Reg::rcx, Reg::r11);
                    if (tt->is_lambda) e.mov_reg_reg(Reg::rax, Reg::rdx);
                    emit_gc_write_barrier_call();
                    e.load_reg_mem(Reg::rax, Reg::rsp, 0);
                    if (tt->is_lambda) e.load_reg_mem(Reg::rdx, Reg::rsp, 8);
                    e.add_reg_imm32(Reg::rsp, 16);
                }
            }
        }
        if (a->postfix) {
            // The updated value is now committed; derive the old result from
            // the new value without evaluating target/value again. (Every
            // target kind reaches here, so the postfix push above is always
            // balanced - the former IndexExpr-target early return leaked 8
            // bytes of stack per `a[i]++`.)
            const Type* t=a->target->ty;
            if (t && t->is_float()) {
                bool f64=t->prim==Prim::F64;
                if(f64)e.movsd_xmm_xmm(Xmm::xmm0,Xmm::xmm2);else e.movss_xmm_xmm(Xmm::xmm0,Xmm::xmm2);
                double one=1.0; uint64_t db; float onef=1.0f; uint32_t fb;
                if(f64){std::memcpy(&db,&one,8);mov_imm64(Reg::rax,int64_t(db));e.byte(0x66);e.byte(0x48);e.byte(0x0F);e.byte(0x6E);e.byte(0xC8);}
                else{std::memcpy(&fb,&onef,4);mov_imm64(Reg::rax,int64_t(fb));e.byte(0x66);e.byte(0x0F);e.byte(0x6E);e.byte(0xC8);}
                if(*a->compound==BinExpr::Op::Add){if(f64)e.subsd_xmm(Xmm::xmm0,Xmm::xmm1);else e.subss_xmm(Xmm::xmm0,Xmm::xmm1);}
                else {if(f64)e.addsd_xmm(Xmm::xmm0,Xmm::xmm1);else e.addss_xmm(Xmm::xmm0,Xmm::xmm1);}
            } else {
                e.pop(Reg::rax);
                if(*a->compound==BinExpr::Op::Add)e.sub_reg_imm32(Reg::rax,1);else e.add_reg_imm32(Reg::rax,1);
                normalize_rax(t);
            }
        }
        return;
    }
    if (auto* c = ast_as<const CallExpr*>(&ex)) {
        if (c->tc_lowered) cg_fail("internal: typed-container call reached lowering unresolved");
        // Compile-time-folded assert_eq_* (sema.cpp's CallExpr check): both
        // arguments were compile-time constants that compared equal, so
        // sema already proved this call can never trap. Emit NOTHING.
        if (c->elided) return;
        if (is_by_value_agg_ty(c->ty)) {
            // F24: a struct-returning call in a statement / scalar position
            // (e.g. a bare `h(a, b);` through a fn handle or lambda) still
            // gets a real destination - never a garbage hidden pointer.
            const int32_t tmp = alloc_struct_temp(c->ty);
            e.lea_reg_mem_disp(Reg::rax, Reg::rbp, tmp);
            eval_struct_returning_call(*c);
            e.lea_reg_mem_disp(Reg::rax, Reg::rbp, tmp);
            return;
        }
        emit_call(*c, 0);
        return;
    }
    if (auto* lit = ast_as<const StringLit*>(&ex)) {
        const uint32_t string_off = append_rodata(lit->baked_ptr, size_t(lit->baked_len));
        // slice ABI: rax=ptr, rdx=len.
        // String encryption (default): if the string is XOR-encrypted in
        // rodata, decrypt INLINE into a compiler-hidden temp frame slot
        // (see alloc_str_temp / count_str_temps_block) and yield the slot's
        // address as the slice ptr. The plaintext is TRANSIENT - it lives only
        // in this stack frame for the expression's lifetime and is reclaimed
        // when the frame is torn down (rbp-relative, part of the frame). No
        // heap, no host native call, no leak: the encrypted form alone lives
        // in rodata, and raw strings never appear in the JIT'd executable
        // memory. The same path serves the implicit-to-`string` conversion
        // below (string_from_slice copies out of the frame slot into the host
        // string store, after which the slot's plaintext is dead). Registers:
        // r11 = enc source (volatile), r10 = dest (volatile), al = scratch
        // byte (volatile), then rax = dest ptr, rdx = len. No callee-saved
        // register is touched.
        if (string_lit_frame_copy(*lit)) {
            // Allocate the temp frame slot at this use site. eval is called once
            // per AST node at compile time; the emitted XOR runs per runtime use
            // (e.g. per loop iteration). A literal used textually twice is two
            // separate StringLit nodes, so each gets its own slot (mirrors how
            // struct temps are allocated one-per-materialization-site). The
            // slot's bytes were pre-counted by count_str_temps_block into the
            // frame sizing pass, so alloc_local's next_local_off bump stays
            // within the already-sized frame.
            const int32_t slot_off = alloc_str_temp(lit->baked_len);
            const int64_t len = lit->baked_len;
            // key 0 (plaintext literal, R12): the same loop as a plain copy.
            const uint8_t key = (lit->encrypted && lit->baked_key != 0) ? lit->baked_key : uint8_t(0);
            // r11 = enc source (rodata base + string_off)
            e.mov_reg_imm64_external(Reg::r11, AbsFixup::FunctionRodataBase, string_off);
            // r10 = rbp; sub r10, slot_off  -> r10 = frame slot address
            // (lea_reg_mem_sib only supports mod=00 [no disp], so mov+sub.)
            e.mov_reg_reg(Reg::r10, Reg::rbp);
            e.sub_reg_imm32(Reg::r10, -slot_off);  // slot_off is negative; -slot_off is positive
            // Inline byte XOR: for each byte i, mov al,[r11+i]; xor al,key; mov [r10+i],al.
            // Unrolled for len <= 256 (covers every in-tree literal; tightest code for
            // the common short-literal case); a runtime loop for longer literals.
            // Displacement encoding: i < 128 fits a signed disp8 (mod=01); i >= 128
            // needs a disp32 (mod=10) because disp8 is signed -128..127 (a raw 0x80
            // disp8 byte would read [r11 - 128], the wrong address). The modrm rm
            // field is r11's low 3 bits (011) for the load and r10's (010) for the
            // store; mod goes 01->10 when switching disp8->disp32.
            auto emit_byte_xor = [&](int64_t i) {
                bool disp32 = i >= 128;
                if (!disp32) {
                    // mov al, [r11 + disp8]  ->  0x41, 0x8A, 0x43, disp8
                    e.byte(0x41); e.byte(0x8A); e.byte(0x43); e.byte(uint8_t(i));
                } else {
                    // mov al, [r11 + disp32] ->  0x41, 0x8A, 0x83, disp32 (4 bytes LE)
                    e.byte(0x41); e.byte(0x8A); e.byte(0x83); e.imm32(int32_t(i));
                }
                // xor al, imm8          ->  0x34, key (omitted for a plain copy)
                if (key != 0) { e.byte(0x34); e.byte(key); }
                if (!disp32) {
                    // mov [r10 + disp8], al ->  0x41, 0x88, 0x42, disp8
                    e.byte(0x41); e.byte(0x88); e.byte(0x42); e.byte(uint8_t(i));
                } else {
                    // mov [r10 + disp32], al->  0x41, 0x88, 0x82, disp32
                    e.byte(0x41); e.byte(0x88); e.byte(0x82); e.imm32(int32_t(i));
                }
            };
            if (len <= 256) {
                for (int64_t i = 0; i < len; ++i) emit_byte_xor(i);
            } else {
                // Runtime loop: rcx=len (counter), r11=src (post-inc), r10=dst (post-inc), al scratch.
                // After the loop r10 has been incremented `len` times (points PAST the
                // slot), so the post-loop rax must RE-DERIVE the slot base from rbp
                // (NOT use r10). The unrolled path doesn't have this issue (it uses
                // [r10+i] displacements and never mutates r10).
                mov_imm64(Reg::rcx, len);
                Label loop = e.alloc_label();
                e.bind(loop);
                // mov al, [r11]        ->  REX.B 0x41, 0x8A, modrm(11,000,011)=0x03
                e.byte(0x41); e.byte(0x8A); e.byte(0x03);
                // xor al, key          ->  0x34, key (omitted for a plain copy)
                if (key != 0) { e.byte(0x34); e.byte(key); }
                // mov [r10], al        ->  REX.B 0x41, 0x88, modrm(11,000,010)=0x02
                e.byte(0x41); e.byte(0x88); e.byte(0x02);
                // inc r11              ->  REX.WB 0x49, 0xFF, modrm(11,000,011)=0xC3
                e.byte(0x49); e.byte(0xFF); e.byte(0xC3);
                // inc r10              ->  REX.WB 0x49, 0xFF, modrm(11,000,010)=0xC2
                e.byte(0x49); e.byte(0xFF); e.byte(0xC2);
                // dec rcx              ->  REX.W 0x48, 0xFF, modrm(11,001,001)=0xC9
                e.byte(0x48); e.byte(0xFF); e.byte(0xC9);
                // cmp rcx, 0           ->  REX.W 0x48, 0x83, 0xF9, 0x00
                e.byte(0x48); e.byte(0x83); e.byte(0xF9); e.byte(0x00);
                // ember while-loop pattern: conditional FORWARD exit (je done) plus
                // an UNCONDITIONAL back-edge (jmp loop). jcc as a direct back-branch
                // is never used elsewhere in the codebase (all back-edges are jmp).
                Label done = e.alloc_label();
                e.jcc(Cond::e, done);   // rcx == 0 -> exit (forward branch)
                e.jmp(loop);            // rcx != 0 -> iterate (unconditional back)
                e.bind(done);
            }
            // rax = dest ptr (the frame slot BASE). For the unrolled path r10 was
            // never mutated, so rax = r10 is the base. For the runtime-loop path
            // r10 was incremented `len` times (points past the slot), so re-derive
            // the base from rbp instead of using the now-advanced r10.
            if (len > 256) {
                e.mov_reg_reg(Reg::rax, Reg::rbp);
                e.sub_reg_imm32(Reg::rax, -slot_off);  // rax = rbp - slot_off = slot base
            } else {
                e.mov_reg_reg(Reg::rax, Reg::r10);
            }
            mov_imm64(Reg::rdx, len);
        } else {
            // read-only use (empty literal, or a key-0 literal handed straight
            // to the implicit `string` conversion): raw rodata pointer.
            e.mov_reg_imm64_external(Reg::rax, AbsFixup::FunctionRodataBase, string_off);
            mov_imm64(Reg::rdx, lit->baked_len);
        }
        // Implicit conversion to a `string` handle (see sema.cpp's StringLit
        // check_expr case, which only sets implicit_to_string when a `string`
        // was specifically expected here - never for slice<u8> or untyped
        // contexts, so this never fires for an unrelated existing call like
        // print_str("literal")). rax=ptr, rdx=len from whichever branch just
        // ran above; call string_from_slice(ptr,len) and let ITS result (an
        // i64 handle, already the Win64 return register) stand in for this
        // expression's value instead of the raw slice.
        if (lit->implicit_to_string && lit->to_string_native_fn) {
            // mov rcx,rax FIRST, before sub rsp touches anything else - keeps
            // this obviously correct rather than "correct because nothing
            // happens to intervene" (string encryption is on by default for
            // every compile, so the encrypted branch above - itself a native
            // call that clobbers rdx and re-derives it - is the common case
            // this runs after, not a rare corner case).
            e.mov_reg_reg(Reg::rcx, Reg::rax);
            const int32_t call_sz = call_frame(32); // shadow space (parity-aware, F73)
            e.sub_reg_imm32(Reg::rsp, call_sz);
            emit_counted_named_native(lit->to_string_native_fn,
                                      lit->to_string_native_name,
                                      "string conversion native");
            e.add_reg_imm32(Reg::rsp, call_sz);
            // rax = string handle (i64) - already the correct convention
        }
        return;
    }
    if (auto* ix = ast_as<const IndexExpr*>(&ex)) {
        // base[index] for any addressable base (local / global, fixed array /
        // slice, nested field or element) or any slice-valued expression.
        // Bounds-checked in emit_place; the base is never held in a volatile
        // register across a non-leaf index (F8).
        Place p;
        if (!emit_place(*ix, p)) cg_fail("unsupported index expression");
        load_place_value(p);
        return;
    }
    if (auto* v = ast_as<const ViewExpr*>(&ex)) {
        // arr[..]: fixed array T[N] (any addressable place) -> slice T[]
        // {ptr = &arr, len = N}.
        // GA-LANG-04: s[..] on a slice is the slice; s[lo..hi] / s[lo..] /
        // s[..hi] always spill (no leaf fast path): the base {ptr,len} is
        // stored before lo/hi are evaluated (they may call), then lo and hi,
        // then BoundsCheck(hi, len+1) and BoundsCheck(lo, hi+1) and the
        // result {ptr + lo*esz, hi - lo}. Order: base, lo, hi (as thin_lower).
        const bool base_slice = v->base->ty && v->base->ty->is_slice;
        const bool vhold = gc_hold || (!(v->bounds_proven && !base_slice) &&
                           ((v->lo && expr_may_collect(*v->lo)) || (v->hi && expr_may_collect(*v->hi))));
        if (base_slice || v->lo || v->hi) {
            const Type* bt = v->base->ty;
            if (!bt || !bt->elem || !(bt->is_slice || bt->array_len > 0))
                cg_fail("unsupported '[..]' view base");
            int64_t n = 0;
            HoldScope vhs(*this, vhold);
            if (base_slice) {
                Place bp;
                if (emit_place(*v->base, bp)) {
                    if (!bp.ty || !bp.ty->is_slice) cg_fail("unsupported '[..]' view base");
                    load_two_words(bp);
                } else {
                    eval(*v->base);
                }
                if (!v->lo && !v->hi) return;   // s[..]: the slice itself
            } else {
                Place p;
                if (!emit_place(*v->base, p) || !p.ty || p.ty->array_len == 0)
                    cg_fail("unsupported '[..]' view base");
                Reg b = place_base(p);
                e.lea_reg_mem_disp(Reg::rax, b, p.disp);
                n = int64_t(p.ty->array_len);
                mov_imm64(Reg::rdx, n);
            }
            gc_hold = false;
            const bool proven = v->bounds_proven && !base_slice;
            e.sub_reg_imm32(Reg::rsp, 32);
            e.store_reg_mem(Reg::rsp, 0, Reg::rax);
            e.store_reg_mem(Reg::rsp, 8, Reg::rdx);
            if (proven) {
                mov_imm64(Reg::rax, v->lo_const);
                e.store_reg_mem(Reg::rsp, 16, Reg::rax);
                mov_imm64(Reg::rax, v->hi_const);
                e.store_reg_mem(Reg::rsp, 24, Reg::rax);
            } else {
                if (v->lo) eval(*v->lo); else mov_imm64(Reg::rax, 0);
                e.store_reg_mem(Reg::rsp, 16, Reg::rax);
                if (v->hi) eval(*v->hi); else e.load_reg_mem(Reg::rax, Reg::rsp, 8);
                e.store_reg_mem(Reg::rsp, 24, Reg::rax);
            }
            e.load_reg_mem(Reg::r10, Reg::rsp, 0);    // ptr
            e.load_reg_mem(Reg::r9,  Reg::rsp, 8);    // len
            e.load_reg_mem(Reg::r8,  Reg::rsp, 16);   // lo
            e.load_reg_mem(Reg::rcx, Reg::rsp, 24);   // hi
            e.add_reg_imm32(Reg::rsp, 32);
            if (!proven) {
                const TrapOps rops{Reg::r8, false, Reg::rcx, 0, TrapOpMode::Triple, Reg::r9};
                if (v->hi) {
                    e.lea_reg_mem_disp(Reg::rdx, Reg::r9, 1);          // len + 1 (len <= INT64_MAX)
                    emit_bounds_check_reg(Reg::rcx, Reg::rdx, true, &rops);  // hi (unsigned) <= len
                }
                if (v->lo) {
                    e.lea_reg_mem_disp(Reg::rdx, Reg::rcx, 1);         // hi + 1
                    emit_bounds_check_reg(Reg::r8, Reg::rdx, true, &rops);   // lo (unsigned) <= hi
                }
            }
            const int32_t width = value_bytes(bt->elem.get(), ctx.structs);
            e.mov_reg_reg(Reg::rax, Reg::r8);
            if (width > 1) {
                mov_imm64(Reg::rdx, int64_t(width));
                e.imul_reg_reg(Reg::rax, Reg::rdx);
            }
            e.add_reg_reg(Reg::rax, Reg::r10);        // ptr + lo*esz
            e.mov_reg_reg(Reg::rdx, Reg::rcx);
            e.sub_reg_reg(Reg::rdx, Reg::r8);         // hi - lo
            return;
        }
        Place p;
        if (!emit_place(*v->base, p) || !p.ty || p.ty->array_len == 0)
            cg_fail("unsupported '[..]' view base");
        Reg b = place_base(p);
        e.lea_reg_mem_disp(Reg::rax, b, p.disp);
        mov_imm64(Reg::rdx, int64_t(p.ty->array_len));
        return;
    }
    if (auto* fl = ast_as<const FieldExpr*>(&ex)) {
        // struct field read (p.x) of any addressable struct (local / global,
        // nested field, array/slice element) or of a struct-returning call.
        // Slice / lambda fields load both words (an embedded slice word is
        // absolute - K2); narrow fields load their exact width.
        if (fl->is_len) {
            // GA-LANG-04: `.len` / len(x). Slice: eval the base ({rax=ptr,
            // rdx=len}) and move the length into rax. Fixed array / string
            // literal: sema's constant, after evaluating a base that is more
            // than a plain local/global path (its bounds / null checks run).
            if (fl->len_const < 0) {
                eval(*fl->base);
                e.mov_reg_reg(Reg::rax, Reg::rdx);
                return;
            }
            const Expr* root = fl->base.get();
            bool pure = true;
            while (auto* inner = ast_as<const FieldExpr*>(root)) {
                if (inner->base && inner->base->ty && inner->base->ty->is_gc_ref) pure = false;
                root = inner->base.get();
            }
            if (!ast_as<const Ident*>(root) && !ast_as<const StringLit*>(root)) pure = false;
            if (!pure) {
                Place bp;
                if (!emit_place(*fl->base, bp)) eval(*fl->base);
            }
            mov_imm64(Reg::rax, fl->len_const);
            return;
        }
        Place p;
        if (!emit_place(*fl, p)) cg_fail("unsupported field access");
        load_place_value(p);
        return;
    }
    if (auto* s = ast_as<const SizeofExpr*>(&ex)) { mov_imm64(Reg::rax, int64_t(s->resolved)); return; }
    if (auto* o = ast_as<const OffsetofExpr*>(&ex)) { mov_imm64(Reg::rax, int64_t(o->resolved)); return; }
    if (auto* al = ast_as<const ArrayLit*>(&ex)) {
        if (al->repeat) cg_fail("internal: repeat array literal reached lowering");
        // Array-literal rvalue (chunk c2). sema only lets a SLICE ArrayLit
        // reach eval() (a fixed-array ArrayLit is let-init-only and never
        // eval'd - see sema's ArrayLit case + the LetStmt init branch in
        // exec_stmt). Materialize the backing elements into a fresh temp
        // (alloc_arr_temp - a distinct __arrtmp$ slot, pre-reserved by
        // count_arr_temps_block), then yield the slice ABI {rax=ptr, rdx=len}
        // so the existing 2-word slice-arg path (CallExpr's op.words==2 stash)
        // works for a slice array literal passed as an argument. The backing
        // lives in THIS frame, so the resulting slice must never outlive it:
        // returning it (or storing it in a global / escaping field) would be
        // a dangling stack pointer. That is sema's escape analysis
        // (is_local_array_view tags an ArrayLit as a frame-local view and the
        // return / global-store guards reject it); codegen does not make such
        // a return safe. A fixed-array ArrayLit reaching here is an internal
        // error (sema should have rejected it) - trap rather than silently
        // emit a truncated rax.
        const Type* at = al->ty;
        if (!at || !at->is_slice || !at->elem) {
            emit_trap(int(TrapReason::IllegalInstruction),
                      "internal: fixed-array array literal reached eval() (sema should reject)");
            return;
        }
        const Type* elem_ty = at->elem.get();
        int32_t elem_sz = value_bytes(elem_ty, ctx.structs);
        uint32_t count = uint32_t(al->elements.size());
        int32_t back_off = alloc_arr_temp(elem_ty, count);
        for (size_t i = 0; i < al->elements.size(); ++i) {
            store_value_to_memory(*al->elements[i], elem_ty, Reg::rbp,
                                  back_off + int32_t(i) * elem_sz);
        }
        // rax = lea [rbp+back_off]; rdx = count (slice ABI).
        e.byte(0x48); e.byte(0x8D); e.byte(0x85); e.imm32(back_off); // lea rax, [rbp+back_off]
        mov_imm64(Reg::rdx, int64_t(count));
        return;
    }
    // StructLit is handled at its LetStmt init site; it is multi-word.
    // (eval never sees a StructLit for a sema-clean program.)
    if (ast_as<const StructLit*>(&ex)) {
        // intentionally a no-op here: a bare StructLit rvalue is multi-word and
        // is materialized by the LetStmt-init / return / call-arg paths, never
        // by eval(). Reaching this point for a StructLit means a NEW call site
        // forgot to handle it; trap rather than silently emit nothing.
        emit_trap(int(TrapReason::IllegalInstruction),
                  "internal: StructLit reached eval() as a scalar rvalue (should be handled at its let/return/call-arg site)");
        return;
    }
    // Defensive: any expression node sema did not classify (a future node type,
    // or an EnumAccessExpr that escaped the enum-access pre-pass) must NOT
    // silently compile to whatever rax happens to hold. Previously eval()
    // fell off the end with no emitted instruction, producing wrong code with
    // zero diagnostic. Trap so a miscompile is loud, not silent.
    emit_trap(int(TrapReason::IllegalInstruction),
              "internal: unhandled expression node reached codegen eval()");
}

void CG::exec_block(const Block& b) {
    safety::DepthGuard guard(cg_depth, MAX_COMPILE_DEPTH, "codegen::exec_block");
    // Snapshot bindings so inner-block shadowing restores on exit, and align
    // one runtime cleanup scope exactly with this lexical Block.
    auto saved_locals = locals;
    auto saved_types = local_types;
    auto saved_byref_cells = byref_cell_locals;
    CleanupScope scope;
    for (auto& s : b.stmts) {
        if (auto* ds = ast_as<const DeferStmt*>(s.get())) {
            auto it = defer_site_indices.find(ds);
            if (it != defer_site_indices.end()) scope.reached_sites.push_back(it->second);
        }
    }
    if (ctx.use_context_reg && !scope.reached_sites.empty()) {
        UnwindPadInfo pi = unwind_pad_info(b);
        scope.pad_stmt = pi.install_at;
        scope.repush = pi.repush;
    }
    cleanup_scopes.push_back(std::move(scope));
    // A loop re-enters the same generated block. Reset all direct sites here,
    // not once in the function prologue, so each iteration has fresh state.
    if (!cleanup_scopes.back().reached_sites.empty()) {
        mov_imm64(Reg::rax, 0);
        for (size_t site : cleanup_scopes.back().reached_sites)
            e.store_reg_mem(Reg::rbp, defer_sites[site].flag_offset, Reg::rax);
    }
    for (auto& s : b.stmts) exec_stmt(*s);
    emit_cleanup_scope(cleanup_scopes.size() - 1); // normal fallthrough
    if (cleanup_scopes.back().pad_installed) {
        // GA-LANG-01: pop the pad after the block's own defers ran, then emit
        // the landing code out of line (jumped over on the normal path).
        CleanupScope& sc = cleanup_scopes.back();
        emit_try_pop();
        --active_try_depth;
        handler_marks.pop_back();
        Label after = e.alloc_label();
        e.jmp(after);
        e.bind(sc.pad_label);
        emit_catch_landing_gc_restore();
        e.load_reg_mem(Reg::rax, Reg::r14, context_offsets::thrown_value());
        e.store_reg_mem(Reg::rbp, unwind_slot(), Reg::rax);
        e.load_reg_mem(Reg::rax, Reg::r14, context_offsets::thrown_type_id());
        e.store_reg_mem(Reg::rbp, unwind_tag_slot(), Reg::rax);
        emit_save_thrown_payload(unwind_payload_slot());
        if (sc.repush) { emit_try_push(sc.pad_label); ++active_try_depth; }
        {
            auto saved_byref = byref_cell_locals;
            for (auto it = sc.reached_sites.rbegin(); it != sc.reached_sites.rend(); ++it)
                if (defer_sites[*it].lowered) emit_defer_site(*it);
            byref_cell_locals = std::move(saved_byref);
        }
        if (sc.repush) { emit_try_pop(); --active_try_depth; }
        e.load_reg_mem(Reg::rax, Reg::rbp, unwind_slot());
        e.load_reg_mem(Reg::r10, Reg::rbp, unwind_tag_slot());
        emit_throw_rax(/*has_tag_in_r10=*/true, unwind_payload_slot(), 0);
        e.bind(after);
    }
    cleanup_scopes.pop_back();
    locals = std::move(saved_locals);
    local_types = std::move(saved_types);
    byref_cell_locals = std::move(saved_byref_cells);
}

void CG::exec_stmt(const Stmt& s) {
    DbgLocScope dbg_scope(*this, s.loc);
    const size_t gc_mark = stmt_gc_roots.size();
    exec_stmt_body(s);
    flush_stmt_gc_roots(gc_mark, true);
}
void CG::exec_stmt_body(const Stmt& s) {
    safety::DepthGuard guard(cg_depth, MAX_COMPILE_DEPTH, "codegen::exec_stmt");
    // static_assert produces NO codegen (sema resolved it: true -> elided,
    // false / non-const -> compile error that never reaches here). Skip it
    // before any dispatch so the tree-walker emits nothing for it.
    if (ast_as<const StaticAssertStmt*>(&s)) return;
    if (auto* ls = ast_as<const LetStmt*>(&s)) {
        if (ls->is_byref_cell && gc_active()) {
            const Type* t = ls->init ? ls->init->ty : ls->ty.get();
            std::vector<uint32_t> cell_refs;
            if (t && t->is_gc_ref) cell_refs.push_back(0);
            int32_t off = alloc_local("__cell$" + std::to_string(temp_counter++), &type_i64());
            add_gc_ptr_slot(off);
            mov_imm64(Reg::rax, 0);
            e.store_reg_mem(Reg::rbp, off, Reg::rax);
            emit_gc_alloc_obj(8, cell_refs);
            e.store_reg_mem(Reg::rbp, off, Reg::rax);
            if (ls->init) {
                eval(*ls->init);
                e.load_reg_mem(Reg::r11, Reg::rbp, off);
                if (t && t->prim == Prim::F64) e.movsd_mem_xmm(Reg::r11, 0, Xmm::xmm0);
                else if (t && t->is_float()) e.movss_mem_xmm(Reg::r11, 0, Xmm::xmm0);
                else {
                    normalize_rax(t);
                    e.store_rax_elem(Reg::r11, 0, 8);
                    if (t && t->is_gc_ref) {
                        e.mov_reg_reg(Reg::rcx, Reg::r11);
                        emit_gc_write_barrier_call();
                    }
                }
            }
            locals[ls->name] = off;
            local_types[ls->name] = t;
            byref_cell_locals.insert(ls->name);
            if (!cleanup_scopes.empty())
                cleanup_scopes.back().gc_slots.push_back(off);
            return;
        }
        if (!ls->init) {
            // no initializer (parser only allows this for explicitly-typed
            // let/const): alloc the frame slot(s) and zero-fill them - e.g. a
            // fixed array later populated via indexed assignment.
            const Type* t = ls->ty.get();
            int32_t off = alloc_local(ls->name, t);
            if (gc_active() && !cleanup_scopes.empty())
                collect_gc_ref_offsets(t, off, ctx.structs, cleanup_scopes.back().gc_slots);
            int32_t remaining = local_width_bytes(t, ctx.structs);
            int32_t cur = off;
            mov_imm64(Reg::rax, 0);
            while (remaining > 0) {
                int32_t chunk = remaining >= 8 ? 8 : remaining >= 4 ? 4 : remaining >= 2 ? 2 : 1;
                e.store_rax_elem(Reg::rbp, cur, chunk);
                cur += chunk; remaining -= chunk;
            }
            return;
        }
        // Every initializer is evaluated BEFORE the new name is bound: a
        // `let x = x + 1;` (or a struct literal / copy / call argument naming
        // the shadowed variable) reads the OUTER binding, never the new,
        // uninitialized slot. Storage is reserved under an anonymous name and
        // the declared name is bound only once the value is in place.
        auto bind_name = [&](int32_t off, const Type* t) {
            locals[ls->name] = off;
            local_types[ls->name] = t;
            if (gc_active() && !cleanup_scopes.empty())
                collect_gc_ref_offsets(t, off, ctx.structs, cleanup_scopes.back().gc_slots);
        };
        auto anon_slot = [&](const Type* t) {
            return alloc_local("__let$" + std::to_string(temp_counter++), t);
        };
        if (ast_as<const StructLit*>(ls->init.get())) {
            // struct-literal init: materialized field by field (exact widths)
            // into the new slot, then bound.
            const Type* st = ls->init->ty;
            if (!is_registered_struct_ty(st)) cg_fail("struct literal of an unregistered type");
            int32_t base_off = anon_slot(st);
            materialize_into(*ls->init, st, base_off);
            bind_name(base_off, st);
            return;
        }
        if (auto* alit = ast_as<const ArrayLit*>(ls->init.get())) {
            if (alit->repeat) cg_fail("internal: repeat array literal reached lowering");
            // Array-literal init (chunk c2): (a) fixed array T[N] - elements
            // go straight into the local's slot; (b) slice T[] - elements go
            // into a separate backing temp and the local holds {ptr,len}.
            const Type* at = ls->init->ty;
            const Type* elem_ty = at && at->elem ? at->elem.get() : nullptr;
            int32_t elem_sz = value_bytes(elem_ty, ctx.structs);
            if (at && at->array_len > 0) {
                int32_t base_off = anon_slot(at);
                materialize_into(*ls->init, at, base_off);
                bind_name(base_off, at);
            } else if (at && at->is_slice) {
                uint32_t count = uint32_t(alit->elements.size());
                int32_t back_off = alloc_arr_temp(elem_ty, count);  // count*elem_sz bytes
                for (size_t i = 0; i < alit->elements.size(); ++i) {
                    store_value_to_memory(*alit->elements[i], elem_ty, Reg::rbp,
                                          back_off + int32_t(i) * elem_sz);
                }
                int32_t slot_off = anon_slot(at);  // 16 bytes
                e.lea_reg_mem_disp(Reg::rax, Reg::rbp, back_off);
                e.store_reg_mem(Reg::rbp, slot_off, Reg::rax);
                mov_imm64(Reg::rax, int64_t(count));
                e.store_reg_mem(Reg::rbp, slot_off + 8, Reg::rax);
                bind_name(slot_off, at);
            } else {
                cg_fail("array literal of unsupported type");
            }
            return;
        }
        if (auto* call = ast_as<const CallExpr*>(ls->init.get())) {
            const Type* ct = call->ty;
            if (is_by_value_agg_ty(ct)) {
                // struct-returning call: the callee writes the result through
                // the hidden pointer straight into the (not yet bound) slot.
                int32_t off = anon_slot(ct);
                e.lea_reg_mem_disp(Reg::rax, Reg::rbp, off);
                eval_struct_returning_call(*call);
                bind_name(off, ct);
                return;
            }
        }
        if (is_aggregate_ty(ls->init->ty)) {
            // K3: `let q = p;`, `let q: S = global;`, `let q = arr[i];`,
            // `let q = p.inner;`, `let q = c ? p : r;`, same-type casts - the
            // value's exact byte size, never the 8-byte scalar path.
            const Type* at = ls->init->ty;
            int32_t off = anon_slot(at);
            materialize_into(*ls->init, at, off);
            bind_name(off, at);
            return;
        }
        const Type* t = ls->init->ty;
        int32_t off = anon_slot(t);
        eval(*ls->init);
        if (t->is_slice || t->is_lambda) {
            e.store_reg_mem(Reg::rbp, off, Reg::rax);
            e.store_reg_mem(Reg::rbp, off + 8, Reg::rdx);
        } else if (t->is_float()) store_xmm0_to_rbp(*this, off, t);
        else { normalize_rax(t); store_rax_to_rbp(*this, off); }
        bind_name(off, t);
        return;
    }
    if (auto* es = ast_as<const ExprStmt*>(&s)) {
        // A check-only element statement whose element is an aggregate: the
        // bounded-list desugar emits `items[i];` for the bounds checks of
        // push/pop/insert/remove/remove_swap, and a struct or fixed-array
        // element has no scalar value to load. Emitting the place performs the
        // bounds check; nothing is loaded. Scalar elements keep eval (same code).
        if (ast_as<const IndexExpr*>(es->expr.get()) && is_aggregate_ty(es->expr->ty)) {
            Place p;
            if (!emit_place(*es->expr, p)) cg_fail("unsupported index expression");
            return;
        }
        eval(*es->expr);
        return;
    }
    if (auto* ds = ast_as<const DeferStmt*>(&s)) {
        auto it = defer_site_indices.find(ds);
        if (it != defer_site_indices.end()) {
            DeferSite& site = defer_sites[it->second];
            site.locals_at_decl = locals;
            site.types_at_decl = local_types;
            site.lowered = true;
            mov_imm64(Reg::rax, 1);
            e.store_reg_mem(Reg::rbp, site.flag_offset, Reg::rax);
            // GA-LANG-01: first direct defer of a block whose later code can
            // run a script call installs the block's unwind pad.
            if (!cleanup_scopes.empty() && cleanup_scopes.back().pad_stmt == ds &&
                !cleanup_scopes.back().pad_installed) {
                cleanup_scopes.back().pad_label = e.alloc_label();
                cleanup_scopes.back().pad_installed = true;
                emit_try_push(cleanup_scopes.back().pad_label);
                ++active_try_depth;
                handler_marks.push_back(cleanup_scopes.size());
            }
        }
        return;
    }
    if (auto* dl = ast_as<const DeleteStmt*>(&s)) {
        Place p;
        const bool addressable = store_target_addressable(*dl->expr);
        const bool placed = addressable && emit_place(*dl->expr, p);
        if (addressable && !placed && !ast_as<const Ident*>(dl->expr.get()))
            cg_fail("unsupported 'delete' operand place");
        if (placed) {
            int32_t pslot = 0;
            if (p.kind == Place::R11) { pslot = alloc_ptr_slot(); e.store_reg_mem(Reg::rbp, pslot, Reg::r11); }
            load_place_value(p);
            e.sub_reg_imm32(Reg::rsp, 16);
            e.store_reg_mem(Reg::rsp, 0, Reg::rax);
            if (p.kind == Place::R11) e.load_reg_mem(Reg::r11, Reg::rbp, pslot);
            mov_imm64(Reg::rax, 0);
            store_place_value(p);
            e.load_reg_mem(Reg::rcx, Reg::rsp, 0);
            e.add_reg_imm32(Reg::rsp, 16);
        } else {
            eval(*dl->expr);
            e.mov_reg_reg(Reg::rcx, Reg::rax);
        }
        emit_gc_delete_obj();
        return;
    }
    if (auto* rs = ast_as<const ReturnStmt*>(&s)) {
        bool has_defers = has_active_cleanups();
        if (returns_struct_by_ptr()) {
            // struct-by-value return: no register-based result to stash
            // across defers (the callee writes through the hidden pointer
            // directly, at whatever point in this sequence that happens) -
            // sema guarantees rs->value is a bare Ident, a same-return-type
            // forwarding call, or a struct literal of the return type (see
            // check_stmt's ReturnStmt handling). The struct-literal case has
            // no source frame address, so materialize it into a compiler-hidden
            // temp slot first (alloc_struct_temp - sized into the frame by
            // count_struct_temps_block), then copy the temp's bytes through the
            // hidden pointer - mirroring the Ident branch with the temp
            // standing in for the named local.
            if (rs->value) {
                if (auto* call = ast_as<const CallExpr*>(rs->value.get());
                    call && is_by_value_agg_ty(call->ty)) {
                    // forward this function's own hidden pointer
                    e.load_reg_mem(Reg::rax, Reg::rbp, struct_ret_ptr_offset);
                    eval_struct_returning_call(*call);
                } else {
                    // local / global / field / element / literal: copy by the
                    // exact size through the hidden pointer. R1: a static
                    // place is copied directly (r10 = destination, so a
                    // global source may use r11); anything else goes
                    // through a pooled temp.
                    const int32_t rsz = value_bytes(f.ret.get(), ctx.structs);
                    Place rsp_;
                    if (static_place(*rs->value, rsp_) && rsp_.ty &&
                        value_bytes(rsp_.ty, ctx.structs) == rsz) {
                        Reg sb = place_base(rsp_);
                        e.load_reg_mem(Reg::r10, Reg::rbp, struct_ret_ptr_offset);
                        copy_bytes(Reg::r10, 0, sb, rsp_.disp, rsz);
                    } else {
                        const int32_t tmp = materialize_aggregate(*rs->value, f.ret.get());
                        e.load_reg_mem(Reg::r11, Reg::rbp, struct_ret_ptr_offset);
                        copy_bytes(Reg::r11, 0, Reg::rbp, tmp, rsz);
                        release_temp(tmp);
                    }
                }
            }
            if (has_defers) emit_cleanups_to(0);
            emit_catch_unwind_to(0);
            // Cleanup calls may clobber rax; the hidden-pointer ABI requires
            // the destination pointer to be returned there as well.
            e.load_reg_mem(Reg::rax, Reg::rbp, struct_ret_ptr_offset);
            flush_stmt_gc_roots(0, false);
            emit_epilogue();
            return;
        }
        bool is_float_ret = f.ret && f.ret->is_float();
        bool is_f64_ret = f.ret && f.ret->prim == Prim::F64;
        bool is_slice_ret = f.ret && f.ret->is_slice;
        bool is_lambda_ret = f.ret && f.ret->is_lambda;  // #20: 16-byte {slot, env_ptr}
        bool is_two_word_ret = is_slice_ret || is_lambda_ret;
        if (rs->value) {
            eval(*rs->value);
            // float return -> xmm0 (already there if float eval); int -> rax (already)
            if (has_defers) {
                // stash the return value(s) across defer evaluation - a
                // defer's own expression may clobber rax/xmm0/rdx.
                // Keep rsp 16-byte aligned while cleanup expressions run:
                // they may make arbitrary script/native calls. A one-word
                // push (or 8-byte SSE spill) would leave rsp%16 == 8 at those
                // call sites and violate Win64 even though the value itself
                // only occupies one word. Use one uniform 16-byte temporary.
                e.sub_reg_imm32(Reg::rsp, 16);
                if (is_float_ret) {
                    if(is_f64_ret)e.movsd_mem_xmm(Reg::rsp,0,Xmm::xmm0);else e.movss_mem_xmm(Reg::rsp,0,Xmm::xmm0);
                } else {
                    e.store_reg_mem(Reg::rsp, 0, Reg::rax);
                    if (is_two_word_ret) e.store_reg_mem(Reg::rsp, 8, Reg::rdx);
                    root_gc_words_at(Reg::rsp, 0, f.ret.get());
                }
            }
        }
        if (has_defers) {
            emit_cleanups_to(0);
            if (rs->value) {
                if (is_float_ret) {
                    if(is_f64_ret)e.movsd_xmm_mem(Xmm::xmm0,Reg::rsp,0);else e.movss_xmm_mem(Xmm::xmm0,Reg::rsp,0);
                } else {
                    e.load_reg_mem(Reg::rax, Reg::rsp, 0);
                    if (is_two_word_ret) e.load_reg_mem(Reg::rdx, Reg::rsp, 8);
                }
                e.add_reg_imm32(Reg::rsp, 16);
            }
        }
        emit_catch_unwind_to(0);
        flush_stmt_gc_roots(0, false);
        emit_epilogue();
        return;
    }
    if (auto* is = ast_as<const IfStmt*>(&s)) {
        eval_flushed(*is->cond);
        e.cmp_reg_imm32(Reg::rax, 0);
        Label else_l = e.alloc_label(), end_l = e.alloc_label();
        e.jcc(Cond::e, else_l);
        exec_block(is->then_b);
        if (is->has_else) e.jmp(end_l);
        e.bind(else_l);
        if (is->has_else) { exec_block(is->else_b); e.bind(end_l); }
        return;
    }
    if (auto* ws = ast_as<const WhileStmt*>(&s)) {
        // H-M4-1: a dedicated charged `latch` label is the `continue` target
        // (NOT `top`), so the back-edge budget charge runs before the
        // condition is re-evaluated - mirroring the for/do-while latches.
        // Pre-fix `continue` jumped to `top` and skipped the charge, so a
        // `while(true){...;continue;}` loop completed under any budget.
        Label top = e.alloc_label(), latch = e.alloc_label(), end = e.alloc_label();
        e.bind(top);
        eval_flushed(*ws->cond);
        e.cmp_reg_imm32(Reg::rax, 0);
        e.jcc(Cond::e, end);
        // Item E ("hot local pinning"): entered after the condition check
        // (so it never activates on the "never entered the loop" path),
        // cleared before the backward jump - matches this loop's own
        // lexical extent (loop-scoped, not whole-function). v1 supports at
        // most one active pin: if an OUTER loop already holds it, this loop
        // simply doesn't get one (falls back to ordinary [rbp+off] codegen
        // for its body) rather than clobbering the outer loop's pin - only
        // the loop that actually set it clears it on exit.
        bool set_pin_here = false;
        if (!active_pin) {
            auto pin_name = find_pin_candidate(ws->body);
            if (pin_name) {
                // pin-entry: reload once per iteration (this whole region
                // reruns every time `top` is reached, including the
                // backward jump below) - still a net win per Task 2's N=2
                // floor: N memory loads become 1 load + N register reads.
                e.load_reg_mem(Reg::rbx, Reg::rbp, locals[*pin_name]);
                active_pin = PinState{*pin_name, locals[*pin_name], Reg::rbx};
                set_pin_here = true;
            }
        }
        loops.push_back({latch, end, false, cleanup_scopes.size(), active_try_depth});
        exec_block(ws->body);
        loops.pop_back();
        if (set_pin_here) active_pin.reset();
        e.bind(latch);
        // F109 (x86 side): the condition re-runs every iteration, so it is
        // charged at the back-edge together with the body (R5: the exact
        // ThinLowerer::loop_latch_cost formula, +1 for the branch).
        emit_budget_check(loop_latch_cost(ws->body, ws->cond.get(), nullptr),
                          "budget exceeded at loop back-edge");
        e.jmp(top);
        e.bind(end);
        return;
    }
    if (auto* ds = ast_as<const DoWhileStmt*>(&s)) {
        // Bottom-tested loop: body first; continue goes to the condition;
        // budget is charged only on the taken back edge.
        Label body = e.alloc_label(), cond = e.alloc_label(), end = e.alloc_label();
        e.bind(body);
        loops.push_back({cond, end, false, cleanup_scopes.size(), active_try_depth});
        exec_block(ds->body);
        loops.pop_back();
        e.bind(cond);
        eval_flushed(*ds->cond); e.cmp_reg_imm32(Reg::rax, 0); e.jcc(Cond::e, end);
        emit_budget_check(loop_latch_cost(ds->body, ds->cond.get(), nullptr),
                          "budget exceeded at loop back-edge");
        e.jmp(body);
        e.bind(end);
        return;
    }
    if (auto* fe = ast_as<const ForEachStmt*>(&s)) {
        NameScope fe_scope(*this);   // the loop variable is scoped to this statement
        // for (x in iter) { body } — desugars to a while loop.
        //
        // iterable() hook (Tier 1): two iterable kinds share this shape.
        //   - slice T[]           -> ptr+len indexing (the shipped path below)
        //   - array<T> handle     -> array_length(h) + array_get_*(h, i) natives
        // Sema sets fe->array_elem_ty only for the array-handle case; when it
        // is set we take the array branch, otherwise the slice branch runs
        // unchanged (existing slice for-each tests are byte-for-byte identical).
        if (fe->array_elem_ty) {
            // ---- array-handle for-each ----
            // len = array_length(h);  i = 0;
            // while (i < len) { x = array_get_*(h, i); body; i = i + 1; }
            const Type* elem_ty = fe->array_elem_ty;
            // Map/Host kinds carry their own len/get native names (descriptor).
            const bool generic_iter = !fe->len_native.empty();
            const char* get_name = generic_iter ? fe->get_native.c_str() :
                (elem_ty->prim == Prim::U8)  ? "array_get_u8"  :
                (elem_ty->prim == Prim::F32) ? "array_get_f32" :
                /* I64 default */              "array_get_i64";
            const char* len_name_n = generic_iter ? fe->len_native.c_str() : "array_length";
            const NativeSig* len_sig = native_named(len_name_n);
            const NativeSig* get_sig = native_named(get_name);
            // The array extension registers array_new/array_length/array_get_*
            // together, so if sema tagged this handle (array_new resolved),
            // these are present. Guard anyway so a misconfigured host traps
            // instead of dereferencing a null fn ptr.
            if (!len_sig || !get_sig || !len_sig->fn_ptr || !get_sig->fn_ptr) {
                emit_trap(int(TrapReason::IllegalInstruction),
                          "internal: for-each array native missing (array extension not registered?)");
                return;
            }
            static const Type i64_ty = make_prim(Prim::I64);
            int fe_id = fe_counter++;
            std::string h_name   = "__fe_h$"   + std::to_string(fe_id);
            std::string len_name = "__fe_len$" + std::to_string(fe_id);
            std::string idx_name = "__fe_idx$" + std::to_string(fe_id);
            int32_t h_off   = alloc_local(h_name, &i64_ty);
            int32_t len_off = alloc_local(len_name, &i64_ty);
            int32_t idx_off = alloc_local(idx_name, &i64_ty);
            // Evaluate the iterable -> rax = the i64 array handle; stash it.
            // (The loop variable is bound only after the iterable is
            // evaluated, so `for (x in x)`-style shadowing reads the outer x.)
            eval(*fe->iter);
            e.store_reg_mem(Reg::rbp, h_off, Reg::rax);
            int32_t var_off = alloc_local(fe->var, elem_ty);
            // len = array_length(h).  Win64: rcx = handle, 32-byte shadow,
            // result in rax. rsp is 16-aligned in the body; sub 32 keeps it so.
            const int32_t lf = call_frame(32);
            e.sub_reg_imm32(Reg::rsp, lf);
            e.load_reg_mem(Reg::rcx, Reg::rbp, h_off);
            emit_counted_named_native(len_sig->fn_ptr, len_name_n, "for-each array_length");
            e.add_reg_imm32(Reg::rsp, lf);
            e.store_reg_mem(Reg::rbp, len_off, Reg::rax);
            // i = 0.
            mov_imm64(Reg::rax, 0);
            e.store_reg_mem(Reg::rbp, idx_off, Reg::rax);
            Label top = e.alloc_label(), latch = e.alloc_label(), end = e.alloc_label();
            e.bind(top);
            e.load_reg_mem(Reg::rax, Reg::rbp, idx_off);
            e.load_reg_mem(Reg::rdx, Reg::rbp, len_off);
            e.cmp_reg_reg(Reg::rax, Reg::rdx);
            e.jcc(Cond::ge, end);
            // x = array_get_*(h, i).  rcx = handle, rdx = index, 32-byte shadow.
            // result: rax (u8/i64) or xmm0 (f32).
            const int32_t gf = call_frame(32);
            e.sub_reg_imm32(Reg::rsp, gf);
            e.load_reg_mem(Reg::rcx, Reg::rbp, h_off);
            e.load_reg_mem(Reg::rdx, Reg::rbp, idx_off);
            emit_counted_named_native(get_sig->fn_ptr, get_name, "for-each array_get");
            e.add_reg_imm32(Reg::rsp, gf);
            // Store the element into the loop variable's slot. store_slot
            // handles int (normalize_rax + 8-byte mov; scalar slots are 8
            // bytes per local_width_bytes) and f32 (movss_mem_xmm from xmm0).
            store_slot(var_off, elem_ty);
            loops.push_back({latch, end, false, cleanup_scopes.size(), active_try_depth});
            exec_block(fe->body);
            loops.pop_back();
            e.bind(latch);
            e.load_reg_mem(Reg::rax, Reg::rbp, idx_off);
            e.add_reg_imm32(Reg::rax, 1);
            e.store_reg_mem(Reg::rbp, idx_off, Reg::rax);
            emit_budget_check(cost_add(block_cost(fe->body), foreach_elem_cost(*fe)),
                              "budget exceeded at for-each back-edge");
            e.jmp(top);
            e.bind(end);
            return;
        }
        // ---- slice for-each (unchanged) ----
        // The iter is a slice {ptr, len}; x gets the element at each index.
        const Type* iter_ty = fe->iter->ty;
        const Type* elem_ty = iter_ty && iter_ty->elem ? iter_ty->elem.get() : nullptr;
        int32_t esz = value_bytes(elem_ty, ctx.structs);
        if (esz <= 0) esz = 8;
        // Static i64 type for the ptr/len/index slots.
        static const Type i64_ty = make_prim(Prim::I64);
        // Unique names for the for-each internals (a nested for-each would
        // overwrite the outer's locals map entries if they shared names).
        int fe_id = fe_counter++;
        std::string ptr_name = "__fe_ptr$" + std::to_string(fe_id);
        std::string len_name = "__fe_len$" + std::to_string(fe_id);
        std::string idx_name = "__fe_idx$" + std::to_string(fe_id);
        // Alloc frame slots for: ptr, len, index, var.
        int32_t ptr_off = alloc_local(ptr_name, &i64_ty);
        int32_t len_off = alloc_local(len_name, &i64_ty);
        int32_t idx_off = alloc_local(idx_name, &i64_ty);
        // Evaluate the iterable → rax=ptr, rdx=len (the slice ABI). The loop
        // variable is bound only afterwards (shadowing reads the outer name).
        eval(*fe->iter);
        e.store_reg_mem(Reg::rbp, ptr_off, Reg::rax);
        e.mov_reg_reg(Reg::rax, Reg::rdx);
        e.store_reg_mem(Reg::rbp, len_off, Reg::rax);
        int32_t var_off = alloc_local(fe->var, elem_ty ? elem_ty : &i64_ty);
        mov_imm64(Reg::rax, 0);
        e.store_reg_mem(Reg::rbp, idx_off, Reg::rax);
        // The loop.
        Label top = e.alloc_label(), latch = e.alloc_label(), end = e.alloc_label();
        e.bind(top);
        e.load_reg_mem(Reg::rax, Reg::rbp, idx_off);
        e.load_reg_mem(Reg::rdx, Reg::rbp, len_off);
        e.cmp_reg_reg(Reg::rax, Reg::rdx);
        e.jcc(Cond::ge, end);
        // Load element at [ptr + index*esz].
        e.load_reg_mem(Reg::rax, Reg::rbp, ptr_off);   // rax = ptr
        e.load_reg_mem(Reg::rcx, Reg::rbp, idx_off);   // rcx = index
        // Compute element address: rax = ptr + index * esz.
        // For power-of-2 sizes (1,2,4,8), use SIB scaling (lea with scale).
        // For non-power-of-2 sizes (e.g. 12 for a 3-float struct), use imul.
        if (esz == 1 || esz == 2 || esz == 4 || esz == 8) {
            uint8_t scale = 0;
            if (esz == 2) scale = 1; else if (esz == 4) scale = 2; else if (esz == 8) scale = 3;
            e.lea_reg_mem_sib(Reg::rax, Reg::rax, Reg::rcx, scale);
        } else {
            // Non-power-of-2: imul rcx, esz; add rax, rcx
            mov_imm64(Reg::r11, int64_t(esz));
            e.imul_reg_reg(Reg::rcx, Reg::r11);  // rcx = index * esz
            e.add_reg_reg(Reg::rax, Reg::rcx);   // rax = ptr + index*esz
        }
        // Load the element. A scalar of width 1/2/4/8 moves through rax; any
        // other element (struct, slice, lambda, fixed array) is copied by its
        // EXACT size into the loop variable's slot (K3) - never a partial
        // 8-byte copy (a stale slice len) or an over-wide load past the end
        // of the iterated storage.
        const bool scalar_elem = elem_ty && !elem_ty->is_slice && !elem_ty->is_lambda &&
                                 !is_aggregate_ty(elem_ty) &&
                                 (esz == 1 || esz == 2 || esz == 4 || esz == 8);
        if (scalar_elem) {
            e.load_elem_to_rax(Reg::rax, 0, esz, false);
            e.store_rax_elem(Reg::rbp, var_off, esz);
        } else {
            e.mov_reg_reg(Reg::r11, Reg::rax);
            copy_bytes(Reg::rbp, var_off, Reg::r11, 0, esz);
        }
        loops.push_back({latch, end, false, cleanup_scopes.size(), active_try_depth});
        exec_block(fe->body);
        loops.pop_back();
        e.bind(latch);
        e.load_reg_mem(Reg::rax, Reg::rbp, idx_off);
        e.add_reg_imm32(Reg::rax, 1);
        e.store_reg_mem(Reg::rbp, idx_off, Reg::rax);
        emit_budget_check(cost_add(block_cost(fe->body), foreach_elem_cost(*fe)),
                          "budget exceeded at for-each back-edge");
        e.jmp(top);
        e.bind(end);
        return;
    }
    if (auto* fs = ast_as<const ForStmt*>(&s)) {
        // for (init; cond; step) { body } desugars to:
        //   init; L_cond: if(!cond) goto L_end; body; L_step: step; goto L_cond; L_end:
        // continue -> L_step (runs step, THEN rechecks cond) - not L_cond directly,
        // or `continue` would skip the step (a real, easy-to-get-wrong bug).
        auto saved_locals = locals;
        auto saved_types = local_types;
        if (fs->init) exec_stmt(*fs->init);
        Label cond_top = e.alloc_label();
        Label step_l = e.alloc_label();
        Label end_l = e.alloc_label();
        e.bind(cond_top);
        if (fs->cond) {
            eval_flushed(*fs->cond);
            e.cmp_reg_imm32(Reg::rax, 0);
            e.jcc(Cond::e, end_l);
        }
        // Item E ("hot local pinning"): candidate search over the loop body,
        // but kept active THROUGH the step clause too (a for-loop's own
        // counter update is almost always there, e.g. `i = i + 1`) - only
        // cleared right before the exit label. Same "outer loop already
        // holds the single pin slot" nesting rule as WhileStmt above.
        bool set_pin_here = false;
        if (!active_pin) {
            auto pin_name = find_pin_candidate(fs->body);
            if (pin_name) {
                // pin-entry: reload once per iteration, right after the
                // per-iteration cond check - same reasoning as WhileStmt
                // above. Stays active through the step clause below too.
                e.load_reg_mem(Reg::rbx, Reg::rbp, locals[*pin_name]);
                active_pin = PinState{*pin_name, locals[*pin_name], Reg::rbx};
                set_pin_here = true;
            }
        }
        loops.push_back({step_l, end_l, false, cleanup_scopes.size(), active_try_depth});
        exec_block(fs->body);
        loops.pop_back();
        e.bind(step_l);
        if (fs->step) eval_flushed(*fs->step);
        // F109 (x86 side): cond + step run every iteration; charge them too.
        emit_budget_check(loop_latch_cost(fs->body, fs->cond.get(), fs->step.get()),
                          "budget exceeded at loop back-edge");
        e.jmp(cond_top);
        e.bind(end_l);
        if (set_pin_here) active_pin.reset();
        locals = std::move(saved_locals);
        local_types = std::move(saved_types);
        return;
    }
    if (auto* sw = ast_as<const SwitchStmt*>(&s)) {
        // Dispatch prologue: compare the subject against each case constant
        // in order, jump to the first match (or default, or past everything).
        // Case BODIES are then emitted back to back with NO jump inserted
        // between them, so execution falls through from one case into the
        // next exactly like C's switch unless a `break` (or `return`) exits
        // early - correctness-first, matching this tree-walker's style
        // (no jump-table optimization).
        eval(*sw->subject);
        // Win64 r10 is volatile, unlike the old r13 scratch.  Sema permits
        // only IntLit/BoolLit case values; their eval paths are immediate
        // loads into rax and cannot clobber r10, so the subject remains live
        // across the complete compare chain without a nonvolatile save.
        e.mov_reg_reg(Reg::r10, Reg::rax);
        std::vector<Label> case_labels;
        for (size_t i = 0; i < sw->cases.size(); ++i) case_labels.push_back(e.alloc_label());
        Label end_label = e.alloc_label();
        int default_idx = -1;
        for (size_t i = 0; i < sw->cases.size(); ++i) {
            if (sw->cases[i].is_default) { default_idx = int(i); continue; }
            if (sw->cases[i].value_hi || !sw->cases[i].alts.empty()) {
                // GA-LANG-07 stage 2: several values / inclusive ranges in one case
                const SwitchCase& c = sw->cases[i];
                const bool uns = sw->subject->ty && sw->subject->ty->is_uint();
                const size_t n = 1 + c.alts.size();
                for (size_t k = 0; k < n; ++k) {
                    const Expr& lo = k == 0 ? *c.value : *c.alts[k - 1].lo;
                    const Expr* hi = k == 0 ? c.value_hi.get() : c.alts[k - 1].hi.get();
                    eval(lo);
                    e.cmp_reg_reg(Reg::r10, Reg::rax);
                    if (!hi) { e.jcc(Cond::e, case_labels[i]); continue; }
                    Label skip = e.alloc_label();
                    e.jcc(uns ? Cond::b : Cond::l, skip);
                    eval(*hi);
                    e.cmp_reg_reg(Reg::r10, Reg::rax);
                    e.jcc(uns ? Cond::be : Cond::le, case_labels[i]);
                    e.bind(skip);
                }
                continue;
            }
            eval(*sw->cases[i].value);
            e.cmp_reg_reg(Reg::r10, Reg::rax);
            e.jcc(Cond::e, case_labels[i]);
        }
        e.jmp(default_idx >= 0 ? case_labels[size_t(default_idx)] : end_label);
        for (size_t i = 0; i < sw->cases.size(); ++i) {
            e.bind(case_labels[i]);
            loops.push_back({Label{0}, end_label, true, cleanup_scopes.size(), active_try_depth}); // continue skips switch frames
            exec_block(sw->cases[i].body);
            loops.pop_back();
        }
        e.bind(end_label);
        return;
    }
    if (auto* ms = ast_as<const MatchStmt*>(&s)) {
        // match (expr) { pattern => body, ... _ => default }
        // Two forms: (1) literal patterns on int/bool subject (existing),
        // (2) struct destructure patterns on a struct subject (Tier 1).
        bool has_struct_pat = false;
        for (auto& arm : ms->arms) if (arm.has_struct_pat) { has_struct_pat = true; break; }
        const bool is_payload_match = ms->subject && ms->subject->ty &&
            is_registered_struct_ty(ms->subject->ty) &&
            ctx.structs->at(ms->subject->ty->struct_name).is_payload_enum;
        if (has_struct_pat || is_payload_match) {
            // Tier 1 struct destructure / GA-LANG-13 payload enum match.
            // The subject must be a local struct variable. Get its frame offset.
            int32_t subj_off = 0; const Type* subj_ty = nullptr;
            if (!local_value_offset(*ms->subject, subj_off, subj_ty) || !is_registered_struct_ty(subj_ty)) {
                // Any other struct-valued subject (global, element, field of
                // a global, struct-returning call): materialize it once into
                // a frame temp (exact size) and match against the copy.
                subj_ty = ms->subject->ty;
                if (!is_registered_struct_ty(subj_ty)) cg_fail("match struct subject is not a struct");
                subj_off = materialize_aggregate(*ms->subject, subj_ty);
            }
            const auto& layout = ctx.structs->at(subj_ty->struct_name);
            auto resolve_pat_field = [&](const MatchArm& arm, const std::string& fname,
                                         const Type*& out_ty, int32_t& out_off) -> bool {
                if (layout.is_payload_enum) {
                    const PayloadVariantLayout* vl = layout.find_variant(arm.struct_pat.struct_name);
                    if (!vl) return false;
                    const PayloadVariantFieldLayout* vf = vl->find_field(fname);
                    if (!vf) return false;
                    out_ty = vf->ty;
                    out_off = subj_off + layout.payload_off + vf->rel_offset;
                    return true;
                }
                auto fit = layout.fields.find(fname);
                if (fit == layout.fields.end()) return false;
                out_ty = fit->second.ty;
                out_off = subj_off + fit->second.offset;
                return true;
            };
            std::vector<Label> arm_labels;
            for (size_t i = 0; i < ms->arms.size(); ++i) arm_labels.push_back(e.alloc_label());
            Label end_label = e.alloc_label();
            int wildcard_idx = -1;
            // Capture slots per arm, allocated + copied ONCE (before the
            // guard when the arm has one, so the guard sees the captures
            // exactly like thin_lower; at body entry otherwise). The body
            // rebinds the names to the same slots without re-copying.
            struct ArmCapture { std::string name; int32_t off; const Type* ty; };
            std::vector<std::vector<ArmCapture>> arm_caps(ms->arms.size());
            std::vector<bool> arm_caps_bound(ms->arms.size(), false);
            auto bind_arm_captures = [&](size_t ai) {
                if (!arm_caps_bound[ai]) {
                    for (auto& spf : ms->arms[ai].struct_pat.fields) {
                        if (spf.literal) continue;  // capture-only
                        const Type* ct = nullptr;
                        int32_t foff = 0;
                        if (!resolve_pat_field(ms->arms[ai], spf.name, ct, foff)) continue;
                        const int32_t cap_off = alloc_local(spf.name, ct);
                        if (ct && !ct->is_slice && !ct->is_lambda && !is_aggregate_ty(ct) &&
                            !ct->is_float() && value_bytes(ct, ctx.structs) < 8) {
                            // A narrow scalar capture fills its whole 8-byte
                            // slot (zero/sign-extended), like every other
                            // scalar local: a bare 1-byte copy left 7 stale
                            // bytes that a bool read (no narrowing) saw.
                            e.load_elem_to_rax(Reg::rbp, foff, value_bytes(ct, ctx.structs), is_signed_prim(ct));
                            e.store_reg_mem(Reg::rbp, cap_off, Reg::rax);
                        } else {
                            copy_bytes(Reg::rbp, cap_off, Reg::rbp, foff, value_bytes(ct, ctx.structs));
                        }
                        arm_caps[ai].push_back({spf.name, cap_off, ct});
                    }
                    arm_caps_bound[ai] = true;
                    return;
                }
                for (const auto& c : arm_caps[ai]) { locals[c.name] = c.off; local_types[c.name] = c.ty; }
            };
            // For each arm: compare tag (payload enum) + literal-matched fields + eval guard.
            for (size_t i = 0; i < ms->arms.size(); ++i) {
                if (ms->arms[i].is_wildcard) { wildcard_idx = int(i); continue; }
                if (!ms->arms[i].has_struct_pat) continue;  // mixed literal+struct not supported in v1
                // Compare tag (if payload enum) + ALL literal-matched fields. Per-arm fail label:
                // if any mismatches, jump to the next arm's check.
                Label fail_label = e.alloc_label();
                if (layout.is_payload_enum) {
                    const PayloadVariantLayout* vl = layout.find_variant(ms->arms[i].struct_pat.struct_name);
                    if (!vl) cg_fail("unknown payload enum variant in match");
                    const Type* tag_ty = layout.fields.at("__tag").ty;
                    e.load_elem_to_rax(Reg::rbp, subj_off, layout.tag_size, is_signed_prim(tag_ty));
                    mov_imm64(Reg::r10, vl->tag);
                    e.cmp_reg_reg(Reg::rax, Reg::r10);
                    e.jcc(Cond::ne, fail_label);
                }
                for (auto& spf : ms->arms[i].struct_pat.fields) {
                    if (!spf.literal) continue;  // capture-only, no comparison
                    const Type* ft = nullptr;
                    int32_t foff = 0;
                    if (!resolve_pat_field(ms->arms[i], spf.name, ft, foff)) continue;
                    if (ft && ft->is_float()) {
                        // IEEE compare (F177 x86 side): -0.0 matches 0.0 and
                        // a NaN field never matches (unordered -> PF=1). The
                        // pattern is evaluated with the field parked on the
                        // stack, so a call in the pattern cannot clobber it.
                        const bool f64 = ft->prim == Prim::F64;
                        e.sub_reg_imm32(Reg::rsp, 16);
                        if (f64) { e.movsd_xmm_mem(Xmm::xmm0, Reg::rbp, foff); e.movsd_mem_xmm(Reg::rsp, 0, Xmm::xmm0); }
                        else     { e.movss_xmm_mem(Xmm::xmm0, Reg::rbp, foff); e.movss_mem_xmm(Reg::rsp, 0, Xmm::xmm0); }
                        eval(*spf.literal);                    // xmm0 = pattern
                        if (f64) e.movsd_xmm_mem(Xmm::xmm1, Reg::rsp, 0); else e.movss_xmm_mem(Xmm::xmm1, Reg::rsp, 0);
                        e.add_reg_imm32(Reg::rsp, 16);
                        if (f64) e.ucomisd_xmm(Xmm::xmm1, Xmm::xmm0); else e.ucomiss_xmm(Xmm::xmm1, Xmm::xmm0);
                        e.jcc(Cond::ne, fail_label);           // ZF=0 -> different
                        e.jcc(static_cast<Cond>(0xA), fail_label);  // jp: unordered (NaN) -> fail
                        continue;
                    }
                    if (!ft || ft->is_slice || ft->is_lambda || is_aggregate_ty(ft))
                        cg_fail("unsupported struct-pattern field type");
                    // Integer / bool field at its exact width, parked on the
                    // stack across the pattern evaluation.
                    {
                        const int32_t fw = value_bytes(ft, ctx.structs);
                        e.load_elem_to_rax(Reg::rbp, foff, fw, is_signed_prim(ft));
                        e.sub_reg_imm32(Reg::rsp, 16);
                        e.store_reg_mem(Reg::rsp, 0, Reg::rax);
                        eval(*spf.literal);                    // rax = pattern
                        normalize_rax(ft);
                        e.load_reg_mem(Reg::r10, Reg::rsp, 0);
                        e.add_reg_imm32(Reg::rsp, 16);
                        e.cmp_reg_reg(Reg::r10, Reg::rax);
                        e.jcc(Cond::ne, fail_label);  // mismatch -> fail this arm
                    }
                }
                // Guard check (if present): eval the guard, fail if false.
                // The arm's captures are bound (scoped to the guard) first.
                if (ms->arms[i].guard) {
                    NameScope guard_scope(*this);
                    bind_arm_captures(i);
                    eval(*ms->arms[i].guard);
                    e.cmp_reg_imm32(Reg::rax, 0);
                    e.jcc(Cond::e, fail_label);  // guard false -> fail
                }
                // All fields matched (+ guard true): jump to the arm body.
                e.jmp(arm_labels[i]);
                e.bind(fail_label);
            }
            emit_match_default(*ms, wildcard_idx, arm_labels, end_label);  // RC32: `_` guard honoured
            for (size_t i = 0; i < ms->arms.size(); ++i) {
                e.bind(arm_labels[i]);
                // Captures are scoped to this arm: they must not leak into a
                // later arm or past the match.
                NameScope arm_scope(*this);
                // Bind captured fields as locals (a frame slot holding a copy
                // of the subject's field; already copied if the arm has a
                // guard).
                if (ms->arms[i].has_struct_pat) bind_arm_captures(i);
                loops.push_back({Label{0}, end_label, true, cleanup_scopes.size(), active_try_depth});
                exec_block(ms->arms[i].body);
                loops.pop_back();
                e.jmp(end_label);
            }
            e.bind(end_label);
            return;
        }
        // Literal-pattern match (existing path). The subject is parked in a
        // frame slot (not a volatile register) so no pattern evaluation can
        // replace it; a float subject compares IEEE-correctly.
        const Type* subj_t = ms->subject->ty;
        const bool subj_float = subj_t && subj_t->is_float();
        const bool subj_f64 = subj_float && subj_t->prim == Prim::F64;
        if (subj_t && (subj_t->is_slice || subj_t->is_lambda || is_aggregate_ty(subj_t)))
            cg_fail("unsupported literal-match subject type");
        const int32_t subj_slot = alloc_local("__match$" + std::to_string(temp_counter++), &type_i64());
        eval(*ms->subject);
        if (subj_float) { if (subj_f64) e.movsd_mem_xmm(Reg::rbp, subj_slot, Xmm::xmm0); else e.movss_mem_xmm(Reg::rbp, subj_slot, Xmm::xmm0); }
        else e.store_reg_mem(Reg::rbp, subj_slot, Reg::rax);
        std::vector<Label> arm_labels;
        for (size_t i = 0; i < ms->arms.size(); ++i) arm_labels.push_back(e.alloc_label());
        Label end_label = e.alloc_label();
        int wildcard_idx = -1;
        for (size_t i = 0; i < ms->arms.size(); ++i) {
            if (ms->arms[i].is_wildcard) { wildcard_idx = int(i); continue; }
            if (ms->arms[i].pattern_hi || !ms->arms[i].alts.empty()) {
                // GA-LANG-07 stage 2: several values / inclusive ranges in one arm
                const MatchArm& arm = ms->arms[i];
                const bool uns = subj_t && subj_t->is_uint();
                Label next = e.alloc_label();
                Label hit = arm.guard ? e.alloc_label() : arm_labels[i];
                const size_t n = 1 + arm.alts.size();
                for (size_t k = 0; k < n; ++k) {
                    const Expr& lo = k == 0 ? *arm.pattern : *arm.alts[k - 1].lo;
                    const Expr* hi = k == 0 ? arm.pattern_hi.get() : arm.alts[k - 1].hi.get();
                    eval(lo);
                    e.load_reg_mem(Reg::r10, Reg::rbp, subj_slot);
                    e.cmp_reg_reg(Reg::r10, Reg::rax);
                    if (!hi) { e.jcc(Cond::e, hit); continue; }
                    Label skip = e.alloc_label();
                    e.jcc(uns ? Cond::b : Cond::l, skip);          // subject < lo
                    eval(*hi);
                    e.load_reg_mem(Reg::r10, Reg::rbp, subj_slot);
                    e.cmp_reg_reg(Reg::r10, Reg::rax);
                    e.jcc(uns ? Cond::be : Cond::le, hit);         // subject <= hi
                    e.bind(skip);
                }
                e.jmp(next);
                if (arm.guard) {
                    e.bind(hit);
                    eval(*arm.guard);
                    e.cmp_reg_imm32(Reg::rax, 0);
                    e.jcc(Cond::e, next);
                    e.jmp(arm_labels[i]);
                }
                e.bind(next);
                continue;
            }
            eval(*ms->arms[i].pattern);
            // RC32: a guarded literal arm (`3 if c => ...`) is taken only when
            // the pattern matches AND the guard is true; otherwise the next
            // arm's compare runs (the guard used to be ignored, so the arm
            // was taken whenever the pattern matched).
            const bool guarded = ms->arms[i].guard != nullptr;
            Label next = e.alloc_label();
            if (subj_float) {
                if (subj_f64) { e.movsd_xmm_mem(Xmm::xmm1, Reg::rbp, subj_slot); e.ucomisd_xmm(Xmm::xmm1, Xmm::xmm0); }
                else          { e.movss_xmm_mem(Xmm::xmm1, Reg::rbp, subj_slot); e.ucomiss_xmm(Xmm::xmm1, Xmm::xmm0); }
                e.jcc(static_cast<Cond>(0xA), next);   // jp: unordered never matches
                if (guarded) e.jcc(Cond::ne, next);
                else         e.jcc(Cond::e, arm_labels[i]);
            } else {
                e.load_reg_mem(Reg::r10, Reg::rbp, subj_slot);
                e.cmp_reg_reg(Reg::r10, Reg::rax);
                if (guarded) e.jcc(Cond::ne, next);
                else         e.jcc(Cond::e, arm_labels[i]);
            }
            if (guarded) {
                eval(*ms->arms[i].guard);
                e.cmp_reg_imm32(Reg::rax, 0);
                e.jcc(Cond::e, next);                  // guard false -> next arm
                e.jmp(arm_labels[i]);
            }
            e.bind(next);
        }
        emit_match_default(*ms, wildcard_idx, arm_labels, end_label);  // RC32: `_` guard honoured
        for (size_t i = 0; i < ms->arms.size(); ++i) {
            e.bind(arm_labels[i]);
            loops.push_back({Label{0}, end_label, true, cleanup_scopes.size(), active_try_depth});
            exec_block(ms->arms[i].body);
            loops.pop_back();
            e.jmp(end_label);  // no fallthrough — each arm jumps to end
        }
        e.bind(end_label);
        return;
    }
    if (auto* bs = ast_as<const BlockStmt*>(&s)) { exec_block(bs->block); return; }
    // Tier 4: try { ... } catch (name) { ... } — in-language exceptions.
    // Emits an inline setjmp (save callee-saved regs + rsp + catch-entry rip
    // into context_t::catch_bufs[catch_depth]), increments catch_depth, runs
    // the try body, then on normal completion decrements catch_depth and jumps
    // past the catch. A throw (see ThrowStmt below) restores the saved state
    // + longjmps to the catch-entry rip, which lands here at the catch label.
    // The catch block reads context_t::thrown_value and binds it to catch_name.
    //
    // The save buffer is 8 × int64_t: [rbx, rbp, r12, r13, r14, r15, rsp, rip].
    // We control both the save (here) and the restore (ThrowStmt), so no libc
    // jmp_buf format dependency. catch_saved_call_depths[depth] snapshots
    // call_depth at try-entry so a cross-frame throw restores the catching
    // frame's call_depth (the abandoned frames' depth incs are discarded).
    //
    // Only emitted when ctx.use_context_reg (the B1 per-context model) — the
    // catch stack lives in context_t, so the JIT'd code must access it via r14.
    // Without a context register, try/catch falls back to a trap (the host
    // didn't opt into the context-register model, so in-language exceptions
    // are unavailable — a clear, loud failure, not a silent miscompile).
    if (auto* tc = ast_as<const TryCatchStmt*>(&s)) {
        if (!ctx.use_context_reg) {
            emit_trap(int(TrapReason::IllegalInstruction),
                      "try/catch requires a context register (use_context_reg)");
            return;
        }
        Label catch_label = e.alloc_label();
        Label end_label   = e.alloc_label();

        emit_try_push(catch_label);
        const size_t try_gc_mark = stmt_gc_roots.size();

        // --- normal path: run the try body ---
        ++active_try_depth;
        handler_marks.push_back(cleanup_scopes.size());
        exec_block(tc->try_body);
        handler_marks.pop_back();
        --active_try_depth;

        // --- normal try completion: pop the catch handler + jump past catch ---
        emit_try_pop();
        e.jmp(end_label);

        // --- catch entry: a throw longjmps here with registers restored ---
        e.bind(catch_label);
        // On entry here: rbx/rbp/r12-r15/rsp are restored to the try-entry
        // state, call_depth is restored (by the throw), and thrown_value has
        // the thrown i64. Bind thrown_value to the catch variable's frame slot.
        // Precise GC: a cross-frame throw longjmp'd past the abandoned inner
        // frames WITHOUT running their epilogues, so their GcFrameRecords are
        // still linked onto gc_frame_head (and their stack memory is now
        // reclaimed). Restore head to THIS (catching) frame's record, unlinking
        // the stale intermediate records so a subsequent collect does not walk
        // freed frames. rbp is the catching frame's base; the record is at
        // rbp + gc_rec_off. No-op when precise GC is off.
        emit_catch_landing_gc_restore();
        if (gc_active() && gc_map && !gc_root_all.empty()) {
            bool zeroed = false;
            for (int32_t off : gc_root_all) {
                bool live_outer = false;
                for (size_t i = 0; i < try_gc_mark; ++i)
                    if (stmt_gc_roots[i] == off) { live_outer = true; break; }
                if (live_outer) continue;
                if (!zeroed) { mov_imm64(Reg::r11, 0); zeroed = true; }
                e.store_reg_mem(Reg::rbp, off, Reg::r11);
            }
        }
        // The catch_name was declared as an i64 local by sema in the catch
        // block's scope; exec_block will push a scope and the catch_name is
        // the first local. But exec_block uses alloc_local for lets inside
        // the block — the catch_name itself is NOT a let inside catch_body,
        // it's a sema-declared binding. We must alloc the slot HERE (before
        // exec_block) so the catch_name is a real frame slot the catch body
        // can reference via the locals map.
        //
        // The catch block's scope: sema pushed a scope + declared catch_name
        // as i64 before checking catch_body. Codegen mirrors this: alloc the
        // catch_name slot here, then exec_block(catch_body) runs in a scope
        // that includes it. exec_block snapshots/restores locals, so we set
        // up catch_name in `locals` before exec_block and it's visible inside.
        if (tc->catches.size() == 1 && !tc->catches[0].type) {
            const auto& cc = tc->catches[0];
            auto saved_locals = locals;
            auto saved_types = local_types;
            int32_t catch_off = alloc_local(cc.name, &type_i64());
            // load thrown_value into the catch variable's slot
            e.load_reg_mem(Reg::rax, Reg::r14, context_offsets::thrown_value());
            store_rax_to_rbp(*this, catch_off);
            // run the catch body (catch_name is now a visible local)
            exec_block(cc.body);
            locals = std::move(saved_locals);
            local_types = std::move(saved_types);
        } else {
            bool has_catch_all_decl = false;
            bool any_payload_catch = false;
            for (const auto& cc : tc->catches) {
                if (!cc.type) has_catch_all_decl = true;
                else if (is_payload_enum_ty(cc.type.get())) any_payload_catch = true;
            }
            const bool need_payload_slot = any_payload_catch || !has_catch_all_decl;
            auto saved_slot_locals = locals;
            auto saved_slot_types = local_types;
            int32_t val_off = alloc_local("__catch_val$", &type_i64());
            int32_t tag_off = alloc_local("__catch_tag$", &type_i64());
            locals = std::move(saved_slot_locals);
            local_types = std::move(saved_slot_types);
            int32_t payload_off = need_payload_slot
                ? alloc_raw_bytes(8 + context_t::MAX_THROWN_PAYLOAD_BYTES) : 0;
            e.load_reg_mem(Reg::rax, Reg::r14, context_offsets::thrown_value());
            store_rax_to_rbp(*this, val_off);
            e.load_reg_mem(Reg::rax, Reg::r14, context_offsets::thrown_type_id());
            store_rax_to_rbp(*this, tag_off);
            if (payload_off != 0) emit_save_thrown_payload(payload_off);
            bool has_catch_all = false;
            for (const auto& cc : tc->catches) {
                if (!cc.type) {
                    auto saved_locals = locals;
                    auto saved_types = local_types;
                    int32_t catch_off = alloc_local(cc.name, &type_i64());
                    e.load_reg_mem(Reg::rax, Reg::rbp, val_off);
                    store_rax_to_rbp(*this, catch_off);
                    exec_block(cc.body);
                    locals = std::move(saved_locals);
                    local_types = std::move(saved_types);
                    e.jmp(end_label);
                    has_catch_all = true;
                    break;
                }
                Label next_label = e.alloc_label();
                const Type* et = cc.type.get();
                const bool is_payload = is_payload_enum_ty(et);
                const std::string& en = is_payload ? et->struct_name : et->enum_name;
                int32_t want_len = 0;
                if (is_payload) {
                    const StructLayout& layout = ctx.structs->at(et->struct_name);
                    if (layout.size < 0 || layout.size > context_t::MAX_THROWN_PAYLOAD_BYTES)
                        cg_fail("payload enum '" + en + "' exceeds maximum thrown payload size");
                    want_len = layout.size;
                }
                e.load_reg_mem(Reg::rax, Reg::rbp, tag_off);
                mov_imm64(Reg::r11, enum_error_tag(en));
                e.cmp_reg_reg(Reg::rax, Reg::r11);
                e.jcc(Cond::ne, next_label);
                if (payload_off != 0) {
                    e.load_reg_mem(Reg::rax, Reg::rbp, payload_off);
                    e.cmp_reg_imm32(Reg::rax, want_len);
                    e.jcc(Cond::ne, next_label);
                }
                {
                    auto saved_locals = locals;
                    auto saved_types = local_types;
                    int32_t catch_off = alloc_local(cc.name, et);
                    if (is_payload) {
                        copy_bytes(Reg::rbp, catch_off, Reg::rbp, payload_off + 8, want_len);
                    } else {
                        e.load_reg_mem(Reg::rax, Reg::rbp, val_off);
                        store_rax_to_rbp(*this, catch_off);
                    }
                    exec_block(cc.body);
                    locals = std::move(saved_locals);
                    local_types = std::move(saved_types);
                }
                e.jmp(end_label);
                e.bind(next_label);
            }
            if (!has_catch_all) {
                const size_t mark = handler_marks.empty() ? 0 : handler_marks.back();
                if (scopes_have_sites_from(mark)) emit_cleanups_to(mark);
                e.load_reg_mem(Reg::rax, Reg::rbp, val_off);
                e.load_reg_mem(Reg::r10, Reg::rbp, tag_off);
                emit_throw_rax(/*has_tag_in_r10=*/true, payload_off, 0);
            }
        }
        e.bind(end_label);
        return;
    }
    // Tier 4: throw expr; — raises an i64 exception that unwinds to the
    // nearest enclosing catch (or to the host if none). Eval the expr, store
    // it in context_t::thrown_value, then: if catch_depth > 0, restore the
    // saved state from catch_bufs[catch_depth-1] and longjmp to the catch
    // entry rip; if catch_depth == 0, trap via UnhandledThrow (the host's
    // trap stub longjmps to the host checkpoint, mirroring runtime_error).
    if (auto* th = ast_as<const ThrowStmt*>(&s)) {
        if (th->assert_trap) {   // GA-LANG-08: a failed assert traps with its own reason and text
            emit_trap(int(TrapReason::AssertFailed), trap_text_of(intern_trap_text(th->assert_detail)).c_str());
            return;
        }
        if (!ctx.use_context_reg) {
            emit_trap(int(TrapReason::IllegalInstruction),
                      "throw requires a context register (use_context_reg)");
            return;
        }
        // GA-LANG-13 Slice 2: throwing a POD payload enum by value.
        if (th->value && th->value->ty && is_payload_enum_ty(th->value->ty)) {
            const Type* vt = th->value->ty;
            const StructLayout& layout = ctx.structs->at(vt->struct_name);
            if (layout.size < 0 || layout.size > context_t::MAX_THROWN_PAYLOAD_BYTES)
                cg_fail("payload enum '" + vt->struct_name + "' exceeds maximum thrown payload size");
            int32_t src_off = 0; const Type* src_ty = nullptr;
            if (!local_value_offset(*th->value, src_off, src_ty)) {
                src_off = materialize_aggregate(*th->value, vt);
            }
            const Type* tag_ty = layout.fields.at("__tag").ty;
            e.load_elem_to_rax(Reg::rbp, src_off, layout.tag_size,
                               tag_ty && tag_ty->is_int() && !tag_ty->is_uint());
            int32_t th_off = src_off;
            int32_t th_len = layout.size;
            const size_t mark = handler_marks.empty() ? 0 : handler_marks.back();
            if (scopes_have_sites_from(mark)) {
                int32_t snap = unwind_payload_slot();
                e.store_reg_mem(Reg::rbp, unwind_slot(), Reg::rax);
                mov_imm64(Reg::rax, layout.size);
                e.store_reg_mem(Reg::rbp, snap, Reg::rax);
                copy_bytes(Reg::rbp, snap + 8, Reg::rbp, src_off, layout.size);
                emit_cleanups_to(mark);
                e.load_reg_mem(Reg::rax, Reg::rbp, unwind_slot());
                th_off = snap;
                th_len = 0;
            }
            mov_imm64(Reg::r10, enum_error_tag(vt->struct_name));
            emit_throw_rax(/*has_tag_in_r10=*/true, th_off, th_len);
            return;
        }
        // eval the throw expression (i64/enum result in rax)
        eval(*th->value);
        int64_t err_tag = 0;
        if (th->value && th->value->ty && !th->value->ty->enum_name.empty())
            err_tag = enum_error_tag(th->value->ty->enum_name);
        // GA-LANG-01: run the pending defers of every scope between here and
        // the innermost in-function handler before leaving (value parked in
        // the hidden frame slot across the cleanup code).
        {
            const size_t mark = handler_marks.empty() ? 0 : handler_marks.back();
            if (scopes_have_sites_from(mark)) {
                e.store_reg_mem(Reg::rbp, unwind_slot(), Reg::rax);
                emit_cleanups_to(mark);
                e.load_reg_mem(Reg::rax, Reg::rbp, unwind_slot());
            }
        }
        if (err_tag != 0) {
            mov_imm64(Reg::r10, err_tag);
            emit_throw_rax(/*has_tag_in_r10=*/true);
        } else {
            emit_throw_rax();
        }
        return;
    }
    // #21 coroutine yield: `yield expr;` suspends the coroutine + hands `expr`
    // to the caller as the next() value. Lowered to a call to the internal
    // native __ember_coro_yield(i64): the native stores the value on the
    // current coroutine + SwitchToFibers back to the caller's fiber; when the
    // caller resumes the coroutine (coroutine_next -> SwitchToFiber to this
    // coro's fiber), __ember_coro_yield returns + the fn continues after this
    // statement. No JIT'd context-switch code — the fiber switch is entirely
    // inside the native, so this is just a single-i64-arg native call.
    //
    // Sema guarantees the enclosing fn is a coroutine (is_coroutine) + the
    // yield value's type matches coroutine_yield_type (i64 for v1). A void
    // yield (`yield;`) passes 0. The native's return (i64) is ignored — the
    // value is stashed on the coroutine, not returned through rax.
    if (auto* ys = ast_as<const YieldStmt*>(&s)) {
        // Eval the yield value into rax (i64). For a void yield, pass 0.
        if (ys->value) {
            eval(*ys->value);  // result in rax (int) / xmm0 (float) — v1 is i64
        } else {
            mov_imm64(Reg::rax, 0);
        }
        // Set up the call to __ember_coro_yield with the value in rcx (the
        // Win64 first-arg register). Keep rsp 16-aligned: at this point rsp is
        // 16-aligned (the frame is round16-aligned after the prologue), so a
        // plain `sub rsp, 32` reserves the mandatory Win64 shadow space AND
        // preserves alignment (32 is a multiple of 16). Stash the value in
        // [rsp] across the depth check (emit_depth_check clobbers rax/eax in
        // the context-register path — it loads max_call_depth into eax — so
        // the value must not live in rax across it; rcx is NOT clobbered by
        // the depth check, so moving it to rcx first is also safe).
        const int32_t yf = call_frame(32);
        e.sub_reg_imm32(Reg::rsp, yf);          // shadow space (parity-aware)
        e.mov_reg_reg(Reg::rcx, Reg::rax);      // arg 0 = yield value
        // Look up the native binding (sema registered __ember_coro_yield via
        // ext_coroutine::register_natives). emit_counted_named_native emits
        // the depth check + `mov rax, native_ptr; call rax` + depth leave.
        const NativeSig* ysig = native_named("__ember_coro_yield");
        if (ysig && ysig->fn_ptr) {
            emit_counted_named_native(ysig->fn_ptr, "__ember_coro_yield",
                                      "coroutine yield");
        } else {
            // No binding registered (the host did not call
            // ext_coroutine::register_natives) -> trap loudly. A silent no-op
            // would miscompile (yield drops the value + continues without
            // suspending). This is a host-setup error, not a script error.
            emit_trap(int(TrapReason::IllegalInstruction),
                      "yield requires the coroutine extension to be registered");
        }
        e.add_reg_imm32(Reg::rsp, yf);          // reclaim shadow space
        // __ember_coro_yield returned (the coroutine was resumed). Continue
        // to the next statement — the fn's frame is intact on the coro stack.
        return;
    }
    if (ast_as<const BreakStmt*>(&s)) {
        if (!loops.empty()) {
            emit_cleanups_to(loops.back().cleanup_depth);
            emit_catch_unwind_to(loops.back().catch_depth);
            e.jmp(loops.back().brk);
        }
        return;
    }
    if (ast_as<const ContinueStmt*>(&s)) {
        // skip past any enclosing switch frame(s) - continue always targets
        // the nearest real loop, never a switch (which is break-only).
        for (int i = int(loops.size()) - 1; i >= 0; --i) {
            if (!loops[size_t(i)].is_switch) {
                emit_cleanups_to(loops[size_t(i)].cleanup_depth);
                emit_catch_unwind_to(loops[size_t(i)].catch_depth);
                e.jmp(loops[size_t(i)].cont);
                break;
            }
        }
        return;
    }
    // Defensive: any statement type not handled above (a future node, or a
    // ForEachStmt/MatchStmt that escaped the IR-backend pre-scan on the
    // tree-walker path) must NOT silently compile to nothing. Previously
    // exec_stmt fell off the end emitting no instructions for the stmt,
    // producing wrong runtime behavior with zero diagnostic. Trap so a
    // miscompile is loud, not silent. (ForEachStmt/MatchStmt ARE handled
    // above; this catches anything genuinely unhandled.)
    emit_trap(int(TrapReason::IllegalInstruction),
              "internal: unhandled statement node reached codegen exec_stmt()");
}

// v0.4/M4 instruction-budget cost estimator (docs/spec/SAFETY_AND_SANDBOX.md §3).
// Reach-aware recursive cost: counts statements PLUS the emitted work they
// reach - expression nodes (each lowered operand emits real instructions),
// native-call setup + arg marshalling, aggregate byte copies, switch compare
// chains, and for init/step. Trusted native BODY execution time is explicitly
// OUTSIDE the unit (a single nap() returning under budget is intended, not a
// counter-example): only the JIT call-site setup is charged. Saturating
// arithmetic keeps arbitrarily large legal ASTs encodable as the positive
// imm32 consumed by emit_budget_check (never truncate/wrap negative).
static int64_t cost_add(int64_t a, int64_t b) {
    const int64_t cap = std::numeric_limits<int32_t>::max();
    return a >= cap - b ? cap : a + b;
}
// Charge for a struct/array copy of N bytes: proportional to N (one emitted
// load/store chunk per 8 bytes), floored at 1 so a 1-byte copy still charges.
// Slices are always a 2-word {ptr,len} copy regardless of element count.
static int64_t aggregate_copy_cost(const Type* t, const StructLayoutTable* structs) {
    if (!t) return 1;
    if (t->is_slice) return 2;
    int32_t bytes = CG::value_bytes(t, structs);
    int64_t n = (int64_t(bytes) + 7) / 8;
    return n < 1 ? 1 : n;
}
int64_t CG::block_cost(const Block& b) {
    safety::DepthGuard guard(cg_depth, MAX_COMPILE_DEPTH, "codegen::block_cost");
    int64_t n = 0;
    for (auto& s : b.stmts) n = cost_add(n, cost_add(1, stmt_cost(*s)));
    return n < 1 ? 1 : n;  // floor at 1: empty functions/loops still charge
}
// Count AST expression nodes plus native-call setup + arg marshalling. Each
// node ~one lowered instruction; each CallExpr site adds setup+call (+2) plus
// one per marshalled arg; aggregate by-value args add their byte-copy cost.
// RC21(a): the whole model is a mechanical mirror of ThinLowerer's
// expr_cost / stmt_cost (thin_lower.cpp), so a script is metered the same on
// the x86 tree-walker as on ARM64 / x86 IR / WASM. Every by-value struct /
// fixed-array typed node is charged its copy size (1 unit per 8 bytes): the
// tree-walker copies such values in full too (materialize_into /
// copy_bytes), so a loop moving 120 KB per iteration is not charged a couple
// of units. The one exception (GA-PERF-07) is the base of an index, a field
// access or a view when it is a place: it is addressed, not copied (see
// CG::base_cost).
int64_t CG::expr_cost(const Expr& ex) {
    int64_t n = expr_cost_node(ex);
    if (is_aggregate_ty(ex.ty)) n = cost_add(n, aggregate_copy_cost(ex.ty, ctx.structs));
    return n;
}
// GA-PERF-07: the base of an index, a field access or a view is only
// addressed, not copied, when it is a place (a chain of Ident, DerefExpr,
// FieldExpr and IndexExpr), so it is charged for its own nodes alone. A base
// that is a call, a ternary, a literal or a cast is materialised into a temp
// and is still charged as a copy. An Ident that names a lambda capture is
// copied out of the environment at each use: also a copy. Mirror of
// ThinLowerer::base_cost (thin_lower.cpp); keep the two identical.
int64_t CG::base_cost(const Expr& b) {
    bool place = false;
    if (auto* id = ast_as<const Ident*>(&b))
        place = !(compiling_lambda && lambda_captures.count(id->name));
    else
        place = ast_as<const DerefExpr*>(&b) || ast_as<const FieldExpr*>(&b) ||
                ast_as<const IndexExpr*>(&b);
    return place ? expr_cost_node(b) : expr_cost(b);
}
int64_t CG::foreach_elem_cost(const ForEachStmt& fe) {
    if (fe.array_elem_ty) return 1;
    const Type* it = fe.iter ? fe.iter->ty : nullptr;
    const Type* et = (it && it->elem) ? it->elem.get() : nullptr;
    return is_aggregate_ty(et) ? cost_add(1, aggregate_copy_cost(et, ctx.structs)) : 1;
}
int64_t CG::expr_cost_node(const Expr& ex) {
    safety::DepthGuard guard(cg_depth, MAX_COMPILE_DEPTH, "codegen::expr_cost");
    if (auto* li = ast_as<const IntLit*>(&ex))    { (void)li; return 1; }
    if (ast_as<const FloatLit*>(&ex))             return 1;
    if (ast_as<const BoolLit*>(&ex))              return 1;
    // A literal is copied (decrypted) into a frame buffer per use (R12).
    if (auto* sl = ast_as<const StringLit*>(&ex))
        return cost_add(1, sl->baked_len > 0 ? sl->baked_len / 8 : 0);
    if (ast_as<const Ident*>(&ex))               return 1;
    if (ast_as<const FnHandleExpr*>(&ex))         return 1;
    if (ast_as<const SizeofExpr*>(&ex))          return 1;
    if (ast_as<const OffsetofExpr*>(&ex))        return 1;
    if (ast_as<const EnumAccessExpr*>(&ex))      return 1;
    if (auto* b = ast_as<const BinExpr*>(&ex)) {
        int64_t n = 1;  // the binop itself
        n = cost_add(n, expr_cost(*b->lhs));
        n = cost_add(n, expr_cost(*b->rhs));
        if (b->is_overload) n = cost_add(n, 2);  // overload dispatch = native call site
        return n;
    }
    if (auto* u = ast_as<const UnaryExpr*>(&ex))
        return cost_add(1, expr_cost(*u->operand));
    if (auto* c = ast_as<const CastExpr*>(&ex))
        return cost_add(1, expr_cost(*c->operand));
    if (auto* t = ast_as<const TernaryExpr*>(&ex))
        return cost_add(cost_add(cost_add(1, expr_cost(*t->cond)), expr_cost(*t->then_e)), expr_cost(*t->else_e));
    if (auto* a = ast_as<const AssignExpr*>(&ex)) {
        int64_t n = cost_add(1, expr_cost(*a->value));
        if (a->target) n = cost_add(n, expr_cost(*a->target));
        return n;
    }
    if (auto* ix = ast_as<const IndexExpr*>(&ex))
        return cost_add(cost_add(1, base_cost(*ix->base)), expr_cost(*ix->index));
    if (auto* fx = ast_as<const FieldExpr*>(&ex))
        return cost_add(1, base_cost(*fx->base));
    if (auto* v = ast_as<const ViewExpr*>(&ex))
        return cost_add(cost_add(cost_add(1, base_cost(*v->base)), v->lo ? expr_cost(*v->lo) : 0), v->hi ? expr_cost(*v->hi) : 0);
    if (auto* sl = ast_as<const StructLit*>(&ex)) {
        int64_t n = 1;
        for (auto& kv : sl->fields) n = cost_add(n, expr_cost(*kv.second));
        return n;
    }
    if (auto* c = ast_as<const CallExpr*>(&ex)) {
        // Call-site setup + the call itself (+2), plus one per marshalled arg,
        // plus aggregate byte-copy cost for any by-value struct/array arg.
        int64_t n = 2;
        if (c->receiver) n = cost_add(n, expr_cost(*c->receiver));
        for (auto& a : c->args) {
            n = cost_add(n, expr_cost(*a));
            n = cost_add(n, 1);  // arg marshalling
            if (a) n = cost_add(n, aggregate_copy_cost(a->ty, ctx.structs));
        }
        if (c->indirect_target) n = cost_add(n, expr_cost(*c->indirect_target));
        if (c->lambda_target) n = cost_add(n, expr_cost(*c->lambda_target));
        return n;
    }
    if (auto* al = ast_as<const ArrayLit*>(&ex)) {
        int64_t n = 1;
        for (auto& el : al->elements) if (el) n = cost_add(n, expr_cost(*el));
        return n;
    }
    return 1;  // unknown leaf expression
}
int64_t CG::stmt_cost(const Stmt& s) {
    safety::DepthGuard guard(cg_depth, MAX_COMPILE_DEPTH, "codegen::stmt_cost");
    // static_assert produces no code, so it costs zero (a passing
    // compile-time check adds nothing to the instruction budget).
    if (ast_as<const StaticAssertStmt*>(&s)) return 0;
    if (auto* bs = ast_as<const BlockStmt*>(&s))  return block_cost(bs->block);
    if (auto* is = ast_as<const IfStmt*>(&s))
        return cost_add(cost_add(1, is->cond ? expr_cost(*is->cond) : 0),
                        cost_add(block_cost(is->then_b), is->has_else ? block_cost(is->else_b) : 0));
    if (auto* ws = ast_as<const WhileStmt*>(&s))
        return cost_add(cost_add(1, ws->cond ? expr_cost(*ws->cond) : 0), block_cost(ws->body));
    if (auto* fs = ast_as<const ForStmt*>(&s)) {
        int64_t n = cost_add(1, block_cost(fs->body));
        if (fs->cond) n = cost_add(n, expr_cost(*fs->cond));
        if (fs->step)  n = cost_add(n, expr_cost(*fs->step));
        if (fs->init)  n = cost_add(n, stmt_cost(*fs->init));
        return n;
    }
    if (auto* ds = ast_as<const DoWhileStmt*>(&s))
        return cost_add(cost_add(1, ds->cond ? expr_cost(*ds->cond) : 0), block_cost(ds->body));
    if (auto* fe = ast_as<const ForEachStmt*>(&s))
        return cost_add(cost_add(cost_add(1, fe->iter ? expr_cost(*fe->iter) : 0), 1),
                        cost_add(block_cost(fe->body), foreach_elem_cost(*fe)));
    if (auto* sw = ast_as<const SwitchStmt*>(&s)) {
        // subject eval + one compare per case + each case body.
        int64_t n = sw->subject ? expr_cost(*sw->subject) : 0;
        n = cost_add(n, int64_t(sw->cases.size()));  // compare chain
        for (auto& c : sw->cases) n = cost_add(n, block_cost(c.body));
        return n;
    }
    if (auto* ms = ast_as<const MatchStmt*>(&s)) {
        int64_t n = ms->subject ? expr_cost(*ms->subject) : 0;
        n = cost_add(n, int64_t(ms->arms.size()));  // compare chain
        for (auto& arm : ms->arms) {
            if (arm.guard) n = cost_add(n, expr_cost(*arm.guard));
            if (arm.pattern) n = cost_add(n, expr_cost(*arm.pattern));
            n = cost_add(n, block_cost(arm.body));
        }
        return n;
    }
    if (auto* ls = ast_as<const LetStmt*>(&s)) {
        if (ls->init) return cost_add(1, expr_cost(*ls->init));
        // An uninitialized by-value aggregate is zero-filled in full.
        const Type* lt = ls->ty.get();
        return is_aggregate_ty(lt) ? cost_add(1, aggregate_copy_cost(lt, ctx.structs)) : 1;
    }
    if (auto* rs = ast_as<const ReturnStmt*>(&s))
        return rs->value ? cost_add(1, expr_cost(*rs->value)) : 1;
    if (auto* es = ast_as<const ExprStmt*>(&s))
        return cost_add(1, expr_cost(*es->expr));
    if (auto* ds = ast_as<const DeferStmt*>(&s))
        return ds->expr ? cost_add(1, expr_cost(*ds->expr)) : 1;
    // Tier 4: try/catch setjmp/longjmp overhead + both body blocks.
    if (auto* tc = ast_as<const TryCatchStmt*>(&s)) {
        int64_t cost = cost_add(20, block_cost(tc->try_body));
        for (const auto& cc : tc->catches) cost = cost_add(cost, block_cost(cc.body));
        return cost;
    }
    // Tier 4: throw — expr eval + longjmp sequence (~15 instructions).
    if (auto* th = ast_as<const ThrowStmt*>(&s))
        return cost_add(15, th->value ? expr_cost(*th->value) : 0);
    // #21 coroutine yield — expr eval + native-call setup (shadow space +
    // arg marshal + the __ember_coro_yield call). Same shape as a 1-arg
    // native call (~5 instructions of setup + the call).
    if (auto* ys = ast_as<const YieldStmt*>(&s))
        return cost_add(6, ys->value ? expr_cost(*ys->value) : 0);
    return 1;  // Break/Continue and other leaf statements
}

} // namespace

GlobalsBlock* g_globals_for_codegen = nullptr;

// v1.0 Tier 2 (docs/planning/plan_FUNCTION_REFS.md §5.2): build the registered-fn allowlist.
std::vector<uint8_t> build_fn_allowlist(
    const std::unordered_map<std::string, int>& script_slots, int slot_count) {
    std::vector<uint8_t> bits(slot_count > 0 ? (size_t(slot_count) + 7) / 8 : 0, 0);
    for (const auto& kv : script_slots) {
        int s = kv.second;
        if (s >= 0 && s < slot_count) bits[size_t(s) / 8] |= uint8_t(1u << (s % 8));
    }
    return bits;
}

std::vector<uint8_t> build_exported_fn_allowlist(
    const std::unordered_map<std::string, int>& script_slots, int slot_count,
    const std::function<bool(const std::string&)>& is_exported) {
    std::vector<uint8_t> bits(slot_count > 0 ? (size_t(slot_count) + 7) / 8 : 0, 0);
    for (const auto& kv : script_slots) {
        int s = kv.second;
        if (s < 0 || s >= slot_count) continue;
        if (!is_exported || !is_exported(kv.first)) continue;
        bits[size_t(s) / 8] |= uint8_t(1u << (s % 8));
    }
    return bits;
}

// ─── Red 5: IR-backend availability + the checked compile boundary ───
//
// Returns a non-empty reason string when the IR backend cannot compile `f`
// (it must fall back to the tree-walker), or nullptr when the IR backend is
// available. Shared by compile_func (legacy) and compile_func_checked so the
// fallback policy is identical. Mirrors the original inline obf / coroutine
// detection. Tier 4 try/catch/throw no longer force a fallback (they lower to
// TryCatch/CatchCleanup/CatchEntry/Throw ThinOps through the IR backend).

// On x86 the IR backend (emit_x64 of ThinIR) cannot yet emit for-each / match
// / defer — those were lowered to ThinIR in Phase 6d (for the ARM64 emit_arm64
// path), but emit_x64 has gaps for them (the optimization_validation --passes
// gate segfaults on Windows/x86 when these reach the IR backend). On ARM64
// emit_arm64 handles all three, so the gate is x86-only. This restores the
// pre-Phase-6d x86 behavior (tree-walker fallback for these constructs) while
// keeping the ARM64 ThinIR path. Recursively walks the function body.
#if !defined(__aarch64__) && !defined(_M_ARM64) && !(defined(__linux__) && defined(__x86_64__))
// F71: driven by the exhaustive AstVisitor, so a for-each / match / defer
// nested in ANY statement kind (try/catch bodies included, and any future
// block-bearing statement) forces the tree-walker fallback on Win64.
static bool x86_ir_cannot_emit_func(const FuncDecl& f) {
    bool cannot = false;
    AstVisitor v;
    v.sf = [&](const Stmt& s) {
        if (ast_as<const ForEachStmt*>(&s) || ast_as<const MatchStmt*>(&s) ||
            ast_as<const DeferStmt*>(&s))
            cannot = true;
    };
    v.block(f.body);
    return cannot;
}
#endif
static const char* ir_backend_unavailable_reason(const FuncDecl& f,
                                                  const CodeGenCtx& ctx) {
    for (auto& ann : f.annotations) {
        if (ann.name == "obf")
            return "IR backend unavailable: function uses obf annotations";
#if !(defined(__linux__) && defined(__x86_64__))
        if (ann.name == "obf_keyed")
            return "IR backend unavailable: function uses obf annotations";
#endif
    }
    if (ctx.obf.mba || ctx.obf.opaque)
        return "IR backend unavailable: ctx obf flags set";
#if !(defined(__linux__) && defined(__x86_64__))
    if (ctx.obf.keyed)
        return "IR backend unavailable: ctx obf flags set";
#endif
#if !defined(__aarch64__) && !defined(_M_ARM64) && !(defined(__linux__) && defined(__x86_64__))
    // Win64 x86 IR backend falls back to the tree-walker for for-each / match /
    // defer; ARM64 emit_arm64 and Linux SysV x64 ThinIR emit_x64 handle all three.
    if (x86_ir_cannot_emit_func(f))
        return "IR backend unavailable (x86): function uses for-each/match/defer, "
               "which emit_x64 does not yet support (use the tree-walker; ARM64 "
               "emit_arm64 handles them)";
#endif
    // Tier 4: try/catch/throw are now lowered to the IR backend (TryCatch /
    // CatchCleanup / CatchEntry / Throw ThinOps + the same setjmp/longjmp emit
    // as the tree-walker), so they no longer force a tree-walker fallback.
    // #21 coroutines: YieldStmt is now lowered to ThinIR (a CallNative to
    // __ember_coro_yield), so coroutines no longer force a tree-walker
    // fallback. The Darwin ARM64 context switch (ember_ctx_switch) + the
    // macOS coroutine lifecycle in ext_coroutine handle yield/resume.
    return nullptr;
}

// True when control cannot reach the end of `body`: its last statement returns, or is a block or an if/else
// whose arms all do. Everything else counts as reachable. Iterative: an else-if chain can be very long.
static bool never_reaches_end(const Block& body) {
    std::vector<const Block*> todo{&body};
    while (!todo.empty()) {
        const Block* b = todo.back();
        todo.pop_back();
        if (b->stmts.empty()) return false;
        const Stmt* last = b->stmts.back().get();
        if (ast_as<const ReturnStmt*>(last)) continue;
        if (auto* bs = ast_as<const BlockStmt*>(last)) { todo.push_back(&bs->block); continue; }
        auto* is = ast_as<const IfStmt*>(last);
        if (!is || !is->has_else) return false;
        todo.push_back(&is->then_b);
        todo.push_back(&is->else_b);
    }
    return true;
}

// ─── Red 5: the IR-backend + checked compile boundary ───
//
// The tree-walker is the legacy/default backend. compile_tree_walker_ is the
// ORIGINAL compile_func body (byte-identical, default-off path) with the IR-
// backend prefix factored out so the checked compile can drive the IR path
// itself. compile_impl_ is the single internal implementation both public
// entry points delegate to: it picks the IR backend (run_checked when a pass
// manager is present, ordinary run otherwise) or falls back to the tree-
// walker, and is EXCEPTION-SAFE so neither public boundary propagates.
static CompiledFn compile_tree_walker_(const FuncDecl& f, const CodeGenCtx& ctx) {
    // K1-LAMBDA-ENV-UAR (tree-walker side, same rule as lowering): sema marks
    // a fn whose capturing lambda escapes its frame (returned, stored in a
    // global, handed to a retaining callee). Without GC lambda environments
    // the env is a temp in this frame; once the frame returns, every captured
    // word reads back whatever the next call left there (a captured fn
    // handle included). Refuse to compile it (compile_impl_ turns the throw
    // into a structured compile failure).
    if (f.lambda_env_escapes && !ctx.use_gc_env)
        throw std::runtime_error("x86 tree-walker: fn '" + f.name +
            "': a lambda capture environment escapes the frame that created it; "
            "compile with GC lambda environments (CodeGenCtx::use_gc_env) or keep "
            "the lambda within its creating frame");
    CG cg(ctx, f);
    // #20: if this is a synthetic lambda fn, set up the capture map so the
    // Ident eval loads captures from [env_ptr + offset]. The __env param is
    // params[0]; its frame slot is assigned during the param-spill loop below
    // (recorded into cg.lambda_env_off).
    if (f.is_lambda) {
        cg.compiling_lambda = true;
        for (size_t i = 0; i < f.lambda_captures.size(); ++i) {
            cg.lambda_captures[f.lambda_captures[i]] = {
                f.lambda_capture_offsets[i],
                f.lambda_capture_types[i].get(),
                i < f.lambda_capture_by_ref.size() && f.lambda_capture_by_ref[i]
            };
        }
    }
    // prescan: find max_args, makes_calls
    cg.prescan_block(f.body);

    // prologue
    cg.e.push(Reg::rbp);
    cg.e.mov_reg_reg(Reg::rbp, Reg::rsp);
    // Reserve the rbx-save slot FIRST, before any other frame slot, so it's
    // always at a fixed, predictable offset (-8) regardless of what else
    // the function declares (Item E). Actual save happens via a plain store
    // after `sub rsp, frame_size` below, once the frame is live - not via
    // push, which would touch rsp and break the 16-byte-aligned frame_size
    // computation the rest of this function already depends on.
    cg.next_local_off += 8;
    cg.rbx_save_offset = -cg.next_local_off;
    // Precise GC: allocate the GcFrameMap NOW (before the prologue) so its
    // address is known + can be baked into the prologue, then reserve the
    // 24-byte GcFrameRecord region (prev/frame_base/map) right after rbx_save
    // so its offsets are deterministic. The map's `offs` are filled during
    // body emission (add_gc_ptr_slot) and stable once compile completes. Only
    // when use_gc_env (the GC heap env backend); otherwise gc_map stays null
    // and the prologue/epilogue maintenance is a no-op (byte-identical path).
    if (ctx.use_gc_env) {
        cg.gc_map = std::make_shared<gc::GcFrameMap>();
        cg.next_local_off += 24;
        cg.gc_rec_off = -cg.next_local_off;            // prev field (record base)
        cg.gc_rec_base_off = cg.gc_rec_off + 8;        // frame_base field
        cg.gc_rec_map_off = cg.gc_rec_off + 16;        // map field
    }
    // locals + arg temps (arg temps = max_args * 8, after locals)
    // We alloc locals during exec. But frame size must be known up front.
    // Simplification: give a generous fixed frame based on a quick count of let-stmts.
    // Count locals: walk and count LetStmt occurrences.
    // sum actual byte widths (slices=16, fixed arrays/structs recursive, else 8)
    // rather than a flat per-local count*8 - needed now that locals can be
    // wider than 8 bytes (slice ABI / fixed arrays).
    int32_t locals_area = 8; // rbx_save_offset's reservation above (Item E) - must track next_local_off's starting bump
    // Precise GC: reserve a 24-byte GcFrameRecord region (prev/frame_base/map)
    // in the frame, reserved right after rbx_save so its offsets are
    // deterministic. Only when use_gc_env (the GC heap env backend).
    if (ctx.use_gc_env) locals_area += 24;
    for (size_t i = 0; i < f.params.size(); ++i) locals_area += CG::local_width_bytes(f.params[i].ty.get(), ctx.structs);
    if (cg.returns_struct_by_ptr()) locals_area += 8; // hidden return-pointer slot (struct_ret_ptr_offset)
    std::function<void(const Block&)> sum_bytes = [&](const Block& b) {
        for (auto& s : b.stmts) {
            if (auto* ls = ast_as<const LetStmt*>(s.get()))
                locals_area += CG::local_width_bytes(ls->init ? ls->init->ty : ls->ty.get(), ctx.structs);
            if (auto* is = ast_as<const IfStmt*>(s.get())) { sum_bytes(is->then_b); if(is->has_else) sum_bytes(is->else_b); }
            if (auto* ws = ast_as<const WhileStmt*>(s.get())) sum_bytes(ws->body);
            if (auto* ds = ast_as<const DoWhileStmt*>(s.get())) sum_bytes(ds->body);
            if (auto* fe = ast_as<const ForEachStmt*>(s.get())) {
                // for-each allocates: ptr(8) + len(8) + idx(8) + var(elem_width)
                locals_area += 24;  // ptr + len + idx
                const Type* et = fe->iter && fe->iter->ty && fe->iter->ty->elem ? fe->iter->ty->elem.get() : nullptr;
                locals_area += CG::local_width_bytes(et, ctx.structs);  // var
                sum_bytes(fe->body);
            }
            if (auto* bs = ast_as<const BlockStmt*>(s.get())) sum_bytes(bs->block);
            if (auto* fs = ast_as<const ForStmt*>(s.get())) {
                if (fs->init) locals_area += CG::local_width_bytes(fs->init->init ? fs->init->init->ty : fs->init->ty.get(), ctx.structs);
                sum_bytes(fs->body);
            }
            if (auto* sw = ast_as<const SwitchStmt*>(s.get()))
                for (auto& c : sw->cases) sum_bytes(c.body);
            // Tier 4: each try/catch allocates one i64 catch-variable slot
            // (alloc_local in exec_stmt's TryCatchStmt case). Recurse into
            // both try + catch bodies for nested locals.
            if (auto* tc = ast_as<const TryCatchStmt*>(s.get())) {
                locals_area += 8 * (int32_t(tc->catches.size()) + 2);  // catch var(s) + val/tag temps
                sum_bytes(tc->try_body);
                for (const auto& cc : tc->catches) sum_bytes(cc.body);
            }
        }
    };
    sum_bytes(f.body);
    // Reserve frame bytes for the compiler-hidden struct temp slots (see
    // temp_counter / count_struct_temps_block). These are synthesized during
    // exec for struct-by-value general-expression args and struct-literal
    // return values; sum_bytes above only counts user LetStmt locals, so the
    // temps would otherwise overflow the pre-sized frame. Counting the SUM is
    // a safe over-reservation (temps are short-lived, but reserving them as
    // full frame slots keeps alloc_local's offsets within the frame).
    int32_t struct_temp_bytes = 0;
    cg.count_struct_temps_block(f.body, struct_temp_bytes);
    locals_area += struct_temp_bytes;
    // Chunk c2: reserve frame bytes for array-literal backing temps (see
    // arr_temp_counter / count_arr_temps_block). A slice array literal's
    // backing region is synthesized during exec; sum_bytes above only counts
    // user LetStmt locals (the slice's own 16-byte {ptr,len} slot IS counted
    // there via local_width_bytes(ls->init->ty)=16, but the separate backing
    // array is not). Counting the SUM is a safe over-reservation.
    int32_t arr_temp_bytes = 0;
    cg.count_arr_temps_block(f.body, arr_temp_bytes);
    locals_area += arr_temp_bytes;
    // Chunk c3: reserve frame bytes for string-literal inline-decryption
    // temps (see str_temp_counter / count_str_temps_block). An encrypted
    // string literal's plaintext is decrypted inline into a stack temp at
    // each use site; sum_bytes above does not count these compiler-hidden
    // temps. Counting the SUM is a safe over-reservation (each temp is
    // short-lived but reserved as a full frame slot, mirroring struct/arr).
    int32_t str_temp_bytes = 0;
    cg.count_str_temps_block(f.body, str_temp_bytes);
    locals_area += str_temp_bytes;
    // Collect textual sites once for frame layout. Runtime cleanup ownership
    // is established later by exec_block's lexical cleanup-scope stack.
    std::function<void(const Block&)> collect_defers = [&](const Block& b) {
        for (auto& s : b.stmts) {
            if (auto* ds = ast_as<const DeferStmt*>(s.get())) {
                size_t index = cg.defer_sites.size();
                cg.defer_sites.push_back(CG::DeferSite{ds});
                cg.defer_site_indices[ds] = index;
            }
            if (auto* is = ast_as<const IfStmt*>(s.get())) { collect_defers(is->then_b); if (is->has_else) collect_defers(is->else_b); }
            if (auto* ws = ast_as<const WhileStmt*>(s.get())) collect_defers(ws->body);
            if (auto* ds = ast_as<const DoWhileStmt*>(s.get())) collect_defers(ds->body);
            if (auto* fe = ast_as<const ForEachStmt*>(s.get())) collect_defers(fe->body);
            if (auto* bs = ast_as<const BlockStmt*>(s.get())) collect_defers(bs->block);
            if (auto* fs = ast_as<const ForStmt*>(s.get())) collect_defers(fs->body);
            if (auto* sw = ast_as<const SwitchStmt*>(s.get())) for (auto& c : sw->cases) collect_defers(c.body);
            if (auto* ms = ast_as<const MatchStmt*>(s.get())) for (auto& arm : ms->arms) collect_defers(arm.body);
            // Tier 4: recurse into try/catch bodies for defer collection.
            if (auto* tc = ast_as<const TryCatchStmt*>(s.get())) { collect_defers(tc->try_body); for (const auto& cc : tc->catches) collect_defers(cc.body); }
        }
    };
    collect_defers(f.body);
    locals_area += int32_t(cg.defer_sites.size()) * 8;
    int32_t arg_temps_area = cg.max_args * 8;
    cg.arg_temps_base = -locals_area; // arg temps come after locals (more negative)
    // Wait: locals are at [-1..-locals_area], arg_temps at [-locals_area-1 .. -locals_area-arg_temps_area].
    // Let's set arg_temps_base so arg_temps[i] = arg_temps_base - i*8 lives below locals.
    // Simpler: arg_temps at [-locals_area - 8 - i*8]. Set arg_temps_base = -(locals_area + 8).
    cg.arg_temps_base = -(locals_area + 8);
    // Security: check for int32_t overflow in frame size accumulation (audit MEDIUM finding).
    // locals_area + arg_temps_area + 16 could overflow int32_t for pathological functions.
    int64_t total_check = int64_t(locals_area) + int64_t(arg_temps_area) + 16;
    if (total_check > INT32_MAX) {
        std::fprintf(stderr, "ember: frame size overflow (locals=%d args=%d) — function too large\n",
                     locals_area, arg_temps_area);
        return CompiledFn{};  // empty fn — caller checks exec != nullptr
    }
    int32_t total = int32_t(total_check); // +16 slack
    cg.frame_size = round16(total);
    // sub rsp, frame_size. F9: the pre-pass above is only a LOWER BOUND - it
    // historically missed match arms, struct-pattern captures and temps
    // inside array literals, placing those slots below rsp where call
    // stashes / outgoing args overwrote them. The imm32 is back-patched after
    // body emission from the real high-water mark of next_local_off, so no
    // slot can ever land outside the reserved frame.
    cg.e.sub_reg_imm32(Reg::rsp, cg.frame_size);
    const size_t frame_imm_off = cg.e.code.size() - 4;
    // TC43: from here on the emitter measures how far below the frame the
    // body lowers rsp (call areas, operand pushes, index parks, overload and
    // trap call frames); the back-patch below caps and probes that depth.
    cg.e.reset_rsp_depth();
    // Save rbx into its reserved frame slot now that the (still 16-byte
    // aligned) frame is live (Item E) - paired with emit_epilogue()'s
    // load_reg_mem restore. Unconditional regardless of whether this
    // function's own pinning heuristic ends up using rbx.
    cg.e.store_reg_mem(Reg::rbp, cg.rbx_save_offset, Reg::rbx);
    // (Stage 1 local regalloc uses the VOLATILE r10 as its holding register, so
    // there is NO callee-saved save/restore in the prologue — zero tax on any
    // function. A RHS containing a call falls back to push/pop since r10 is
    // volatile; a no-call RHS uses r10 with no prologue cost.)
    // Precise GC: link this frame's GcFrameRecord onto context_t::gc_frame_head
    // (the shadow stack). The record (prev/frame_base/map) lives in the frame
    // at gc_rec_off; the collector walks the chain from the head. Emitted only
    // when use_gc_env; a no-op otherwise (byte-identical to the pre-GC path).
    // Done after the frame is live (sub rsp) + rbx save, before the body. rax
    // is volatile + free here (no value live yet).
    cg.emit_gc_frame_record_prologue();
    // Zero every GC frame-map slot at entry (parity with thin_emit's prologue
    // zeroing): stale callee-frame words in mapped slots would otherwise pin
    // dead objects nondeterministically. Out-of-line stub bound after the final
    // epilogue (TC43 stack-probe pattern); r11 only, so arg registers survive.
    const bool gc_zero = cg.gc_active() && cg.gc_map;
    Label gc_zero_stub{}, gc_zero_back{};
    size_t gc_zero_site = 0;
    if (gc_zero) { gc_zero_stub = cg.e.alloc_label(); gc_zero_back = cg.e.alloc_label(); gc_zero_site = cg.e.code.size(); cg.e.jmp(gc_zero_stub); cg.e.bind(gc_zero_back); }

    // spill incoming params to frame slots (Win64: rcx/rdx/r8/r9 int, xmm0-3 float).
    // Done BEFORE the CPUID gate (cpuid clobbers rcx/rdx) and before the body.
    // Word-indexed (not param-indexed): a slice param consumes 2 consecutive
    // int-register words (ptr, len), a struct-by-value param consumes
    // ceil(size/8) words (raw bytes, always via int registers) - matching
    // the CallExpr caller-side convention above.
    static const Reg int_arg_regs[4] = {Reg::rcx, Reg::rdx, Reg::r8, Reg::r9};
    static const Xmm flt_arg_regs[4] = {Xmm::xmm0, Xmm::xmm1, Xmm::xmm2, Xmm::xmm3};
    // Word w<4 comes from a register (int_arg_regs[w]/flt_arg_regs[w]); word
    // w>=4 comes from the CALLER's outgoing stack-argument area. That area is
    // NOT at the textbook Win64 offset [rbp+16+(w-4)*8] - this codebase's
    // caller-side (CallExpr / eval_struct_returning_call) redundantly
    // stashes ALL words (including 0-3, which also go into registers) on the
    // stack first, THEN reserves shadow space, THEN the outgoing words 4+:
    // [caller_rsp + 0..n*8) = full word stash, [+n*8..+32) = shadow space,
    // [+n*8+32+(w-4)*8] = outgoing word w. From the callee's rbp (after
    // `call` pushes a return address and this prologue's `push rbp`, so
    // callee_rbp = caller_rsp_at_call - 16), that's
    // [rbp + 16 + n*8 + 32 + (w-4)*8] = [rbp + 48 + n*8 + (w-4)*8], where n
    // is THIS function's own total word count (hidden ptr + all params) -
    // it must equal what the caller used, since sema's arity check already
    // guarantees the call site matches this signature.
    // Resolving per-WORD (not per-param) means a param whose word range
    // straddles the register/stack boundary is handled correctly too.
    // This used to bail out entirely past word 4 (silently dropping any
    // later parameter with no error - found via a struct-by-value return,
    // whose hidden pointer eats word 0 and pushes ordinary 4-parameter
    // functions past the old limit), which is now fixed for every caller.
    int32_t total_words = cg.returns_struct_by_ptr() ? 1 : 0;
    for (auto& p : f.params) total_words += CG::words_for_type(p.ty.get(), ctx.structs);
    auto spill_word = [&](int32_t w, int32_t dst_off, const Type* float_ty) {
        if (w < 4) {
            if (float_ty) { if(float_ty->prim==Prim::F64)cg.e.movsd_mem_xmm(Reg::rbp,dst_off,flt_arg_regs[w]);else cg.e.movss_mem_xmm(Reg::rbp,dst_off,flt_arg_regs[w]); }
            else cg.e.store_reg_mem(Reg::rbp, dst_off, int_arg_regs[w]);
        } else {
            int32_t src_off = 48 + total_words * 8 + (w - 4) * 8;
            if (float_ty) {
                if(float_ty->prim==Prim::F64){cg.e.movsd_xmm_mem(Xmm::xmm4,Reg::rbp,src_off);cg.e.movsd_mem_xmm(Reg::rbp,dst_off,Xmm::xmm4);}
                else { cg.e.movss_xmm_mem(Xmm::xmm4, Reg::rbp, src_off); cg.e.movss_mem_xmm(Reg::rbp, dst_off, Xmm::xmm4); }
            } else {
                cg.e.load_reg_mem(Reg::rax, Reg::rbp, src_off);
                cg.e.store_reg_mem(Reg::rbp, dst_off, Reg::rax);
            }
        }
    };
    int32_t param_word = 0;
    if (cg.returns_struct_by_ptr()) {
        // word 0 is the hidden return-buffer pointer (see CG::
        // returns_struct_by_ptr / eval_struct_returning_call). Spilled to a
        // dedicated frame slot directly (bumping next_local_off by hand,
        // bypassing alloc_local's name->offset map) since it's not a
        // script-visible variable - ReturnStmt's codegen retrieves it via
        // struct_ret_ptr_offset, not by name.
        cg.next_local_off += 8;
        cg.struct_ret_ptr_offset = -cg.next_local_off;
        spill_word(0, cg.struct_ret_ptr_offset, nullptr);
        param_word = 1;
    }
    for (size_t i = 0; i < f.params.size(); ++i) {
        const Type* pt = f.params[i].ty.get();
        int wcount = CG::words_for_type(pt, ctx.structs);
        bool is_struct = CG::is_by_value_agg_type(pt, ctx.structs);
        const size_t gc_offs_before = gc_zero ? cg.gc_map->offs.size() : 0;
        int32_t off = cg.alloc_local(f.params[i].name, pt, /*zero_inline=*/false);
        if (f.is_lambda && i == 0) {
            cg.lambda_env_off = off;  // #20: record __env's frame slot
            // Precise GC: the __env param holds the heap env pointer (a GC
            // object pointer) for the lambda fn's whole frame. Record it.
            if (cg.gc_active()) cg.add_gc_ptr_slot(off);
        }
        int32_t written_bytes = 8;
        if (is_struct) {
            // A struct param's byte size is frequently NOT a multiple of 8
            // (e.g. Mixed: i64+f32+u8+bool = 14 bytes, wcount=2 words). The
            // LAST word must only write its real remaining bytes: writing a
            // full 8 bytes there overruns past this param's frame slot into
            // whatever sits right after it - when the struct is this
            // function's first local, that's its OWN saved rbp, so a naive
            // full-word spill corrupts the frame pointer (confirmed via a
            // crash whose symptom was garbled control flow well after the
            // corrupting call returned, not an immediate fault).
            int32_t struct_bytes = CG::value_bytes(pt, ctx.structs);
            written_bytes = struct_bytes;
            int32_t byte_pos = 0;
            for (int w = 0; w < wcount; ++w) {
                int32_t word_bytes = std::min<int32_t>(8, struct_bytes - byte_pos);
                int32_t w_global = param_word + w;
                if (word_bytes >= 8) {
                    spill_word(w_global, off + byte_pos, nullptr);
                } else {
                    if (w_global < 4) cg.e.mov_reg_reg(Reg::rax, int_arg_regs[w_global]);
                    else {
                        int32_t src_off = 48 + total_words * 8 + (w_global - 4) * 8;
                        cg.e.load_reg_mem(Reg::rax, Reg::rbp, src_off);
                    }
                    cg.store_rax_bytes(Reg::rbp, off + byte_pos, word_bytes);
                }
                byte_pos += word_bytes;
            }
        } else if (pt->is_slice || pt->is_lambda) {
            // a slice ({ptr, len}) and a lambda ({slot, env_ptr}) are each 2
            // consecutive integer words — spill both to the param's frame slot
            // (word 0 -> off, word 1 -> off+8). Missing the lambda's env_ptr
            // word here left the callee reading a garbage env_ptr when it
            // later called the lambda-typed param (off-by-1 / wrong capture).
            written_bytes = 16;
            spill_word(param_word, off, nullptr);
            spill_word(param_word + 1, off + 8, nullptr);
        } else if (pt->is_float()) {
            spill_word(param_word, off, pt);
        } else {
            spill_word(param_word, off, nullptr);
        }
        if (gc_zero) {
            for (size_t gi = gc_offs_before; gi < cg.gc_map->offs.size(); ++gi) {
                const int32_t go = cg.gc_map->offs[gi];
                if (go >= off && go + 8 <= off + written_bytes)
                    cg.gc_param_home_offs.push_back(go);
            }
        }
        param_word += wcount;
    }
    // Tier 3 GC by-ref shared mutable cells for parameters captured by `&`:
    // now that all incoming arg registers are safely spilled to frame slots,
    // box any `is_byref_cell` parameter into an 8-byte GC cell and replace its
    // frame slot with the rooted `cell_ptr`.
    if (cg.gc_active()) {
        for (size_t i = 0; i < f.params.size(); ++i) {
            if (!f.params[i].is_byref_cell) continue;
            const Type* pt = f.params[i].ty.get();
            int32_t off = cg.locals[f.params[i].name];
            std::vector<uint32_t> cell_refs;
            if (pt && pt->is_gc_ref) cell_refs.push_back(0);
            cg.emit_gc_alloc_obj(8, cell_refs);  // rax = cell_ptr
            cg.e.load_reg_mem(Reg::rcx, Reg::rbp, off);  // rcx = initial value bits
            cg.e.store_reg_mem(Reg::rax, 0, Reg::rcx);   // [cell_ptr + 0] = initial value
            cg.e.store_reg_mem(Reg::rbp, off, Reg::rax); // frame slot = cell_ptr
            cg.add_gc_ptr_slot(off);
            cg.byref_cell_locals.insert(f.params[i].name);
        }
    }

    // Reserve one activation flag per textual site. Each owning Block resets
    // its direct flags at runtime entry, including every loop iteration.
    for (auto& site : cg.defer_sites) {
        cg.next_local_off += 8;
        site.flag_offset = -cg.next_local_off;
    }

    // M4: charge the complete recursive body estimate once per function
    // invocation after the frame, hidden pointer, and parameters are safely
    // established, and before annotation gates or body execution. Loop
    // back-edge charges remain in place for repeated work. In portable `.em`
    // CLI mode budget checks are disabled, so this emits no process-local
    // address or rejection metadata.
    cg.emit_budget_check(cg.block_cost(f.body), "budget exceeded at function entry");

    // @obf: layer on top of ctx.obf defaults, then emit the CPUID-keyed gate
    // (AFTER param spilling so cpuid's rcx/rdx clobber is safe) + opaque junk.
    cg.obf = ctx.obf;
    for (auto& ann : f.annotations) {
        if (ann.name == "obf") {
            for (auto& a : ann.args) {
                if (a == "mba" || a == "\"mba\"")       cg.obf.mba = true;
                if (a == "opaque" || a == "\"opaque\"") cg.obf.opaque = true;
            }
        }
        if (ann.name == "obf_keyed") { cg.obf.keyed = true; }
    }
    if (cg.obf.keyed) cg.emit_cpuid_gate();
    cg.emit_opaque_junk();

    // body
    cg.exec_block(f.body);

    // Implicit void return. exec_block already emitted the function body's
    // normal-fallthrough lexical cleanup before returning to us. A non-void
    // body that runs off its end (an enum value outside its variants reaching
    // the end of an exhaustive match) has no value to return: trap, as ThinIR does.
    // Only where the end can be reached: a body that always returns gets no dead trap
    // (it would add code, and host pointers that keep the function out of an .em file).
    if (f.ret && !f.ret->is_void() && !never_reaches_end(f.body)) cg.emit_trap(int(TrapReason::MissingReturn), intern_trap_detail(trap_term_detail(uint8_t(TrapReason::MissingReturn), f.name)));
    else cg.emit_epilogue();
    if (gc_zero) {
        std::vector<int32_t> entry_zero_offs;
        entry_zero_offs.reserve(cg.gc_map->offs.size());
        for (int32_t o : cg.gc_map->offs) {
            bool is_param_home = false;
            for (int32_t po : cg.gc_param_home_offs) {
                if (po == o) { is_param_home = true; break; }
            }
            if (!is_param_home) entry_zero_offs.push_back(o);
        }
        if (entry_zero_offs.empty()) {
            cg.e.cancel_jmp(gc_zero_site);   // only param home slots (already spilled): no stub, no jumps per call
        } else {
            cg.e.bind(gc_zero_stub);
            cg.mov_imm64(Reg::r11, 0);
            for (int32_t o : entry_zero_offs) cg.e.store_reg_mem(Reg::rbp, o, Reg::r11);
            cg.e.jmp(gc_zero_back);
        }
    }

    // F9: back-patch the frame reservation from the final high-water mark.
    // R1: the pre-count above is a stale over-estimate (it sums every
    // textual temp site, while value temps are now pooled); next_local_off
    // is the exact extent of every slot handed out, so it alone sizes the
    // frame.
    {
        const int64_t need = int64_t(cg.next_local_off) + 16;
        int64_t fs = (need + 15) & ~int64_t(15);
        // The frame plus the deepest stack held below it (live call argument
        // areas, and - TC43 - every other push / park / call frame the
        // emitter tracked, e.g. a 3000-term chain of overloaded `+` that
        // holds one 48-byte call frame per level) is the most this function
        // ever holds below its return address.
        const int64_t below = std::max<int64_t>(cg.max_live_call_bytes, cg.e.rsp_depth_max());
        if (fs + below > int64_t(CG::MAX_FRAME_BYTES)) {
            CG::cg_fail("stack use of " + std::to_string(fs + below) +
                        " bytes (frame " + std::to_string(fs) + " + call argument areas / temporaries " +
                        std::to_string(below) + ") exceeds the " +
                        std::to_string(CG::MAX_FRAME_BYTES) + "-byte limit for one function; "
                        "split the function or pass large structs less deeply nested");
        }
        cg.frame_size = int32_t(fs);   // multiple of 16: rsp parity unchanged
        uint32_t u = uint32_t(cg.frame_size);
        for (int i = 0; i < 4; ++i) cg.e.code[frame_imm_off + size_t(i)] = uint8_t(u >> (8 * i));
        // TC43 (stack probes, x86 tree-walker side). Windows commits a thread
        // stack one guard page at a time; a frame or call argument area more
        // than a page below the last touched page skips the guard page and
        // the first access faults instead of growing the stack (a host
        // crash). When the frame plus the deepest stack below it exceeds one
        // page, the prologue's 7-byte `sub rsp, fs` becomes `jmp` to a probe
        // stub appended to the function: it moves rsp down one page at a
        // time and reads the word at rsp, past the whole extent (top to
        // bottom, so each read hits the guard page in order), resets rsp
        // from rbp, does the `sub rsp, fs` and jumps back. The extent is the
        // frame plus the emitter-measured depth below it (call areas,
        // pushes, parks, nested call frames), so it never exceeds the
        // 128 KiB cap checked above. Functions whose extent is at most one
        // page keep the byte-identical `sub rsp, fs`. rax is free
        // at entry (Win64: not an argument register). Labels and
        // fixups are unaffected: the site is patched in place (same length)
        // and the stub is position-independent code after every label.
        constexpr int64_t kPage = 4096;
        const int64_t extent = fs + below;
        if (extent > kPage) {
            const int64_t probe = extent;
            const size_t site = frame_imm_off - 3;          // 48 81 EC imm32
            // The stub resets rsp from rbp, so the site must directly follow
            // `mov rbp, rsp` (48 89 E5) and be the 7-byte `sub rsp, imm32`.
            if (site < 3 || cg.e.code[site - 3] != 0x48 || cg.e.code[site - 2] != 0x89 ||
                cg.e.code[site - 1] != 0xE5 ||
                cg.e.code[site] != 0x48 || cg.e.code[site + 1] != 0x81 || cg.e.code[site + 2] != 0xEC)
                CG::cg_fail("internal: frame reservation is not `mov rbp, rsp; sub rsp, imm32`");
            auto& c = cg.e.code;
            const size_t stub = c.size();
            auto put32 = [&](int64_t v) {
                const uint32_t w = uint32_t(int32_t(v));
                for (int i = 0; i < 4; ++i) c.push_back(uint8_t(w >> (8 * i)));
            };
            // rsp itself walks down (each read is AT rsp, never below it, so
            // a kernel that refuses stack growth far below rsp is satisfied
            // too), then is reset from rbp (rsp == rbp at the site).
            c.push_back(0xB8); put32(probe);                              // mov eax, probe
            // loop: (18 bytes)
            c.push_back(0x48); c.push_back(0x81); c.push_back(0xEC); put32(kPage);  // sub rsp, 4096
            c.push_back(0x48); c.push_back(0x85); c.push_back(0x24); c.push_back(0x24); // test [rsp], rsp (read)
            c.push_back(0x2D); put32(kPage);                              // sub eax, 4096
            c.push_back(0x7F); c.push_back(uint8_t(int8_t(-18)));         // jg loop
            c.push_back(0x48); c.push_back(0x89); c.push_back(0xEC);    // mov rsp, rbp
            c.push_back(0x48); c.push_back(0x81); c.push_back(0xEC); put32(fs);     // sub rsp, fs
            c.push_back(0xE9);                                            // jmp back past the site
            put32(int64_t(site + 7) - int64_t(c.size() + 4));
            // the site: jmp stub ; nop ; nop
            const int64_t rel = int64_t(stub) - int64_t(site + 5);
            c[site] = 0xE9;
            for (int i = 0; i < 4; ++i) c[site + 1 + size_t(i)] = uint8_t(uint32_t(int32_t(rel)) >> (8 * i));
            c[site + 5] = 0x90; c[site + 6] = 0x90;
        }
    }

    cg.e.resolve_fixups();

    // Fill the absolute-imm64 placeholders recorded by mov_reg_imm64_external
    // (docs/BUNDLING_AND_EM_MODULES.md Section 2.4). resolve_fixups does not touch these  - 
    // absolute relocation is deferred to the `.em` loader, but at JIT time we
    // still need the real addresses baked so the JIT'd code runs identically to
    // before. This writes the 8-byte imm64 at each AbsFixup's code_offset, the
    // exact bytes the old raw `mov_reg_imm64(Reg::r11, ctx.dispatch_base)` /
    // `mov_reg_imm64(Reg::r11, g_globals_for_codegen->base)` would have emitted,
    // so the byte output is unchanged. The `.em` serializer reads the SAME
    // AbsFixup list (via X64Emitter::abs_fixups()) to record the relocs, and
    // the loader repoints them at load time - the placeholders are what the
    // serializer sees pre-fill (and the post-fill bytes are what the JIT runs).
    for (const auto& af : cg.e.abs_fixups()) {
        if (af.code_offset + 8 > cg.e.code.size()) continue; // sanity
        uint8_t* p = cg.e.code.data() + af.code_offset;
        uint64_t v = 0;
        switch (af.kind) {
            case AbsFixup::DispatchTableBase:  v = uint64_t(ctx.dispatch_base); break;
            case AbsFixup::GlobalsBase:       v = uint64_t(ctx.globals_base); break;
            case AbsFixup::ModuleRegistryBase: v = uint64_t(ctx.registry_base); break; // v0.5 cross-module (ModuleRegistry::base())
            case AbsFixup::FunctionRodataBase: v = uint64_t(cg.rodata.data() + af.addend); break;
        }
        for (int i = 0; i < 8; ++i) p[i] = uint8_t(v >> (8 * i));
    }

    CompiledFn out;
    out.name = f.name;
    out.abs_fixups = cg.e.abs_fixups(); // capture for .em serialization (Section 2.4)
    // Symbol/signature comes from the exact sema resolution, not reverse
    // lookup by pointer. This covers overload-only symbols and pointer aliases.
    for (const auto& pending : cg.pending_natives) {
        out.native_fixups.push_back(pending.binding);
        if (pending.binding.code_offset + 8 > cg.e.code.size()) continue;
        uint64_t v = reinterpret_cast<uintptr_t>(pending.target);
        for (int i = 0; i < 8; ++i)
            cg.e.code[pending.binding.code_offset + i] = uint8_t(v >> (8 * i));
    }

    // --- Stage 1: post-emit peephole (docs/spec/CODEGEN_OPTIMIZATION_DESIGN.md §4.5) ---
    // Runs ONLY when ctx.enable_peephole (default false -> byte-identical to
    // the pre-Stage-1 tree-walker, the gate holds). Runs AFTER resolve_fixups
    // AND after the AbsFixup/native-fixup patching above, so: (a) the guarded
    // regions (AbsFixup/NativeFixup code_offsets) now point at the real filled
    // addresses and the peephole skips them (they are relocatable; the `.em`
    // serializer reads the fixup list by offset, so they must stay 10 bytes);
    // (b) the plain `mov r, imm64` literals (IntLit loads, baked fn ptrs) read
    // their final imm64 values, so the SmartImm range checks see the real
    // constants. The peephole is a strictly local in-place rewrite padded with
    // trailing NOPs, so NO label offset shifts and NO branch fixup needs re-
    // resolving. out.abs_fixups / out.native_fixups (captured above) keep their
    // original code_offsets (the peephole does not touch the guarded regions).
    if (ctx.enable_peephole && !cg.e.code.empty()) {
        PeepholeGuardedRegions guarded;
        for (const auto& af : out.abs_fixups) guarded.imm64_offsets.insert(af.code_offset);
        for (const auto& nf : out.native_fixups) guarded.imm64_offsets.insert(nf.code_offset);
        PeepholeCtx pctx{ cg.e.code, cg.e.resolved_labels_view(), std::move(guarded) };
        pctx.literal_imm64_sites = &cg.e.imm64_literal_sites;   // R8 / F87: boundary-aware SmartImm
        auto pipeline = make_stage1_pipeline();
        pipeline.run_all(pctx);
    }

    out.rodata = std::move(cg.rodata);
    out.non_serializable_reason = std::move(cg.non_serializable_reason);
    out.gc_frame_map = std::move(cg.gc_map);  // precise GC frame map (null when off)
    out.bytes = std::move(cg.e.code);
    out.debug_locs = std::move(cg.dbg);   // GA-DIAG-04 (null unless --debug)
    return out;
}

// ─── Red 5: the IR-backend + checked compile boundary (internal) ───
//
// The single internal implementation BOTH public entry points delegate to.
// `checked` selects the checked pass path (run_checked, pass reports, optional
// transformed IR, and a pre-regalloc/emit verification gate) versus the legacy
// ordinary path (run, no reports, no transformed). In BOTH modes the IR
// backend is taken whenever it is available — `backend` reports the ACTUAL
// backend used (IRBackend whenever the IR path ran, including when
// pass_manager is null; TreeWalker only on a real fallback). Stale/pre-existing
// regalloc is cleared before the single allowed allocation stage. The whole
// compile is wrapped so NO exception crosses the boundary: a thrown pass or
// backend error becomes a structured CompileResult failure (checked) or an
// empty CompiledFn (legacy), never a propagated exception.
static CompileResult compile_impl_(const FuncDecl& f, const CodeGenCtx& ctx,
                                   bool checked) {
    CompileResult cr;
    // Append a stage-trace entry. `reached`=true means the stage was
    // attempted; `ok` is its own outcome; `detail` is a short note.
    auto stage = [&](CompileStage s, bool reached, bool ok,
                     std::string detail) {
        CompileStageTrace t; t.stage=s; t.reached=reached; t.ok=ok;
        t.detail=std::move(detail);
        cr.stage_trace.push_back(std::move(t));
    };
    try {
        // IR backend is taken whenever it is enabled AND available for this
        // function — independent of whether a pass manager is present. A null
        // pass_manager simply means "lower -> (no passes) -> regalloc -> emit"
        // through the IR backend (backend == IRBackend).
        // On ARM64 and Linux x86-64 (SysV), the tree-walker is Win64-only, so
        // the ThinIR backend is the SOLE codegen path: force it on regardless
        // of ctx.enable_ir_backend.
#if defined(__aarch64__) || defined(_M_ARM64) || (defined(__linux__) && defined(__x86_64__))
        const bool ir_enabled_eff = true;
#else
        const bool ir_enabled_eff = ctx.enable_ir_backend;
#endif
        // R7: why lowering gave up (ThinFunction::non_serializable_reason),
        // surfaced in cr.reason when there is no tree-walker fallback.
        std::string lowering_reason;
        if (ir_enabled_eff &&
            ir_backend_unavailable_reason(f, ctx) == nullptr) {
            ThinFunction thf = lower_function(f, ctx);
            const size_t lowered_blocks = thf.blocks.size();
            const size_t lowered_instrs =
                [&]{ size_t n=0; for (const auto& b: thf.blocks) n+=b.instrs.size(); return n; }();
            if (!thf.blocks.empty()) {
                cr.backend = CompileBackend::IRBackend;
                stage(CompileStage::Lowering, /*reached=*/true, /*ok=*/true,
                      "blocks=" + std::to_string(lowered_blocks) +
                      " instrs=" + std::to_string(lowered_instrs));
                // Run the passes. In checked mode the pass manager (if any) is
                // driven through run_checked with the structured report + per-
                // pass validation + rollback; in legacy mode it is driven through
                // the ordinary run (which also enforces the hard growth ceilings).
                // Honor ctx.analysis_manager (the host's cached analyses flow to
                // the passes) instead of always constructing a local manager.
                EmberAnalysisManager local_am;
                EmberAnalysisManager& am = ctx.analysis_manager ? *ctx.analysis_manager : local_am;
                // Interprocedural callee resolver for `inline` (N1): lazily
                // lowers eligible intra-module callees (raw pre-pass IR,
                // cached per compile) while respecting `@noinline` and the
                // hot-reload safety contract. Restored on scope exit before
                // the cache is destroyed.
                std::unordered_map<int32_t, std::optional<ThinFunction>> inline_callee_cache;
                struct CalleeResolverGuard {
                    EmberAnalysisManager* am_ptr = nullptr;
                    std::function<const ThinFunction*(int32_t)> prev;
                    ~CalleeResolverGuard() {
                        if (am_ptr) am_ptr->callee_resolver = std::move(prev);
                    }
                } inline_resolver_guard;
                if (ctx.pass_manager && ctx.inline_funcs && !am.callee_resolver) {
                    inline_resolver_guard.am_ptr = &am;
                    inline_resolver_guard.prev = std::move(am.callee_resolver);
                    const std::vector<FuncDecl>* funcs = ctx.inline_funcs;
                    const int32_t self_slot = f.slot;
                    const bool assume_static = ctx.inline_assume_static_module;
                    am.callee_resolver = [funcs, self_slot, assume_static, &ctx,
                                          &inline_callee_cache](int32_t slot) -> const ThinFunction* {
                        if (slot < 0 || slot == self_slot) return nullptr;
                        auto cit = inline_callee_cache.find(slot);
                        if (cit != inline_callee_cache.end()) {
                            return cit->second ? &(*cit->second) : nullptr;
                        }
                        const FuncDecl* target = nullptr;
                        for (const auto& cand : *funcs) {
                            if (cand.slot == slot) { target = &cand; break; }
                        }
                        if (!target) {
                            inline_callee_cache.emplace(slot, std::nullopt);
                            return nullptr;
                        }
                        if (target->is_lambda || target->is_coroutine ||
                            ir_backend_unavailable_reason(*target, ctx) != nullptr) {
                            inline_callee_cache.emplace(slot, std::nullopt);
                            return nullptr;
                        }
                        bool has_inline_ann = false;
                        for (const auto& ann : target->annotations) {
                            if (ann.name == "noinline") {
                                inline_callee_cache.emplace(slot, std::nullopt);
                                return nullptr;
                            }
                            if (ann.name == "inline") has_inline_ann = true;
                        }
                        if (!target->is_constexpr && !has_inline_ann && !assume_static) {
                            inline_callee_cache.emplace(slot, std::nullopt);
                            return nullptr;
                        }
                        CodeGenCtx callee_ctx = ctx;
                        callee_ctx.pass_manager = nullptr;
                        callee_ctx.analysis_manager = nullptr;
                        callee_ctx.inline_funcs = nullptr;
                        callee_ctx.enable_regalloc = false;
                        ThinFunction lowered = lower_function(*target, callee_ctx);
                        if (lowered.blocks.empty() || lowered.non_serializable) {
                            inline_callee_cache.emplace(slot, std::nullopt);
                            return nullptr;
                        }
                        auto [it, _] = inline_callee_cache.emplace(slot, std::move(lowered));
                        return it->second ? &(*it->second) : nullptr;
                    };
                }
                if (ctx.pass_manager) {
                    if (checked) {
                        CheckedRunOptions opts;
                        PassRunReport rep = ctx.pass_manager->run_checked(thf, am, opts);
                        cr.pass_reports.push_back(rep);
                        // Evidence: the checked pass execution. The report's
                        // stop_reason + the per-pass validation-after-mutation
                        // count (rep.rounds / rep.final_count) prove the pipeline
                        // ran and validated after every reported mutation.
                        stage(CompileStage::CheckedPasses, /*reached=*/true,
                              rep.stop_reason == PassStopReason::Completed,
                              "stop=" + std::to_string(int(rep.stop_reason)) +
                              " final_count=" + std::to_string(rep.final_count) +
                              (rep.pass_name.empty() ? "" : (" last='" + rep.pass_name + "'")));
                        // A failure (ValidationFailure / GrowthLimit / PassError /
                        // ExceptionError) stops BEFORE regalloc/emit: no executable
                        // is produced. thf was rolled back inside run_checked.
                        // Record regalloc + emission as NOT reached (the audit
                        // proof that no partial executable was produced).
                        if (rep.stop_reason != PassStopReason::Completed) {
                            cr.ok_ = false;
                            cr.reason = "checked pass pipeline failed: " + rep.error;
                            stage(CompileStage::PreEmitVerify, /*reached=*/false, /*ok=*/false,
                                  "skipped: checked passes failed");
                            stage(CompileStage::StaleRegallocClear, /*reached=*/false, /*ok=*/false,
                                  "skipped: checked passes failed");
                            stage(CompileStage::Regalloc, /*reached=*/false, /*ok=*/false,
                                  "skipped: checked passes failed");
                            stage(CompileStage::Emission, /*reached=*/false, /*ok=*/false,
                                  "skipped: checked passes failed");
                            stage(CompileStage::FinalizationEligible, /*reached=*/false, /*ok=*/false,
                                  "skipped: checked passes failed");
                            return cr;
                        }
                    } else {
                        // Legacy ordinary run (exception-safe: caught below).
                        ctx.pass_manager->run(thf, am);
                        stage(CompileStage::CheckedPasses, /*reached=*/true, /*ok=*/true,
                              "legacy ordinary run (no per-pass report)");
                        // R10 (F143): the ordinary run does not validate after
                        // each pass, so a pass that broke the IR must not reach
                        // regalloc / emission on this path either: verify the
                        // result and fail closed (no executable, no fallback).
                        std::string lverr;
                        if (!verify_thin_function_for_codegen(thf, &lverr)) {
                            cr.ok_ = false;
                            cr.reason = "codegen verify after legacy pass run failed: " + lverr;
                            cr.compiled = CompiledFn{};
                            stage(CompileStage::PreEmitVerify, /*reached=*/true, /*ok=*/false, lverr);
                            stage(CompileStage::Emission, /*reached=*/false, /*ok=*/false,
                                  "skipped: post-pass verify failed");
                            stage(CompileStage::FinalizationEligible, /*reached=*/false, /*ok=*/false,
                                  "skipped: post-pass verify failed");
                            return cr;
                        }
                    }
                } else {
                    stage(CompileStage::CheckedPasses, /*reached=*/false, /*ok=*/true,
                          "skipped: no pass manager");
                }
                // Checked mode only: the pre-regalloc/emit verification gate.
                // The checked run already validated after each mutation; this
                // re-verify is defense-in-depth, the single gate that guarantees
                // a validation failure cannot reach regalloc/emit. In legacy mode
                // the ordinary run does not validate per pass, so the IR is
                // verified once right after it (R10 / F143, above); with no pass
                // manager the lowered IR is emitted as produced.
                if (checked) {
                    std::string verr;
                    bool vok = verify_thin_function_for_codegen(thf, &verr);
                    stage(CompileStage::PreEmitVerify, /*reached=*/true, vok,
                          vok ? ("ok blocks=" + std::to_string(thf.blocks.size())) : verr);
                    if (!vok) {
                        cr.ok_ = false;
                        cr.reason = "codegen verify before regalloc/emit failed: " + verr;
                        stage(CompileStage::StaleRegallocClear, /*reached=*/false, /*ok=*/false,
                              "skipped: pre-emit verify failed");
                        stage(CompileStage::Regalloc, /*reached=*/false, /*ok=*/false,
                              "skipped: pre-emit verify failed");
                        stage(CompileStage::Emission, /*reached=*/false, /*ok=*/false,
                              "skipped: pre-emit verify failed");
                        stage(CompileStage::FinalizationEligible, /*reached=*/false, /*ok=*/false,
                              "skipped: pre-emit verify failed");
                        return cr;
                    }
                } else {
                    stage(CompileStage::PreEmitVerify, /*reached=*/ctx.pass_manager != nullptr, /*ok=*/true,
                          ctx.pass_manager ? "legacy mode: verified after the ordinary pass run"
                                           : "skipped: legacy mode, no passes ran");
                }
                // Hand back the post-pass ThinFunction when the host asked for it
                // (checked mode only; the legacy wrapper returns just the CompiledFn
                // and never populates `transformed`). The copy is taken AFTER the
                // verification gate so a requested `transformed` is always clean.
                if (checked && ctx.request_transformed_ir) {
                    cr.transformed = thf;
                }
                // Stale/pre-existing regalloc is cleared before the single allowed
                // allocation stage. Lowering produces ra.enabled=false and
                // ThinIRMutation::commit clears stale ra; this clear is the
                // boundary guarantee that a bogus ra from a hand-rolled pass never
                // reaches emit.
                thf.ra = RegAllocResult{};
                stage(CompileStage::StaleRegallocClear, /*reached=*/true, /*ok=*/true,
                      "cleared (ra.enabled=false before allocation)");
                if (ctx.enable_regalloc) {
                    // Red 5 (plan_IMPLICIT_ENVIRONMENTAL_KEYED_DISPATCH.md §6.4):
                    // on X64, when runtime_key == R15, exclude r15 from the
                    // regalloc pool (the transient route word lives there).
                    // On ARM64, run_regalloc selects the AAPCS64 x20..x28 pool.
                    bool exclude_r15 = (ctx.keyed_dispatch != nullptr &&
                                        ctx.keyed_dispatch->runtime_key == RuntimeKeyLocation::R15);
                    run_regalloc(thf, 0, exclude_r15, RegAllocTarget::Native, ctx.audio.regs);
                    stage(CompileStage::Regalloc, /*reached=*/true, /*ok=*/true,
                          std::string("ran once (enabled=") +
                          (thf.ra.enabled ? "true" : "false") +
                          " assigned=" + std::to_string(thf.ra.map.size()) + ")");
                } else {
                    stage(CompileStage::Regalloc, /*reached=*/false, /*ok=*/true,
                          "skipped: regalloc disabled (zero invocations)");
                }
                // Target dispatch: ARM64 uses emit_arm64 (the sole codegen path on
                // arm64 — the tree-walker is x86-only). plan_MACOS_ARM64.md Phase 4.
#if defined(__aarch64__) || defined(_M_ARM64)
                cr.compiled = emit_arm64(thf, ctx);
#else
                cr.compiled = emit_x64(thf, ctx);
#endif
                // Empty/failed emission is a STRUCTURED compile failure, not a
                // silent success: an emit that produced no bytes cannot be
                // finalized or executed, so the boundary reports ok_=false + a
                // reason and records FinalizationEligible as not reached. Note
                // `compiled.exec` is intentionally null here — exec memory is
                // allocated by the host's separate finalize() step, NOT by
                // emit_x64 — so the success test is bytes-non-empty only.
                const bool emitted = !cr.compiled.bytes.empty();
                stage(CompileStage::Emission, /*reached=*/true, emitted,
                      emitted ? ("bytes=" + std::to_string(cr.compiled.bytes.size()))
                             : "emit_x64 produced no executable bytes");
                if (!emitted) {
                    cr.ok_ = false;
                    cr.reason = "IR backend emit_x64 produced no executable (empty emission)";
                    cr.compiled = CompiledFn{};
                    stage(CompileStage::FinalizationEligible, /*reached=*/false, /*ok=*/false,
                          "skipped: empty emission");
                    return cr;
                }
                stage(CompileStage::FinalizationEligible, /*reached=*/true, /*ok=*/true,
                      "eligible (exec + bytes non-empty)");
                cr.ok_ = true;
                cr.reason.clear();
                return cr;
            }
            // empty body / lowering gave up (non_serializable) -> fall through
            // to the tree-walker fallback below.
            lowering_reason = thf.non_serializable_reason;
            stage(CompileStage::Lowering, /*reached=*/true, /*ok=*/false,
                  lowering_reason.empty() ? std::string("lower_function produced no blocks (non-serializable)")
                                          : lowering_reason);
        }
        // Fallback: the tree-walker (IR backend disabled, unavailable for this
        // function, or lowering produced no blocks). backend == TreeWalker.
        const char* fb = ir_enabled_eff ? ir_backend_unavailable_reason(f, ctx) : nullptr;
#if defined(__aarch64__) || defined(_M_ARM64) || (defined(__linux__) && defined(__x86_64__))
        // ARM64 and Linux x86-64 (SysV) are ThinIR-only: the Win64 tree-walker
        // fallback is unavailable here. Fail closed cleanly.
        if (cr.stage_trace.empty()) {
            stage(CompileStage::Lowering, /*reached=*/false, /*ok=*/false,
                  fb ? ("ThinIR backend unavailable: " + std::string(fb))
                     : "ThinIR backend disabled/unavailable (tree-walker codegen is Win64-only)");
        }
        cr.ok_ = false;
        cr.reason = fb ? ("ThinIR-only target: IR backend unavailable for this function: " + std::string(fb))
                       : !lowering_reason.empty()
                           ? ("ThinIR-only target: " + lowering_reason + " (tree-walker codegen is Win64-only)")
                           : "ThinIR-only target: IR backend produced no blocks (tree-walker codegen is Win64-only)";
        cr.compiled = CompiledFn{};
        stage(CompileStage::Emission, /*reached=*/false, /*ok=*/false, "skipped: no tree-walker fallback");
        stage(CompileStage::FinalizationEligible, /*reached=*/false, /*ok=*/false, "skipped");
        return cr;
#else
        // If we did not already record a Lowering stage above (the IR path was
        // not even attempted because the backend was disabled/unavailable),
        // record that the IR lowering stage was not reached.
        if (cr.stage_trace.empty()) {
            stage(CompileStage::Lowering, /*reached=*/false, /*ok=*/false,
                  fb ? ("IR backend unavailable: " + std::string(fb))
                     : "IR backend disabled");
        }
        cr.compiled = compile_tree_walker_(f, ctx);
        cr.backend = CompileBackend::TreeWalker;
        // `compiled.exec` is null until the host's finalize() step; the
        // emission-success test is bytes-non-empty only (see the IR-backend
        // path above for the same rationale).
        const bool tw_emitted = !cr.compiled.bytes.empty();
        stage(CompileStage::Emission, /*reached=*/true, tw_emitted,
              tw_emitted ? ("tree-walker bytes=" + std::to_string(cr.compiled.bytes.size()))
                         : "tree-walker produced no executable bytes");
        if (!tw_emitted) {
            cr.ok_ = false;
            cr.reason = "tree-walker emit produced no executable (empty emission)";
            cr.compiled = CompiledFn{};
            stage(CompileStage::FinalizationEligible, /*reached=*/false, /*ok=*/false,
                  "skipped: empty emission");
            return cr;
        }
        stage(CompileStage::FinalizationEligible, /*reached=*/true, /*ok=*/true,
              "eligible (tree-walker exec + bytes non-empty)");
        cr.ok_ = true;
#endif
        if (fb) cr.reason = fb;
        else if (ctx.enable_ir_backend)
            cr.reason = lowering_reason.empty()
                ? std::string("IR backend unavailable: lower_function produced no blocks")
                : ("IR backend unavailable: " + lowering_reason);
        else cr.reason.clear();
        return cr;
    } catch (const PassError& e) {
        cr.ok_ = false;
        cr.compiled = CompiledFn{};
        cr.backend = CompileBackend::TreeWalker;
        cr.reason = std::string("checked compile PassError: ") + e.what();
        if (checked) {
            PassRunReport rep;
            rep.stop_reason = PassStopReason::PassError;
            rep.pass_name = e.pass_name;
            rep.error = e.message;
            cr.pass_reports.push_back(std::move(rep));
        }
        stage(CompileStage::Regalloc, /*reached=*/false, /*ok=*/false,
              "skipped: PassError before regalloc");
        stage(CompileStage::Emission, /*reached=*/false, /*ok=*/false,
              "skipped: PassError before emission");
        stage(CompileStage::FinalizationEligible, /*reached=*/false, /*ok=*/false,
              "skipped: PassError");
        return cr;
    } catch (const std::exception& e) {
        cr.ok_ = false;
        cr.compiled = CompiledFn{};
        cr.backend = CompileBackend::TreeWalker;
        cr.reason = std::string("checked compile exception: ") + e.what();
        if (checked) {
            PassRunReport rep;
            rep.stop_reason = PassStopReason::ExceptionError;
            rep.error = e.what();
            cr.pass_reports.push_back(std::move(rep));
        }
        stage(CompileStage::Regalloc, /*reached=*/false, /*ok=*/false,
              "skipped: exception before regalloc");
        stage(CompileStage::Emission, /*reached=*/false, /*ok=*/false,
              "skipped: exception before emission");
        stage(CompileStage::FinalizationEligible, /*reached=*/false, /*ok=*/false,
              "skipped: exception");
        return cr;
    } catch (...) {
        cr.ok_ = false;
        cr.compiled = CompiledFn{};
        cr.backend = CompileBackend::TreeWalker;
        cr.reason = "checked compile: unknown exception";
        if (checked) {
            PassRunReport rep;
            rep.stop_reason = PassStopReason::ExceptionError;
            rep.error = "unknown exception";
            cr.pass_reports.push_back(std::move(rep));
        }
        stage(CompileStage::Regalloc, /*reached=*/false, /*ok=*/false,
              "skipped: unknown exception before regalloc");
        stage(CompileStage::Emission, /*reached=*/false, /*ok=*/false,
              "skipped: unknown exception before emission");
        stage(CompileStage::FinalizationEligible, /*reached=*/false, /*ok=*/false,
              "skipped: unknown exception");
        return cr;
    }
}

// Source-compatible legacy wrapper: returns just the CompiledFn. It is
// EXCEPTION-SAFE — a thrown pass or backend error becomes an empty CompiledFn
// (exec == nullptr), never a propagated exception across this public boundary.
CompiledFn compile_func(const FuncDecl& f, const CodeGenCtx& ctx) {
    return compile_impl_(f, ctx, /*checked=*/false).compiled;
}

// The checked, structured compile boundary. See compile_impl_ for the contract.
CompileResult compile_func_checked(const FuncDecl& f, const CodeGenCtx& ctx) {
    return compile_impl_(f, ctx, /*checked=*/true);
}

// Emit-only test hook (codegen.hpp): the x86 tree-walker on any host. A
// compile error (cg_fail / CodeGenError) is reported, never propagated.
bool compile_tree_walker_emit_only(const FuncDecl& f, const CodeGenCtx& ctx,
                                   CompiledFn* out, std::string* err) {
    try {
        CompiledFn cf = compile_tree_walker_(f, ctx);
        if (cf.bytes.empty()) {
            if (err) *err = "tree-walker produced no bytes";
            return false;
        }
        if (out) *out = std::move(cf);
        return true;
    } catch (const std::exception& ex) {
        if (err) *err = ex.what();
        return false;
    } catch (...) {
        if (err) *err = "unknown exception";
        return false;
    }
}

} // namespace ember
