// thin_emit.cpp — Stage A c3: the ThinFunction -> x86-64 emit pass.
//
// See thin_emit.hpp for the contract + the VReg materialization model. This
// file reproduces the tree-walker's (src/codegen.cpp compile_func / eval) byte
// sequences keyed off ThinOp, producing a CompiledFn whose JIT'd execution is
// value-equivalent to the tree-walker JIT'ing the same source.
//
// LAZY MODE: no optimization beyond the tree-walker. Value-equivalence, not
// byte-identity. The peephole + AbsFixup/native-fixup lists are correct so the
// .em serializer + Stage 1 peephole compose with the IR path.

#include "audio_abi.hpp"
#include "thin_emit.hpp"
#include "call_layout.hpp"
#include "codegen.hpp"    // CodeGenCtx, GlobalsBlock, ObfOptions
#include "engine.hpp"     // CompiledFn, CompiledNativeBinding
#include "context.hpp"    // TrapReason, context_offsets
#include "module_layout.hpp"  // Red 6: ember_resolve_keyed_dispatch (keyed call lowering)
#include "peephole.hpp"   // PeepholeGuardedRegions, make_stage1_pipeline, PeepholeCtx
#include "x64_emitter.hpp"
#include "x64_numconv_emit.hpp"
#include "sysv_x64_classify.hpp"
#include "thin_ir.hpp"
#include "checked_arith.hpp"
#include "trap_detail_intern.hpp"  // intern_native_budget_detail
#include "trap_locs.hpp"  // GA-DIAG-04: FnDebugLocs, debug_trap_capture_fn
#include "regalloc.hpp"   // RegAllocResult (Stage 3 regalloc map)
#include "ast.hpp"

#include <cassert>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>
#include <algorithm>
#include <array>
#include <limits>
#include <unordered_map>
#include <unordered_set>

// Deliberate faults for the controls of tests/emit_places_test.cpp (5: no check of accesses from rbp, 6: none of places that are only named, 7: none of a
// compare fused with its branch, 8: none of an access through a field address) and of the fuzzer (tools/fuzz/jit_fuzz.py), compiled in only with EMBER_JIT_MUTANTS:
// 1 the left operand is read into the register the right one lives in, 2 a copied struct or array loses its last byte,
// 3 a thrown payload enum loses its last eight bytes, 4 a frame does not tell the collector of its last pointer.
#ifdef EMBER_JIT_MUTANTS
namespace ember { int g_jit_mutant = 0; }
#define JIT_MUT(n) (::ember::g_jit_mutant == (n))
#else
#define JIT_MUT(n) false
#endif

namespace ember {

namespace {

// ─── helpers mirroring CG's static utilities (value_bytes / words_for_type /
//     int_bits / normalize) so this TU is self-contained and does NOT reach
//     into codegen.cpp's anonymous CG struct ───

inline int32_t round16(int32_t n) { return (n + 15) & ~15; }

// F32 / TC5 (defence in depth, mirrors sema's is_registered_struct and
// codegen.cpp's is_struct_value_type): a by-value script struct type is
// always prim=Void with a struct_name in the layout table; an opaque native
// handle (`string`, `vec3`, ...) is prim=I64 with a struct_name. Classify by
// BOTH, so a handle-typed value (including one in deserialized .em IR whose
// Type names a registered struct) never takes the by-value struct size, word
// count, copy or calling convention. Every struct classification in this
// file goes through this one predicate.
static bool is_registered_struct(const Type* t, const StructLayoutTable* structs) {
    return t && structs && t->prim == Prim::Void && !t->is_slice && !t->is_lambda &&
           t->array_len == 0 && !t->is_fn_handle && !t->struct_name.empty() &&
           structs->count(t->struct_name) != 0;
}

// Script-ABI by-value aggregate: a registered struct or a fixed array T[N].
// Native calls (CallNative) continue to use is_registered_struct strictly.
static bool is_by_value_agg(const Type* t, const StructLayoutTable* structs) {
    return is_registered_struct(t, structs) || (t && t->array_len > 0 && !t->is_slice);
}

static int32_t value_bytes(const Type* t, const StructLayoutTable* structs) {
    if (!t) return 8;
    if (t->is_slice || t->is_lambda) return 16;
    if (t->array_len > 0)
        return int32_t(t->array_len) * value_bytes(t->elem.get(), structs);
    if (is_registered_struct(t, structs)) return structs->find(t->struct_name)->second.size;
    switch (t->prim) {
    case Prim::Bool: case Prim::I8: case Prim::U8: return 1;
    case Prim::I16: case Prim::U16: return 2;
    case Prim::I32: case Prim::U32: case Prim::F32: return 4;
    default: return 8;
    }
}

static int32_t words_for_type(const Type* t, const StructLayoutTable* structs) {
    if (t && (t->is_slice || t->is_lambda)) return 2;
    if (is_by_value_agg(t, structs)) return (value_bytes(t, structs) + 7) / 8;
    return 1;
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

// K3: the exact byte width of a scalar global access (1/2/4/8). Derived from
// the type; a narrower meta.width (the lowering's field width) wins, since a
// narrower access is always within the field.
static int global_scalar_width(const Type* t, int32_t meta_width) {
    int w = 8;
    if (t && t->struct_name.empty() && !t->is_fn_handle && !t->is_slice && !t->is_lambda) {
        switch (t->prim) {
        case Prim::Bool: case Prim::I8: case Prim::U8: w = 1; break;
        case Prim::I16: case Prim::U16: w = 2; break;
        case Prim::I32: case Prim::U32: case Prim::F32: w = 4; break;
        default: w = 8; break;
        }
    }
    if ((meta_width == 1 || meta_width == 2 || meta_width == 4) && meta_width < w) w = meta_width;
    return w;
}

// ─── free-function byte helpers (mirrors of codegen.cpp's file-scope helpers) ───

static void store_rax_to_rbp(X64Emitter& e, int32_t off) {
    // REX.W 89 /r  mod=10 reg=rax(0) rm=rbp(5) -> 48 89 85 <disp32>
    e.in_frame(Reg::rbp, off, 8);
    e.byte(0x48); e.byte(0x89); e.byte(0x85); e.imm32(off);
}
static void load_rbp_to_rax(X64Emitter& e, int32_t off) {
    // REX.W 8B /r mod=10 reg=rax(0) rm=rbp(5) -> 48 8B 85 <disp32>
    e.in_frame(Reg::rbp, off, 8, /*load=*/true);
    e.byte(0x48); e.byte(0x8B); e.byte(0x85); e.imm32(off);
}
static void store_xmm0_to_rbp(X64Emitter& e, int32_t off, const Type* t) {
    if (t && t->prim == Prim::F64) e.movsd_mem_xmm(Reg::rbp, off, Xmm::xmm0);
    else e.movss_mem_xmm(Reg::rbp, off, Xmm::xmm0);
}
static void store_xmm0_to_global(X64Emitter& e, int32_t off, const Type* t) {
    e.mov_reg_imm64_external(Reg::r11, AbsFixup::GlobalsBase);
    if (t && t->prim == Prim::F64) e.movsd_mem_xmm(Reg::r11, off, Xmm::xmm0);
    else e.movss_mem_xmm(Reg::r11, off, Xmm::xmm0);
}

// Float `%` helpers called by the FMod emit (xmm0 = dividend, xmm1 = divisor,
// result in xmm0). Matches thin_interp's std::fmod and emit_arm64's
// fmod/fmodf. emit_x64 calls them with the Win64 convention it emits
// everywhere (shadow space; rsi/rdi/xmm6-15 callee-saved). On a non-Windows
// x86-64 host they are declared ms_abi so the callee honours that contract
// (a SysV callee may clobber rsi/rdi/xmm6-15, which the JIT treats as
// preserved).
#if defined(__x86_64__) && !defined(_WIN32)
#define EMBER_THIN_WIN64_ABI __attribute__((ms_abi))
#else
#define EMBER_THIN_WIN64_ABI
#endif
static double EMBER_THIN_WIN64_ABI ember_thin_fmod_f64(double a, double b) { return std::fmod(a, b); }
static float  EMBER_THIN_WIN64_ABI ember_thin_fmod_f32(float a, float b)   { return std::fmod(a, b); }
// Native host-ABI fmod helpers used by SysV x86-64 emit mode (xmm0, xmm1 -> xmm0).
static double ember_thin_fmod_sysv_f64(double a, double b) { return std::fmod(a, b); }
static float  ember_thin_fmod_sysv_f32(float a, float b)   { return std::fmod(a, b); }

// ─── the emit context ───

struct EmitCtx {
    X64Emitter e;
    const ThinFunction& thf;
    const CodeGenCtx& ctx;
    const bool is_sysv;
    const RegAllocResult* ra;  // Stage 3: the regalloc map (thf.ra), or &thf.ra

    // VReg -> storage info. A VReg may be frame-backed (frame_off != 0) and/or
    // currently live in rax (rax_vreg) / xmm0 (xmm0_vreg). The emit prefers the
    // frame slot for materialization (robust across clobbers); falls back to the
    // register if the VReg is the most-recently-produced value still there.
    //
    // Stage 3 (regalloc): when thf.ra.enabled, a VReg in ra.map with in_reg=true
    // lives in its assigned pool register (rbx/rsi/rdi/r12/r13/r15). load_int_vreg
    // does `mov rax, R` for such a VReg; record_dst does `mov R, rax`. A VReg with
    // in_reg=false uses its existing frame slot (the fallback path). The regalloc
    // map is authoritative when enabled; the vregs[] frame_off tracking below is
    // the fallback for non-candidate / non-regalloc VRegs.
    struct VRegInfo {
        int32_t frame_off = 0;   // 0 = not frame-backed
        const Type* type = nullptr;
        int32_t place = 0;       // a FieldAddr: the value is the address rbp + place (0: not such a value)
    };
    std::unordered_map<VReg, VRegInfo> vregs;
    VReg rax_vreg = 0;    // which VReg's int value is currently in rax (0 = unknown)
    VReg xmm0_vreg = 0;   // which VReg's float value is currently in xmm0
    // audio.forward: VReg whose normalized integer value the immediately preceding
    // instruction left in rax (reset before every instruction and at every block entry).
    VReg rax_fwd_vreg = 0;
    const Type* rax_fwd_type = nullptr;
    VReg prev_rax_fwd_vreg = 0;
    const Type* prev_rax_fwd_type = nullptr;
    void set_rax_fwd(VReg v, const Type* t) { rax_fwd_vreg = v; rax_fwd_type = t; }
    void clear_rax_fwd() { rax_fwd_vreg = 0; rax_fwd_type = nullptr; }
    static bool needs_int_norm(const Type* t) {
        return is_plain_bool(t) ||
               (t && t->is_int() && !t->is_fn_handle && t->struct_name.empty() && int_bits(t) < 64);
    }
    static bool same_norm_type(const Type* a, const Type* b) {
        if (!needs_int_norm(b)) return true;
        if (!a || !b) return false;
        if (is_plain_bool(a) && is_plain_bool(b)) return true;
        if (a->is_int() && b->is_int() && !a->is_fn_handle && !b->is_fn_handle &&
            a->struct_name.empty() && b->struct_name.empty())
            return int_bits(a) == int_bits(b) && a->is_uint() == b->is_uint();
        return false;
    }
    bool can_use_prev_rax_fwd(VReg v, const Type* ty = nullptr) const {
        if (!ctx.audio.forward || v == 0 || v != prev_rax_fwd_vreg) return false;
        const Type* want = ty ? ty : vreg_type(v);
        return same_norm_type(prev_rax_fwd_type, want);
    }
    // Stage 3: which VReg is currently in each pool register (0 = unknown).
    // Indexed by the reg_id (Reg enum value). Only pool registers used by the
    // regalloc are tracked. Used to detect when a VReg is already in its
    // register (skip the mov R, rax after a def that left it there).
    std::unordered_map<int32_t, VReg> reg_holds;

    // block labels (indexed by block id)
    std::vector<Label> block_labels;
    // Every block-id use goes through here (TC20 / F14, mirrors emit_arm64's
    // label_for): a block id, branch target or TryCatch catch-block slot
    // outside [0, blocks.size()) — malformed or deserialized IR, or a pass
    // bug — fails the compile instead of indexing past block_labels.
    // (meta.slot is int32_t; a negative slot converts to a huge id.)
    Label label_for(uint64_t block_id, const char* what) const {
        if (block_id >= block_labels.size())
            throw std::runtime_error(std::string("emit_x64: ") + what + " names out-of-range block id " +
                                     std::to_string(block_id) + " (function has " +
                                     std::to_string(block_labels.size()) + " blocks)");
        return block_labels[size_t(block_id)];
    }

    // pending native bindings (for CompiledNativeBinding + JIT-time ptr fill)
    struct PendingNative {
        CompiledNativeBinding binding;
        void* target = nullptr;
    };
    std::vector<PendingNative> pending_natives;

    std::string non_serializable_reason;

    // ── Precise GC root scanning (shadow stack) ──────────────────────────
    // Active only when ctx.use_gc_env. The frame reserves a 24-byte
    // GcFrameRecord region (prev/frame_base/map) at gc_rec_off; the prologue
    // links it onto context_t::gc_frame_head, the epilogue unlinks it. gc_map
    // is the compile-time GcFrameMap built from thf.frame.gc_ptr_frame_offs;
    // its ADDRESS is baked into the prologue. Moved into the CompiledFn at the
    // end. gc_rec_off / gc_rec_base_off / gc_rec_map_off are the rbp-relative
    // (negative) offsets of the record's three fields.
    std::shared_ptr<gc::GcFrameMap> gc_map;
    int32_t gc_rec_off = 0;
    int32_t gc_rec_base_off = 0;
    int32_t gc_rec_map_off = 0;
    bool gc_active() const { return ctx.use_gc_env; }

    // GA-DIAG-04: the pc -> (line, col) table, only under --debug
    // (CodeGenCtx::debug_trap_locs); null keeps release output untouched.
    std::shared_ptr<FnDebugLocs> dbg;

    EmitCtx(const ThinFunction& f, const CodeGenCtx& c)
        : thf(f), ctx(c), is_sysv(c.target_arch == TargetArch::X64_SysV), ra(&f.ra) {
        if (c.debug_trap_locs) {
            dbg = std::make_shared<FnDebugLocs>();
            dbg->fn = f.report_name();
            dbg->smap = c.debug_source_map;
        }
    }

    // Bounds-check / div / overflow / slice-range operands for the debug capture call.
    struct TrapOps {
        Reg idx; bool len_imm; Reg len; int64_t len_v;
        TrapOpMode mode = TrapOpMode::Pair;
        Reg op2 = Reg::rax;
    };

    // audio.cold: trap sequences emitted after the last block instead of inline.
    struct ColdTrap {
        Label at;
        int reason;
        const char* detail;
        bool has_ops;
        TrapOps ops;
        bool from_ctx;
        uint8_t rsp_mod16;
        uint32_t line, col;
    };
    std::vector<ColdTrap> cold_;
    uint32_t cur_line_ = 0, cur_col_ = 0, first_line_ = 0, first_col_ = 0;
    Label cold_trap(int reason, const char* detail, const TrapOps* ops = nullptr, bool from_ctx = false) {
        Label l = e.alloc_label();
        cold_.push_back({l, reason, detail, ops != nullptr, ops ? *ops : TrapOps{Reg::rax, true, Reg::rax, 0},
                         from_ctx, e.rsp_mod16(), cur_line_, cur_col_});
        return l;
    }
    void flush_cold() {
        const uint8_t saved = e.rsp_mod16();
        for (size_t i = 0; i < cold_.size(); ++i) {
            const ColdTrap c = cold_[i];
            e.bind(c.at);
            e.set_rsp_mod16(c.rsp_mod16);
            if (dbg) dbg->note(uint32_t(e.code.size()), c.line ? c.line : first_line_, c.line ? c.col : first_col_);
            emit_trap(c.reason, c.detail, c.has_ops ? &c.ops : nullptr, c.from_ctx);
        }
        e.set_rsp_mod16(saved);
        cold_.clear();
    }

    // Every literal `mov r64, imm64` goes through here so its instruction
    // START is recorded: the Stage-1 SmartImm peephole may rewrite ONLY at
    // these boundaries (a byte scan also matches `48|49 B8..BF` inside other
    // instructions' displacement/immediate fields). Relocatable loads
    // (mov_reg_imm64_external / mov_reg_native) are deliberately not recorded.
    std::vector<uint32_t> imm64_literal_sites;
    void mov_imm64(Reg dst, int64_t imm) {
        imm64_literal_sites.push_back(uint32_t(e.code.size()));
        e.mov_reg_imm64(dst, imm);
    }

    // ─── type / width helpers ───
    const StructLayoutTable* structs() const { return ctx.structs; }

    // Stage B rebind: resolve a CallNative target by symbolic name from the
    // host's ctx.natives table. Returns nullptr if no host table is attached or
    // the name is absent / has no fn_ptr. emit_native_call uses this for a
    // deserialized / hand-built ThinFunction whose native_fn was dropped by the
    // serializer (the design intent was always to rebind by name at emit time,
    // mirroring em_loader's load-time rebind).
    void* resolve_native_ptr(const std::string& name) const {
        if (!ctx.natives) return nullptr;
        auto it = ctx.natives->find(name);
        if (it == ctx.natives->end() || !it->second.fn_ptr) return nullptr;
        return it->second.fn_ptr;
    }

    bool vreg_is_float(VReg v) const {
        auto it = vregs.find(v);
        return it != vregs.end() && it->second.type && it->second.type->is_float();
    }
    bool vreg_is_slice(VReg v) const {
        auto it = vregs.find(v);
        return it != vregs.end() && it->second.type &&
               (it->second.type->is_slice || it->second.type->is_lambda);
    }
    const Type* vreg_type(VReg v) const {
        auto it = vregs.find(v);
        return it != vregs.end() ? it->second.type : nullptr;
    }

    // ─── Stage 3: regalloc helpers ───
    // The regalloc map (thf.ra) is authoritative when ra->enabled. These helpers
    // query it. When regalloc is off (ra == nullptr or !ra->enabled), every query
    // returns the "not in reg / use frame" answer, so the emit falls back to the
    // existing all-frame-slot path — byte-identical to the pre-Stage-3 emit.
    const RegAllocResult::Assign* ra_get(VReg v) const {
        if (!ra || !ra->enabled) return nullptr;
        auto it = ra->map.find(v);
        return it != ra->map.end() ? &it->second : nullptr;
    }
    bool ra_in_reg(VReg v) const {
        const auto* a = ra_get(v);
        return a && a->in_reg;
    }
    Reg ra_reg(VReg v) const {
        const auto* a = ra_get(v);
        return (a && a->in_reg) ? Reg(a->reg_id) : Reg::rax;
    }
    // The frame_off to use for a spilled (in_reg=false) VReg. When regalloc is
    // on, this is the regalloc's frame_off (which is the VReg's existing slot).
    // When regalloc is off, the caller uses the instruction's meta.frame_off
    // (the existing behavior).
    int32_t ra_frame_off(VReg v) const {
        const auto* a = ra_get(v);
        return (a && !a->in_reg) ? a->frame_off : 0;
    }
    bool ra_promoted_frame(int32_t off) const {
        return ra && ra->enabled && ra->frame_reg_map.find(off) != ra->frame_reg_map.end();
    }
    Reg ra_frame_reg(int32_t off) const {
        auto it = ra->frame_reg_map.find(off);
        return it != ra->frame_reg_map.end() ? Reg(it->second) : Reg::rax;
    }

    // ─── GA-PERF-04: XMM float regalloc helpers (strictly behind audio.regs) ───
    const RegAllocResult::FpAssign* ra_fp_get(VReg v) const {
        if (!ctx.audio.regs || !ra || !ra->fp_enabled) return nullptr;
        auto it = ra->fp_map.find(v);
        return it != ra->fp_map.end() ? &it->second : nullptr;
    }
    bool ra_fp_in_reg(VReg v) const {
        const auto* a = ra_fp_get(v);
        return a && a->in_reg;
    }
    Xmm ra_fp_reg(VReg v) const {
        const auto* a = ra_fp_get(v);
        return (a && a->in_reg) ? Xmm(a->reg_id) : Xmm::xmm0;
    }
    bool ra_fp_is_f64(VReg v) const {
        const auto* a = ra_fp_get(v);
        return a ? a->is_f64 : true;
    }
    bool ra_fp_promoted_frame(int32_t off) const {
        return ctx.audio.regs && ra && ra->fp_enabled &&
               ra->fp_frame_reg_map.find(off) != ra->fp_frame_reg_map.end();
    }
    RegAllocResult::FpFrameSlot ra_fp_frame(int32_t off) const {
        auto it = ra->fp_frame_reg_map.find(off);
        return it != ra->fp_frame_reg_map.end() ? it->second : RegAllocResult::FpFrameSlot{int32_t(Xmm::xmm0), true};
    }
    void emit_fp_mov(bool f64, Xmm dst, Xmm src) {
        if (dst == src) return;
        if (f64) e.movsd_xmm_xmm(dst, src);
        else     e.movss_xmm_xmm(dst, src);
    }
    void emit_sse_binop(ThinOp op, bool f64, Xmm dst, Xmm src) {
        switch (op) {
        case ThinOp::FAdd: if (f64) e.addsd_xmm(dst, src); else e.addss_xmm(dst, src); break;
        case ThinOp::FSub: if (f64) e.subsd_xmm(dst, src); else e.subss_xmm(dst, src); break;
        case ThinOp::FMul: if (f64) e.mulsd_xmm(dst, src); else e.mulss_xmm(dst, src); break;
        case ThinOp::FDiv: if (f64) e.divsd_xmm(dst, src); else e.divss_xmm(dst, src); break;
        default: break;
        }
    }
    void emit_mov_xmm_rax(Xmm dst, bool f64) {
        e.byte(0x66);
        const bool ext = X64Emitter::is_extended(Reg(uint8_t(dst)));
        if (f64 || ext) e.byte(X64Emitter::rex(f64, ext, false, false));
        e.byte(0x0F); e.byte(0x6E);
        e.byte(X64Emitter::modrm(0b11, Reg(uint8_t(dst)), Reg::rax));
    }
    void load_fp_imm(Xmm dst, bool f64, double val) {
        if (f64) {
            uint64_t bits; std::memcpy(&bits, &val, 8);
            mov_imm64(Reg::rax, int64_t(bits));
        } else {
            float fv = float(val); uint32_t bits; std::memcpy(&bits, &fv, 4);
            mov_imm64(Reg::rax, int64_t(int32_t(bits)));
        }
        emit_mov_xmm_rax(dst, f64);
    }
    void emit_cvt_fp(bool from_f64, Xmm dst, Xmm src) {
        // cvtsd2ss: F2 [REX] 0F 5A /r; cvtss2sd: F3 [REX] 0F 5A /r
        e.byte(from_f64 ? 0xF2 : 0xF3);
        const bool rx = X64Emitter::is_extended(Reg(uint8_t(dst)));
        const bool rb = X64Emitter::is_extended(Reg(uint8_t(src)));
        if (rx || rb) e.byte(X64Emitter::rex(false, rx, false, rb));
        e.byte(0x0F); e.byte(0x5A);
        e.byte(X64Emitter::modrm(0b11, Reg(uint8_t(dst)), Reg(uint8_t(src))));
    }
    Xmm resolve_fp_operand(VReg v, Xmm scratch, bool f64) {
        if (ra_fp_in_reg(v)) return ra_fp_reg(v);
        auto it = vregs.find(v);
        if (it != vregs.end() && it->second.frame_off != 0) {
            const int32_t off = it->second.frame_off;
            if (!is_emitter_slot(off) && ra_fp_promoted_frame(off)) {
                return Xmm(ra_fp_frame(off).reg_id);
            }
            const bool is_f32 = it->second.type ? (it->second.type->prim == Prim::F32) : !f64;
            require_raw_home_bytes(v, it->second.type, is_f32 ? 4 : 8, "float");
            require_no_saved_reg_bytes(v, off, is_f32 ? 4 : 8, "float");
            if (is_f32) e.movss_xmm_mem(scratch, Reg::rbp, off);
            else        e.movsd_xmm_mem(scratch, Reg::rbp, off);
            if (scratch == Xmm::xmm0) xmm0_vreg = v;
            return scratch;
        }
        if (v != 0 && v == xmm0_vreg) {
            if (scratch != Xmm::xmm0) emit_fp_mov(f64, scratch, Xmm::xmm0);
            return scratch;
        }
        fail_unhomed("float", v);
        return scratch;
    }
    void pin_fp_dst(VReg dst, const ThinMeta& meta, const Type* ty) {
        if (dst == 0) return;
        if (ra_fp_in_reg(dst)) {
            emit_fp_mov(ra_fp_is_f64(dst), ra_fp_reg(dst), Xmm::xmm0);
            vregs[dst].type = ty;
            return;
        }
        if (meta.frame_off != 0) {
            store_xmm0_to_rbp(e, meta.frame_off, ty);
            vregs[dst].frame_off = meta.frame_off;
        }
    }
    void emit_fp_binop_operands(const ThinInstr& in, Xmm target, bool skip_pin) {
        const bool f64 = !in.meta.is_f32;
        const bool is_comm = (in.op == ThinOp::FAdd || in.op == ThinOp::FMul);
        Xmm lhs = resolve_fp_operand(in.src1, Xmm::xmm1, f64);
        Xmm rhs = Xmm::xmm0;
        if (in.src2 == 0) load_fp_imm(Xmm::xmm0, f64, in.imm.f);
        else              rhs = resolve_fp_operand(in.src2, Xmm::xmm0, f64);

        if (target == lhs) {
            emit_sse_binop(in.op, f64, target, rhs);
        } else if (is_comm && target == rhs) {
            emit_sse_binop(in.op, f64, target, lhs);
        } else if (target != rhs) {
            emit_fp_mov(f64, target, lhs);
            emit_sse_binop(in.op, f64, target, rhs);
        } else {
            // Non-commutative and target aliases rhs (e.g. target = lhs - target):
            // stage lhs in xmm2 so rhs is not overwritten before the op.
            emit_fp_mov(f64, Xmm::xmm2, lhs);
            emit_sse_binop(in.op, f64, Xmm::xmm2, rhs);
            emit_fp_mov(f64, target, Xmm::xmm2);
        }

        if (target == Xmm::xmm0) xmm0_vreg = in.dst;
        else                     xmm0_vreg = 0;

        if (!skip_pin) {
            if (in.dst != 0) {
                VRegInfo info;
                info.type = in.meta.type;
                vregs[in.dst] = info;
            }
            if (ra_fp_in_reg(in.dst)) {
                if (target != ra_fp_reg(in.dst))
                    emit_fp_mov(f64, ra_fp_reg(in.dst), target);
            } else if (in.meta.frame_off != 0 && in.dst != 0) {
                if (target != Xmm::xmm0) emit_fp_mov(f64, Xmm::xmm0, target);
                store_xmm0_to_rbp(e, in.meta.frame_off, in.meta.type);
                vregs[in.dst].frame_off = in.meta.frame_off;
            }
        }
    }

    // ALU helpers for operand-aware ISel (audio.operands / audio.cold).
    // ext: 0=add, 1=or, 4=and, 5=sub, 6=xor, 7=cmp.
    void emit_alu_reg_imm(Reg dst, uint8_t ext, int32_t imm) {
        e.byte(X64Emitter::rex(true, false, false, X64Emitter::is_extended(dst)));
        if (imm >= -128 && imm <= 127) {
            e.byte(0x83);
            e.byte(X64Emitter::modrm(0b11, Reg(ext), dst));
            e.byte(uint8_t(int8_t(imm)));
        } else {
            e.byte(0x81);
            e.byte(X64Emitter::modrm(0b11, Reg(ext), dst));
            e.imm32(imm);
        }
    }
    void emit_alu_reg_reg(ThinOp op, Reg dst, Reg src) {
        switch (op) {
        case ThinOp::Add: e.add_reg_reg(dst, src); break;
        case ThinOp::Sub: e.sub_reg_reg(dst, src); break;
        case ThinOp::Mul: e.imul_reg_reg(dst, src); break;
        case ThinOp::And:
            e.byte(X64Emitter::rex(true, X64Emitter::is_extended(src), false, X64Emitter::is_extended(dst)));
            e.byte(0x21);
            e.byte(X64Emitter::modrm(0b11, src, dst));
            break;
        case ThinOp::Or:
            e.byte(X64Emitter::rex(true, X64Emitter::is_extended(src), false, X64Emitter::is_extended(dst)));
            e.byte(0x09);
            e.byte(X64Emitter::modrm(0b11, src, dst));
            break;
        case ThinOp::Xor:
            e.byte(X64Emitter::rex(true, X64Emitter::is_extended(src), false, X64Emitter::is_extended(dst)));
            e.byte(0x31);
            e.byte(X64Emitter::modrm(0b11, src, dst));
            break;
        case ThinOp::Shl:
            e.byte(X64Emitter::rex(true, false, false, X64Emitter::is_extended(dst)));
            e.byte(0xD3);
            e.byte(X64Emitter::modrm(0b11, Reg(4), dst));
            break;
        default: break;
        }
    }
    void emit_shift_reg_imm(Reg dst, uint8_t ext, uint8_t imm) {
        e.byte(X64Emitter::rex(true, false, false, X64Emitter::is_extended(dst)));
        e.byte(0xC1);
        e.byte(X64Emitter::modrm(0b11, Reg(ext), dst));
        e.byte(imm);
    }
    void emit_shift_reg_cl(Reg dst, uint8_t ext) {
        e.byte(X64Emitter::rex(true, false, false, X64Emitter::is_extended(dst)));
        e.byte(0xD3);
        e.byte(X64Emitter::modrm(0b11, Reg(ext), dst));
    }
    void emit_imul_reg_imm(Reg dst, int32_t imm) {
        const bool ext = X64Emitter::is_extended(dst);
        e.byte(X64Emitter::rex(true, ext, false, ext));
        if (imm >= -128 && imm <= 127) {
            e.byte(0x6B);
            e.byte(X64Emitter::modrm(0b11, dst, dst));
            e.byte(uint8_t(int8_t(imm)));
        } else {
            e.byte(0x69);
            e.byte(X64Emitter::modrm(0b11, dst, dst));
            e.imm32(imm);
        }
    }
    void normalize_reg(Reg r, const Type* t) {
        if (r == Reg::rax) { normalize_rax(t); return; }
        if (is_plain_bool(t)) {
            // REX is required when r >= 4 so sil/dil are addressed instead of dh/bh.
            e.byte(X64Emitter::rex(false, X64Emitter::is_extended(r), false, X64Emitter::is_extended(r)));
            e.byte(0x0F); e.byte(0xB6); e.byte(X64Emitter::modrm(0b11, r, r));
            return;
        }
        if (!t || !t->is_int() || t->is_fn_handle || !t->struct_name.empty()) return;
        const int bits = int_bits(t);
        if (bits == 64) return;
        if (bits == 32) {
            if (t->is_uint()) {
                if (X64Emitter::is_extended(r))
                    e.byte(X64Emitter::rex(false, true, false, true));
                e.byte(0x89); e.byte(X64Emitter::modrm(0b11, r, r));
            } else {
                e.byte(X64Emitter::rex(true, X64Emitter::is_extended(r), false, X64Emitter::is_extended(r)));
                e.byte(0x63); e.byte(X64Emitter::modrm(0b11, r, r));
            }
            return;
        }
        emit_shift_reg_imm(r, 4, uint8_t(64 - bits));
        emit_shift_reg_imm(r, t->is_uint() ? 5 : 7, uint8_t(64 - bits));
    }
    // Resolve scalar int VReg `v` into a GP register holding its normalized value.
    // Returns a resident pool/promoted register directly (0 instructions) when no
    // normalization is required, or `Reg::rax` when forwarded by the preceding
    // instruction (audio.forward); otherwise loads into `scratch`.
    Reg resolve_int_operand(VReg v, Reg scratch, bool allow_rax_fwd) {
        const Type* ty = vreg_type(v);
        if (allow_rax_fwd && can_use_prev_rax_fwd(v, ty)) return Reg::rax;
        if (ra_in_reg(v)) {
            Reg r = ra_reg(v);
            if (!needs_int_norm(ty)) return r;
            if (scratch != r) e.mov_reg_reg(scratch, r);
            normalize_reg(scratch, ty);
            if (scratch == Reg::rax) rax_vreg = v;
            return scratch;
        }
        auto it = vregs.find(v);
        if (it != vregs.end() && is_emitter_slot(it->second.frame_off)) {
            e.load_reg_mem(scratch, Reg::rbp, it->second.frame_off);
            normalize_reg(scratch, it->second.type);
            if (scratch == Reg::rax) rax_vreg = v;
            return scratch;
        }
        int32_t off = 0;
        if (ra && ra->enabled) {
            int32_t ra_off = ra_frame_off(v);
            if (ra_off != 0) off = ra_off;
        }
        if (off == 0 && it != vregs.end()) off = it->second.frame_off;
        const Type* load_ty = it != vregs.end() ? it->second.type : ty;
        if (off != 0) {
            if (ra_promoted_frame(off)) {
                Reg r = ra_frame_reg(off);
                if (!needs_int_norm(load_ty)) return r;
                if (scratch != r) e.mov_reg_reg(scratch, r);
            } else {
                e.load_reg_mem(scratch, Reg::rbp, off);
            }
            normalize_reg(scratch, load_ty);
            if (scratch == Reg::rax) rax_vreg = v;
            return scratch;
        }
        if (v != 0 && v == rax_vreg) {
            if (scratch != Reg::rax) e.mov_reg_reg(scratch, Reg::rax);
            return scratch;
        }
        fail_unhomed("int", v);
    }

    // The register a scalar int VReg already lives in (its pool register, or the
    // one its home slot is promoted to), or rax when reading it takes a load.
    // Whoever writes an operand into a register of its own choice asks this
    // about the operands that are still to be read.
    Reg int_resident_reg(VReg v) const {
        if (v == 0) return Reg::rax;
        if (ra_in_reg(v)) return ra_reg(v);
        auto it = vregs.find(v);
        int32_t off = it != vregs.end() ? it->second.frame_off : 0;
        if (is_emitter_slot(off)) return Reg::rax;
        if (const int32_t ro = ra_frame_off(v); ro != 0) off = ro;
        return off != 0 && ra_promoted_frame(off) ? ra_frame_reg(off) : Reg::rax;
    }

    // ─── normalize rax to a type's int width (mirrors CG::normalize_rax) ───
    // A plain bool is a 1-byte value: zero-extend its low byte. Without this
    // an 8-byte frame read of a packed bool struct field (the ordinary
    // LoadFrame path, and every reload of a VReg homed at the field) pulled
    // the 7 neighbouring bytes (the next fields, or the saved rbx) into the
    // bool, so `s.f == true`, `!s.f` and `if (s.f)` disagreed with the stored
    // value (K3; emit_arm64's K3-N2).
    static bool is_plain_bool(const Type* t) {
        return t && t->prim == Prim::Bool && !t->is_slice && !t->is_lambda &&
               t->array_len == 0 && t->struct_name.empty() && !t->is_fn_handle;
    }
    void normalize_rax(const Type* t) {
        if (is_plain_bool(t)) {
            e.byte(0x0F); e.byte(0xB6); e.byte(0xC0);   // movzx eax, al (zero-extends rax)
            return;
        }
        if (!t || !t->is_int() || t->is_fn_handle || !t->struct_name.empty()) return;
        int bits = int_bits(t);
        if (bits == 64) return;
        if (bits == 32) {
            if (t->is_uint()) { e.byte(0x89); e.byte(0xC0); }       // mov eax,eax
            else { e.byte(0x48); e.byte(0x63); e.byte(0xC0); }      // movsxd rax,eax
            return;
        }
        // shl rax, 64-bits; then sar (signed) or shr (unsigned) 64-bits
        e.byte(0x48); e.byte(0xC1); e.byte(0xE0); e.byte(uint8_t(64 - bits));
        e.byte(0x48); e.byte(0xC1); e.byte(t->is_uint() ? 0xE8 : 0xF8); e.byte(uint8_t(64 - bits));
    }

    // ─── copy_bytes / store_rax_bytes (mirrors CG's helpers) ───
    // ─── places of the frame that are only named (the accesses themselves are checked by the emitter: X64Emitter::in_frame) ───
    // The place an instruction names by two numbers, summed in 64 bits: a pair that wraps around 32 bits must not pass as a place inside.
    int32_t field_place(const ThinInstr& in) const {
        const int64_t at = int64_t(in.meta.frame_off) + int64_t(in.meta.field_off);
        if (!JIT_MUT(6)) e.in_frame(Reg::rbp, at, 1);
        return int32_t(at);
    }
    // An access of `span` bytes at [base + disp] where `base` is an address a FieldAddr made: as if the access named the place itself.
    void check_place_access(VReg base, int64_t disp, int64_t span) const {
        const auto it = vregs.find(base);
        if (it != vregs.end() && it->second.place != 0 && !JIT_MUT(8)) e.in_frame(Reg::rbp, int64_t(it->second.place) + disp, span);
    }
    static int64_t access_bytes(const Type* ty, int32_t width) {
        if (ty && ty->is_float()) return ty->prim == Prim::F32 ? 4 : 8;
        if (ty && (ty->is_slice || ty->is_lambda)) return 16;
        return width == 1 || width == 2 || width == 4 ? width : 8;      // as the access is written (load_elem_to_rax, store_rax_elem)
    }
    // A result a fusion leaves unwritten: its slot must be a place of the frame all the same, as the store would have asked.
    void check_unwritten_home(const ThinInstr& in) const {
        const Type* t = in.meta.type;
        if (in.meta.frame_off != 0 && !JIT_MUT(7)) e.in_frame(Reg::rbp, in.meta.frame_off, in.op != ThinOp::Cmp && t && t->is_float() && t->prim == Prim::F32 ? 4 : 8);
    }
    void check_local_array(const ThinInstr& in) const {       // the base of a local array; with a constant index the element too
        if (JIT_MUT(6)) return;
        e.in_frame(Reg::rbp, in.meta.frame_off, 1);
        if (in.src2 != 0) return;
        const int64_t w = in.meta.width > 1 ? in.meta.width : 1, far = int64_t(1) << 40, i = in.imm.i;
        const int64_t at = i > far / w ? far : i < -(far / w) ? -far : int64_t(in.meta.frame_off) + i * w;   // saturated: it must not wrap back into the frame
        e.in_frame(Reg::rbp, at, w);
    }
    void check_backing_array(const ThinInstr& in) const {     // MakeSlice over a local array: every later access is checked against this length only
        if (JIT_MUT(6)) return;
        const Type* t = in.meta.type;
        const Type* el = t && t->elem ? t->elem.get() : nullptr;
        const int64_t each = el ? std::max<int64_t>(value_bytes(el, structs()), 0) : 1;
        e.in_frame(Reg::rbp, in.meta.frame_off, in.meta.len < 0 ? -1 : std::max<int64_t>(each * in.meta.len, 1));
    }
    void copy_bytes(Reg dst_base, int32_t dst_off, Reg src_base, int32_t src_off, int32_t total_bytes) {
        int32_t done = 0;
        while (done < total_bytes) {
            int32_t remaining = total_bytes - done;
            int chunk = remaining >= 8 ? 8 : remaining >= 4 ? 4 : remaining >= 2 ? 2 : 1;
            e.load_elem_to_rax(src_base, src_off + done, chunk, false);
            e.store_rax_elem(dst_base, dst_off + done, chunk);
            done += chunk;
        }
        if (total_bytes > 0) rax_vreg = 0;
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
        rax_vreg = 0;
    }
    void store_rax_bytes(Reg base, int32_t off, int32_t nbytes) {
        int32_t done = 0;
        while (done < nbytes) {
            int chunk = nbytes - done >= 4 ? 4 : nbytes - done >= 2 ? 2 : 1;
            e.store_rax_elem(base, off + done, chunk);
            done += chunk;
            if (done < nbytes) e.shr_reg_imm8(Reg::rax, uint8_t(chunk * 8));
        }
    }

    // ─── trap / safety guards (mirrors CG's emit_* helpers) ───
    // GA-DIAG-04: under --debug, call the location-capture function before the
    // (unchanged) trap-stub sequence. `sysv_style`: SysV or Win64 register set.
    // Emits nothing when no capture function exists for the ABI (WASM / aarch64).
    void emit_debug_capture(bool sysv_style, const TrapOps* ops) {
        if (!dbg) return;
        const bool is_ex = ops && trap_op_mode_is_ex(ops->mode);
        const void* cap = is_ex
            ? debug_trap_capture_ex_fn(sysv_style ? TrapCaptureAbi::Native : TrapCaptureAbi::Win64)
            : debug_trap_capture_fn(sysv_style ? TrapCaptureAbi::Native : TrapCaptureAbi::Win64,
                                    ops != nullptr);
        if (!cap) return;
        if (ops) {
            auto staging = [](Reg r) { return r == Reg::r10 || r == Reg::r11; };
            if (staging(ops->idx) || (!ops->len_imm && ops->mode != TrapOpMode::Single && staging(ops->len)) ||
                (ops->mode == TrapOpMode::Triple && staging(ops->op2)))
                throw std::logic_error("emit_trap: trap operand lives in a capture staging register");
            if (sysv_style && ops->mode == TrapOpMode::Triple) {
                e.push(ops->op2);
                e.mov_reg_reg(Reg::r10, ops->idx);
                e.mov_reg_reg(Reg::r11, ops->len);
                e.pop(Reg::r8);
            } else if (!sysv_style && ops->mode == TrapOpMode::Triple) {
                e.store_reg_mem(Reg::rsp, 32, ops->op2);
                e.mov_reg_reg(Reg::r10, ops->idx);
                e.mov_reg_reg(Reg::r11, ops->len);
            } else {
                e.mov_reg_reg(Reg::r10, ops->idx);
                if (ops->mode == TrapOpMode::Single) mov_imm64(Reg::r11, 0);
                else if (ops->len_imm)               mov_imm64(Reg::r11, ops->len_v);
                else                                 e.mov_reg_reg(Reg::r11, ops->len);
                if (is_ex) {
                    if (sysv_style) mov_imm64(Reg::r8, 0);
                    else { mov_imm64(Reg::rax, 0); e.store_reg_mem(Reg::rsp, 32, Reg::rax); }
                }
            }
        }
        if (sysv_style) {
            if (ctx.use_context_reg) e.mov_reg_reg(Reg::rdi, Reg::r14);
            else                     mov_imm64(Reg::rdi, int64_t(ctx.trap_ctx));
            e.mov_reg_reg(Reg::rsi, Reg::rbp);
            if (ops) { e.mov_reg_reg(Reg::rdx, Reg::r10); e.mov_reg_reg(Reg::rcx, Reg::r11); }
            if (is_ex) mov_imm64(Reg::r9, int64_t(ops->mode));
            mov_imm64(Reg::r11, host_address(ctx, cap, "debug_trap_capture"));
            e.require_win64_call_alignment();
            e.call_reg(Reg::r11);
        } else {
            if (is_ex) {
                mov_imm64(Reg::rax, int64_t(ops->mode));
                e.store_reg_mem(Reg::rsp, 40, Reg::rax);
            }
            if (ctx.use_context_reg) e.mov_reg_reg(Reg::rcx, Reg::r14);
            else                     mov_imm64(Reg::rcx, int64_t(ctx.trap_ctx));
            e.mov_reg_reg(Reg::rdx, Reg::rbp);
            if (ops) { e.mov_reg_reg(Reg::r8, Reg::r10); e.mov_reg_reg(Reg::r9, Reg::r11); }
            mov_imm64(Reg::rax, host_address(ctx, cap, "debug_trap_capture"));
            e.require_win64_call_alignment();
            e.call_reg(Reg::rax);
        }
    }
    // reason_from_ctx: the reason is read from context_t::pending_trap_flag AFTER the debug-location capture
    // (the capture call clobbers r10/r11 and the argument registers); reason_ord is then ignored.
    void emit_trap(int reason_ord, const char* detail, const TrapOps* ops = nullptr, bool reason_from_ctx = false) {
        if (ctx.trap_stub) {
            if (non_serializable_reason.empty())
                non_serializable_reason = "trap stub/context/detail pointers require a host runtime binding";
            if (is_sysv) {
                const int32_t call_frame = e.sysv_call_frame_size(0);
                if (call_frame > 0) e.sub_reg_imm32(Reg::rsp, call_frame);
                emit_debug_capture(true, ops);
                if (ctx.use_context_reg) e.mov_reg_reg(Reg::rdi, Reg::r14);
                else                     mov_imm64(Reg::rdi, int64_t(ctx.trap_ctx));
                if (reason_from_ctx) e.load_reg_mem8_zx(Reg::rsi, Reg::r14, context_offsets::pending_trap_flag());
                else                 mov_imm64(Reg::rsi, int64_t(reason_ord));
                mov_imm64(Reg::rdx, host_address(ctx, detail, detail));
                mov_imm64(Reg::r11, int64_t(ctx.trap_stub));
                e.xor_eax_eax();
                e.require_win64_call_alignment();
                e.call_reg(Reg::r11);
                e.byte(0x0F); e.byte(0x0B); // ud2
                if (call_frame > 0) e.add_reg_imm32(Reg::rsp, call_frame);
            } else {
                const int32_t frame_need = (ops && trap_op_mode_is_ex(ops->mode)) ? 48 : 32;
                const int32_t call_frame = e.win64_call_frame_size(frame_need);
                e.sub_reg_imm32(Reg::rsp, call_frame);
                emit_debug_capture(false, ops);
                if (ctx.use_context_reg) e.mov_reg_reg(Reg::rcx, Reg::r14);
                else                     mov_imm64(Reg::rcx, int64_t(ctx.trap_ctx));
                if (reason_from_ctx) e.load_reg_mem8_zx(Reg::rdx, Reg::r14, context_offsets::pending_trap_flag());
                else                 mov_imm64(Reg::rdx, int64_t(reason_ord));
                mov_imm64(Reg::r8,  host_address(ctx, detail, detail));
                mov_imm64(Reg::rax, int64_t(ctx.trap_stub));
                e.require_win64_call_alignment();
                e.call_reg(Reg::rax);
                e.byte(0x0F); e.byte(0x0B); // ud2
                e.add_reg_imm32(Reg::rsp, call_frame);
            }
        } else {
            e.byte(0x0F); e.byte(0x0B); // ud2
        }
    }
    void emit_budget_check(int64_t body_cost, const char* detail) {
        if (!ctx.emit_budget_checks || body_cost <= 0) return;
        const int32_t encoded_cost = body_cost > std::numeric_limits<int32_t>::max()
            ? std::numeric_limits<int32_t>::max() : int32_t(body_cost);
        if (!ctx.use_context_reg && !ctx.budget_ptr) return;
        if (!ctx.use_context_reg && non_serializable_reason.empty())
            non_serializable_reason = "instruction-budget storage is process-local";
        if (ctx.audio.cold && ctx.use_context_reg) {
            // The trap fires when budget <= 0 OR budget <= cost. Since cost > 0,
            // `sub r10, cost; jle trap` is exact for all int64 values including
            // INT64_MIN (wrap sets SF=0, OF=1, so jle is taken).
            const Label bad = cold_trap(int(TrapReason::BudgetExceeded), detail);
            e.load_reg_mem(Reg::r10, Reg::r14, context_offsets::budget());
            emit_alu_reg_imm(Reg::r10, 5 /*sub*/, encoded_cost);
            e.jcc(Cond::le, bad);
            e.store_reg_mem(Reg::r14, context_offsets::budget(), Reg::r10);
            return;
        }
        // Compare before subtracting: signed subtraction of a very negative
        // counter can wrap positive and otherwise bypass exhaustion.
        if (ctx.use_context_reg) {
            e.load_reg_mem(Reg::r10, Reg::r14, context_offsets::budget());
        } else {
            mov_imm64(Reg::r11, int64_t(ctx.budget_ptr));
            e.load_reg_mem(Reg::r10, Reg::r11, 0);
        }
        e.cmp_reg_imm32(Reg::r10, 0);
        Label cont = e.alloc_label(), trap = e.alloc_label();
        e.jcc(Cond::le, trap);
        e.cmp_reg_imm32(Reg::r10, encoded_cost);
        e.jcc(Cond::be, trap);  // unsigned <= after positivity check
        e.sub_reg_imm32(Reg::r10, encoded_cost);
        if (ctx.use_context_reg) e.store_reg_mem(Reg::r14, context_offsets::budget(), Reg::r10);
        else                     e.store_reg_mem(Reg::r11, 0, Reg::r10);
        e.jmp(cont);
        e.bind(trap);
        emit_trap(int(TrapReason::BudgetExceeded), detail);
        e.bind(cont);
    }
    // CodeGenCtx::native_budget_recheck: right after a CallNative returns (rsp back at frame alignment),
    // deliver a pending trap, else trap BudgetExceeded when the native left the budget at or below 0.
    // The fast path touches only r10 and the flags: rax, rdx, xmm0 and xmm1 (the native's result) survive.
    void emit_native_budget_recheck(const ThinInstr& in) {
        if (!ctx.native_budget_recheck || !ctx.emit_budget_checks || !ctx.trap_stub || !ctx.use_context_reg) return;
        if (ctx.audio.cold) {
            e.load_reg_mem8_zx(Reg::r10, Reg::r14, context_offsets::pending_trap_flag());
            e.test_reg32(Reg::r10, Reg::r10);
            e.jcc(Cond::ne, cold_trap(int(TrapReason::BudgetExceeded), "pending trap", nullptr, /*from_ctx=*/true));
            e.load_reg_mem(Reg::r10, Reg::r14, context_offsets::budget());
            e.cmp_reg_imm32(Reg::r10, 0);
            e.jcc(Cond::le, cold_trap(int(TrapReason::BudgetExceeded), intern_native_budget_detail(in.meta.native_name)));
            return;
        }
        Label pending = e.alloc_label(), budget = e.alloc_label(), cont = e.alloc_label();
        e.load_reg_mem8_zx(Reg::r10, Reg::r14, context_offsets::pending_trap_flag());
        e.test_reg32(Reg::r10, Reg::r10);
        e.jcc(Cond::ne, pending);
        e.load_reg_mem(Reg::r10, Reg::r14, context_offsets::budget());
        e.cmp_reg_imm32(Reg::r10, 0);
        e.jcc(Cond::le, budget);
        e.jmp(cont);
        e.bind(pending);
        emit_trap(int(TrapReason::BudgetExceeded), "pending trap", nullptr, /*reason_from_ctx=*/true);
        e.bind(budget);
        emit_trap(int(TrapReason::BudgetExceeded), intern_native_budget_detail(in.meta.native_name));
        e.bind(cont);
    }
    void emit_depth_check() {
        if (!ctx.emit_depth_checks) return;
        if (!ctx.use_context_reg && !ctx.depth_ptr) return;
        if (!ctx.use_context_reg && non_serializable_reason.empty())
            non_serializable_reason = "call-depth storage is process-local";
        if (ctx.audio.cold && ctx.use_context_reg) {
            const Label bad = cold_trap(int(TrapReason::StackOverflow), "stack overflow: call depth exceeded");
            e.load_reg_mem32(Reg::r10, Reg::r14, context_offsets::depth());
            e.load_reg_mem32(Reg::rax, Reg::r14, context_offsets::max_depth());
            e.sub_reg_imm32(Reg::rax, 1);
            e.cmp_reg_imm32(Reg::r10, 0);
            e.jcc(Cond::l, bad);
            if (ctx.emit_stack_limit_check) {
                // GA-SAFE-06: cmp rsp, [r14 + stack_limit]; jb trap (limit 0 never traps)
                e.byte(0x49); e.byte(0x3B); e.byte(0xA6); e.imm32(context_offsets::stack_limit());
                e.jcc(Cond::b, bad);
            }
            e.cmp_reg_reg(Reg::r10, Reg::rax);
            e.jcc(Cond::ge, bad);
            e.add_reg_imm32(Reg::r10, 1);
            e.store_reg_mem32(Reg::r14, context_offsets::depth(), Reg::r10);
            return;
        }
        // Compare before incrementing so INT32_MAX cannot wrap negative and
        // pass the signed depth check. Preserve the historical ++depth < max
        // boundary by requiring current depth < max-1.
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
        Label ok = e.alloc_label(), trap = e.alloc_label(), after = e.alloc_label();
        e.jcc(Cond::l, trap);
        if (ctx.use_context_reg && ctx.emit_stack_limit_check) {
            // GA-SAFE-06: cmp rsp, [r14 + stack_limit]; jb trap (limit 0 never traps)
            e.byte(0x49); e.byte(0x3B); e.byte(0xA6); e.imm32(context_offsets::stack_limit());
            e.jcc(Cond::b, trap);
        }
        e.cmp_reg_reg(Reg::r10, Reg::rax);
        e.jcc(Cond::l, ok);
        e.jmp(trap);
        e.bind(ok);
        e.add_reg_imm32(Reg::r10, 1);
        if (ctx.use_context_reg) e.store_reg_mem32(Reg::r14, context_offsets::depth(), Reg::r10);
        else                     e.store_reg_mem32(Reg::r11, 0, Reg::r10);
        e.jmp(after);
        e.bind(trap);
        emit_trap(int(TrapReason::StackOverflow), "stack overflow: call depth exceeded");
        e.bind(after);
    }
    void emit_depth_leave() {
        if (!ctx.emit_depth_checks) return;
        if (!ctx.use_context_reg && !ctx.depth_ptr) return;
        if (ctx.use_context_reg) {
            e.byte(0x41); e.byte(0xFF); e.byte(0x8E); e.imm32(context_offsets::depth());
        } else {
            mov_imm64(Reg::r10, int64_t(ctx.depth_ptr));
            // dec dword ptr [r10]  (41 FF 0A: REX.B only). depth_ptr is an
            // int32_t*; the REX.W form (49 FF 0A = dec qword) would read-modify-
            // write the 4 bytes after the counter (context_t::max_call_depth, or
            // out of bounds for a standalone int32).
            e.byte(0x41); e.byte(0xFF); e.byte(0x0A);
        }
    }
    // Call-target provenance guard for the handle in rax (REDSHELL #6).
    //   * fn_slot_count > 0 and fn_allowlist_base != 0: range check
    //     (handle < fn_slot_count, unsigned) + allowlist bit test.
    //   * fn_slot_count > 0, no allowlist: range check only (TC91; mirrors
    //     emit_arm64), so a forged handle can never index past the dispatch
    //     table even when the host supplied only the slot count (not for a
    //     keyed caller, whose resolver validates intra/cross handles).
    //   * fn_slot_count <= 0: NO allowlist configured -> indirect calls are
    //     emitted UNGUARDED (fail-open; the handle is trusted to come from
    //     `&fn` / a lambda, which sema keeps unforgeable). Hosts compiling
    //     untrusted code must set fn_allowlist_base / fn_slot_count (see
    //     build_fn_allowlist and docs/spec/SAFETY_AND_SANDBOX.md section 2).
    //     Only the cross-module bit-63 check in emit_indirect_call remains.
    void emit_call_target_guard(int64_t allowlist_override = 0) {
        if (ctx.fn_slot_count <= 0) return;   // no allowlist: UNGUARDED (fail-open), see above
        const int64_t allowlist_base = allowlist_override ? allowlist_override : ctx.fn_allowlist_base;
        const bool have_allowlist = allowlist_base != 0;
        // A keyed caller's indirect call may legitimately carry a bit-63
        // cross-module handle that its keyed resolver validates; a range-only
        // check would reject it, so without an allowlist leave keyed callers
        // to that resolver (with an allowlist, the full path below skips only
        // a bit-63 handle, and only when that resolver validates it).
        if (!have_allowlist && keyed_caller()) return;
        if (have_allowlist && non_serializable_reason.empty())
            non_serializable_reason = "function-reference allowlist storage is process-local";
        Label trap = e.alloc_label();
        if (ctx.fn_slot_count > std::numeric_limits<int32_t>::max())
            throw std::runtime_error("emit_x64: fn_slot_count does not fit the call-target guard");
        // Cross-module handles (`&mod::fn`, bit 63 set) are NOT validated by
        // this INTRA-module allowlist: a valid one is a huge value that always
        // fails the range check below. When this call's dispatch goes through
        // emit_keyed_indirect_resolve_thin (keyed_cross_handle_dispatch()),
        // skip the intra checks for a bit-63 handle; that resolver's cross
        // branch validates it against the TARGET module's handle record (mod_id
        // < records_count, slot < slot_count, allowlist bit) before any table
        // load. Mirrors the tree-walker's cross_aware guard (codegen.cpp) and
        // emit_arm64. In every other configuration no skip is emitted: a bit-63
        // value fails the range check and traps (the non-keyed x86 IR dispatch
        // has no cross-module path; the keyed path without records would hand
        // it to the same-module resolver as a logical slot).
        const bool cross_aware = keyed_cross_handle_dispatch() || unkeyed_cross_handle_dispatch();
        Label cross_skip{};
        if (cross_aware) {
            cross_skip = e.alloc_label();
            e.byte(0x48); e.byte(0x0F); e.byte(0xBA); e.byte(0xE0); e.byte(0x3F);  // bt rax, 63
            e.jcc(Cond::b, cross_skip);                                           // bit 63 set -> cross
        }
        e.byte(0x48); e.byte(0x81); e.byte(0xF8); e.imm32(int32_t(ctx.fn_slot_count));
        e.jcc(Cond::ae, trap);
        if (!have_allowlist) {
            Label in_range = e.alloc_label();
            e.jmp(in_range);
            e.bind(trap);
            emit_trap(int(TrapReason::BadCallTarget),
                      "call-target provenance: handle is out of the dispatch range");
            e.bind(in_range);
            if (cross_aware) e.bind(cross_skip);
            return;
        }
        mov_imm64(Reg::r11, allowlist_base);
        e.mov_reg_reg(Reg::rcx, Reg::rax);
        e.byte(0x48); e.byte(0xC1); e.byte(0xE9); e.byte(0x03);
        e.byte(0x49); e.byte(0x01); e.byte(0xCB);
        e.mov_reg_reg(Reg::rcx, Reg::rax);
        e.byte(0x48); e.byte(0x83); e.byte(0xE1); e.byte(0x07);
        // Test the handle's bit with a BYTE-granular access. The allowlist is
        // exactly ceil(fn_slot_count/8) bytes (codegen.hpp contract); the memory
        // form `bt qword [r11], rcx` would load 8 bytes at base+handle/8 and read
        // up to 7 bytes past the allocation for a handle in the last byte.
        //   movzx r11d, byte ptr [r11]   45 0F B6 1B
        //   bt    r11d, ecx              41 0F A3 CB   (register form; BT, never
        //                                 BTS, so the allowlist is never written)
        // rcx = handle & 7, so the register bit offset selects exactly that bit.
        e.byte(0x45); e.byte(0x0F); e.byte(0xB6); e.byte(0x1B);
        e.byte(0x41); e.byte(0x0F); e.byte(0xA3); e.byte(0xCB);
        e.jcc(Cond::ae, trap);
        Label after = e.alloc_label();
        e.jmp(after);
        e.bind(trap);
        emit_trap(int(TrapReason::BadCallTarget),
                  "call-target provenance: handle is not a registered function");
        e.bind(after);
        if (cross_aware) e.bind(cross_skip);  // a bit-63 handle lands past the intra guard
    }
    // Red 6: whether same-module keyed resolution is active for this compile.
    bool keyed_same_module() const {
        return ctx.keyed_dispatch && ctx.keyed_dispatch->module_record;
    }
    // Red 7: whether a CallIndirect dispatches through
    // emit_keyed_indirect_resolve_thin (the only x86 IR path with a validated
    // cross-module handle branch). The call-target guard's bit-63 skip and the
    // dispatch selection in emit_call_arg_stash use this ONE predicate, so the
    // guard never lets a bit-63 handle through to a dispatch that would not
    // validate it.
    bool keyed_cross_handle_dispatch() const {
        return keyed_same_module() && ctx.module_dispatch_records_base != 0 &&
               ctx.module_handle_records_base != 0;
    }
    // Unkeyed cross-module fn handles (`&mod::fn`, bit 63 set) on Linux SysV
    // x86-64 (ThinIR-only, mirroring emit_arm64): validate against
    // ModuleHandleRecord ({dispatch_base[0], allowlist_base[8], slot_count[16]}).
    bool unkeyed_cross_handle_dispatch() const {
        return is_sysv && !keyed_same_module() && ctx.module_handle_records_base != 0;
    }
    // Resolve an intra- or cross-module indirect handle stored at [rsp + handle_off]
    // into r11 BEFORE call arg registers are loaded. Clobbers rax, rcx, r10, r11.
    void emit_unkeyed_indirect_resolve_thin(int32_t handle_off) {
        if (non_serializable_reason.empty())
            non_serializable_reason = "cross-module handle records table is process-local";
        e.load_reg_mem(Reg::rax, Reg::rsp, handle_off);
        Label cross = e.alloc_label();
        Label after = e.alloc_label();
        Label xtrap = e.alloc_label();
        e.byte(0x48); e.byte(0x0F); e.byte(0xBA); e.byte(0xE0); e.byte(0x3F); // bt rax, 63
        e.jcc(Cond::b, cross);                                                // bit 63 set -> cross

        // Intra-module path: r11 = [dispatch_base + rax * 8]
        e.mov_reg_imm64_external(Reg::r11, AbsFixup::DispatchTableBase);
        e.lea_reg_mem_sib(Reg::r11, Reg::r11, Reg::rax, 3);
        e.load_reg_mem(Reg::r11, Reg::r11, 0);
        e.jmp(after);

        // Cross-module path:
        //   r10 = slot   = handle & 0xFFFFFFFF
        //   rax = mod_id = (handle >> 32) & 0x7FFFFFFF
        e.bind(cross);
        e.byte(0x41); e.byte(0x89); e.byte(0xC2);                             // mov r10d, eax (zero-ext)
        e.byte(0x48); e.byte(0xC1); e.byte(0xE8); e.byte(0x20);               // shr rax, 32
        e.byte(0x25); e.imm32(0x7FFFFFFF);                                    // and eax, 0x7FFFFFFF
        mov_imm64(Reg::rcx, ctx.module_handle_records_count);
        e.cmp_reg_reg(Reg::rax, Reg::rcx);
        e.jcc(Cond::ae, xtrap);                                               // mod_id >= count -> trap
        // r11 = module_handle_records_base + mod_id * 24 (sizeof(ModuleHandleRecord) == 24)
        e.byte(0x48); e.byte(0x6B); e.byte(0xC0); e.byte(0x18);               // imul rax, rax, 24
        mov_imm64(Reg::r11, ctx.module_handle_records_base);
        e.add_reg_reg(Reg::r11, Reg::rax);
        // ModuleHandleRecord: [0]=dispatch_base, [8]=allowlist_base, [16]=slot_count
        e.load_reg_mem(Reg::rax, Reg::r11, 16);                               // rax = slot_count
        e.cmp_reg_reg(Reg::r10, Reg::rax);
        e.jcc(Cond::ae, xtrap);                                               // slot >= slot_count -> trap
        e.load_reg_mem(Reg::rax, Reg::r11, 8);                                // rax = allowlist_base
        e.cmp_reg_imm32(Reg::rax, 0);
        e.jcc(Cond::e, xtrap);                                                // null allowlist -> trap
        e.mov_reg_reg(Reg::rcx, Reg::r10);
        e.byte(0x48); e.byte(0xC1); e.byte(0xE9); e.byte(0x03);               // shr rcx, 3
        e.add_reg_reg(Reg::rax, Reg::rcx);
        e.byte(0x0F); e.byte(0xB6); e.byte(0x00);                             // movzx eax, byte ptr [rax]
        e.mov_reg_reg(Reg::rcx, Reg::r10);
        e.byte(0x48); e.byte(0x83); e.byte(0xE1); e.byte(0x07);               // and rcx, 7
        e.byte(0x0F); e.byte(0xA3); e.byte(0xC8);                             // bt eax, ecx
        e.jcc(Cond::ae, xtrap);                                               // bit clear -> trap
        e.load_reg_mem(Reg::r11, Reg::r11, 0);                                // r11 = dispatch_base
        e.lea_reg_mem_sib(Reg::r11, Reg::r11, Reg::r10, 3);
        e.load_reg_mem(Reg::r11, Reg::r11, 0);                                // r11 = callee entry
        e.jmp(after);

        e.bind(xtrap);
        emit_trap(int(TrapReason::BadCallTarget),
                  "cross-module call-target provenance: handle is not a registered function in the target module");
        e.bind(after);
    }
    // Red 7: whether the caller is keyed (has a keyed_dispatch descriptor).
    bool keyed_caller() const {
        return ctx.keyed_dispatch != nullptr;
    }
    // Red 7 (§9.7): emit the keyed cross-module resolve for a CallCrossModule.
    // A keyed caller resolves the TARGET's current ModuleDispatchRecord at call
    // time from [dispatch_records_base + mod_id*8] (acquire), then calls
    // ember_resolve_keyed_dispatch(rec, logical_slot, r15). The entry lands in
    // r11. Emitted BEFORE arg placement (the resolver clobbers rcx/rdx/r8).
    void emit_keyed_cross_module_resolve_thin(uint32_t mod_id, uint32_t logical_slot) {
        // Load the target's current record: mov r11, dispatch_records_base;
        // mov {rdi|rcx}, [r11 + mod_id*8].
        mov_imm64(Reg::r11, ctx.module_dispatch_records_base);
        if (is_sysv) {
            e.load_reg_mem(Reg::rdi, Reg::r11, int32_t(mod_id) * 8);
            e.byte(0x48); e.byte(0xC7); e.byte(0xC6); e.imm32(int32_t(logical_slot));  // mov rsi, imm32
            e.mov_reg_reg(Reg::rdx, Reg::r15);
            e.xor_eax_eax();
            mov_imm64(Reg::r11, int64_t(reinterpret_cast<uintptr_t>(
                &ember_resolve_keyed_dispatch)));
            const int32_t pad = e.sysv_call_frame_size(0);
            if (pad > 0) e.sub_reg_imm32(Reg::rsp, pad);
            e.require_win64_call_alignment();
            e.call_reg(Reg::r11);
            if (pad > 0) e.add_reg_imm32(Reg::rsp, pad);
        } else {
            e.load_reg_mem(Reg::rcx, Reg::r11, int32_t(mod_id) * 8);
            // Resolve: ember_resolve_keyed_dispatch(rcx=rec, rdx=logical_slot, r8=r15).
            e.sub_reg_imm32(Reg::rsp, 32);
            e.byte(0x48); e.byte(0xC7); e.byte(0xC2); e.imm32(int32_t(logical_slot));  // mov rdx, imm32
            e.mov_reg_reg(Reg::r8, Reg::r15);
            mov_imm64(Reg::r11, int64_t(reinterpret_cast<uintptr_t>(
                &ember_resolve_keyed_dispatch)));
            e.call_reg(Reg::r11);
            e.add_reg_imm32(Reg::rsp, 32);
        }
        e.cmp_reg_imm32(Reg::rax, 0);
        Label trap = e.alloc_label(), after = e.alloc_label();
        e.jcc(Cond::e, trap);
        e.mov_reg_reg(Reg::r11, Reg::rax);
        e.jmp(after);
        e.bind(trap);
        emit_trap(int(TrapReason::BadCallTarget),
                  "keyed cross-module dispatch: resolver returned null (malformed target record or bad logical slot)");
        e.bind(after);
        if (non_serializable_reason.empty())
            non_serializable_reason = "keyed cross-module dispatch requires process-local module dispatch records";
    }

    // Red 7 (§9.7): emit the keyed INDIRECT resolve for a keyed caller (Thin IR).
    // A keyed caller's indirect call may hold an intra or cross-module handle.
    // Branch on bit 63 at runtime: intra → same-module keyed resolve; cross →
    // extract module_id + slot, load the target's current record, resolve (or
    // fall back to the raw-table index for an identity target). Emitted BEFORE
    // arg placement (the resolver clobbers rcx/rdx/r8). The entry lands in r11.
    void emit_keyed_indirect_resolve_thin(int32_t stash_size) {
        e.load_reg_mem(Reg::rax, Reg::rsp, stash_size);
        Label cross = e.alloc_label(), after = e.alloc_label();
        // bt rax, 63
        e.byte(0x48); e.byte(0x0F); e.byte(0xBA); e.byte(0xE0); e.byte(0x3F);
        e.jcc(Cond::b, cross);
        // intra: same-module keyed resolve (rax = logical slot).
        emit_keyed_resolve_thin(0, /*logical_slot_in_rax=*/true);
        e.jmp(after);
        // cross: extract module_id + slot, load target record, resolve.
        e.bind(cross);
        {
            e.mov_reg_reg(Reg::r11, Reg::rax);          // mov r11, rax
            e.byte(0x45); e.byte(0x89); e.byte(0xDB);   // mov r11d, r11d -> r11 = slot
            if (!is_sysv) e.mov_reg_reg(Reg::rdx, Reg::r11);  // Win64: rdx = slot (resolver arg2)
            e.shr_reg_imm8(Reg::rax, 32);                // shr rax, 32
            e.byte(0x48); e.byte(0x25); e.imm32(int32_t(0x7FFFFFFF));  // and rax, 0x7FFFFFFF
            // Validate the cross-module handle against the TARGET module's
            // handle record BEFORE any table load (mirrors codegen's
            // emit_cross_module_indirect_dispatch): mod_id < records_count,
            // slot < record.slot_count, and the record's allowlist bit
            // (byte-granular). Without this, a forged bit-63 value (reachable
            // when no intra allowlist is configured) indexed the dispatch
            // records / registry / target table unchecked. Keeps rax (mod_id),
            // r11 / rdx (slot); scratch rcx, r8, r10.
            {
                Label xtrap = e.alloc_label(), xok = e.alloc_label();
                const int64_t rc = ctx.module_handle_records_count;
                e.cmp_reg_imm32(Reg::rax, int32_t(rc > 0 && rc <= INT32_MAX ? rc : 0));
                e.jcc(Cond::ae, xtrap);                         // mod_id >= count (or no records)
                mov_imm64(Reg::r10, ctx.module_handle_records_base);
                e.imul_reg_imm32(Reg::rcx, Reg::rax, 24);       // rcx = mod_id * sizeof(record)
                e.add_reg_reg(Reg::r10, Reg::rcx);              // r10 = &records[mod_id]
                e.load_reg_mem(Reg::rcx, Reg::r10, 16);         // rcx = slot_count
                e.cmp_reg_reg(Reg::r11, Reg::rcx);
                e.jcc(Cond::ae, xtrap);                         // slot >= slot_count
                e.load_reg_mem(Reg::rcx, Reg::r10, 8);          // rcx = allowlist_base
                e.mov_reg_reg(Reg::r8, Reg::r11);
                e.shr_reg_imm8(Reg::r8, 3);
                e.add_reg_reg(Reg::rcx, Reg::r8);               // rcx = &allowlist[slot >> 3]
                e.byte(0x0F); e.byte(0xB6); e.byte(0x09);       // movzx ecx, byte [rcx]
                e.mov_reg_reg(Reg::r8, Reg::r11);
                e.byte(0x49); e.byte(0x83); e.byte(0xE0); e.byte(0x07);  // and r8, 7
                e.byte(0x44); e.byte(0x0F); e.byte(0xA3); e.byte(0xC1);  // bt ecx, r8d
                e.jcc(Cond::b, xok);                            // bit set -> registered
                e.bind(xtrap);
                emit_trap(int(TrapReason::BadCallTarget),
                          "cross-module call-target provenance: handle is not a registered function in the target module");
                e.bind(xok);
            }
            mov_imm64(Reg::r10, ctx.module_dispatch_records_base);
            e.byte(0x48); e.byte(0xC1); e.byte(0xE0); e.byte(0x03);  // shl rax, 3
            e.add_reg_reg(Reg::r10, Reg::rax);           // r10 = base + mod_id*8
            Label id_path = e.alloc_label();
            if (is_sysv) {
                e.load_reg_mem(Reg::rdi, Reg::r10, 0);   // rdi = target record
                e.cmp_reg_imm32(Reg::rdi, 0);
                e.jcc(Cond::e, id_path);                 // null record -> identity raw-table
                e.mov_reg_reg(Reg::rsi, Reg::r11);       // rsi = slot
                e.mov_reg_reg(Reg::rdx, Reg::r15);       // rdx = route word
                e.xor_eax_eax();
                mov_imm64(Reg::r11, int64_t(reinterpret_cast<uintptr_t>(
                    &ember_resolve_keyed_dispatch)));
                const int32_t pad = e.sysv_call_frame_size(0);
                if (pad > 0) e.sub_reg_imm32(Reg::rsp, pad);
                e.require_win64_call_alignment();
                e.call_reg(Reg::r11);
                if (pad > 0) e.add_reg_imm32(Reg::rsp, pad);
            } else {
                e.load_reg_mem(Reg::rcx, Reg::r10, 0);   // rcx = target record
                e.cmp_reg_imm32(Reg::rcx, 0);
                e.jcc(Cond::e, id_path);                 // null record -> identity raw-table
                // keyed target: resolve.
                e.sub_reg_imm32(Reg::rsp, 32);
                e.mov_reg_reg(Reg::r8, Reg::r15);
                mov_imm64(Reg::rax, int64_t(reinterpret_cast<uintptr_t>(
                    &ember_resolve_keyed_dispatch)));
                e.call_reg(Reg::rax);
                e.add_reg_imm32(Reg::rsp, 32);
            }
            e.cmp_reg_imm32(Reg::rax, 0);
            Label ktrap = e.alloc_label();
            e.jcc(Cond::e, ktrap);
            e.mov_reg_reg(Reg::r11, Reg::rax);
            e.jmp(after);
            e.bind(ktrap);
            emit_trap(int(TrapReason::BadCallTarget),
                      "keyed cross-module handle: resolver returned null (malformed target record or bad logical slot)");
            // identity target: raw-table dispatch.
            e.bind(id_path);
            e.load_reg_mem(Reg::rax, Reg::rsp, stash_size);  // reload handle
            e.shr_reg_imm8(Reg::rax, 32);
            e.byte(0x48); e.byte(0x25); e.imm32(int32_t(0x7FFFFFFF));
            e.mov_reg_imm64_external(Reg::r10, AbsFixup::ModuleRegistryBase);
            e.byte(0x48); e.byte(0xC1); e.byte(0xE0); e.byte(0x03);  // shl rax, 3
            e.add_reg_reg(Reg::r10, Reg::rax);
            e.load_reg_mem(Reg::r10, Reg::r10, 0);       // r10 = target table base
            e.lea_reg_mem_sib(Reg::r11, Reg::r10, Reg::r11, 3);  // lea r11, [r10 + r11*8]
            e.load_reg_mem(Reg::r11, Reg::r11, 0);
            e.jmp(after);
        }
        e.bind(after);
        if (non_serializable_reason.empty())
            non_serializable_reason = "keyed indirect dispatch requires process-local module record + dispatch records";
    }
    // Red 6: emit the keyed same-module resolution.
    void emit_keyed_resolve_thin(uint32_t logical_slot, bool logical_slot_in_rax) {
        const ModuleDispatchRecord* rec = ctx.keyed_dispatch->module_record;
        if (is_sysv) {
            if (logical_slot_in_rax) {
                e.mov_reg_reg(Reg::rsi, Reg::rax);
            } else {
                e.byte(0x48); e.byte(0xC7); e.byte(0xC6); e.imm32(int32_t(logical_slot));  // mov rsi, imm32
            }
            mov_imm64(Reg::rdi, int64_t(reinterpret_cast<uintptr_t>(rec)));
            e.mov_reg_reg(Reg::rdx, Reg::r15);
            e.xor_eax_eax();
            mov_imm64(Reg::r11, int64_t(reinterpret_cast<uintptr_t>(
                &ember_resolve_keyed_dispatch)));
            const int32_t pad = e.sysv_call_frame_size(0);
            if (pad > 0) e.sub_reg_imm32(Reg::rsp, pad);
            e.require_win64_call_alignment();
            e.call_reg(Reg::r11);
            if (pad > 0) e.add_reg_imm32(Reg::rsp, pad);
        } else {
            e.sub_reg_imm32(Reg::rsp, 32);
            mov_imm64(Reg::rcx, int64_t(reinterpret_cast<uintptr_t>(rec)));
            if (logical_slot_in_rax) {
                e.mov_reg_reg(Reg::rdx, Reg::rax);
            } else {
                e.byte(0x48); e.byte(0xC7); e.byte(0xC2); e.imm32(int32_t(logical_slot));
            }
            e.mov_reg_reg(Reg::r8, Reg::r15);
            mov_imm64(Reg::r11, int64_t(reinterpret_cast<uintptr_t>(
                &ember_resolve_keyed_dispatch)));
            e.call_reg(Reg::r11);
            e.add_reg_imm32(Reg::rsp, 32);
        }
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
    void emit_bounds_check_reg(Reg idx_reg, Reg len_reg, bool report_ops = true) {
        if (ctx.audio.cold) {
            e.cmp_reg_reg(idx_reg, len_reg);
            const TrapOps ops{idx_reg, false, len_reg, 0};
            e.jcc(Cond::ae, cold_trap(int(TrapReason::BoundsCheck), "bounds check: index out of range", report_ops ? &ops : nullptr));
            return;
        }
        e.cmp_reg_reg(idx_reg, len_reg);
        Label ok = e.alloc_label();
        e.jcc(Cond::b, ok);
        const TrapOps ops{idx_reg, false, len_reg, 0};
        emit_trap(int(TrapReason::BoundsCheck), "bounds check: index out of range", report_ops ? &ops : nullptr);
        e.bind(ok);
    }
    void emit_bounds_check_imm(Reg idx_reg, int64_t len, bool report_ops = true) {
        if (ctx.audio.cold) {
            e.cmp_reg_imm32(idx_reg, int32_t(len));
            const TrapOps ops{idx_reg, true, Reg::rax, len};
            e.jcc(Cond::ae, cold_trap(int(TrapReason::BoundsCheck), "bounds check: index out of range", report_ops ? &ops : nullptr));
            return;
        }
        e.cmp_reg_imm32(idx_reg, int32_t(len));
        Label ok = e.alloc_label();
        e.jcc(Cond::b, ok);
        const TrapOps ops{idx_reg, true, Reg::rax, len};
        emit_trap(int(TrapReason::BoundsCheck), "bounds check: index out of range", report_ops ? &ops : nullptr);
        e.bind(ok);
    }
    // Sign-extend the low `bits` of rcx in place (the divisor twin of normalize_rax).
    void sext_rcx(int bits) {
        if (bits >= 64) return;
        if (bits == 32) { e.byte(0x48); e.byte(0x63); e.byte(0xC9); return; }  // movsxd rcx,ecx
        e.byte(0x48); e.byte(0xC1); e.byte(0xE1); e.byte(uint8_t(64 - bits));  // shl rcx, 64-bits
        e.byte(0x48); e.byte(0xC1); e.byte(0xF9); e.byte(uint8_t(64 - bits));  // sar rcx, 64-bits
    }
    // Sign-extend the low `bits` of rax in place.
    void sext_rax(int bits) {
        if (bits >= 64) return;
        if (bits == 32) { e.byte(0x48); e.byte(0x63); e.byte(0xC0); return; }  // movsxd rax,eax
        e.byte(0x48); e.byte(0xC1); e.byte(0xE0); e.byte(uint8_t(64 - bits));  // shl rax, 64-bits
        e.byte(0x48); e.byte(0xC1); e.byte(0xF8); e.byte(uint8_t(64 - bits));  // sar rax, 64-bits
    }
    // D3: signed MIN_w / -1 (and MIN_w % -1) traps DivOverflow at the operand
    // width. Preconditions: rax = dividend, rcx = divisor, both already
    // sign-extended from `bits` (so a 64-bit compare against the sign-extended
    // MIN_w is exact even when the IR carried a non-canonical narrow value).
    void emit_min_over_neg1_trap(int bits) {
        Label safe = e.alloc_label(), overflow = e.alloc_label();
        e.cmp_reg_imm32(Reg::rcx, -1); e.jcc(Cond::ne, safe);
        mov_imm64(Reg::r10, bits >= 64 ? INT64_MIN : -(int64_t(1) << (bits - 1)));
        e.cmp_reg_reg(Reg::rax, Reg::r10); e.jcc(Cond::e, overflow);
        e.jmp(safe); e.bind(overflow);
        const TrapOps oops{Reg::rax, true, Reg::rcx, -1};
        emit_trap(int(TrapReason::DivOverflow), "signed division overflow", &oops); e.bind(safe);
    }
    void emit_integer_divmod(bool want_mod, bool is_unsigned, int bits = 64) {
        if (!is_unsigned) { sext_rax(bits); sext_rcx(bits); }
        Label nonzero = e.alloc_label();
        e.cmp_reg_imm32(Reg::rcx, 0); e.jcc(Cond::ne, nonzero);
        const TrapOps zops{Reg::rax, true, Reg::rcx, 0, is_unsigned ? TrapOpMode::PairUnsigned : TrapOpMode::Pair};
        emit_trap(int(TrapReason::DivByZero), "integer division by zero", &zops); e.bind(nonzero);
        if (!is_unsigned) {
            emit_min_over_neg1_trap(bits);
            e.byte(0x48); e.byte(0x99);              // cqo
            e.byte(0x48); e.byte(0xF7); e.byte(0xF9); // idiv rcx
        } else {
            e.byte(0x48); e.byte(0x31); e.byte(0xD2); // xor rdx,rdx
            e.byte(0x48); e.byte(0xF7); e.byte(0xF1); // div rcx
        }
        if (want_mod) e.mov_reg_reg(Reg::rax, Reg::rdx);
    }

    // ─── VReg materialization ───
    // A VReg with no frame home that is not the value most recently produced
    // into rax / xmm0 is UNDEFINED here (malformed IR, or a pass that left a
    // use the frame plan did not see). FAIL CLOSED (compile error): the old
    // best-effort "trust rax / trust xmm0" fallback turned such a VReg into
    // whatever the register happened to hold (F22 / K4). Mirrors emit_arm64.
    // Raw reloads (a float's 4/8 bytes, a pair's two 8-byte words, an
    // explicit two-word call operand) bypass load_int_vreg's normalization,
    // so they must not expose bytes the program could not otherwise read:
    // the saved rbp / return address at [rbp+0, ...) and the callee-saved
    // register save slots (rbx at rbx_save_offset, the regalloc saves). That
    // is the .em validator's model (every other frame byte is readable by a
    // LoadFrame anyway). Two checks (RV-arm64loader-5 x86 twin, round 3b
    // review):
    //   - require_raw_home_bytes: the home's recorded type must be at least
    //     as wide as the raw read (as emit_arm64 does for both pair words);
    //   - require_no_saved_reg_bytes: the bytes actually read must not
    //     overlap a save slot or reach [rbp+0]. x86 reads a pair's second
    //     word at head + 8 (not v+1's own home as emit_arm64 does), so this
    //     is what bounds that word: a full-width i64 head at -16 with rbx
    //     saved at -8 would otherwise return the saved rbx.
    // Widths: plain int / bool by prim; a float by prim; a pair, handle,
    // array, struct-named or untyped value is a full word.
    static int32_t home_value_bytes(const Type* t) {
        if (!t || t->is_slice || t->is_lambda || t->array_len != 0 ||
            !t->struct_name.empty() || t->is_fn_handle) return 8;
        switch (t->prim) {
        case Prim::Bool: case Prim::I8: case Prim::U8: return 1;
        case Prim::I16: case Prim::U16: return 2;
        case Prim::I32: case Prim::U32: case Prim::F32: return 4;
        default: return 8;
        }
    }
    void require_raw_home_bytes(VReg v, const Type* home_ty, int32_t read_bytes,
                                const char* what) const {
        if (home_value_bytes(home_ty) >= read_bytes) return;
        throw std::runtime_error(
            std::string("emit_x64: ") + what + " reload of vreg v" + std::to_string(v) +
            " in fn '" + thf.name + "' reads " + std::to_string(read_bytes) +
            " raw bytes from a home holding a " + std::to_string(home_value_bytes(home_ty)) +
            "-byte " + (home_ty ? home_ty->to_string() : std::string("value")) +
            " (the rest of the slot is neighbouring frame data)");
    }
    void require_no_saved_reg_bytes(VReg v, int64_t off, int64_t span, const char* what) const {
        auto overlaps = [&](int64_t slot) { return off < slot + 8 && slot < off + span; };
        bool bad = off + span > 0 || overlaps(int64_t(thf.frame.rbx_save_offset));
        if (!bad && ra && ra->enabled)
            for (int32_t s : ra->save_offsets)
                if (overlaps(int64_t(s))) { bad = true; break; }
        if (!bad) return;
        throw std::runtime_error(
            std::string("emit_x64: ") + what + " reload of vreg v" + std::to_string(v) +
            " in fn '" + thf.name + "' reads [rbp" + std::to_string(off) + ", rbp" +
            std::to_string(off + span) + "), which reaches a callee-saved register's save slot "
            "or the saved rbp / return address");
    }
    [[noreturn]] void fail_unhomed(const char* kind, VReg v) const {
        throw std::runtime_error(
            std::string("emit_x64: ") + kind + " vreg v" + std::to_string(v) +
            " in fn '" + thf.name + "' has no frame home and is not live in a "
            "register (refusing to read a stale register)");
    }
    // Load a scalar int VReg's value into rax. Priority:
    //   1. regalloc: if v is assigned to a pool register R, `mov rax, R` (with
    //      normalize). This is the Stage-3 fast path — no memory access.
    //   2. an emitter-owned home (private / scalar home, below the lowering's
    //      frame): authoritative, never a regalloc slot or a promoted local.
    //   3. frame-backed: load from the VReg's frame slot (with normalize).
    //   4. rax_vreg: already in rax (produced by the previous instruction).
    //   otherwise: fail closed.
    void load_int_vreg(VReg v) {
        // Stage 3: regalloc register-resident path
        if (ra_in_reg(v)) {
            e.mov_reg_reg(Reg::rax, ra_reg(v));
            normalize_rax(vreg_type(v));
            rax_vreg = v;
            return;
        }
        auto it = vregs.find(v);
        if (it != vregs.end() && is_emitter_slot(it->second.frame_off)) {
            load_rbp_to_rax(e, it->second.frame_off);
            normalize_rax(it->second.type);
            rax_vreg = v;
            return;
        }
        // Stage 3: when regalloc is on, a spilled VReg uses its regalloc frame_off
        int32_t off = 0;
        if (ra && ra->enabled) {
            int32_t ra_off = ra_frame_off(v);
            if (ra_off != 0) off = ra_off;
        }
        if (off == 0 && it != vregs.end()) off = it->second.frame_off;
        if (off != 0) {
            // Stage 3 promotion: if this VReg's frame slot has been promoted to
            // a callee-saved register (ra.frame_reg_map), the canonical value
            // lives in that register — every StoreFrame to the slot wrote the
            // register and every LoadFrame read it. Reading the frame slot here
            // would bypass the promotion and return a stale value (the slot is
            // never updated while promoted). Read the promoted register instead.
            if (ra_promoted_frame(off)) {
                e.mov_reg_reg(Reg::rax, ra_frame_reg(off));
            } else {
                load_rbp_to_rax(e, off);
            }
            normalize_rax(it != vregs.end() ? it->second.type : vreg_type(v));
            rax_vreg = v;
        } else if (v != 0 && v == rax_vreg) {
            // already in rax (defined there by the previous instruction)
        } else {
            fail_unhomed("int", v);
        }
    }
    // Load a float VReg's value into xmm0 (frame home, else the value the
    // previous instruction produced into xmm0; otherwise fail closed).
    void load_float_vreg(VReg v) {
        if (ra_fp_in_reg(v)) {
            emit_fp_mov(ra_fp_is_f64(v), Xmm::xmm0, ra_fp_reg(v));
            xmm0_vreg = v;
            return;
        }
        auto it = vregs.find(v);
        if (it != vregs.end() && it->second.frame_off != 0) {
            const int32_t off = it->second.frame_off;
            if (!is_emitter_slot(off) && ra_fp_promoted_frame(off)) {
                const auto fp = ra_fp_frame(off);
                emit_fp_mov(fp.is_f64, Xmm::xmm0, Xmm(fp.reg_id));
                xmm0_vreg = v;
                return;
            }
            const bool is_f32 = it->second.type && it->second.type->prim == Prim::F32;
            require_raw_home_bytes(v, it->second.type, is_f32 ? 4 : 8, "float");
            require_no_saved_reg_bytes(v, off, is_f32 ? 4 : 8, "float");
            if (is_f32)
                e.movss_xmm_mem(Xmm::xmm0, Reg::rbp, off);
            else
                e.movsd_xmm_mem(Xmm::xmm0, Reg::rbp, off);
            xmm0_vreg = v;
        } else if (v != 0 && v == xmm0_vreg) {
            // already in xmm0
        } else {
            fail_unhomed("float", v);
        }
    }
    // Load a slice VReg's {ptr, len} into {rax, rdx}. The slice VReg v is the
    // ptr VReg; v+1 is the len VReg.
    // K4: FAIL CLOSED when the VReg has no frame home. Every pair producer is
    // homed (home_pair_dst / LoadFrame / params), so a homeless pair VReg means
    // malformed or unsupported IR (e.g. an unlowered shape yielding VReg 0).
    // Trusting {rax, rdx} here marshalled whatever an intervening instruction
    // left in them (a scalar argument, a ConstInt, DepthCheck's max-depth) as
    // the slice pointer — a script-controlled out-of-bounds read/write.
    // Both words are read from the HEAD's 16-byte home (home(v) and
    // home(v)+8); a pair def homes them contiguously. Only load_pair_arg
    // honours an explicitly named second-word VReg (a pass-renamed len /
    // env word), whose home can be unrelated to the head's.
    void load_slice_vreg(VReg v) {
        auto it = vregs.find(v);
        if (it != vregs.end() && it->second.frame_off != 0) {
            // The head must be a full-word home, and the 16 bytes read must
            // stay clear of the save slots and [rbp+0] (see
            // require_no_saved_reg_bytes).
            require_raw_home_bytes(v, it->second.type, 8, "pair first-word");
            require_no_saved_reg_bytes(v, it->second.frame_off, 16, "pair");
            load_word_to(Reg::rax, it->second.frame_off);
            load_word_to(Reg::rdx, it->second.frame_off + 8);
            return;
        }
        throw std::runtime_error("emit_x64: slice/lambda value v" + std::to_string(v) +
                                 " has no frame home (refusing to use stale registers)");
    }
    // A two-word call operand: the flattened args[] name BOTH words. When the
    // second is the head's companion (vreg+1) the pair's own home is used;
    // when a pass renamed it (copyprop replaced a forwarded `Move len <- x`
    // by x), the explicitly named VReg is authoritative: reading the head's
    // home+8 then would observe a slot that was overwritten after the head
    // was loaded (and regalloc sees only the explicit operand).
    void load_pair_arg(VReg w0, VReg w1) {
        if (w1 == 0 || w1 == w0 + 1) { load_slice_vreg(w0); return; }
        load_scalar_word_to(Reg::rax, w0);
        load_scalar_word_to(Reg::rdx, w1);
    }
    // Load the raw 8-byte word of VReg `w` into `dst` (no normalization),
    // resolving its home exactly like load_int_vreg (a regalloc register, an
    // emitter home, the regalloc spill slot, or its frame slot; a pair head's
    // home is its FIRST word). Used only for EXPLICIT operands, so a register
    // assignment is live here.
    void load_scalar_word_to(Reg dst, VReg w) {
        if (ra_in_reg(w)) { e.mov_reg_reg(dst, ra_reg(w)); return; }
        auto it = vregs.find(w);
        const int32_t own = it != vregs.end() ? it->second.frame_off : 0;
        int32_t off = own;
        if (!is_emitter_slot(own) && ra && ra->enabled) {
            const int32_t ro = ra_frame_off(w);
            if (ro != 0) off = ro;
        }
        if (off == 0) fail_unhomed("two-word operand", w);
        if (is_emitter_slot(off) || !ra_promoted_frame(off)) {   // a memory read
            require_raw_home_bytes(w, it != vregs.end() ? it->second.type : nullptr, 8,
                                   "two-word operand");
            require_no_saved_reg_bytes(w, off, 8, "two-word operand");
        }
        load_word_to(dst, off);
    }
    // Load one 8-byte word homed at rbp+off into `dst`, honouring a promoted
    // frame slot (its canonical value is in the pool register).
    void load_word_to(Reg dst, int32_t off) {
        if (!is_emitter_slot(off) && ra_promoted_frame(off)) e.mov_reg_reg(dst, ra_frame_reg(off));
        else e.load_reg_mem(dst, Reg::rbp, off);
    }

    // Record a dst VReg's production. The result is in rax (int) / xmm0 (float)
    // / {rax,rdx} (slice). If meta.frame_off is set, store to the frame slot and
    // mark the VReg frame-backed. Records the VReg's type for future
    // materialization.
    void record_dst(VReg dst, const ThinMeta& meta) {
        if (dst == 0) return;  // struct-by-ptr calls have dst=0 (result via hidden ptr)
        VRegInfo info;
        info.type = meta.type;
        if (meta.frame_off != 0) {
            info.frame_off = meta.frame_off;
            // store the result to the frame slot
            if (meta.type && (meta.type->is_slice || meta.type->is_lambda)) {
                e.store_reg_mem(Reg::rbp, meta.frame_off, Reg::rax);
                e.store_reg_mem(Reg::rbp, meta.frame_off + 8, Reg::rdx);
                // also record the len VReg's frame slot
                VRegInfo len_info;
                len_info.frame_off = meta.frame_off + 8;
                len_info.type = meta.type;  // slice type (the len's companion)
                vregs[dst + 1] = len_info;
            } else if (meta.type && meta.type->is_float()) {
                store_xmm0_to_rbp(e, meta.frame_off, meta.type);
                xmm0_vreg = dst;
            } else {
                normalize_rax(meta.type);
                store_rax_to_rbp(e, meta.frame_off);
                rax_vreg = dst;
            }
        } else {
            // no frame slot: result is in rax/xmm0 only. A pair's second word
            // must not keep a stale home from an earlier def / param seed.
            if (meta.type && (meta.type->is_slice || meta.type->is_lambda)) vregs[dst + 1] = VRegInfo{};
            if (meta.type && meta.type->is_float()) xmm0_vreg = dst;
            else rax_vreg = dst;
        }
        vregs[dst] = info;
    }
    // Record a dst whose 0/1 (or address) result is in RAX even though the
    // recorded type is the lowering's meta.type (Cmp carries its OPERAND type,
    // which may be a float): the value is in rax, never in xmm0.
    void record_dst_int_result(VReg dst, const Type* ty) {
        if (dst == 0) return;
        VRegInfo info;
        info.type = ty;
        vregs[dst] = info;
        if (xmm0_vreg == dst) xmm0_vreg = 0;
        rax_vreg = dst;
    }
    // Record a dst without storing to frame (result left in rax/xmm0). Used by
    // ops where the lowering doesn't assign a frame slot to the dst (the value
    // flows to the next instr via rax).
    void record_dst_rax(VReg dst, const Type* ty) {
        if (dst == 0) return;
        VRegInfo info;
        info.type = ty;
        vregs[dst] = info;
        if (ty && ty->is_float()) xmm0_vreg = dst;
        else rax_vreg = dst;
    }

    // ─── Stage 3: pin an int result to its regalloc home ───
    // After producing an int result in rax, this either pins it to its assigned
    // pool register (`mov R, rax`) or spills it to its frame slot (normalize +
    // `store_rax_to_rbp`). Replaces the per-instr pattern:
    //     if (meta.frame_off != 0 && dst != 0) { normalize; store; vregs[dst].frame_off = off; }
    // for int/bool dsts. The normalize happens ONLY in the frame path (matching
    // the original code where normalize is inside the frame_off block). When
    // regalloc is off, this is byte-identical to the pattern above. When the
    // VReg is register-resident, no normalize is emitted here — the use-site
    // `load_int_vreg` normalizes when it does `mov rax, R`.
    void pin_int_dst(VReg dst, const ThinMeta& meta, const Type* ty) {
        if (dst == 0) return;
        if (ra_in_reg(dst)) {
            Reg r = ra_reg(dst);
            e.mov_reg_reg(r, Reg::rax);  // mov R, rax
            reg_holds[int32_t(r)] = dst;
            rax_vreg = dst;  // rax still holds the value (mov doesn't clobber)
            return;
        }
        // frame-slot path (regalloc spilled, or regalloc off)
        int32_t off = meta.frame_off;
        if (ra && ra->enabled) { int32_t ro = ra_frame_off(dst); if (ro != 0) off = ro; }
        if (off != 0) {
            normalize_rax(ty);
            store_rax_to_rbp(e, off);
            vregs[dst].frame_off = off;
        }
    }

    // ─── prologue / epilogue ───
    // Precise GC: shadow-stack frame-record maintenance. The prologue links a
    // GcFrameRecord (in the frame's reserved 24-byte region) onto
    // context_t::gc_frame_head; the epilogue unlinks it. The collector walks
    // the chain from the head. Emitted only when gc_active() (use_gc_env) AND
    // a record region was reserved (gc_rec_off != 0). The head is addressed
    // via [r14 + off] when use_context_reg, else via the baked
    // gc_frame_head_ptr. CRITICAL: the epilogue must NOT clobber rax (the i64
    // return value) — uses r11 as the scratch (volatile, not rax).
    void emit_load_gc_head(Reg dst) {
        if (ctx.use_context_reg) {
            e.load_reg_mem(dst, Reg::r14, context_offsets::gc_frame_head());
        } else {
            mov_imm64(dst, reinterpret_cast<int64_t>(ctx.gc_frame_head_ptr));
            e.load_reg_mem(dst, dst, 0);
        }
    }
    void emit_store_gc_head(Reg src) {
        if (ctx.use_context_reg) {
            e.store_reg_mem(Reg::r14, context_offsets::gc_frame_head(), src);
        } else {
            Reg scratch = (src == Reg::r11) ? Reg::r10 : Reg::r11;
            mov_imm64(scratch, reinterpret_cast<int64_t>(ctx.gc_frame_head_ptr));
            e.store_reg_mem(scratch, 0, src);
        }
    }
    void emit_gc_frame_record_prologue() {
        if (!gc_active() || thf.frame.gc_rec_off == 0 || !gc_map) return;
        // Zero all mapped GC pointer slots BEFORE linking the record so an
        // early collect never observes stale stack bytes. Uses rax only
        // (preserves all incoming Win64 & SysV argument registers).
        if (!gc_map->offs.empty()) {
            mov_imm64(Reg::rax, 0);
            for (int32_t off : gc_map->offs) e.store_reg_mem(Reg::rbp, off, Reg::rax);
        }
        emit_load_gc_head(Reg::rax);
        e.store_reg_mem(Reg::rbp, thf.frame.gc_rec_off, Reg::rax);          // prev = head
        e.store_reg_mem(Reg::rbp, thf.frame.gc_rec_base_off, Reg::rbp);     // frame_base = rbp
        mov_imm64(Reg::rax, reinterpret_cast<int64_t>(gc_map.get())); // map ptr
        e.store_reg_mem(Reg::rbp, thf.frame.gc_rec_map_off, Reg::rax);
        e.mov_reg_reg(Reg::rax, Reg::rbp);                                   // rax = &record
        e.add_reg_imm32(Reg::rax, thf.frame.gc_rec_off);
        emit_store_gc_head(Reg::rax);                                      // head = &record
    }
    void emit_gc_frame_record_epilogue() {
        if (!gc_active() || thf.frame.gc_rec_off == 0 || !gc_map) return;
        e.load_reg_mem(Reg::r11, Reg::rbp, thf.frame.gc_rec_off);            // r11 = prev (NOT rax)
        emit_store_gc_head(Reg::r11);                                      // head = prev
    }
    // ─── emitter-owned 16-byte homes for register-only pair results (K4) ───
    // A slice/lambda VReg is consumed by loading both words from its frame
    // home (load_slice_vreg). Several producers leave the pair ONLY in
    // {rax, rdx}: MakeSlice (its meta.frame_off is the BACKING array), slice
    // LoadGlobal, ConstStringRef/StringDecrypt without a slot, slice/lambda
    // call results, pair Moves and computed-address pair loads. On x86 the
    // very next instruction (e.g. the ConstInt defining the companion len
    // VReg, a DepthCheck, or an earlier call argument's reload) clobbers rax,
    // so trusting the registers later marshalled a stale/script-chosen pointer
    // (write-what-where). Every such producer now stores {rax, rdx} into a
    // dedicated 16-byte slot BELOW the lowering's frame (reserved by a
    // pre-scan; one slot per destination VReg) and marks dst / dst+1
    // frame-backed. The lowering's own meta.frame_off is honored where it is
    // a 16-byte slice home, and for a lambda call result / computed lambda
    // load only where it is the lowering's ROOTED 16-byte pair home (see
    // rooted_lambda_home); any other lambda-typed Move / computed load / call
    // uses the emitter home.
    static bool is_pair_type(const Type* t) { return t && (t->is_slice || t->is_lambda); }
    std::unordered_map<VReg, int32_t> pair_home_slot;
    // RC24 (K4 / precise GC): the lowering gives every lambda-returning call
    // and computed-address lambda LoadFrame a 16-byte home in meta.frame_off
    // and registers its env word (frame_off + 8) in gc_ptr_frame_offs. Under
    // gc_env that home must be used: an emitter slot is NOT a GC root, so an
    // env pointer held only there could be collected across an allocating
    // call while the lambda value is still live (a use-after-free). The home
    // is trusted only when it has exactly that rooted shape (inside the
    // lowering's frame, 8-aligned, env word registered as a root), so a stray
    // 8-byte scalar spill slot on a lambda def is never widened to 16 bytes.
    bool rooted_lambda_home(const ThinInstr& in, const Type* t) const {
        if (!gc_active() || !t || !t->is_lambda || in.dst == 0) return false;
        const bool shape = is_call_op(in.op) || (in.op == ThinOp::LoadFrame && in.src1 != 0);
        const int64_t off = in.meta.frame_off;
        if (!shape || off >= 0 || (off & 7) != 0 || -off > int64_t(thf.frame.frame_size)) return false;
        const int64_t env = off + 8;
        for (int32_t o : thf.frame.gc_ptr_frame_offs)
            if (int64_t(o) == env) return true;
        return false;
    }
    static const Type* pair_result_type(const ThinInstr& in) {
        switch (in.op) {
        case ThinOp::CallNative: case ThinOp::CallScript:
        case ThinOp::CallIndirect: case ThinOp::CallCrossModule:
            return in.ret_type;
        default:
            return in.meta.type;
        }
    }
    bool producer_needs_pair_home(const ThinInstr& in) const {
        if (in.dst == 0) return false;
        const Type* t = pair_result_type(in);
        switch (in.op) {
        case ThinOp::MakeSlice:
            return true;
        case ThinOp::ConstStringRef:
            return in.meta.frame_off == 0;
        case ThinOp::StringDecrypt:
            return in.meta.data_temp_off == 0 || in.meta.frame_off == 0;
        case ThinOp::LoadGlobal:
            return is_pair_type(t);
        case ThinOp::LoadFrame:
            return in.src1 != 0 && is_pair_type(t) && !rooted_lambda_home(in, t);
        case ThinOp::Move:
            // A typeless Move takes its source's type at emit time; reserve.
            if (!t) return true;
            return is_pair_type(t) && (t->is_lambda || in.meta.frame_off == 0);
        case ThinOp::CallNative: case ThinOp::CallScript:
        case ThinOp::CallIndirect: case ThinOp::CallCrossModule:
            return is_pair_type(t) && !call_returns_struct_by_ptr(t) &&
                   (t->is_lambda ? !rooted_lambda_home(in, t) : in.meta.frame_off == 0);
        default:
            return false;
        }
    }
    // ─── frame plan (runs before the prologue) ───────────────────────────
    // All emitter-owned slots live BELOW the lowering's frame
    // (thf.frame.frame_size, which already includes the regalloc save slots):
    //  * pair homes (above): one 16-byte slot per register-only slice/lambda
    //    producer;
    //  * scalar homes (F22): an 8-byte slot for every scalar result the
    //    emitter would otherwise leave ONLY in rax / xmm0, unless its sole
    //    consumer is the very next instruction and that instruction reads it
    //    first. Passes (cse, gvn, forward, licm) extend the live ranges of
    //    addresses and temporaries the lowering left unspilled; the old
    //    "trust rax" fallback then read whatever rax held;
    //  * private homes (F121): a value whose natural home is a slot that is
    //    written again while the value is still live. An ordinary LoadFrame
    //    homes its dst AT the variable's (mutable) slot, and a forwarded Move
    //    / a pinned def keeps a slot another instruction rewrites, so
    //    `x + (x = 5)` or `take2(s, (s = y[..]))` read the NEW value (and a
    //    bounds-checked index re-read from such a slot could change between
    //    the check and the access). Such a value is ALSO stored to its private
    //    slot at every def, and every later read uses that copy.
    std::unordered_map<VReg, int32_t> scalar_home_slot;   // F22
    std::unordered_map<VReg, int32_t> private_home;       // F121
    int32_t emitter_home_bytes = 0;
    static bool is_call_op(ThinOp op) {
        return op == ThinOp::CallNative || op == ThinOp::CallScript ||
               op == ThinOp::CallIndirect || op == ThinOp::CallCrossModule;
    }
    static bool defines_value(const ThinInstr& in) {
        return in.dst != 0 && in.op != ThinOp::CopyBytes;   // CopyBytes' dst is a USE
    }
    // Is `off` an emitter-owned slot (below the lowering's frame)? Such a home
    // is never a regalloc spill slot nor a promoted local, so it is read
    // directly (it takes precedence over ra_frame_off / frame_reg_map).
    bool is_emitter_slot(int32_t off) const {
        return off < 0 && -int64_t(off) > int64_t(thf.frame.frame_size);
    }
    // The int result of these ops is in rax regardless of the (operand) type
    // the lowering stored in meta.type (Cmp carries the OPERAND type).
    static bool produces_value(ThinOp op) {
        switch (op) {
        case ThinOp::StoreFrame: case ThinOp::StoreGlobal: case ThinOp::StoreAddr:
        case ThinOp::CopyBytes: case ThinOp::BoundsCheck: case ThinOp::DivOverflowCheck: case ThinOp::IntOverflowCheck:
        case ThinOp::StructLitInit: case ThinOp::ArrayLitInit:
        case ThinOp::DepthCheck: case ThinOp::BudgetCheck: case ThinOp::CallTargetGuard:
        case ThinOp::TryCatch: case ThinOp::CatchCleanup: case ThinOp::CatchEntry: case ThinOp::Throw:
        case ThinOp::GcDerefCheck:
            return false;
        default:
            return true;
        }
    }
    static bool result_in_rax(ThinOp op) {
        return op == ThinOp::Cmp || op == ThinOp::LAnd || op == ThinOp::LOr ||
               op == ThinOp::IndexAddr || op == ThinOp::FieldAddr;
    }
    void plan_frame() {
        const int64_t lowered = thf.frame.frame_size;
        if (lowered < 0) throw std::runtime_error("emit_x64: negative frame_size");
        // The prologue's register save slots must lie inside the allocated
        // frame (RX1, the x86 mirror of emit_arm64's RC51 fold). Before
        // RX2(a) (round 3) the .em validator bounded rbx_save_offset by
        // frame_size only when frame_size > 0, so a loaded leaf with
        // frame_size 0 and rbx_save_offset -1 MiB was accepted, and the
        // prologue's `mov [rbp+rso], rbx` wrote 1 MiB below rsp (outside
        // every frame and guard page). The validator now limits a frameless
        // leaf's slot to [-16, -8]; even then, without this fold a leaf with
        // no emitter homes stored rbx below rsp, and with rso -8 the first
        // 8-byte emitter home (alloc(8) = -8) was the rbx save slot itself
        // (CX-24: the epilogue reloaded rbx from a script value). This fold
        // is the emitter-side defence for any ThinFunction that did not pass
        // through that validator (e.g. JIT lowering emitted without a pass
        // manager, or direct emit_x64 callers). A slot that reaches [rbp+0]
        // (saved rbp / return address) fails the compile. A slot below the
        // lowered frame grows the frame to cover it, so the
        // THIN_MAX_FRAME_BYTES cap below bounds it too. The regalloc save
        // slots (thf.ra, never serialized) are checked the same way, and
        // their table must be parallel to used_reg_ids
        // (the prologue / epilogue / tail-call paths index both together).
        // A slot already inside the lowered frame (every lowered function)
        // leaves the frame, and so the emitted bytes, unchanged.
        int64_t base = lowered;
        auto fold_save_slot = [&](int64_t off, const char* what) {
            if (off >= 0 || off + 8 > 0)
                throw std::runtime_error(
                    std::string("emit_x64: ") + what + " save slot (offset " + std::to_string(off) +
                    ") overlaps the saved rbp / return address or the caller's frame");
            base = std::max(base, (-off + 15) & ~int64_t(15));
        };
        fold_save_slot(int64_t(thf.frame.rbx_save_offset), "rbx");
        if (ra && ra->enabled) {
            if (ra->save_offsets.size() != ra->used_reg_ids.size())
                throw std::runtime_error("emit_x64: regalloc save_offsets / used_reg_ids size mismatch");
            for (size_t i = 0; i < ra->used_reg_ids.size(); ++i) {
                if (Reg(ra->used_reg_ids[i]) == Reg::rbx) continue;   // saved at rbx_save_offset
                fold_save_slot(int64_t(ra->save_offsets[i]), "callee-saved register");
            }
        }
        int64_t next = base;
        auto alloc = [&](int64_t bytes) -> int32_t {
            next += bytes;
            if (next > THIN_MAX_FRAME_BYTES)
                throw std::runtime_error(
                    "emit_x64: stack frame exceeds the " + std::to_string(THIN_MAX_FRAME_BYTES) +
                    "-byte limit for one function (locals + compiler temporaries + value homes); "
                    "split the function");
            return int32_t(-next);
        };
        if (base > THIN_MAX_FRAME_BYTES) (void)alloc(0);   // throws

        // 1. pair homes (K4).
        for (const auto& blk : thf.blocks)
            for (const auto& in : blk.instrs) {
                if (!producer_needs_pair_home(in) || pair_home_slot.count(in.dst)) continue;
                pair_home_slot[in.dst] = alloc(16);
            }

        // 2. Program-order scan: the emitter's view of each VReg's type
        //    (a typeless Move takes its source's type at emit time), uses,
        //    direct frame writes, home-slot defs and register-only defs.
        struct Pos { uint32_t b, i; };
        struct Def { VReg v; Pos at; int64_t lo, hi; bool two; };
        struct RegOnly { VReg v; Pos at; bool fp; };
        struct FrameRange { int64_t lo, hi; VReg by; };
        // (Parameters are not VRegs: see emit_param_spills. A use of a VReg
        //  no instruction defines has no type here and fails closed at emit.)
        std::unordered_map<VReg, const Type*> vtype;
        auto type_of = [&](VReg v) -> const Type* {
            auto it = vtype.find(v);
            return it != vtype.end() ? it->second : nullptr;
        };
        // Precise GC roots are only the lowering's gc_ptr_frame_offs. A copy
        // of a GC pointer in an emitter slot is NOT rooted: the old object it
        // keeps alive could be collected across an allocating call and the
        // copy then read (a use-after-free). Under gc_env a def whose natural
        // home overlaps a root slot therefore never gets a private home (it
        // keeps reading the rooted slot), and lambda-typed defs never do.
        std::vector<std::pair<int64_t, int64_t>> gc_roots;
        if (gc_active())
            for (int32_t o : thf.frame.gc_ptr_frame_offs) gc_roots.push_back({o, int64_t(o) + 8});
        auto overlaps_gc_root = [&](int64_t lo, int64_t hi) {
            for (const auto& r : gc_roots) if (lo < r.second && r.first < hi) return true;
            return false;
        };
        std::vector<Def> defs;
        std::vector<RegOnly> reg_only;
        std::unordered_map<VReg, std::vector<Pos>> uses;
        std::vector<std::vector<std::pair<uint32_t, FrameRange>>> writes(thf.blocks.size());
        auto use = [&](VReg v, Pos p, bool two) {
            if (v == 0) return;
            uses[v].push_back(p);
            if (two) uses[v + 1].push_back(p);
        };
        // the slots whose address the function hands out (by-reference lambda captures): any call may write them
        std::vector<int64_t> taken;
        for (const auto& bk : thf.blocks)
            for (const auto& in : bk.instrs)
                if (in.op == ThinOp::FieldAddr && in.src1 == 0 && in.meta.frame_off + in.meta.field_off < 0)
                    taken.push_back(int64_t(in.meta.frame_off) + in.meta.field_off);
        std::sort(taken.begin(), taken.end()); taken.erase(std::unique(taken.begin(), taken.end()), taken.end());
        for (uint32_t b = 0; b < thf.blocks.size(); ++b) {
            const ThinBlock& blk = thf.blocks[b];
            for (uint32_t i = 0; i < blk.instrs.size(); ++i) {
                const ThinInstr& in = blk.instrs[i];
                const Pos p{b, i};
                auto write = [&](int64_t lo, int64_t len, VReg by) {
                    if (lo != 0 && len > 0) writes[b].push_back({i, FrameRange{lo, lo + len, by}});
                };
                // ── uses (a pair operand also reads its second word's VReg) ──
                const Type* src1_ty = in.meta.type ? in.meta.type : type_of(in.src1);
                if (in.op == ThinOp::CopyBytes) {
                    use(in.dst, p, false);
                    use(in.src2, p, false);
                } else {
                    bool two = false;
                    switch (in.op) {
                    case ThinOp::Move: case ThinOp::StoreFrame: case ThinOp::StoreAddr:
                    case ThinOp::StructLitInit: case ThinOp::ArrayLitInit: case ThinOp::StoreGlobal:
                        two = is_pair_type(src1_ty) || !src1_ty;
                        break;
                    case ThinOp::IndexAddr:
                        two = true;               // a slice base reads {ptr, len}
                        break;
                    default: break;
                    }
                    use(in.src1, p, two);
                    use(in.src2, p, false);
                }
                for (VReg a : in.args) use(a, p, false);   // pairs are flattened in args[]

                if (is_call_op(in.op)) for (int64_t t : taken) write(t, 8, 0);
                // ── direct frame writes (pointer-based stores are not modelled) ──
                switch (in.op) {
                case ThinOp::StoreFrame:
                    if (in.src2 == 0)
                        write(in.meta.frame_off,
                              (is_pair_type(src1_ty) || !src1_ty) ? 16
                              : (in.meta.field_off != 0 ? std::max<int32_t>(in.meta.width, 1) : 8), 0);
                    break;
                case ThinOp::StructLitInit: case ThinOp::ArrayLitInit:
                    write(int64_t(in.meta.frame_off) + in.meta.field_off,
                          is_pair_type(in.meta.type) ? 16
                          : std::max<int32_t>(value_bytes(in.meta.type, structs()), 8), 0);
                    break;
                case ThinOp::CopyBytes: {
                    const bool global = in.meta.base_kind == AbsFixup::GlobalsBase;
                    const bool dst_is_global = global && in.dst == 0 && in.src1 != 0;
                    if (in.dst == 0 && !dst_is_global) write(in.meta.frame_off, in.meta.len, 0);
                    break;
                }
                case ThinOp::CatchEntry:
                    write(in.meta.frame_off, 8, 0);
                    if (in.meta.field_off != 0) write(in.meta.field_off, 8, 0);
                    if (in.meta.data_temp_off != 0) write(in.meta.data_temp_off, 8 + context_t::MAX_THROWN_PAYLOAD_BYTES, 0);
                    break;
                case ThinOp::StringDecrypt:
                    write(in.meta.data_temp_off != 0 ? in.meta.data_temp_off : in.meta.frame_off,
                          in.meta.len, 0);
                    break;
                default:
                    if (is_call_op(in.op) && call_returns_struct_by_ptr(in.ret_type)) {
                        const VReg a0 = in.args.empty() ? 0 : in.args[0];
                        const int32_t afo0 = in.arg_frame_offs.empty() ? -1 : in.arg_frame_offs[0];
                        if (a0 == 0 && afo0 != -1)
                            write(afo0, std::max<int32_t>(value_bytes(in.ret_type, structs()), 8), 0);
                    }
                    break;
                }

                // ── defs ──
                if (!defines_value(in) || !produces_value(in.op)) continue;
                const VReg d = in.dst;
                const Type* rt = nullptr;      // the type the emitter records for d
                switch (in.op) {
                case ThinOp::Move:      rt = in.meta.type ? in.meta.type : type_of(in.src1); break;
                case ThinOp::IndexAddr: rt = &type_i64(); break;
                case ThinOp::Cmp: case ThinOp::LAnd: case ThinOp::LOr:
                    rt = in.meta.type ? in.meta.type : &type_bool(); break;
                default:
                    rt = is_call_op(in.op) ? in.ret_type : in.meta.type; break;
                }
                vtype[d] = rt;
                const bool two = in.op == ThinOp::MakeSlice ||
                                 (is_pair_type(rt) && !result_in_rax(in.op));
                if (two) vtype[d + 1] = rt;
                if (is_call_op(in.op) && (!rt || rt->is_void() || call_returns_struct_by_ptr(rt)))
                    continue;                                          // no value result
                const bool lambda_gc = gc_active() && rt && rt->is_lambda;
                const int32_t fo = in.meta.frame_off;
                // The emitter's natural home for this def ([lo, hi); lo == 0:
                // none). Mirrors where each emit path stores the result.
                int64_t lo = 0;
                bool ordinary_load = false;
                if (two) {
                    switch (in.op) {
                    case ThinOp::ConstStringRef: lo = fo; break;
                    case ThinOp::StringDecrypt:  lo = in.meta.data_temp_off != 0 ? fo : 0; break;
                    case ThinOp::LoadFrame:
                        if (in.src1 == 0) { lo = fo; ordinary_load = true; }
                        else if (rooted_lambda_home(in, rt)) lo = fo;
                        break;
                    case ThinOp::Move:
                        lo = rt->is_slice ? fo : 0; break;
                    default:
                        lo = (is_call_op(in.op) && (rt->is_slice || rooted_lambda_home(in, rt))) ? fo : 0;
                        break;
                    }
                    // lo == 0: the private 16-byte emitter pair home (step 1).
                    if (lo != 0) {
                        if (!ordinary_load) write(lo, 16, d);          // a pin rewrites its slot
                        if (!lambda_gc && !overlaps_gc_root(lo, lo + 16))
                            defs.push_back({d, p, lo, lo + 16, true});
                    }
                    continue;
                }
                if (in.op != ThinOp::IndexAddr && fo != 0) {
                    lo = fo;
                    ordinary_load = in.op == ThinOp::LoadFrame && in.src1 == 0;
                }
                if (lo != 0) {
                    if (!ordinary_load) write(lo, 8, d);
                    if (!lambda_gc && !overlaps_gc_root(lo, lo + 8))
                        defs.push_back({d, p, lo, lo + 8, false});
                } else {
                    const bool fp = rt && rt->is_float() && !result_in_rax(in.op);
                    reg_only.push_back({d, p, fp});
                }
            }
            const Pos tp{b, uint32_t(blk.instrs.size())};
            use(blk.term.cond, tp, false);
            use(blk.term.ret, tp, is_pair_type(thf.ret_type));
        }

        // 3. Write index (bounded cost on untrusted, arbitrarily long
        //    functions): narrow writes are listed per 8-byte granule in program
        //    order; wide writes (big aggregate copies) per block plus a sorted
        //    union for whole-function queries.
        constexpr int64_t kWideGranules = 8;
        struct WRef { uint32_t b, i; VReg by; int64_t lo, hi; };
        auto gran = [](int64_t off) { return off >= 0 ? off / 8 : -((-off + 7) / 8); };
        std::unordered_map<int64_t, std::vector<WRef>> by_gran;
        std::vector<std::vector<WRef>> wide_in_block(thf.blocks.size());
        std::vector<std::pair<int64_t, int64_t>> wide_union;
        for (uint32_t b = 0; b < writes.size(); ++b)
            for (const auto& w : writes[b]) {
                const FrameRange& r = w.second;
                WRef ref{b, w.first, r.by, r.lo, r.hi};
                const int64_t g0 = gran(r.lo), g1 = gran(r.hi - 1);
                if (g1 - g0 >= kWideGranules) {
                    wide_in_block[b].push_back(ref);
                    wide_union.push_back({r.lo, r.hi});
                } else {
                    for (int64_t g = g0; g <= g1; ++g) by_gran[g].push_back(ref);
                }
            }
        std::sort(wide_union.begin(), wide_union.end());
        {
            std::vector<std::pair<int64_t, int64_t>> m;
            for (const auto& r : wide_union) {
                if (!m.empty() && r.first <= m.back().second) m.back().second = std::max(m.back().second, r.second);
                else m.push_back(r);
            }
            wide_union.swap(m);
        }
        auto ov = [](const WRef& w, int64_t lo, int64_t hi) { return w.lo < hi && lo < w.hi; };
        // A write (not a pin of `self`) overlapping [lo,hi) in block b at an
        // index strictly inside (after, before)?
        auto overlap_in = [&](VReg self, uint32_t b, uint32_t after, uint32_t before, int64_t lo, int64_t hi) {
            for (int64_t g = gran(lo); g <= gran(hi - 1); ++g) {
                auto it = by_gran.find(g);
                if (it == by_gran.end()) continue;
                const auto& v = it->second;   // program order
                auto first = std::lower_bound(v.begin(), v.end(), std::make_pair(b, after + 1),
                    [](const WRef& w, const std::pair<uint32_t, uint32_t>& k) {
                        return w.b < k.first || (w.b == k.first && w.i < k.second); });
                for (auto q = first; q != v.end() && q->b == b && q->i < before; ++q)
                    if (q->by != self && ov(*q, lo, hi)) return true;
            }
            const auto& wv = wide_in_block[b];
            auto first = std::lower_bound(wv.begin(), wv.end(), after + 1,
                [](const WRef& w, uint32_t k) { return w.i < k; });
            for (auto q = first; q != wv.end() && q->i < before; ++q)
                if (ov(*q, lo, hi)) return true;
            return false;
        };
        // ... anywhere in the function (a value live across blocks)?
        auto overlap_anywhere = [&](VReg self, int64_t lo, int64_t hi) {
            for (int64_t g = gran(lo); g <= gran(hi - 1); ++g) {
                auto it = by_gran.find(g);
                if (it == by_gran.end()) continue;
                for (const WRef& w : it->second)
                    if (w.by != self && ov(w, lo, hi)) return true;
            }
            auto q = std::upper_bound(wide_union.begin(), wide_union.end(),
                                      std::make_pair(hi, std::numeric_limits<int64_t>::min()));
            return q != wide_union.begin() && std::prev(q)->second > lo;
        };

        // 4. Private homes (F121).
        for (const Def& d : defs) {
            if (private_home.count(d.v)) continue;
            std::vector<Pos> us;
            if (auto ui = uses.find(d.v); ui != uses.end()) us = ui->second;
            if (d.two) if (auto u2 = uses.find(d.v + 1); u2 != uses.end())
                us.insert(us.end(), u2->second.begin(), u2->second.end());
            bool cross_block = false, any = false; uint32_t last = 0;
            for (const Pos& u : us) {
                if (u.b != d.at.b || u.i <= d.at.i) { cross_block = true; break; }
                last = std::max(last, u.i); any = true;
            }
            const bool conflict = cross_block ? overlap_anywhere(d.v, d.lo, d.hi)
                                              : (any && overlap_in(d.v, d.at.b, d.at.i, last, d.lo, d.hi));
            if (conflict) private_home[d.v] = alloc(d.two ? 16 : 8);
        }

        // 5. Scalar homes (F22): a register-only result stays only in rax /
        //    xmm0 when its sole consumer is the very next instruction and that
        //    instruction reads it FIRST (before anything else is loaded into
        //    rax / xmm0). Mirrors each op's operand load order below.
        auto safe_next_use = [&](const RegOnly& r) -> bool {
            auto ui = uses.find(r.v);
            if (ui == uses.end()) return true;                  // unused
            const ThinBlock& blk = thf.blocks[r.at.b];
            for (const Pos& u : ui->second)
                if (u.b != r.at.b || u.i != r.at.i + 1) return false;
            const VReg v = r.v;
            if (r.at.i + 1 == blk.instrs.size())                // the terminator
                return (blk.term.kind == TermKind::Branch && !r.fp && blk.term.cond == v) ||
                       (blk.term.kind == TermKind::Return && blk.term.ret == v &&
                        !thf.frame.returns_struct_by_ptr && thf.ret_type &&
                        !is_pair_type(thf.ret_type) && thf.ret_type->is_float() == r.fp);
            const ThinInstr& nx = blk.instrs[r.at.i + 1];
            for (VReg a : nx.args) if (a == v) return false;
            if (nx.op == ThinOp::CopyBytes) return !r.fp && nx.dst == v && nx.src2 != v;
            if (nx.dst == v) return false;                      // redefined in place
            if (r.fp) {
                switch (nx.op) {
                case ThinOp::FAdd: case ThinOp::FSub: case ThinOp::FMul:
                case ThinOp::FDiv: case ThinOp::FMod: case ThinOp::Cmp:
                    return nx.src1 == v;                        // lhs -> xmm0 first
                case ThinOp::StoreFrame: case ThinOp::StoreAddr:
                    return nx.src1 == v && nx.src2 != v;        // the address goes through rax
                case ThinOp::Move: case ThinOp::Cast: case ThinOp::StructLitInit:
                case ThinOp::ArrayLitInit: case ThinOp::StoreGlobal:
                    return nx.src1 == v && nx.src2 != v;
                default: return false;
                }
            }
            switch (nx.op) {
            case ThinOp::LoadFrame:   return nx.src1 == v;
            case ThinOp::StoreFrame:  return nx.src2 != 0 ? (nx.src2 == v && nx.src1 != v) : nx.src1 == v;
            case ThinOp::StoreAddr:
            case ThinOp::IndexAddr:   return nx.src2 == v && nx.src1 != v;
            case ThinOp::BoundsCheck: return nx.src1 == v && nx.src2 != v;
            case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul: case ThinOp::And:
            case ThinOp::Or: case ThinOp::Xor: case ThinOp::Shl: case ThinOp::Shr:
            case ThinOp::Div: case ThinOp::Mod: case ThinOp::Cmp:
            case ThinOp::LAnd: case ThinOp::LOr: case ThinOp::DivOverflowCheck:
                return nx.src1 == v;                            // src1 is loaded first
            case ThinOp::Move: case ThinOp::Cast: case ThinOp::Neg: case ThinOp::Not:
            case ThinOp::BitNot: case ThinOp::StructLitInit: case ThinOp::ArrayLitInit:
            case ThinOp::StoreGlobal: case ThinOp::Throw: case ThinOp::GcDerefCheck:
                return nx.src1 == v && nx.src2 != v;
            default: return false;
            }
        };
        for (const RegOnly& r : reg_only)
            if (!scalar_home_slot.count(r.v) && !private_home.count(r.v) && !safe_next_use(r))
                scalar_home_slot[r.v] = alloc(8);

        // rsp must stay 16-byte aligned at the body parity: round the
        // emitter area (8-byte homes can leave it at 8 mod 16).
        next = (next + 15) & ~int64_t(15);
        if (next > THIN_MAX_FRAME_BYTES) (void)alloc(0);   // throws
        // Measured from the LOWERED frame, so frame_size_eff() (the prologue's
        // `sub rsp`) also covers a save slot folded below it above.
        emitter_home_bytes = int32_t(next - lowered);
    }
    // Store {rax, rdx} (a just-produced pair) to dst's home and mark dst/dst+1
    // frame-backed. `lowering_off` is a lowering-provided 16-byte slice home
    // (0 = none / not trusted): it takes precedence over the emitter slot.
    void home_pair_dst(VReg dst, const Type* ty, int32_t lowering_off) {
        if (dst == 0) return;
        int32_t off = lowering_off;
        if (off == 0) {
            auto it = pair_home_slot.find(dst);
            if (it == pair_home_slot.end())
                throw std::runtime_error("emit_x64: internal: pair result v" + std::to_string(dst) +
                                         " has no planned frame home");
            off = it->second;
        }
        e.store_reg_mem(Reg::rbp, off, Reg::rax);
        e.store_reg_mem(Reg::rbp, off + 8, Reg::rdx);
        vregs[dst].frame_off = off;      vregs[dst].type = ty;
        vregs[dst + 1].frame_off = off + 8; vregs[dst + 1].type = ty;
    }
    int32_t frame_size_eff() const { return thf.frame.frame_size + emitter_home_bytes; }

    // Runs right after every instruction's emit: store a just-defined value
    // to its planned private home (F121) or scalar home (F22) and make that
    // home the VReg's canonical location. Every def of the VReg stores there,
    // so the home is valid at every join. r11 is the copy scratch (it never
    // carries a value across instructions); rax / xmm0 / rdx are untouched.
    void home_after_def(const ThinInstr& in) {
        if (!defines_value(in) || !produces_value(in.op)) return;
        const VReg d = in.dst;
        int32_t home = 0;
        if (auto pit = private_home.find(d); pit != private_home.end()) home = pit->second;
        else if (auto sit = scalar_home_slot.find(d); sit != scalar_home_slot.end()) home = sit->second;
        if (home == 0) return;
        if (ra_in_reg(d) || ra_fp_in_reg(d)) return;   // register-resident: no frame slot to alias
        auto vit = vregs.find(d);
        if (vit == vregs.end()) return;
        const Type* ty = vit->second.type;
        if (is_pair_type(ty) && !result_in_rax(in.op)) {
            const int32_t cur = vit->second.frame_off;   // the pair's {word0, word1} home
            if (cur == 0) return;                  // a later use fails closed
            load_word_to(Reg::r11, cur);
            e.store_reg_mem(Reg::rbp, home, Reg::r11);
            load_word_to(Reg::r11, cur + 8);
            e.store_reg_mem(Reg::rbp, home + 8, Reg::r11);
            vregs[d].frame_off = home;
            vregs[d + 1].frame_off = home + 8;
            vregs[d + 1].type = ty;
            return;
        }
        const bool fp = ty && ty->is_float() && !result_in_rax(in.op);
        if (fp && xmm0_vreg == d) {
            store_xmm0_to_rbp(e, home, ty);
        } else if (!fp && rax_vreg == d) {
            store_rax_to_rbp(e, home);
        } else {
            int32_t cur = vit->second.frame_off;
            if (ra && ra->enabled) { int32_t ro = ra_frame_off(d); if (ro != 0 && !is_emitter_slot(cur)) cur = ro; }
            if (cur == 0) return;                  // a later use fails closed
            load_word_to(Reg::r11, cur);
            e.store_reg_mem(Reg::rbp, home, Reg::r11);
        }
        vregs[d].frame_off = home;
    }

    // ─── stack probes (TC43) ───
    // A JIT frame (up to THIN_MAX_FRAME_BYTES plus emitter homes) or a large
    // call-argument stash (struct-by-value copies) can be far bigger than one
    // page. Allocating it with a single `sub rsp` and then touching its
    // lowest address first jumps OVER the stack guard page: on a Windows
    // reserve-only stack that is an access violation on uncommitted memory
    // (no stack growth), and on a pthread / coroutine stack with a one-page
    // guard it is a "stack clash" write into whatever mapping lies below.
    // Like -fstack-clash-protection, a large allocation moves rsp down ONE
    // PAGE AT A TIME and reads [rsp] after each step, so every touch is at
    // most one page below the previous one (the guard page is always hit
    // first), rsp never points more than a page past the last touch, and
    // nothing below rsp is ever read (older Linux kernels refuse to grow a
    // main-thread stack for a fault far below rsp). 4096-byte steps leave the
    // emitter's rsp-parity tracker unchanged.
    //
    // Thresholds: a frame up to kFrameProbeMin and a stash up to
    // kStashProbeMin are not probed. Their sum plus the small fixed rsp uses
    // that follow without a probe (a trap-stub / helper call frame, the
    // callee's return-address push) stays well under one page, so the first
    // touch below an unprobed frame + unprobed stash is still within one page
    // of the frame's own `push rbp`. A probed frame ends with a read of its
    // lowest word; a probed stash starts with a read of [rsp] (the frame's
    // lowest word, within kFrameProbeMin of a touched address).
    static constexpr int32_t kStackProbePage = 4096;
    static constexpr int32_t kFrameProbeMin = 2048;
    static constexpr int32_t kStashProbeMin = 1024;
    void stack_probe_rsp() {                          // test dword [rsp], eax  (85 04 24)
        e.byte(0x85); e.byte(0x04); e.byte(0x24);
    }
    // sub rsp, bytes — in page steps with a read of [rsp] after each step.
    void sub_rsp_probed(int32_t bytes) {
        int32_t rem = bytes;
        while (rem > kStackProbePage) {
            e.sub_reg_imm32(Reg::rsp, kStackProbePage);
            stack_probe_rsp();
            rem -= kStackProbePage;
        }
        e.sub_reg_imm32(Reg::rsp, rem);
        stack_probe_rsp();
    }
    // `sub rsp, bytes` for an argument stash inside the body; probed when
    // large. (The probes only read memory and set flags: rax/rcx survive.)
    int32_t max_stash_bytes = 0;   // CompiledFn::stack_bytes: the largest below-frame drop of one call
    void sub_rsp_stash(int32_t bytes) {
        if (bytes > max_stash_bytes) max_stash_bytes = bytes;
        if (bytes <= kStashProbeMin) { e.sub_reg_imm32(Reg::rsp, bytes); return; }
        stack_probe_rsp();            // bridge: the frame's lowest word
        sub_rsp_probed(bytes);
    }

    // GA-PERF-03: emit_x64 never modifies rbx unless regalloc assigns it.
    // Under audio.regs (L2), skip the rbx frame save/restore when unused.
    bool need_rbx_save() const {
        if (!ctx.audio.regs) return true;
        if (!ra || !ra->enabled) return false;
        for (int32_t rid : ra->used_reg_ids)
            if (Reg(rid) == Reg::rbx) return true;
        return false;
    }

    void emit_prologue() {
        if (is_sysv) e.endbr64();
        e.push(Reg::rbp);
        e.mov_reg_reg(Reg::rbp, Reg::rsp);
        const int32_t frame = frame_size_eff();
        if (frame > kFrameProbeMin) sub_rsp_probed(frame);
        else                        e.sub_reg_imm32(Reg::rsp, frame);
        if (need_rbx_save())
            e.store_reg_mem(Reg::rbp, thf.frame.rbx_save_offset, Reg::rbx);
        // Stage 3: save additional callee-saved registers used by the regalloc.
        // rbx is already saved above; skip it. The save offsets are in
        // thf.ra.save_offsets (parallel to thf.ra.used_reg_ids).
        if (ra && ra->enabled) {
            for (size_t i = 0; i < ra->used_reg_ids.size(); ++i) {
                Reg r = Reg(ra->used_reg_ids[i]);
                if (r == Reg::rbx) continue;  // already saved
                e.store_reg_mem(Reg::rbp, ra->save_offsets[i], r);
            }
        }
        // Precise GC: link this frame's record onto the shadow stack. rax is
        // volatile + free here (no value live yet).
        emit_gc_frame_record_prologue();
    }
    // X64Emitter tracks rsp parity linearly in emission order. An inline
    // epilogue's `mov rsp,rbp; pop rbp` leaves the tracker at the caller's
    // parity, but the code laid out after the RET / tail JMP is only reachable
    // through jumps from body parity. Without a reset every trap emitted after
    // an early return would size its call frame from the wrong parity and call
    // the trap stub with rsp misaligned. X64Emitter has no setter, so restore
    // the tracker with DEAD bytes placed right after the unconditional transfer
    // (never executed): `mov rsp,rbp` (tracker := 0) and, for a non-zero body
    // parity, `sub rsp, 16-parity`.
    void restore_parity_after_transfer(uint8_t want) {
        if (e.rsp_mod16() == want) return;
        e.mov_reg_reg(Reg::rsp, Reg::rbp);
        if (want != 0) e.sub_reg_imm32(Reg::rsp, int32_t((16 - want) & 15));
    }
    void emit_epilogue() {
        const uint8_t body_parity = e.rsp_mod16();
        emit_epilogue_body();
        restore_parity_after_transfer(body_parity);
    }
    void emit_epilogue_body() {
        // Precise GC: unlink this frame's record BEFORE tearing down the frame
        // (the record lives in this frame). Uses r11 (NOT rax, which holds the
        // i64 return value at every exit).
        emit_gc_frame_record_epilogue();
        // Stage 3: restore callee-saved registers used by the regalloc (rbx below).
        if (ra && ra->enabled) {
            for (size_t i = 0; i < ra->used_reg_ids.size(); ++i) {
                Reg r = Reg(ra->used_reg_ids[i]);
                if (r == Reg::rbx) continue;  // restored below
                e.load_reg_mem(r, Reg::rbp, ra->save_offsets[i]);
            }
        }
        if (need_rbx_save())
            e.load_reg_mem(Reg::rbx, Reg::rbp, thf.frame.rbx_save_offset);
        e.mov_reg_reg(Reg::rsp, Reg::rbp);
        e.pop(Reg::rbp);
        e.ret();
    }

    // Parameters are NOT addressable as VRegs (RC39 / F21 / F23 / F26; same
    // as emit_arm64): IR reads a parameter with a LoadFrame of its slot,
    // which is all the lowering ever emits. The legacy "parameter words are
    // VRegs 1..N" seeding let a use of an UNDEFINED VReg whose number matched
    // a parameter (a pass/lowering bug, or loaded IR) silently read the
    // script-chosen argument — a scalar used as an address, or a {ptr, len}
    // pair forged from two scalar parameters — instead of failing closed.
    // Such a use now reaches load_*_vreg's "no home" compile error. The
    // parameter SPILL itself is unconditional.

    // ─── param spill (mirrors compile_func's word-indexed spill_word) ───
    void emit_param_spills() {
        if (is_sysv) {
            static const Reg sysv_gp_regs[6] = {Reg::rdi, Reg::rsi, Reg::rdx, Reg::rcx, Reg::r8, Reg::r9};
            static const Xmm sysv_fp_regs[8] = {
                Xmm::xmm0, Xmm::xmm1, Xmm::xmm2, Xmm::xmm3,
                Xmm::xmm4, Xmm::xmm5, Xmm::xmm6, Xmm::xmm7
            };
            SysVRegState state;
            if (thf.frame.returns_struct_by_ptr) {
                if (thf.frame.struct_ret_ptr_offset != 0)
                    e.store_reg_mem(Reg::rbp, thf.frame.struct_ret_ptr_offset, Reg::rdi);
                state.gp_used = 1;
            }
            for (const auto& p : thf.frame.params) {
                const Type* pt = p.ty;
                if (pt == nullptr) continue;  // skip __struct_ret_ptr sentinel
                SysVArgClass cls = classify_sysv_arg(pt, structs(), state);
                const bool is_struct = is_by_value_agg(pt, structs());
                switch (cls.kind) {
                case SysVArgClass::Kind::ZeroSize:
                    break;
                case SysVArgClass::Kind::Memory: {
                    const int32_t src_off = 16 + cls.stack_offset;
                    if (is_struct) {
                        if (cls.byte_size > 0)
                            copy_bytes(Reg::rbp, p.off, Reg::rbp, src_off, cls.byte_size);
                    } else if (pt->is_float()) {
                        // Use xmm8 (not an arg reg) so unspilled xmm0..xmm7 survive.
                        if (pt->prim == Prim::F64) {
                            e.movsd_xmm_mem(Xmm::xmm8, Reg::rbp, src_off);
                            e.movsd_mem_xmm(Reg::rbp, p.off, Xmm::xmm8);
                        } else {
                            e.movss_xmm_mem(Xmm::xmm8, Reg::rbp, src_off);
                            e.movss_mem_xmm(Reg::rbp, p.off, Xmm::xmm8);
                        }
                    } else {
                        e.load_reg_mem(Reg::rax, Reg::rbp, src_off);
                        e.store_reg_mem(Reg::rbp, p.off, Reg::rax);
                    }
                    break;
                }
                case SysVArgClass::Kind::PairWords: {
                    for (int w = 0; w < 2; ++w) {
                        if (cls.pair[w].in_reg) {
                            e.store_reg_mem(Reg::rbp, p.off + w * 8, sysv_gp_regs[cls.pair[w].reg_index]);
                        } else {
                            e.load_reg_mem(Reg::rax, Reg::rbp, 16 + cls.pair[w].stack_offset);
                            e.store_reg_mem(Reg::rbp, p.off + w * 8, Reg::rax);
                        }
                    }
                    break;
                }
                case SysVArgClass::Kind::DirectRegs: {
                    for (const auto& s : cls.slots) {
                        const int32_t dst_off = p.off + s.byte_offset;
                        if (s.kind == SysVSlot::Kind::GpReg) {
                            if (is_struct && s.byte_width < 8) {
                                e.mov_reg_reg(Reg::rax, sysv_gp_regs[s.reg_index]);
                                store_rax_bytes(Reg::rbp, dst_off, s.byte_width);
                            } else {
                                e.store_reg_mem(Reg::rbp, dst_off, sysv_gp_regs[s.reg_index]);
                            }
                        } else {
                            if (s.byte_width == 4) {
                                e.movss_mem_xmm(Reg::rbp, dst_off, sysv_fp_regs[s.reg_index]);
                            } else if (s.byte_width == 8) {
                                e.movsd_mem_xmm(Reg::rbp, dst_off, sysv_fp_regs[s.reg_index]);
                            } else {
                                // Defensive fallback for unusual partial SSE width: movq rax, xmmN
                                const uint8_t xr = uint8_t(sysv_fp_regs[s.reg_index]);
                                e.byte(0x66);
                                e.byte(uint8_t(0x48 | ((xr & 8) ? 4 : 0)));
                                e.byte(0x0F); e.byte(0x7E);
                                e.byte(uint8_t(0xC0 | ((xr & 7) << 3))); // movq rax, xmmN
                                store_rax_bytes(Reg::rbp, dst_off, s.byte_width);
                            }
                        }
                    }
                    break;
                }
                }
            }
            if (ra && ra->enabled) {
                for (const auto& [off, reg_id] : ra->frame_reg_map) {
                    load_rbp_to_rax(e, off);
                    e.mov_reg_reg(Reg(reg_id), Reg::rax);
                }
            }
            if (ctx.audio.regs && ra && ra->fp_enabled) {
                for (const auto& [off, slot] : ra->fp_frame_reg_map) {
                    if (slot.is_f64) e.movsd_xmm_mem(Xmm(slot.reg_id), Reg::rbp, off);
                    else             e.movss_xmm_mem(Xmm(slot.reg_id), Reg::rbp, off);
                }
            }
            rax_vreg = 0;
            xmm0_vreg = 0;
            return;
        }
        static const Reg int_arg_regs[4] = {Reg::rcx, Reg::rdx, Reg::r8, Reg::r9};
        static const Xmm flt_arg_regs[4] = {Xmm::xmm0, Xmm::xmm1, Xmm::xmm2, Xmm::xmm3};

        // total_words mirrors compile_func: 1 for the hidden return ptr (if
        // any) + the real params' word counts. The __struct_ret_ptr sentinel
        // in thf.frame.params (p.ty == nullptr) is NOT a real param — the hidden
        // ptr is already accounted for by the initial +1 and spilled separately
        // below — so it MUST be skipped here and in the spill loop.
        int32_t total_words = thf.frame.returns_struct_by_ptr ? 1 : 0;
        for (const auto& p : thf.frame.params)
            if (p.ty != nullptr) total_words += words_for_type(p.ty, structs());

        auto spill_word = [&](int32_t w, int32_t dst_off, const Type* float_ty) {
            if (w < 4) {
                if (float_ty) {
                    if (float_ty->prim == Prim::F64) e.movsd_mem_xmm(Reg::rbp, dst_off, flt_arg_regs[w]);
                    else e.movss_mem_xmm(Reg::rbp, dst_off, flt_arg_regs[w]);
                } else {
                    e.store_reg_mem(Reg::rbp, dst_off, int_arg_regs[w]);
                }
            } else {
                int32_t src_off = 48 + total_words * 8 + (w - 4) * 8;
                if (float_ty) {
                    if (float_ty->prim == Prim::F64) {
                        e.movsd_xmm_mem(Xmm::xmm4, Reg::rbp, src_off);
                        e.movsd_mem_xmm(Reg::rbp, dst_off, Xmm::xmm4);
                    } else {
                        e.movss_xmm_mem(Xmm::xmm4, Reg::rbp, src_off);
                        e.movss_mem_xmm(Reg::rbp, dst_off, Xmm::xmm4);
                    }
                } else {
                    e.load_reg_mem(Reg::rax, Reg::rbp, src_off);
                    e.store_reg_mem(Reg::rbp, dst_off, Reg::rax);
                }
            }
        };

        int32_t param_word = 0;
        // hidden return-pointer slot first (word 0) if returns_struct_by_ptr
        if (thf.frame.returns_struct_by_ptr && thf.frame.struct_ret_ptr_offset != 0) {
            spill_word(0, thf.frame.struct_ret_ptr_offset, nullptr);
            param_word = 1;
        }

        // Spill every parameter word to its frame slot (no VReg is seeded).
        for (const auto& p : thf.frame.params) {
            const Type* pt = p.ty;
            if (pt == nullptr) continue;  // skip the __struct_ret_ptr sentinel
            bool is_struct = is_by_value_agg(pt, structs());
            if (is_struct) {
                // struct / fixed-array param: spill ceil(size/8) words with last-word byte trimming
                const int32_t struct_bytes = agg_size(pt);
                int32_t wcount = words_for_type(pt, structs());
                int32_t byte_pos = 0;
                for (int w = 0; w < wcount; ++w) {
                    int32_t word_bytes = std::min<int32_t>(8, struct_bytes - byte_pos);
                    int32_t w_global = param_word + w;
                    if (word_bytes >= 8) {
                        spill_word(w_global, p.off + byte_pos, nullptr);
                    } else {
                        if (w_global < 4) e.mov_reg_reg(Reg::rax, int_arg_regs[w_global]);
                        else {
                            int32_t src_off = 48 + total_words * 8 + (w_global - 4) * 8;
                            e.load_reg_mem(Reg::rax, Reg::rbp, src_off);
                        }
                        store_rax_bytes(Reg::rbp, p.off + byte_pos, word_bytes);
                    }
                    byte_pos += word_bytes;
                }
                // struct: no VReg assigned (structs are frame slots)
            } else if (pt && (pt->is_slice || pt->is_lambda)) {
                spill_word(param_word, p.off, nullptr);
                spill_word(param_word + 1, p.off + 8, nullptr);
            } else if (pt && pt->is_float()) {
                spill_word(param_word, p.off, pt);
            } else {
                spill_word(param_word, p.off, nullptr);
            }
            param_word += words_for_type(pt, structs());
        }

        // Seed promoted frame-slot registers after ABI parameters have been
        // spilled. Local slots may still be uninitialized here, but every
        // well-formed source-level read is dominated at runtime by its local's
        // StoreFrame initialization, which overwrites the promoted register.
        if (ra && ra->enabled) {
            for (const auto& [off, reg_id] : ra->frame_reg_map) {
                load_rbp_to_rax(e, off);
                e.mov_reg_reg(Reg(reg_id), Reg::rax);
            }
            rax_vreg = 0;
        }
        if (ctx.audio.regs && ra && ra->fp_enabled) {
            for (const auto& [off, slot] : ra->fp_frame_reg_map) {
                if (slot.is_f64) e.movsd_xmm_mem(Xmm(slot.reg_id), Reg::rbp, off);
                else             e.movss_xmm_mem(Xmm(slot.reg_id), Reg::rbp, off);
            }
        }
    }

    // ─── call emission (shared arg-stash + ABI reg reload for all 4 call kinds) ───
    // Returns true if the call returns a struct by ptr (hidden word-0 ABI).
    bool call_returns_struct_by_ptr(const Type* ret_type) const {
        return is_by_value_agg(ret_type, structs());
    }

    // Build the operand word layout from the instr's args[]/arg_types[]/arg_frame_offs[].
    // Returns the total word count; fills `slot0` per logical arg into `op_slots`.
    // When `ret_struct` is true, args[0] is the hidden return-dest encoding (not a
    // real operand) and is skipped — the caller decodes it separately.
    // vreg2: a two-word (slice/lambda) operand's SECOND word as it appears in
    // the flattened args[] (normally vreg+1; a pass such as copyprop may have
    // renamed it to another VReg holding the same word).
    struct CallArg { VReg vreg; const Type* ty; int32_t slot0; int words; bool is_struct; int32_t struct_frame_off; VReg vreg2 = 0; };
    std::vector<CallArg> build_call_args(const ThinInstr& in, bool ret_struct) {
        std::vector<CallArg> ops;
        int32_t next_slot = 0;
        // A non-struct-returning CallNative carries the LOGICAL NativeSig
        // params in arg_types (one per param: a slice param is ONE entry) while
        // args[] stays flattened by placement word (a slice is two words). Walk
        // the two with separate cursors in that case; indexing arg_types by the
        // placement word misaligned every operand after a slice (an f64 after
        // a slice was typed nullptr and passed in an integer register).
        const bool logical_types = in.op == ThinOp::CallNative && !ret_struct &&
                                   in.arg_types.size() != in.args.size();
        size_t ti = 0;
        for (size_t i = ret_struct ? 1 : 0; i < in.args.size(); ++i) {
            VReg v = in.args[i];
            const Type* ty = logical_types
                ? (ti < in.arg_types.size() ? in.arg_types[ti] : nullptr)
                : (i < in.arg_types.size() ? in.arg_types[i] : nullptr);
            ++ti;
            int32_t afo = i < in.arg_frame_offs.size() ? in.arg_frame_offs[i] : -1;
            if (v == 0 && afo != -1) {
                // struct-by-value: vreg sentinel + frame offset
                int w = words_for_type(ty, structs());
                ops.push_back({v, ty, next_slot, w, true, afo});
                next_slot += w;
            } else if (ty && (ty->is_slice || ty->is_lambda)) {
                // slice/lambda: 2 words (ptr/slot at this vreg, len/env_ptr at next vreg)
                ops.push_back({v, ty, next_slot, 2, false, -1,
                               i + 1 < in.args.size() ? in.args[i + 1] : VReg(v + 1)});
                next_slot += 2;
                ++i;  // consume the len/env_ptr VReg too
            } else {
                ops.push_back({v, ty, next_slot, 1, false, -1});
                next_slot += 1;
            }
        }
        return ops;
    }

    // Emit the arg stash + ABI reg reload for a call. For a struct-by-ptr
    // return call, `ret_struct` is true and the hidden dest address is encoded
    // in `hidden_dest_vreg` (a vreg holding the dest pointer, when != 0) or, if
    // that is 0, in `hidden_dest_off` (a frame slot the callee writes into, via
    // `lea rax, [rbp+hidden_dest_off]`). For regular calls both are 0 and
    // `ret_struct` is false. The handle word (for indirect calls) is stashed at
    // [rsp+stash_size] (the first 8 bytes of the Win64 shadow space) if
    // `is_indirect`.
    // Win64 aggregate classification: only 1/2/4/8-byte aggregates travel in
    // a register (arguments) / RAX (results); every other size is passed by
    // reference to a caller-owned copy / returned through a hidden pointer.
    int32_t registered_struct_size(const Type* t) const {
        if (!is_registered_struct(t, structs())) return 0;
        return structs()->find(t->struct_name)->second.size;
    }
    int32_t agg_size(const Type* t) const {
        return is_by_value_agg(t, structs()) ? value_bytes(t, structs()) : 0;
    }
    static bool win64_reg_sized(int32_t sz) { return sz == 1 || sz == 2 || sz == 4 || sz == 8; }
    bool native_struct_ret_in_rax(const ThinInstr& in) const {
        return in.op == ThinOp::CallNative && is_registered_struct(in.ret_type, structs()) &&
               win64_reg_sized(registered_struct_size(in.ret_type));
    }

    // Native (host C ABI = Win64) argument marshalling. Layout of the call
    // frame (rsp at the call):
    //   [rsp, +32)                         shadow (home) space, owned by callee
    //   [rsp+32, +8*(n_phys-4))            stack arguments 5.. (physical slots)
    //   [rsp+S0, +8*n)                     the logical-word stash
    // The stash lives ABOVE the shadow + stack-arg area so a by-reference
    // aggregate copy can never be overwritten by the callee's home-space
    // spills. A registered struct whose size is not 1/2/4/8 is passed as ONE
    // physical slot holding the address of its stash copy (the Win64 hidden
    // pointer; the callee may modify the caller-owned copy); a 1/2/4/8-byte
    // struct is passed by value in one slot. A struct result of size
    // 1/2/4/8 comes back in RAX (no hidden pointer, see emit_call); any other
    // size takes the hidden destination pointer in physical slot 0.
    void emit_native_arg_stash(const ThinInstr& in, std::vector<CallArg>& ops,
                               bool ret_struct, VReg hidden_dest_vreg, int32_t hidden_dest_off) {
        const bool hidden = ret_struct && !native_struct_ret_in_rax(in);
        const int base_word = hidden ? 1 : 0;
        int n = base_word;
        for (auto& op : ops) n += op.words;
        struct Phys { int word; bool by_ref; bool is_float; bool is_f64; };
        std::vector<Phys> phys;
        if (hidden) phys.push_back({0, false, false, false});
        for (auto& op : ops) {
            const int w0 = base_word + op.slot0;
            if (op.is_struct) {
                const int32_t sz = registered_struct_size(op.ty);
                if (sz <= 0) throw std::runtime_error("emit_x64: native struct argument of unknown layout");
                phys.push_back({w0, !win64_reg_sized(sz), false, false});
            } else if (op.words == 2) {
                phys.push_back({w0, false, false, false});
                phys.push_back({w0 + 1, false, false, false});
            } else if (op.ty && op.ty->is_float()) {
                phys.push_back({w0, false, true, op.ty->prim == Prim::F64});
            } else {
                phys.push_back({w0, false, false, false});
            }
        }
        const int n_phys = int(phys.size());
        const int32_t S0 = 32 + std::max(0, n_phys - 4) * 8;
        const int32_t stash_size = n * 8;
        const int32_t total = e.win64_call_frame_size(S0 + stash_size);
        sub_rsp_stash(total);
        if (hidden) {
            if (hidden_dest_vreg != 0) load_int_vreg(hidden_dest_vreg);
            else { e.in_frame(Reg::rbp, hidden_dest_off, std::max<int32_t>(value_bytes(in.ret_type, structs()), 1)); e.lea_reg_mem_disp(Reg::rax, Reg::rbp, hidden_dest_off); }
            e.store_reg_mem(Reg::rsp, S0, Reg::rax);
            rax_vreg = 0;
        }
        for (auto& op : ops) {
            const int32_t off = S0 + (base_word + op.slot0) * 8;
            if (op.is_struct) {
                copy_bytes(Reg::rsp, off, Reg::rbp, op.struct_frame_off, registered_struct_size(op.ty));
                rax_vreg = 0;
            } else if (op.words == 2) {
                load_pair_arg(op.vreg, op.vreg2);
                e.store_reg_mem(Reg::rsp, off, Reg::rax);
                e.store_reg_mem(Reg::rsp, off + 8, Reg::rdx);
            } else if (op.ty && op.ty->is_float()) {
                load_float_vreg(op.vreg);
                if (op.ty->prim == Prim::F64) e.movsd_mem_xmm(Reg::rsp, off, Xmm::xmm0);
                else e.movss_mem_xmm(Reg::rsp, off, Xmm::xmm0);
            } else {
                load_int_vreg(op.vreg);
                e.store_reg_mem(Reg::rsp, off, Reg::rax);
            }
        }
        static const Reg int_regs[4] = {Reg::rcx, Reg::rdx, Reg::r8, Reg::r9};
        static const Xmm flt_regs[4] = {Xmm::xmm0, Xmm::xmm1, Xmm::xmm2, Xmm::xmm3};
        // Stack arguments first (they go through rax), then the registers.
        for (int p = 4; p < n_phys; ++p) {
            const int32_t src = S0 + phys[size_t(p)].word * 8;
            if (phys[size_t(p)].by_ref) e.lea_reg_mem_disp(Reg::rax, Reg::rsp, src);
            else e.load_reg_mem(Reg::rax, Reg::rsp, src);
            e.store_reg_mem(Reg::rsp, 32 + (p - 4) * 8, Reg::rax);
        }
        for (int p = 0; p < n_phys && p < 4; ++p) {
            const Phys& ph = phys[size_t(p)];
            const int32_t src = S0 + ph.word * 8;
            if (ph.by_ref) {
                e.lea_reg_mem_disp(int_regs[p], Reg::rsp, src);
            } else if (ph.is_float) {
                if (ph.is_f64) e.movsd_xmm_mem(flt_regs[p], Reg::rsp, src);
                else e.movss_xmm_mem(flt_regs[p], Reg::rsp, src);
            } else {
                e.load_reg_mem(int_regs[p], Reg::rsp, src);
            }
        }
        rax_vreg = 0;
        last_call_total = total;
        last_call_stash_size = S0;
    }

    void emit_sysv_call_arg_stash(const ThinInstr& in, std::vector<CallArg>& ops,
                                  bool ret_struct, VReg hidden_dest_vreg,
                                  int32_t hidden_dest_off, bool is_indirect) {
        static const Reg sysv_gp_regs[6] = {Reg::rdi, Reg::rsi, Reg::rdx, Reg::rcx, Reg::r8, Reg::r9};
        static const Xmm sysv_fp_regs[8] = {
            Xmm::xmm0, Xmm::xmm1, Xmm::xmm2, Xmm::xmm3,
            Xmm::xmm4, Xmm::xmm5, Xmm::xmm6, Xmm::xmm7
        };

        // Determine whether a hidden return pointer is passed in %rdi:
        //   - Script calls (CallScript/CallIndirect/CallCrossModule): always when ret_struct.
        //   - CallNative: only when classify_sysv_return says IndirectRdi (>16B or unaligned MEMORY).
        bool pass_hidden_rdi = ret_struct;
        if (in.op == ThinOp::CallNative && ret_struct) {
            SysVRetClass rcls = classify_sysv_return(in.ret_type, structs());
            pass_hidden_rdi = (rcls.kind == SysVRetClass::Kind::IndirectRdi);
        }

        // Dry-run SysV classification to partition register args vs outgoing stack args.
        SysVRegState state;
        if (pass_hidden_rdi) state.gp_used = 1;  // %rdi reserved for hidden dest ptr
        std::vector<SysVArgClass> arg_classes;
        arg_classes.reserve(ops.size());
        for (const auto& op : ops) {
            if (op.is_struct) {
                const bool native_call = (in.op == ThinOp::CallNative);
                const int32_t sz = native_call ? registered_struct_size(op.ty) : agg_size(op.ty);
                const bool ok_ty = native_call ? is_registered_struct(op.ty, structs())
                                               : is_by_value_agg(op.ty, structs());
                if (!ok_ty || sz < 0 || (int64_t(sz) + 7) / 8 > op.words)
                    throw std::runtime_error("emit_x64: struct argument of unknown layout");
            }
            arg_classes.push_back(classify_sysv_arg(op.ty, structs(), state));
        }

        // Stack layout below rsp at the call:
        //   [rsp + 0 .. stack_args_bytes)        outgoing SysV stack args
        //   [rsp + handle_off]                   8B indirect handle slot (if is_indirect)
        //   [rsp + hidden_stage_off]             8B hidden return ptr staging (if pass_hidden_rdi)
        //   [rsp + stage_off[i] .. +8/16)        register-bound arg staging slots
        int32_t cursor = state.stack_bytes;
        int32_t handle_off = 0;
        if (is_indirect) {
            handle_off = cursor;
            cursor += 8;
        }
        int32_t hidden_stage_off = 0;
        if (pass_hidden_rdi) {
            hidden_stage_off = cursor;
            cursor += 8;
        }
        std::vector<int32_t> stage_off(ops.size(), -1);
        for (size_t i = 0; i < ops.size(); ++i) {
            const auto& cls = arg_classes[i];
            if (cls.kind == SysVArgClass::Kind::DirectRegs) {
                stage_off[i] = cursor;
                int32_t sz8 = ((cls.byte_size + 7) / 8) * 8;
                if (sz8 < 8) sz8 = 8;
                cursor += sz8;
            } else if (cls.kind == SysVArgClass::Kind::PairWords &&
                       (cls.pair[0].in_reg || cls.pair[1].in_reg)) {
                stage_off[i] = cursor;
                cursor += 16;
            }
        }

        const int32_t total = e.sysv_call_frame_size(cursor);
        if (total > 0) sub_rsp_stash(total);

        // Save validated indirect handle (currently in rax) immediately.
        if (is_indirect) {
            e.store_reg_mem(Reg::rsp, handle_off, Reg::rax);
        }

        // Stage hidden return pointer if needed.
        if (pass_hidden_rdi) {
            if (hidden_dest_vreg != 0) load_int_vreg(hidden_dest_vreg);
            else { e.in_frame(Reg::rbp, hidden_dest_off, std::max<int32_t>(value_bytes(in.ret_type, structs()), 1)); e.lea_reg_mem_disp(Reg::rax, Reg::rbp, hidden_dest_off); }
            e.store_reg_mem(Reg::rsp, hidden_stage_off, Reg::rax);
            rax_vreg = 0;
        }

        // Evaluate every operand into its outgoing stack slot (Memory) or staging slot (DirectRegs/PairWords).
        for (size_t i = 0; i < ops.size(); ++i) {
            const auto& op = ops[i];
            const auto& cls = arg_classes[i];
            switch (cls.kind) {
            case SysVArgClass::Kind::ZeroSize:
                break;
            case SysVArgClass::Kind::Memory: {
                if (op.is_struct) {
                    const int32_t sz = (in.op == ThinOp::CallNative) ? registered_struct_size(op.ty) : agg_size(op.ty);
                    if (sz > 0) copy_bytes(Reg::rsp, cls.stack_offset, Reg::rbp, op.struct_frame_off, sz);
                    rax_vreg = 0;
                } else if (op.ty && op.ty->is_float()) {
                    load_float_vreg(op.vreg);
                    if (op.ty->prim == Prim::F64) e.movsd_mem_xmm(Reg::rsp, cls.stack_offset, Xmm::xmm0);
                    else e.movss_mem_xmm(Reg::rsp, cls.stack_offset, Xmm::xmm0);
                } else {
                    load_int_vreg(op.vreg);
                    e.store_reg_mem(Reg::rsp, cls.stack_offset, Reg::rax);
                }
                break;
            }
            case SysVArgClass::Kind::PairWords: {
                load_pair_arg(op.vreg, op.vreg2);
                const int32_t dst0 = cls.pair[0].in_reg ? stage_off[i] : cls.pair[0].stack_offset;
                const int32_t dst1 = cls.pair[1].in_reg ? (stage_off[i] + 8) : cls.pair[1].stack_offset;
                e.store_reg_mem(Reg::rsp, dst0, Reg::rax);
                e.store_reg_mem(Reg::rsp, dst1, Reg::rdx);
                break;
            }
            case SysVArgClass::Kind::DirectRegs: {
                const int32_t soff = stage_off[i];
                if (op.is_struct) {
                    const int32_t sz = (in.op == ThinOp::CallNative) ? registered_struct_size(op.ty) : agg_size(op.ty);
                    const int32_t sz8 = ((sz + 7) / 8) * 8;
                    e.xor_eax_eax();
                    for (int32_t o = 0; o < sz8; o += 8) e.store_reg_mem(Reg::rsp, soff + o, Reg::rax);
                    if (sz > 0) copy_bytes(Reg::rsp, soff, Reg::rbp, op.struct_frame_off, sz);
                    rax_vreg = 0;
                } else if (op.ty && op.ty->is_float()) {
                    load_float_vreg(op.vreg);
                    if (op.ty->prim == Prim::F64) e.movsd_mem_xmm(Reg::rsp, soff, Xmm::xmm0);
                    else e.movss_mem_xmm(Reg::rsp, soff, Xmm::xmm0);
                } else {
                    load_int_vreg(op.vreg);
                    e.store_reg_mem(Reg::rsp, soff, Reg::rax);
                }
                break;
            }
            }
        }

        // Keyed resolution (same-module, cross-module, indirect) and unkeyed
        // cross-module indirect resolution must run BEFORE loading SysV arg
        // registers (rdi/rsi/rdx/rcx/r8/r9); the target lands in r11.
        if (keyed_same_module() &&
            (in.op == ThinOp::CallScript || in.op == ThinOp::CallIndirect)) {
            if (in.op == ThinOp::CallIndirect) {
                if (keyed_cross_handle_dispatch()) {
                    emit_keyed_indirect_resolve_thin(handle_off);
                } else {
                    e.load_reg_mem(Reg::rax, Reg::rsp, handle_off);
                    emit_keyed_resolve_thin(0, /*logical_slot_in_rax=*/true);
                }
            } else {
                emit_keyed_resolve_thin(uint32_t(in.meta.slot), /*logical_slot_in_rax=*/false);
            }
        } else if (keyed_caller() && in.op == ThinOp::CallCrossModule &&
                   in.meta.cross_module_target_mode == 1 &&
                   ctx.module_dispatch_records_base != 0) {
            emit_keyed_cross_module_resolve_thin(uint32_t(in.meta.mod_id),
                                                 uint32_t(in.meta.slot));
        } else if (is_indirect && unkeyed_cross_handle_dispatch()) {
            emit_unkeyed_indirect_resolve_thin(handle_off);
        }

        // Reload all register-bound arguments into SysV GP/FP registers.
        if (pass_hidden_rdi) {
            e.load_reg_mem(Reg::rdi, Reg::rsp, hidden_stage_off);
        }
        for (size_t i = 0; i < ops.size(); ++i) {
            const auto& cls = arg_classes[i];
            if (cls.kind == SysVArgClass::Kind::PairWords) {
                for (int w = 0; w < 2; ++w) {
                    if (cls.pair[w].in_reg) {
                        e.load_reg_mem(sysv_gp_regs[cls.pair[w].reg_index], Reg::rsp, stage_off[i] + w * 8);
                    }
                }
            } else if (cls.kind == SysVArgClass::Kind::DirectRegs) {
                for (const auto& s : cls.slots) {
                    const int32_t src = stage_off[i] + s.byte_offset;
                    if (s.kind == SysVSlot::Kind::GpReg) {
                        e.load_reg_mem(sysv_gp_regs[s.reg_index], Reg::rsp, src);
                    } else {
                        if (s.byte_width == 4) e.movss_xmm_mem(sysv_fp_regs[s.reg_index], Reg::rsp, src);
                        else e.movsd_xmm_mem(sysv_fp_regs[s.reg_index], Reg::rsp, src);
                    }
                }
            }
        }

        rax_vreg = 0;
        xmm0_vreg = 0;
        last_call_total = total;
        last_call_stash_size = handle_off;
        last_call_sysv_fp_used = state.fp_used;
    }

    void emit_call_arg_stash(const ThinInstr& in, std::vector<CallArg>& ops,
                             bool ret_struct, VReg hidden_dest_vreg,
                             int32_t hidden_dest_off, bool is_indirect) {
        if (is_sysv) {
            emit_sysv_call_arg_stash(in, ops, ret_struct, hidden_dest_vreg, hidden_dest_off, is_indirect);
            return;
        }
        if (in.op == ThinOp::CallNative) {
            emit_native_arg_stash(in, ops, ret_struct, hidden_dest_vreg, hidden_dest_off);
            return;
        }
        int n = 0;
        for (auto& op : ops) n += op.words;
        if (ret_struct) n += 1;  // word 0 = hidden dest ptr
        int32_t stash_size = n * 8;
        // The indirect-call handle lives in the FIRST 8 bytes of the Win64
        // shadow space ([rsp+stash_size]), NOT as a separate word between the
        // stash and the shadow. A separate handle word would shift outgoing
        // stack args by 8 bytes relative to where the callee's param-spill
        // reads them (emit_param_spills expects outgoing at [rbp+48+stash_size+
        // (w-4)*8] = caller rsp + stash_size + 32 + (w-4)*8, i.e. shadow
        // immediately after the stash, outgoing immediately after the 32-byte
        // shadow). The handle is reloaded BEFORE the call (for the keyed
        // resolve or the lea+load dispatch), so the callee reusing its shadow
        // after the call never clobbers a live value. handle_word stays 0 so
        // `total` + the outgoing-arg offsets match that callee expectation.
        int32_t handle_word = 0;
        int32_t outgoing = std::max(0, n - 4) * 8;
        int32_t total = round16(stash_size + handle_word + 32 + outgoing);

        // For indirect calls: the handle was already validated and is in rax
        // ( BEFORE this stash). Store it at [rsp+stash_size] right after sub rsp.
        // (The probes only read memory and set flags: rax/rcx survive.)
        sub_rsp_stash(total);
        if (is_indirect) {
            e.byte(0x48); e.byte(0x89); e.byte(0x84); e.byte(0x24); e.imm32(stash_size);
        }
        // hidden dest address at word 0 (if struct-by-ptr return)
        if (ret_struct) {
            if (hidden_dest_vreg != 0) {
                // dest ptr is in the vreg (forward-return: the loaded incoming
                // hidden ptr, or an IndexAddr/FieldAddr result)
                load_int_vreg(hidden_dest_vreg);
            } else {
                // dest is a frame slot (local/temp): lea rax, [rbp + hidden_dest_off]
                e.in_frame(Reg::rbp, hidden_dest_off, std::max<int32_t>(value_bytes(in.ret_type, structs()), 1));
                e.byte(0x48); e.byte(0x8D); e.byte(0x85); e.imm32(hidden_dest_off);
            }
            e.store_reg_mem(Reg::rsp, 0, Reg::rax);
            // rax now holds the dest address; clear rax_vreg so a later
            // load_int_vreg does not take the stale-rax shortcut.
            rax_vreg = 0;
        }
        // stash each operand
        int32_t word_offset = ret_struct ? 8 : 0;  // shift past hidden ptr
        for (auto& op : ops) {
            int32_t off = word_offset + op.slot0 * 8;
            if (op.is_struct) {
                // struct-by-value: copy bytes from the frame slot to [rsp+off].
                // The copy must fit the op.words stash words reserved above
                // (words_for_type of the same type); a struct-sentinel operand
                // whose type is not a registered by-value struct (TC5: e.g. an
                // opaque handle type naming a registered struct in loaded IR)
                // is malformed -> fail closed. A REGISTERED empty struct
                // (layout size 0, which sema accepts by value) is legal: it
                // takes 0 stash words and copies nothing (RV7: size 0 is not
                // "unregistered").
                const int32_t sz = agg_size(op.ty);
                if (!is_by_value_agg(op.ty, structs()) || sz < 0 ||
                    (int64_t(sz) + 7) / 8 > op.words)
                    throw std::runtime_error("emit_x64: struct argument of unknown layout");
                if (sz > 0) {
                    if ((sz & 7) != 0) {
                        e.xor_eax_eax();
                        e.store_reg_mem(Reg::rsp, off + (sz & ~7), Reg::rax);
                        rax_vreg = 0;
                    }
                    copy_bytes(Reg::rsp, off, Reg::rbp, op.struct_frame_off, sz);
                }
            } else if (op.words == 2) {
                // slice: materialize {rax=ptr, rdx=len}, store both
                load_pair_arg(op.vreg, op.vreg2);
                e.store_reg_mem(Reg::rsp, off, Reg::rax);
                e.store_reg_mem(Reg::rsp, off + 8, Reg::rdx);
            } else if (op.ty && op.ty->is_float()) {
                load_float_vreg(op.vreg);
                if (op.ty->prim == Prim::F64) e.movsd_mem_xmm(Reg::rsp, off, Xmm::xmm0);
                else e.movss_mem_xmm(Reg::rsp, off, Xmm::xmm0);
            } else {
                load_int_vreg(op.vreg);
                e.byte(0x48); e.byte(0x89); e.byte(0x84); e.byte(0x24); e.imm32(off);
            }
        }
        // per-word float width
        std::vector<bool> word_is_float(size_t(n), false), word_is_f64(size_t(n), false);
        int32_t widx = ret_struct ? 1 : 0;
        for (auto& op : ops) {
            if (op.words == 1 && !op.is_struct && op.ty && op.ty->is_float()) {
                word_is_float[size_t(widx)] = true;
                word_is_f64[size_t(widx)] = (op.ty->prim == Prim::F64);
            }
            widx += op.words;
        }
        // place words 0..3 into regs
        if (keyed_same_module() &&
            (in.op == ThinOp::CallScript || in.op == ThinOp::CallIndirect)) {
            if (in.op == ThinOp::CallIndirect) {
                // Red 7: a keyed caller's indirect call may hold an intra or
                // cross-module handle. emit_keyed_indirect_resolve_thin branches
                // on bit 63 at runtime.
                if (keyed_cross_handle_dispatch()) {
                    emit_keyed_indirect_resolve_thin(stash_size);
                } else {
                    e.load_reg_mem(Reg::rax, Reg::rsp, stash_size);
                    emit_keyed_resolve_thin(0, /*logical_slot_in_rax=*/true);
                }
            } else {
                emit_keyed_resolve_thin(uint32_t(in.meta.slot), /*logical_slot_in_rax=*/false);
            }
        } else if (keyed_caller() && in.op == ThinOp::CallCrossModule &&
                   in.meta.cross_module_target_mode == 1 &&
                   ctx.module_dispatch_records_base != 0) {
            // Red 7: keyed caller → keyed target direct cross-module call.
            // Resolve the target's current record at call time using r15,
            // BEFORE arg placement (the resolver clobbers rcx/rdx/r8).
            emit_keyed_cross_module_resolve_thin(uint32_t(in.meta.mod_id),
                                                 uint32_t(in.meta.slot));
        }
        static const Reg int_regs[4] = {Reg::rcx, Reg::rdx, Reg::r8, Reg::r9};
        static const Xmm flt_regs[4] = {Xmm::xmm0, Xmm::xmm1, Xmm::xmm2, Xmm::xmm3};
        for (int w = 0; w < n && w < 4; ++w) {
            int32_t off = w * 8;
            if (word_is_float[size_t(w)]) {
                if (word_is_f64[size_t(w)]) e.movsd_xmm_mem(flt_regs[w], Reg::rsp, off);
                else e.movss_xmm_mem(flt_regs[w], Reg::rsp, off);
            } else {
                e.load_reg_mem(int_regs[w], Reg::rsp, off);
            }
        }
        // words 4+ -> outgoing stack args
        for (int w = 4; w < n; ++w) {
            int32_t src = w * 8;
            int32_t dst = stash_size + handle_word + 32 + (w - 4) * 8;
            e.load_reg_mem(Reg::rax, Reg::rsp, src);
            e.store_reg_mem(Reg::rsp, dst, Reg::rax);
        }
        // The caller does the actual call instruction, then: e.add_reg_imm32(Reg::rsp, total);
        // We stash `total` for the caller via a member.
        last_call_total = total;
        last_call_stash_size = stash_size;
    }
    int32_t last_call_total = 0;
    int32_t last_call_stash_size = 0;
    uint8_t last_call_sysv_fp_used = 0;

    // Emit a native call: mov_reg_native + call + depth leave. The depth CHECK
    // is emitted as a separate DepthCheck ThinInstr before the call instr (by
    // lower_call); we only emit the depth LEAVE here to balance it. Emitting
    // depth_check again here would double-increment the depth counter (a leak
    // that overflows the call-depth limit on deep recursion like fib(15)).
    void emit_native_call(const ThinInstr& in) {
        // On SysV, load target into r11 and set %al = fp_used (0..8) so variadic
        // C functions never see a garbage low byte from a pointer in %rax.
        const Reg target_reg = is_sysv ? Reg::r11 : Reg::rax;
        const std::string& name = in.meta.native_name;
        void* target = in.native_fn;
        if (!target && !name.empty()) target = resolve_native_ptr(name);
        bool missing_arg_types = !in.args.empty() && in.arg_types.empty();
        for (const Type* t : in.arg_types) if (!t) { missing_arg_types = true; break; }
        if (name.empty() || !in.ret_type || missing_arg_types) {
            if (non_serializable_reason.empty())
                non_serializable_reason = "native call has no complete symbolic NativeSig binding";
            mov_imm64(target_reg, int64_t(target));
        } else {
            e.mov_reg_native(target_reg, name);
            PendingNative pn;
            pn.binding.code_offset = e.native_fixups().back().code_offset;
            pn.binding.name = name;
            pn.binding.ret = *in.ret_type;
            for (const Type* t : in.arg_types) pn.binding.params.push_back(*t);
            pn.target = target;
            pending_natives.push_back(std::move(pn));
        }
        if (is_sysv) {
            if (last_call_sysv_fp_used == 0) e.xor_eax_eax();
            else e.mov_eax_imm32(uint32_t(last_call_sysv_fp_used));
            e.require_win64_call_alignment();
        }
        e.call_reg(target_reg);
        emit_depth_leave();
    }
    // Emit a script call: dispatch table + call + depth leave. (Depth check is
    // the separate DepthCheck ThinInstr; see emit_native_call for the rationale.)
    void emit_script_call(const ThinInstr& in) {
        if (keyed_same_module()) {
            e.call_reg(Reg::r11);
            emit_depth_leave();
            return;
        }
        e.mov_reg_imm64_external(Reg::r11, AbsFixup::DispatchTableBase);
        e.call_mem(Reg::r11, int32_t(in.meta.slot) * 8);
        emit_depth_leave();
    }
    // Emit a cross-module call: registry hop + call + depth leave. (Depth check
    // is the separate DepthCheck ThinInstr.)
    // Red 7: a keyed caller to a keyed target has the entry already resolved
    // in r11 (emit_keyed_cross_module_resolve_thin ran before arg placement);
    // just call r11. A keyed caller to an identity target, or a legacy caller
    // to an identity target, takes the legacy registry-hop. A legacy caller to
    // a keyed target is rejected (trap).
    void emit_cross_module_call(const ThinInstr& in) {
        // Red 7: reject legacy caller → keyed target.
        if (!keyed_caller() && in.meta.cross_module_target_mode == 1) {
            emit_trap(int(TrapReason::BadCallTarget),
                      "cross-module call rejected: legacy caller cannot call keyed target (no runtime-key contract)");
            emit_depth_leave();
            if (non_serializable_reason.empty())
                non_serializable_reason = "legacy-to-keyed cross-module call rejected at codegen";
            return;
        }
        // Red 7: keyed caller → keyed target — entry already in r11.
        if (keyed_caller() && in.meta.cross_module_target_mode == 1 &&
            ctx.module_dispatch_records_base != 0) {
            e.call_reg(Reg::r11);
            emit_depth_leave();
            return;
        }
        // Legacy / keyed→identity: registry hop.
        e.mov_reg_imm64_external(Reg::r11, AbsFixup::ModuleRegistryBase);
        e.load_reg_mem(Reg::r11, Reg::r11, int32_t(in.meta.mod_id) * 8);
        e.load_reg_mem(Reg::r11, Reg::r11, int32_t(in.meta.slot) * 8);
        e.call_reg(Reg::r11);
        emit_depth_leave();
    }
    // Emit an indirect call (CallIndirect): reload handle + lea + load + call +
    // depth leave. (Depth check is the separate DepthCheck ThinInstr.) The
    // handle was stashed at [rsp+stash_size] by emit_call_arg_stash.
    void emit_indirect_call(const ThinInstr& in) {
        if (keyed_same_module() || unkeyed_cross_handle_dispatch()) {
            // These two modes resolve the target without the layout table (K1): a host that asked for the check does not get it silently skipped.
            if (ctx.fn_layouts && ctx.fn_layout_base != 0 && ctx.fn_slot_count > 0 &&
                (in.call_allowlist_base != 0 || ctx.fn_allowlist_base != 0))
                throw std::runtime_error("emit_x64: the call-target layout check (fn_layouts) is not available with keyed or cross-module handle dispatch");
            e.call_reg(Reg::r11);
            emit_depth_leave();
            return;
        }
        e.load_reg_mem(Reg::rax, Reg::rsp, last_call_stash_size);  // reload handle
        // The x86 IR backend has no cross-module handle dispatch. A bit-63
        // (`&mod::fn`) handle would otherwise index THIS module's table at
        // dispatch + (mod_id << 35) + slot*8 (2^66 wraps) and call whatever is
        // there; with an intra allowlist the guard already traps it, but the
        // opt-in no-allowlist configuration has no guard. Fail closed.
        {
            Label ok = e.alloc_label();
            e.byte(0x48); e.byte(0x0F); e.byte(0xBA); e.byte(0xE0); e.byte(0x3F);  // bt rax, 63
            e.jcc(Cond::ae, ok);                                                  // bit clear -> intra
            emit_trap(int(TrapReason::BadCallTarget),
                      "cross-module fn handles are not supported by the x86 IR backend");
            e.bind(ok);
        }
        // Layout check (K1, as the interpreter does): the slot's layout number
        // must equal the one this call site was compiled for. The handle was
        // range-checked by the guard above (a slot count and an allowlist are
        // required for the check to be emitted at all).
        if (ctx.fn_layouts && ctx.fn_layout_base != 0 && ctx.fn_slot_count > 0 &&
            (in.call_allowlist_base != 0 || ctx.fn_allowlist_base != 0)) {
            const auto it = vregs.find(in.src1);
            const bool caller_lambda = it != vregs.end() && it->second.type && it->second.type->is_lambda;
            const uint32_t want = ctx.fn_layouts->intern(
                FnLayoutTable::call_layout_key(in, caller_lambda, ctx.structs));
            if (non_serializable_reason.empty())
                non_serializable_reason = "function-layout table storage is process-local";
            Label layout_ok = e.alloc_label();
            mov_imm64(Reg::r11, ctx.fn_layout_base);
            // cmp dword ptr [r11 + rax*4], imm32
            e.byte(0x41); e.byte(0x81); e.byte(0x3C); e.byte(0x83); e.imm32(int32_t(want));
            e.jcc(Cond::e, layout_ok);
            emit_trap(int(TrapReason::BadCallTarget),
                      "call-target signature mismatch: the callee's parameter/return layout does not match the call site");
            e.bind(layout_ok);
        }
        e.mov_reg_imm64_external(Reg::r11, AbsFixup::DispatchTableBase);
        e.lea_reg_mem_sib(Reg::r11, Reg::r11, Reg::rax, 3);  // lea r11, [r11 + rax*8]
        e.load_reg_mem(Reg::r11, Reg::r11, 0);                // mov r11, [r11]
        e.call_reg(Reg::r11);
        emit_depth_leave();
    }

    // ─── the main emit: walk blocks, emit instrs + terms ───
    CompiledFn emit() {
        // allocate block labels
        block_labels.resize(thf.blocks.size());
        for (size_t i = 0; i < thf.blocks.size(); ++i)
            block_labels[i] = e.alloc_label();

        // Precise GC: build the GcFrameMap from the frame plan's GC-pointer
        // slot offsets BEFORE the prologue so its address can be baked into the
        // frame-record link. The map's `offs` are stable once emit completes.
        if (gc_active() && thf.frame.gc_rec_off != 0 && !thf.frame.gc_ptr_frame_offs.empty()) {
            gc_map = std::make_shared<gc::GcFrameMap>();
            gc_map->offs = thf.frame.gc_ptr_frame_offs;
            if (JIT_MUT(4) && !gc_map->offs.empty()) gc_map->offs.pop_back();
        } else if (gc_active() && thf.frame.gc_rec_off != 0) {
            // Reserve a map even when empty so the frame record's `map` field
            // is non-null (the collector iterates an empty map as no slots).
            gc_map = std::make_shared<gc::GcFrameMap>();
        }

        // Reserve the emitter-owned value homes (extends the prologue's frame;
        // enforces the frame ceiling).
        plan_frame();
        // from here on nothing is read or written outside the frame (only the parameters come from above it)
        if (!JIT_MUT(5)) e.frame_limit.size = frame_size_eff();
        // prologue
        emit_prologue();
        // param spills + VReg map init
        e.frame_limit.arguments = true;
        emit_param_spills();
        e.frame_limit.arguments = false;
        // Linux SysV x64: @obf_keyed CPUID.1:EAX entry gate (after param spills
        // so cpuid's clobber of rax/rcx/rdx is safe).
        if (is_sysv && thf.obf_keyed) {
            e.push(Reg::rbx);
            mov_imm64(Reg::rax, 1);
            e.byte(0x0F); e.byte(0xA2);  // cpuid
            e.pop(Reg::rbx);
            e.byte(0x81); e.byte(0xF8); e.imm32(int32_t(ctx.obf.cpuid_key));  // cmp eax, imm32
            Label ok = e.alloc_label();
            e.jcc(Cond::e, ok);
            emit_trap(int(TrapReason::IllegalInstruction), "@obf_keyed: CPUID gate mismatch");
            e.bind(ok);
            if (non_serializable_reason.empty())
                non_serializable_reason = "@obf_keyed CPUID gate is not serializable";
        }
        // A source-lowered function carries its reach-aware entry charge as a
        // BudgetCheck in block 0. Do not charge it twice. A deserialized or
        // hand-built IR that omitted the explicit entry op still gets a
        // fail-safe coarse instruction-count charge here.
        bool has_explicit_entry_budget = false;
        if (!thf.blocks.empty()) {
            for (const ThinInstr& in : thf.blocks[0].instrs) {
                if (in.op == ThinOp::BudgetCheck) { has_explicit_entry_budget = true; break; }
            }
        }
        if (ctx.emit_budget_checks && !has_explicit_entry_budget) {
            int64_t cost = 0;
            for (const auto& b : thf.blocks) cost += int64_t(b.instrs.size()) + 1;
            emit_budget_check(cost, "budget exceeded at function entry");
        }

        // Pre-seed vregs[] with every VReg's static home and type BEFORE the
        // block walk so a VReg used in a block that precedes its defining
        // block in layout order (e.g. a loop-header SSA phi VReg whose edge
        // copies are emitted in a later block or trampoline block) resolves
        // its frame slot and type cleanly instead of seeing an empty vregs[]
        // entry on the first pass!
        for (const auto& blk : thf.blocks) {
            for (const auto& in : blk.instrs) {
                if (in.dst == 0 || in.op == ThinOp::CopyBytes) continue;
                const Type* ty = is_call_op(in.op) ? in.ret_type : in.meta.type;
                auto& info = vregs[in.dst];
                if (!info.type && ty) info.type = ty;
                if (info.frame_off == 0) {
                    if (auto pit = private_home.find(in.dst); pit != private_home.end())
                        info.frame_off = pit->second;
                    else if (auto sit = scalar_home_slot.find(in.dst); sit != scalar_home_slot.end())
                        info.frame_off = sit->second;
                    else if (in.meta.frame_off != 0 &&
                             in.op != ThinOp::IndexAddr && in.op != ThinOp::MakeSlice &&
                             in.op != ThinOp::FieldAddr)
                        info.frame_off = in.meta.frame_off;
                }
            }
        }

        if (ctx.audio.cmp_branch || ctx.audio.boolbr || ctx.audio.operands || ctx.audio.direct || ctx.audio.regs)
            compute_use_counts();
        if (dbg && !thf.blocks.empty()) {
            for (const auto& blk : thf.blocks) {
                for (const auto& in : blk.instrs) {
                    if (in.loc.line != 0) { first_line_ = in.loc.line; first_col_ = in.loc.col; break; }
                }
                if (first_line_ != 0) break;
            }
        }
        // walk blocks in order
        for (size_t bi = 0; bi < thf.blocks.size(); ++bi) {
            const ThinBlock& blk = thf.blocks[bi];
            e.bind(label_for(blk.id, "block"));
            // A block is entered only by a jump (every block ends in an
            // explicit terminator), so nothing produced into rax / xmm0 by the
            // previously LAID-OUT block is live here.
            rax_vreg = 0;
            xmm0_vreg = 0;
            clear_rax_fwd();
            prev_rax_fwd_vreg = 0;
            prev_rax_fwd_type = nullptr;
            // Tail-call emission unit: a block whose FINAL instruction is a
            // CallScript marked is_tail_call with a Return terminator. The
            // tailcall IR pass marks such a call and leaves the Return (ret ==
            // the call's dst) intact; emit it as one tail-emission unit
            // (indirect JMP to the dispatch target) instead of a CALL + result
            // spill + epilogue + RET, and skip the DepthCheck immediately
            // preceding the marked call (a tail JMP does not grow the stack /
            // must not bump call depth). The annotation is nonserialized, so a
            // marked call that is NOT in tail position (not last, or no Return
            // term) falls back to the ordinary call path below.
            bool tail_unit_emitted = false;
            const uint32_t next_id = bi + 1 < thf.blocks.size() ? thf.blocks[bi + 1].id : ~0u;
            for (size_t ii = 0; ii < blk.instrs.size(); ++ii) {
                const ThinInstr& in = blk.instrs[ii];
                prev_rax_fwd_vreg = rax_fwd_vreg;
                prev_rax_fwd_type = rax_fwd_type;
                clear_rax_fwd();
                cur_line_ = in.loc.line; cur_col_ = in.loc.col;
                const bool is_marked_tail_call =
                    in.op == ThinOp::CallScript && in.is_tail_call &&
                    ii + 1 == blk.instrs.size() &&
                    blk.term.kind == TermKind::Return;
                if (dbg) dbg->note(uint32_t(e.code.size()), in.loc.line, in.loc.col);
                if (is_marked_tail_call) {
                    emit_tail_call(in);
                    tail_unit_emitted = true;
                    break;  // control leaves via JMP; do not emit the Return term
                }
                // Skip a DepthCheck that immediately precedes the marked tail
                // call (the last instr). The DepthCheck stays in the IR
                // (nonserialized annotation) but is not emitted on the tail path.
                if (in.op == ThinOp::DepthCheck &&
                    ii + 1 < blk.instrs.size() &&
                    blk.instrs[ii + 1].op == ThinOp::CallScript &&
                    blk.instrs[ii + 1].is_tail_call &&
                    ii + 2 == blk.instrs.size() &&
                    blk.term.kind == TermKind::Return) {
                    continue;
                }
                // audio.inline_samples: the DepthCheck of an inlined native has no call to guard
                if (in.op == ThinOp::DepthCheck && ii + 1 < blk.instrs.size() && intrinsic_of(blk.instrs[ii + 1]) != NativeIntrinsic::None)
                    continue;
                // audio.direct: an ordinary single-use LoadFrame of a local scalar int/bool
                // whose slot is unmodified before its use makes no code (the consumer reads
                // the slot or promoted register directly).
                if (ctx.audio.direct && try_skip_direct_load(blk, ii)) {
                    rax_fwd_vreg = prev_rax_fwd_vreg;
                    rax_fwd_type = prev_rax_fwd_type;
                    continue;
                }
                // audio.regs (GA-PERF-04): skip single-use local float LoadFrame
                // whose slot (promoted XMM reg or frame slot) is unmodified before its use.
                if (ctx.audio.regs && try_skip_direct_fp_load(blk, ii)) {
                    rax_fwd_vreg = prev_rax_fwd_vreg;
                    rax_fwd_type = prev_rax_fwd_type;
                    continue;
                }
                // audio.boolbr: fuse integer Cmp [+ ConstInt/ConstBool 0] + Not/Cmp(==0|!=0) + Branch
                if (ctx.audio.boolbr && in.op == ThinOp::Cmp && blk.term.kind == TermKind::Branch &&
                    try_fuse_bool_branch(blk, ii, next_id)) {
                    tail_unit_emitted = true;
                    break;
                }
                // audio.cmp_branch: an integer compare that only feeds this block's branch
                if (ctx.audio.cmp_branch && ii + 1 == blk.instrs.size() && blk.term.kind == TermKind::Branch &&
                    in.op == ThinOp::Cmp && in.dst != 0 && in.dst == blk.term.cond && use_count(in.dst) == 1 &&
                    !(in.meta.is_f32 != 0 || (in.meta.type && in.meta.type->is_float()))) {
                    check_unwritten_home(in);
                    const uint8_t cc = emit_int_cmp_flags(in);
                    emit_branch_cc(cc, blk.term, next_id);
                    rax_vreg = 0; xmm0_vreg = 0;
                    tail_unit_emitted = true;   // the terminator is done
                    break;
                }
                // audio.operands / audio.direct: fuse single-use i64 binop + immediate StoreFrame
                if ((ctx.audio.operands || ctx.audio.direct) && ii + 1 < blk.instrs.size() &&
                    try_fuse_int_binop_store(in, blk.instrs[ii + 1])) {
                    ++ii;
                    continue;
                }
                // audio.regs (GA-PERF-04): fuse single-use float binop + immediate StoreFrame
                if (ctx.audio.regs && ii + 1 < blk.instrs.size() &&
                    try_fuse_fp_binop_store(in, blk.instrs[ii + 1])) {
                    ++ii;
                    continue;
                }
                emit_instr(in);
                home_after_def(in);
            }
            if (!tail_unit_emitted) {
                prev_rax_fwd_vreg = rax_fwd_vreg;
                prev_rax_fwd_type = rax_fwd_type;
                clear_rax_fwd();
                emit_term(blk.term, next_id);
            }
        }

        // audio.cold: emit deferred trap stubs after the last block
        flush_cold();

        // resolve label fixups
        e.resolve_fixups();

        // fill AbsFixup placeholders (dispatch/globals/registry/rodata bases)
        for (const auto& af : e.abs_fixups()) {
            if (af.code_offset + 8 > e.code.size()) continue;
            uint8_t* p = e.code.data() + af.code_offset;
            uint64_t v = 0;
            switch (af.kind) {
            case AbsFixup::DispatchTableBase:   v = uint64_t(ctx.dispatch_base); break;
            case AbsFixup::GlobalsBase:         v = uint64_t(ctx.globals_base); break;
            case AbsFixup::ModuleRegistryBase:  v = uint64_t(ctx.registry_base); break;
            case AbsFixup::FunctionRodataBase:  v = uint64_t(thf.rodata.data() + af.addend); break;
            }
            for (int i = 0; i < 8; ++i) p[i] = uint8_t(v >> (8 * i));
        }

        // build native_fixups + fill JIT-time ptrs
        std::vector<CompiledNativeBinding> native_bindings;
        for (const auto& pn : pending_natives) {
            native_bindings.push_back(pn.binding);
            if (pn.binding.code_offset + 8 > e.code.size()) continue;
            uint64_t v = reinterpret_cast<uintptr_t>(pn.target);
            for (int i = 0; i < 8; ++i)
                e.code[pn.binding.code_offset + i] = uint8_t(v >> (8 * i));
        }

        // peephole hook (identical to compile_func's peephole block)
        if (ctx.enable_peephole && !e.code.empty()) {
            PeepholeGuardedRegions guarded;
            for (const auto& af : e.abs_fixups()) guarded.imm64_offsets.insert(af.code_offset);
            for (const auto& nf : e.native_fixups()) guarded.imm64_offsets.insert(nf.code_offset);
            PeepholeCtx pctx{ e.code, e.resolved_labels_view(), std::move(guarded) };
            // Instruction-boundary list: SmartImm rewrites only real literal
            // mov sites, never a misaligned byte match.
            pctx.literal_imm64_sites = &imm64_literal_sites;
            auto pipeline = make_stage1_pipeline();
            pipeline.run_all(pctx);
        }

        // assemble CompiledFn
        CompiledFn out;
        out.name = thf.name;
        out.abs_fixups = e.abs_fixups();
        out.native_fixups = std::move(native_bindings);
        out.rodata = thf.rodata;  // copy (ThinFunction keeps its rodata)
        if (non_serializable_reason.empty() && !thf.non_serializable_reason.empty())
            non_serializable_reason = thf.non_serializable_reason;
        out.non_serializable_reason = std::move(non_serializable_reason);
        out.gc_frame_map = std::move(gc_map);  // precise GC frame map (null when off)
        out.debug_locs = std::move(dbg);       // GA-DIAG-04 (null unless --debug)
        {
            // CompiledFn::stack_bytes: frame + saved rbp + return address + the largest area below the frame.
            // The linear rsp tracker (push rbp = 8, then the frame, then every stash / trap call frame) is
            // the cross-check: it can only raise the figure.
            const int64_t frame = frame_size_eff();
            const int64_t tracked = e.rsp_depth_max() - 8 - frame;
            const int64_t area = std::max<int64_t>({int64_t(max_stash_bytes), tracked, 0});
            out.stack_bytes = uint32_t(16 + frame + area);
        }
        out.bytes = std::move(e.code);
        return out;
    }

    // ─── term emission ───
    void emit_branch_cc(uint8_t cc, const ThinTerm& term, uint32_t next_id) {
        const Cond c = Cond(cc);
        const Cond inv = Cond(cc ^ 1);
        if (ctx.audio.layout && term.false_target == next_id) {
            e.jcc(c, label_for(term.target, "branch target"));
        } else if (ctx.audio.layout && term.target == next_id) {
            e.jcc(inv, label_for(term.false_target, "branch false target"));
        } else {
            e.jcc(c, label_for(term.target, "branch target"));
            e.jmp(label_for(term.false_target, "branch false target"));
        }
    }
    void emit_term(const ThinTerm& term, uint32_t next_id = ~0u) {
        const bool layout = ctx.audio.layout;
        switch (term.kind) {
        case TermKind::Jmp:
            if (layout && term.target == next_id) break;
            e.jmp(label_for(term.target, "jump target"));
            break;
        case TermKind::Branch: {
            // test cond vreg; jcc to true/false targets
            if (!can_use_prev_rax_fwd(term.cond))
                load_int_vreg(term.cond);
            e.cmp_reg_imm32(Reg::rax, 0);
            // cond true -> target; cond false -> false_target
            if (layout && term.target == next_id) {
                e.jcc(Cond::e, label_for(term.false_target, "branch false target"));
            } else {
                e.jcc(Cond::ne, label_for(term.target, "branch target"));  // if true, jump to true-target
                if (!(layout && term.false_target == next_id))
                    e.jmp(label_for(term.false_target, "branch false target"));  // else jump to false-target
            }
            break;
        }
        case TermKind::Return:
            emit_return(term);
            break;
        case TermKind::Trap:
            if (dbg && term.loc.line != 0) dbg->note(uint32_t(e.code.size()), term.loc.line, term.loc.col);
            emit_trap(int(term.trap_reason), term.trap_text ? trap_text_of(term.trap_text).c_str() : intern_trap_detail(trap_term_detail(term.trap_reason, thf.name)));
            break;
        case TermKind::None:
            // no terminator (shouldn't happen for a well-formed function)
            break;
        }
    }

    void emit_return(const ThinTerm& term) {
        // struct-by-ptr return: load hidden ptr into rax, epilogue (the struct
        // bytes were already copied through the hidden ptr by earlier instrs).
        if (thf.frame.returns_struct_by_ptr) {
            e.load_reg_mem(Reg::rax, Reg::rbp, thf.frame.struct_ret_ptr_offset);
            emit_epilogue();
            return;
        }
        const Type* rt = thf.ret_type;
        if (term.ret == 0 || rt == nullptr || rt->is_void()) {
            // void return
            emit_epilogue();
            return;
        }
        if (rt->is_float()) {
            load_float_vreg(term.ret);
            emit_epilogue();
            return;
        }
        if (rt->is_slice || rt->is_lambda) {
            load_slice_vreg(term.ret);
            emit_epilogue();
            return;
        }
        // int/bool return: materialize into rax, normalize, epilogue
        if (!can_use_prev_rax_fwd(term.ret, rt))
            load_int_vreg(term.ret);
        normalize_rax(rt);
        emit_epilogue();
    }

    // ─── instruction emission (the big switch) ───
    void emit_instr(const ThinInstr& in) {
        switch (in.op) {
        // ── constants ──
        case ThinOp::ConstInt:
            mov_imm64(Reg::rax, in.imm.i);
            record_dst_rax(in.dst, in.meta.type);
            pin_int_dst(in.dst, in.meta, in.meta.type);
            if (in.dst != 0 && !needs_int_norm(in.meta.type)) set_rax_fwd(in.dst, in.meta.type);
            break;
        case ThinOp::ConstFloat: {
            if (ra_fp_in_reg(in.dst)) {
                load_fp_imm(ra_fp_reg(in.dst), !in.meta.is_f32, in.imm.f);
                VRegInfo info; info.type = in.meta.type;
                vregs[in.dst] = info;
                xmm0_vreg = 0;
                break;
            }
            if (in.meta.is_f32) {
                float fv = float(in.imm.f);
                uint32_t bits; std::memcpy(&bits, &fv, 4);
                mov_imm64(Reg::rax, int64_t(int32_t(bits)));
                e.byte(0x66); e.byte(0x0F); e.byte(0x6E); e.byte(0xC0); // movd xmm0,eax
            } else {
                uint64_t bits; std::memcpy(&bits, &in.imm.f, 8);
                mov_imm64(Reg::rax, int64_t(bits));
                e.byte(0x66); e.byte(0x48); e.byte(0x0F); e.byte(0x6E); e.byte(0xC0); // movq xmm0,rax
            }
            record_dst_rax(in.dst, in.meta.type);
            if (in.meta.frame_off != 0) {
                store_xmm0_to_rbp(e, in.meta.frame_off, in.meta.type);
                if (in.dst != 0) vregs[in.dst].frame_off = in.meta.frame_off;
            }
            break;
        }
        case ThinOp::ConstBool:
            mov_imm64(Reg::rax, in.imm.i ? 1 : 0);
            record_dst_rax(in.dst, in.meta.type);
            pin_int_dst(in.dst, in.meta, in.meta.type);
            if (in.dst != 0) set_rax_fwd(in.dst, in.meta.type);
            break;
        case ThinOp::ConstStringRef: {
            // slice ABI: rax=ptr (rodata base + addend), rdx=len
            e.mov_reg_imm64_external(Reg::rax, AbsFixup::FunctionRodataBase, in.meta.addend);
            mov_imm64(Reg::rdx, int64_t(in.meta.len));
            record_dst_rax(in.dst, in.meta.type);
            // meta.frame_off (when set) is the lowering's 16-byte slice slot.
            home_pair_dst(in.dst, in.meta.type, in.meta.frame_off);
            break;
        }
        case ThinOp::StringDecrypt: {
            // inline XOR decrypt into a temp frame slot, then yield {rax=ptr, rdx=len}
            // data_temp_off = decrypted-data buffer; frame_off = slice result slot
            // (legacy form: data_temp_off == 0 -> frame_off IS the data buffer
            // and the slice has no lowering slot; it must not be stored over
            // the decrypted bytes).
            const int32_t data_off = in.meta.data_temp_off != 0 ? in.meta.data_temp_off : in.meta.frame_off;
            const int32_t slice_off = in.meta.data_temp_off != 0 ? in.meta.frame_off : 0;
            if (data_off >= 0 || int64_t(data_off) + int64_t(in.meta.len) > 0)
                throw std::runtime_error("emit_x64: StringDecrypt data buffer is not inside the frame");
            e.in_frame(Reg::rbp, data_off, std::max<int64_t>(in.meta.len, 0));
            const int64_t len = in.meta.len;
            const uint8_t key = uint8_t(in.imm.i);
            // r11 = enc source (rodata base + addend)
            e.mov_reg_imm64_external(Reg::r11, AbsFixup::FunctionRodataBase, in.meta.addend);
            // r10 = rbp - data_off (frame slot address; data_off is negative)
            e.mov_reg_reg(Reg::r10, Reg::rbp);
            e.sub_reg_imm32(Reg::r10, -data_off);
            // inline copy/XOR (8 bytes at a time, unrolled for len <= 256, loop for longer)
            const uint64_t key64 = uint64_t(key) * 0x0101010101010101ULL;
            auto emit_mem_disp = [&](uint8_t rex_byte, uint8_t opcode, uint8_t rm_bits, int64_t off) {
                e.byte(rex_byte); e.byte(opcode);
                if (off == 0) {
                    e.byte(rm_bits);
                } else if (off >= -128 && off <= 127) {
                    e.byte(uint8_t(0x40 | rm_bits)); e.byte(uint8_t(off));
                } else {
                    e.byte(uint8_t(0x80 | rm_bits)); e.imm32(int32_t(off));
                }
            };
            auto emit_chunk = [&](int64_t off, int width) {
                if (width == 8) {
                    emit_mem_disp(0x49, 0x8B, 0x03, off);          // mov rax, [r11+off]
                    if (key != 0) e.bytes({0x48, 0x31, 0xC8});     // xor rax, rcx
                    emit_mem_disp(0x49, 0x89, 0x02, off);          // mov [r10+off], rax
                } else if (width == 4) {
                    emit_mem_disp(0x41, 0x8B, 0x03, off);          // mov eax, [r11+off]
                    if (key != 0) e.bytes({0x31, 0xC8});           // xor eax, ecx
                    emit_mem_disp(0x41, 0x89, 0x02, off);          // mov [r10+off], eax
                } else if (width == 2) {
                    e.byte(0x66); emit_mem_disp(0x41, 0x8B, 0x03, off); // mov ax, [r11+off]
                    if (key != 0) e.bytes({0x66, 0x31, 0xC8});          // xor ax, cx
                    e.byte(0x66); emit_mem_disp(0x41, 0x89, 0x02, off); // mov [r10+off], ax
                } else {
                    emit_mem_disp(0x41, 0x8A, 0x03, off);          // mov al, [r11+off]
                    if (key != 0) { e.byte(0x34); e.byte(key); }   // xor al, key
                    emit_mem_disp(0x41, 0x88, 0x02, off);          // mov [r10+off], al
                }
            };
            if (len <= 256) {
                if (key != 0 && len >= 2) mov_imm64(Reg::rcx, int64_t(key64));
                int64_t i = 0;
                for (; i + 8 <= len; i += 8) emit_chunk(i, 8);
                if (i + 4 <= len) { emit_chunk(i, 4); i += 4; }
                if (i + 2 <= len) { emit_chunk(i, 2); i += 2; }
                if (i < len) emit_chunk(i, 1);
                e.mov_reg_reg(Reg::rax, Reg::r10);
            } else {
                const int64_t qwords = len / 8;
                const int64_t tail = len & 7;
                if (key != 0) mov_imm64(Reg::rcx, int64_t(key64));
                mov_imm64(Reg::rdx, qwords);
                Label loop = e.alloc_label();
                Label done = e.alloc_label();
                e.bind(loop);
                e.bytes({0x48, 0x85, 0xD2});                       // test rdx, rdx
                e.jcc(Cond::e, done);
                emit_chunk(0, 8);
                e.bytes({0x49, 0x83, 0xC3, 0x08});                 // add r11, 8
                e.bytes({0x49, 0x83, 0xC2, 0x08});                 // add r10, 8
                e.bytes({0x48, 0xFF, 0xCA});                       // dec rdx
                e.jmp(loop);
                e.bind(done);
                int64_t ti = 0;
                if (tail >= 4) { emit_chunk(ti, 4); ti += 4; }
                if (tail - ti >= 2) { emit_chunk(ti, 2); ti += 2; }
                if (ti < tail) emit_chunk(ti, 1);
                // re-derive slot base from rbp (r10 was incremented past the slot)
                e.mov_reg_reg(Reg::rax, Reg::rbp);
                e.sub_reg_imm32(Reg::rax, -data_off);
            }
            mov_imm64(Reg::rdx, len);
            record_dst_rax(in.dst, in.meta.type);
            // slice result is in {rax,rdx}: home it at slice_off (the lowering's
            // slot, NOT data_off — that's the decrypted data buffer) or in an
            // emitter-owned slot.
            home_pair_dst(in.dst, in.meta.type, slice_off);
            break;
        }

        // ── moves / memory ──
        case ThinOp::Move: {
            // dst = src1. Materialize src1 into rax/xmm0/{rax,rdx}, record dst.
            const Type* ty = in.meta.type ? in.meta.type : vreg_type(in.src1);
            if (ty && ty->is_float()) {
                if (ra_fp_in_reg(in.dst)) {
                    const bool f64 = ra_fp_is_f64(in.dst);
                    const Xmm dst_r = ra_fp_reg(in.dst);
                    const Xmm src_r = resolve_fp_operand(in.src1, Xmm::xmm0, f64);
                    emit_fp_mov(f64, dst_r, src_r);
                    VRegInfo info; info.type = ty;
                    vregs[in.dst] = info;
                    xmm0_vreg = 0;
                } else {
                    load_float_vreg(in.src1);
                    record_dst_rax(in.dst, ty);
                    if (in.meta.frame_off != 0 && in.dst != 0) {
                        store_xmm0_to_rbp(e, in.meta.frame_off, ty);
                        vregs[in.dst].frame_off = in.meta.frame_off;
                    }
                }
            } else if (ty && (ty->is_slice || ty->is_lambda)) {
                load_slice_vreg(in.src1);
                record_dst_rax(in.dst, ty);
                // A slice Move's meta.frame_off is a lowering 16-byte home; a
                // lambda Move's may be an 8-byte scalar spill slot (emitter home).
                home_pair_dst(in.dst, ty, ty->is_slice ? in.meta.frame_off : 0);
            } else {
                if (can_use_prev_rax_fwd(in.src1, ty)) {
                    normalize_rax(ty);
                } else {
                    load_int_vreg(in.src1);
                    normalize_rax(ty);
                }
                record_dst_rax(in.dst, ty);
                pin_int_dst(in.dst, in.meta, ty);
                if (in.dst != 0) set_rax_fwd(in.dst, ty);
            }
            break;
        }
        case ThinOp::LoadFrame: {
            // dst = [base + displacement], where base is rbp for an ordinary
            // frame load or a computed IndexAddr/FieldAddr VReg when src1 != 0.
            // For computed loads, field_off is the within-base displacement and
            // frame_off is a separate spill slot for the loaded result.
            const Type* ty = in.meta.type;
            Reg base_reg = Reg::rbp;
            const int32_t load_off = in.src1 != 0 ? in.meta.field_off : in.meta.frame_off;
            if (in.src1 != 0) {
                check_place_access(in.src1, in.meta.field_off, access_bytes(ty, in.meta.width));
                load_int_vreg(in.src1);
                e.mov_reg_reg(Reg::r11, Reg::rax);
                base_reg = Reg::r11;
            }
            if (ty && ty->is_float()) {
                if (in.src1 != 0 && ra_fp_in_reg(in.dst)) {
                    const Xmm dst_r = ra_fp_reg(in.dst);
                    if (ty->prim == Prim::F32) e.movss_xmm_mem(dst_r, base_reg, load_off);
                    else                       e.movsd_xmm_mem(dst_r, base_reg, load_off);
                    VRegInfo info; info.type = ty;
                    vregs[in.dst] = info;
                    xmm0_vreg = 0;
                } else if (base_reg == Reg::rbp && ra_fp_promoted_frame(load_off)) {
                    const auto fp = ra_fp_frame(load_off);
                    emit_fp_mov(fp.is_f64, Xmm::xmm0, Xmm(fp.reg_id));
                    record_dst_rax(in.dst, ty);
                } else {
                    if (ty->prim == Prim::F32) e.movss_xmm_mem(Xmm::xmm0, base_reg, load_off);
                    else e.movsd_xmm_mem(Xmm::xmm0, base_reg, load_off);
                    record_dst_rax(in.dst, ty);
                    if (in.src1 != 0 && in.meta.frame_off != 0) {
                        store_xmm0_to_rbp(e, in.meta.frame_off, ty);
                        vregs[in.dst].frame_off = in.meta.frame_off;
                    }
                }
            } else if (ty && (ty->is_slice || ty->is_lambda)) {
                e.load_reg_mem(Reg::rax, base_reg, load_off);
                e.load_reg_mem(Reg::rdx, base_reg, load_off + 8);
                record_dst_rax(in.dst, ty);
                // A computed-address pair load uses the emitter-owned home,
                // except a lambda whose meta.frame_off is the lowering's
                // rooted 16-byte home under gc_env (RC24: the env stays a GC
                // root while the loaded value is live).
                if (in.src1 != 0 && in.meta.frame_off != 0) e.in_frame(Reg::rbp, in.meta.frame_off, 16);
                if (in.src1 != 0)
                    home_pair_dst(in.dst, ty, rooted_lambda_home(in, ty) ? in.meta.frame_off : 0);
            } else {
                if (base_reg == Reg::rbp && ra_promoted_frame(load_off)) {
                    e.mov_reg_reg(Reg::rax, ra_frame_reg(load_off));
                } else if (base_reg == Reg::rbp) {
                    load_rbp_to_rax(e, load_off);
                } else {
                    e.load_elem_to_rax(base_reg, load_off, in.meta.width,
                                       ty && ty->is_int() && !ty->is_uint());
                }
                normalize_rax(ty);
                record_dst_rax(in.dst, ty);
                if (in.src1 != 0) pin_int_dst(in.dst, in.meta, ty);
                if (in.dst != 0) set_rax_fwd(in.dst, ty);
            }
            if (in.dst != 0 && in.src1 == 0) {
                vregs[in.dst].frame_off = in.meta.frame_off;
                vregs[in.dst].type = ty;
                if (ty && (ty->is_slice || ty->is_lambda)) {
                    vregs[in.dst + 1].frame_off = in.meta.frame_off + 8;
                    vregs[in.dst + 1].type = ty;
                }
            }
            break;
        }
        case ThinOp::StoreFrame: {
            // Store to rbp-relative memory, or to a computed address in src2.
            // Materialize the address first because loading the value uses rax.
            const Type* ty = in.meta.type ? in.meta.type : vreg_type(in.src1);
            Reg base_reg = Reg::rbp;
            if (in.src2 != 0) {
                check_place_access(in.src2, in.meta.frame_off, access_bytes(ty, in.meta.width));
                load_int_vreg(in.src2);
                e.mov_reg_reg(Reg::r10, Reg::rax);
            }
            if (ty && ty->is_float()) {
                if (in.src2 == 0 && in.meta.field_off == 0 && ra_fp_promoted_frame(in.meta.frame_off)) {
                    const auto fp = ra_fp_frame(in.meta.frame_off);
                    const Xmm src_r = resolve_fp_operand(in.src1, Xmm::xmm0, fp.is_f64);
                    emit_fp_mov(fp.is_f64, Xmm(fp.reg_id), src_r);
                } else {
                    load_float_vreg(in.src1);
                    if (in.src2 != 0) {
                        if (ty->prim == Prim::F64) e.movsd_mem_xmm(Reg::r10, in.meta.frame_off, Xmm::xmm0);
                        else e.movss_mem_xmm(Reg::r10, in.meta.frame_off, Xmm::xmm0);
                    } else {
                        store_xmm0_to_rbp(e, in.meta.frame_off, ty);
                    }
                }
            } else if (ty && (ty->is_slice || ty->is_lambda)) {
                load_slice_vreg(in.src1);
                if (in.src2 != 0) base_reg = Reg::r10;
                e.store_reg_mem(base_reg, in.meta.frame_off, Reg::rax);
                e.store_reg_mem(base_reg, in.meta.frame_off + 8, Reg::rdx);
            } else {
                if (in.src2 != 0 || !can_use_prev_rax_fwd(in.src1, ty)) {
                    load_int_vreg(in.src1);
                    normalize_rax(ty);
                } else {
                    rax_vreg = in.src1;
                }
                if (in.src2 != 0) {
                    e.store_rax_elem(Reg::r10, in.meta.frame_off, in.meta.width);
                } else if (in.meta.field_off != 0) {
                    // Aggregate fields are packed. Honor their exact width so
                    // an i32 field cannot overwrite the following field (or an
                    // adjacent hidden return pointer). Ordinary scalar locals
                    // retain the established eight-byte frame-slot store.
                    e.store_rax_elem(Reg::rbp, in.meta.frame_off, in.meta.width);
                } else if (ra_promoted_frame(in.meta.frame_off)) {
                    e.mov_reg_reg(ra_frame_reg(in.meta.frame_off), Reg::rax);
                } else {
                    store_rax_to_rbp(e, in.meta.frame_off);
                }
            }
            // K4 / F121: a StoreFrame never (re-)homes its source VReg. The
            // target is a mutable local, so aliasing the VReg to it would make
            // a later read of the VReg observe a later assignment to that
            // local. Every value read after this point already has a home
            // planned by plan_frame (a register-only value is left unhomed only
            // when THIS instruction is its sole consumer).
            break;
        }
        case ThinOp::StoreAddr: {
            // [computed address in src2 + frame_off] = src1. Keep this as a
            // distinct side-effecting op so optimization passes cannot mistake
            // an element write for a removable frame spill.
            const Type* ty = in.meta.type ? in.meta.type : vreg_type(in.src1);
            check_place_access(in.src2, in.meta.frame_off, access_bytes(ty, in.meta.width));
            load_int_vreg(in.src2);
            e.mov_reg_reg(Reg::r10, Reg::rax);
            if (ty && ty->is_float()) {
                load_float_vreg(in.src1);
                if (ty->prim == Prim::F64) e.movsd_mem_xmm(Reg::r10, in.meta.frame_off, Xmm::xmm0);
                else e.movss_mem_xmm(Reg::r10, in.meta.frame_off, Xmm::xmm0);
            } else if (ty && (ty->is_slice || ty->is_lambda)) {
                load_slice_vreg(in.src1);
                e.store_reg_mem(Reg::r10, in.meta.frame_off, Reg::rax);
                e.store_reg_mem(Reg::r10, in.meta.frame_off + 8, Reg::rdx);
            } else {
                load_int_vreg(in.src1);
                normalize_rax(ty);
                e.store_rax_elem(Reg::r10, in.meta.frame_off, in.meta.width);
            }
            break;
        }
        // ── Tier 4 try/catch/throw: mirror CG::exec_stmt's TryCatchStmt /
        // ThrowStmt emit EXACTLY (same X64Emitter ops, same context_offsets,
        // same EmitCtx::emit_trap which is byte-identical to CG::emit_trap).
        // The IR lowerer lays a try/catch out as: TryCatch (setjmp) in the try
        // block -> try body -> CatchCleanup (pop) + Jmp end; CatchEntry
        // (thrown_value -> catch_name slot) at the catch block head -> catch
        // body -> Jmp end; a continuation end block. The catch-entry rip saved
        // by the setjmp is block_labels[meta.slot] (the catch block's label).
        case ThinOp::TryCatch: {
            // inline setjmp into context_t::catch_bufs[catch_depth]. Mirrors
            // CG::exec_stmt's TryCatchStmt prologue (the save + catch_depth++
            // half); the normal-completion pop is the separate CatchCleanup op.
            if (!ctx.use_context_reg) {
                emit_trap(int(TrapReason::IllegalInstruction),
                          "try/catch requires a context register (use_context_reg)");
                break;
            }
            const int32_t cd_off = context_offsets::catch_depth();
            const int32_t cb_off = context_offsets::catch_bufs();
            const int32_t csd_off = context_offsets::catch_saved_depths();
            // rax = catch_depth; reject a full/corrupted catch stack.
            e.load_reg_mem32(Reg::rax, Reg::r14, cd_off);
            e.cmp_reg_imm32(Reg::rax, context_t::MAX_CATCH_DEPTH);
            Label catch_depth_ok = e.alloc_label();
            e.jcc(Cond::b, catch_depth_ok);
            emit_trap(int(TrapReason::StackOverflow),
                      "try/catch nesting exceeded MAX_CATCH_DEPTH");
            e.bind(catch_depth_ok);
            // r9 = &catch_bufs[catch_depth] = r14 + cb_off + catch_depth*stride
            e.imul_reg_imm32(Reg::r8, Reg::rax, context_offsets::catch_buf_stride());
            e.mov_reg_reg(Reg::r9, Reg::r14);
            e.add_reg_imm32(Reg::r9, cb_off);
            e.add_reg_reg(Reg::r9, Reg::r8);
            // save Win64 callee-saved regs + rbp: [0]=rbx [1]=rbp [2]=r12
            // [3]=r13 [4]=r14 [5]=r15 [6]=rsp [7]=rip [8]=rsi [9]=rdi (D7)
            e.store_reg_mem(Reg::r9, 0,  Reg::rbx);
            e.store_reg_mem(Reg::r9, 8,  Reg::rbp);
            e.store_reg_mem(Reg::r9, 16, Reg::r12);
            e.store_reg_mem(Reg::r9, 24, Reg::r13);
            e.store_reg_mem(Reg::r9, 32, Reg::r14);
            e.store_reg_mem(Reg::r9, 40, Reg::r15);
            e.store_reg_mem(Reg::r9, 48, Reg::rsp);
            // save catch-entry rip: lea rax, [rip + catch_label]; store [r9+56]
            e.lea_reg_rip(Reg::rax, label_for(uint64_t(uint32_t(in.meta.slot)), "TryCatch catch block"));
            e.store_reg_mem(Reg::r9, 56, Reg::rax);
            e.store_reg_mem(Reg::r9, 64, Reg::rsi);
            e.store_reg_mem(Reg::r9, 72, Reg::rdi);
            // save call_depth into catch_saved_call_depths[catch_depth]
            e.load_reg_mem32(Reg::r10, Reg::r14, cd_off);
            e.imul_reg_imm32(Reg::r11, Reg::r10, 4);
            e.mov_reg_reg(Reg::rax, Reg::r14);
            e.add_reg_imm32(Reg::rax, csd_off);
            e.add_reg_reg(Reg::rax, Reg::r11);
            e.load_reg_mem32(Reg::r11, Reg::r14, context_offsets::depth());
            e.store_reg_mem32(Reg::rax, 0, Reg::r11);
            // increment catch_depth
            e.add_reg_imm32(Reg::r10, 1);
            e.store_reg_mem32(Reg::r14, cd_off, Reg::r10);
            // The in-rax model is unsound across the try body (the body may
            // clobber rax via calls/traps); the lowerer frame-backs every live
            // value before the TryCatch, so clearing the rax/xmm tracking here
            // matches the tree-walker's `++active_try_depth` boundary. The
            // longjmp restores rbx/rbp/r12-r15/rsi/rdi/rsp/rip to try-entry
            // values, so register-resident values must not be live across a
            // throw: run_regalloc does not allocate functions containing
            // TryCatch/CatchEntry/CatchCleanup (no VReg in a pool register, no
            // promoted frame slot).
            if (ra && ra->enabled)
                throw std::runtime_error("emit_x64: TryCatch in a register-allocated function "
                                         "(regalloc must skip exception-handler functions)");
            rax_vreg = 0; xmm0_vreg = 0;
            break;
        }
        case ThinOp::CatchCleanup: {
            // Pop catch_depth by in.imm.i (default 1: the normal try-completion
            // pop; N: an unwind before a return/break/continue that exits N
            // enclosing try handlers). Mirrors CG's TryCatchStmt normal-completion
            // pop + emit_catch_unwind_to (catch_depth -= delta).
            if (!ctx.use_context_reg) break;
            const int64_t pops = in.imm.i > 0 ? in.imm.i : 1;
            // A pop count beyond the catch stack is malformed IR; the former
            // int32_t(pops) truncation could even turn a pop into a push.
            if (pops > context_t::MAX_CATCH_DEPTH)
                throw std::runtime_error("emit_x64: CatchCleanup pop count exceeds MAX_CATCH_DEPTH");
            const int32_t cd_off = context_offsets::catch_depth();
            // Over-pop guard: a pop from a depth in [0, pops) (a lowering /
            // pass imbalance) traps instead of leaving catch_depth negative.
            // Scope: catch_depth is loaded ZERO-extended and compared
            // unsigned, so an ALREADY-negative depth passes this guard and is
            // decremented again. The catch_bufs indexing sites bound the depth
            // themselves (TryCatch: unsigned depth < MAX_CATCH_DEPTH; Throw:
            // depth != 0 and unsigned depth <= MAX_CATCH_DEPTH), so a negative
            // depth reaches a trap there, never an out-of-range slot.
            e.load_reg_mem32(Reg::rax, Reg::r14, cd_off);
            e.cmp_reg_imm32(Reg::rax, int32_t(pops));
            Label pop_ok = e.alloc_label();
            e.jcc(Cond::ae, pop_ok);
            emit_trap(int(TrapReason::IllegalInstruction),
                      "corrupt catch stack: try/catch pop below depth 0");
            e.bind(pop_ok);
            e.sub_reg_imm32(Reg::rax, int32_t(pops));
            e.store_reg_mem32(Reg::r14, cd_off, Reg::rax);
            rax_vreg = 0;
            break;
        }
        case ThinOp::CatchEntry: {
            // catch-block prologue: load context_t::thrown_value into the
            // catch_name i64 slot (meta.frame_off). The throw's longjmp already
            // restored registers + rsp + rip to land at this block's label.
            if (!ctx.use_context_reg) break;
            // Precise GC: a cross-frame throw longjmp'd past abandoned inner
            // frames (no epilogues ran), so their records are still linked on
            // gc_frame_head. Restore head to THIS catching frame's record
            // (rbp + gc_rec_off), unlinking the stale records. No-op when off.
            if (gc_active() && thf.frame.gc_rec_off != 0 && gc_map) {
                e.mov_reg_reg(Reg::rax, Reg::rbp);
                e.add_reg_imm32(Reg::rax, thf.frame.gc_rec_off);
                emit_store_gc_head(Reg::rax);
            }
            e.load_reg_mem(Reg::rax, Reg::r14, context_offsets::thrown_value());
            if (in.meta.frame_off != 0) {
                store_rax_to_rbp(e, in.meta.frame_off);
            }
            if (in.meta.field_off != 0) {
                e.load_reg_mem(Reg::rax, Reg::r14, context_offsets::thrown_type_id());
                store_rax_to_rbp(e, in.meta.field_off);
            }
            if (in.meta.data_temp_off != 0) {
                e.load_reg_mem32(Reg::r8, Reg::r14, context_offsets::thrown_payload_len());
                e.cmp_reg_imm32(Reg::r8, context_t::MAX_THROWN_PAYLOAD_BYTES);
                Label pl_ok = e.alloc_label();
                e.jcc(Cond::be, pl_ok);
                emit_trap(int(TrapReason::IllegalInstruction),
                          "corrupt thrown payload length at catch entry");
                e.bind(pl_ok);
                e.in_frame(Reg::rbp, in.meta.data_temp_off, 8 + context_t::MAX_THROWN_PAYLOAD_BYTES);
                e.store_reg_mem(Reg::rbp, in.meta.data_temp_off, Reg::r8);
                e.lea_reg_mem_disp(Reg::r9, Reg::rbp, in.meta.data_temp_off + 8);
                e.lea_reg_mem_disp(Reg::r10, Reg::r14, context_offsets::thrown_payload());
                emit_copy_dyn_bytes();
            }
            rax_vreg = 0;
            break;
        }
        case ThinOp::GcDerefCheck: {
            // Tier 3 GC heap deref check: trap NullDeref if ptr == 0 or
            // *(uint32_t*)(ptr - 8) != 0 (explicitly deleted object).
            load_int_vreg(in.src1);  // rax = ptr
            Label non_null = e.alloc_label();
            Label live_ok = e.alloc_label();
            e.cmp_reg_imm32(Reg::rax, 0);
            e.jcc(Cond::ne, non_null);
            emit_trap(int(TrapReason::NullDeref), "null pointer dereference");
            e.bind(non_null);
            e.mov_reg_reg(Reg::r10, Reg::rax);
            e.load_elem_to_rax(Reg::r10, -8, 4, false);
            e.cmp_reg_imm32(Reg::rax, 0);
            e.jcc(Cond::e, live_ok);
            emit_trap(int(TrapReason::NullDeref), "use-after-free: access to deleted heap object");
            e.bind(live_ok);
            rax_vreg = 0;
            break;
        }
        case ThinOp::Throw: {
            // throw expr; — eval the thrown i64 (src1) into rax, store it in
            // context_t::thrown_value, then longjmp to the nearest catch (or
            // trap UnhandledThrow if none). Mirrors CG::exec_stmt's ThrowStmt.
            if (!ctx.use_context_reg) {
                emit_trap(int(TrapReason::IllegalInstruction),
                          "throw requires a context register (use_context_reg)");
                break;
            }
            if (in.src2 != 0) load_int_vreg(in.src2);
            else { mov_imm64(Reg::rax, 0); rax_vreg = 0; }
            e.store_reg_mem(Reg::r14, context_offsets::thrown_type_id(), Reg::rax);
            load_int_vreg(in.src1);
            e.store_reg_mem(Reg::r14, context_offsets::thrown_value(), Reg::rax);
            if (in.meta.frame_off != 0 && in.meta.len > 0) {
                if (in.meta.len > context_t::MAX_THROWN_PAYLOAD_BYTES)
                    throw std::runtime_error("emit_x64: throw payload exceeds MAX_THROWN_PAYLOAD_BYTES");
                mov_imm64(Reg::rax, in.meta.len);
                e.store_reg_mem32(Reg::r14, context_offsets::thrown_payload_len(), Reg::rax);
                copy_bytes(Reg::r14, context_offsets::thrown_payload(), Reg::rbp, in.meta.frame_off, in.meta.len - (JIT_MUT(3) && in.meta.len > 8 ? 8 : 0));
            } else if (in.meta.frame_off != 0 && in.meta.len == 0) {
                e.in_frame(Reg::rbp, in.meta.frame_off, 8 + context_t::MAX_THROWN_PAYLOAD_BYTES);
                e.load_reg_mem(Reg::r8, Reg::rbp, in.meta.frame_off);
                e.cmp_reg_imm32(Reg::r8, context_t::MAX_THROWN_PAYLOAD_BYTES);
                Label pl_ok = e.alloc_label();
                e.jcc(Cond::be, pl_ok);
                emit_trap(int(TrapReason::IllegalInstruction),
                          "corrupt saved thrown payload length at rethrow");
                e.bind(pl_ok);
                e.store_reg_mem32(Reg::r14, context_offsets::thrown_payload_len(), Reg::r8);
                e.lea_reg_mem_disp(Reg::r9, Reg::r14, context_offsets::thrown_payload());
                e.lea_reg_mem_disp(Reg::r10, Reg::rbp, in.meta.frame_off + 8);
                emit_copy_dyn_bytes();
            } else {
                e.xor_eax_eax();
                e.store_reg_mem32(Reg::r14, context_offsets::thrown_payload_len(), Reg::rax);
            }
            rax_vreg = 0;
            e.load_reg_mem32(Reg::rax, Reg::r14, context_offsets::catch_depth());
            e.cmp_reg_imm32(Reg::rax, 0);
            Label no_handler = e.alloc_label();
            e.jcc(Cond::e, no_handler);
            // Range-check the (zero-extended) depth before ANY catch_bufs /
            // catch_saved_call_depths access: a corrupted depth (e.g. -1 after
            // an over-pop) would otherwise load rsp/rbp/rip from far outside
            // context_t and jump there. 1 <= depth <= MAX_CATCH_DEPTH.
            Label corrupt = e.alloc_label(), depth_ok = e.alloc_label();
            e.cmp_reg_imm32(Reg::rax, context_t::MAX_CATCH_DEPTH);
            e.jcc(Cond::be, depth_ok);
            e.bind(corrupt);
            emit_trap(int(TrapReason::IllegalInstruction),
                      "corrupt catch stack: catch depth out of range at throw");
            e.bind(depth_ok);
            // has a handler: longjmp to catch_bufs[catch_depth-1]
            e.sub_reg_imm32(Reg::rax, 1);
            e.store_reg_mem32(Reg::r14, context_offsets::catch_depth(), Reg::rax);
            // restore call_depth from catch_saved_call_depths[rax]
            e.mov_reg_reg(Reg::r11, Reg::r14);
            e.add_reg_imm32(Reg::r11, context_offsets::catch_saved_depths());
            e.imul_reg_imm32(Reg::r9, Reg::rax, 4);
            e.add_reg_reg(Reg::r11, Reg::r9);
            e.load_reg_mem32(Reg::r9, Reg::r11, 0);
            e.store_reg_mem32(Reg::r14, context_offsets::depth(), Reg::r9);
            // r9 = &catch_bufs[catch_depth-1]
            e.imul_reg_imm32(Reg::r8, Reg::rax, context_offsets::catch_buf_stride());
            e.mov_reg_reg(Reg::r9, Reg::r14);
            e.add_reg_imm32(Reg::r9, context_offsets::catch_bufs());
            e.add_reg_reg(Reg::r9, Reg::r8);
            // load saved catch-entry rip into rax BEFORE restoring regs
            e.load_reg_mem(Reg::rax, Reg::r9, 56);
            // restore Win64 callee-saved registers
            e.load_reg_mem(Reg::rbx, Reg::r9, 0);
            e.load_reg_mem(Reg::rbp, Reg::r9, 8);
            e.load_reg_mem(Reg::r12, Reg::r9, 16);
            e.load_reg_mem(Reg::r13, Reg::r9, 24);
            e.load_reg_mem(Reg::r14, Reg::r9, 32);
            e.load_reg_mem(Reg::r15, Reg::r9, 40);
            e.load_reg_mem(Reg::rsi, Reg::r9, 64);
            e.load_reg_mem(Reg::rdi, Reg::r9, 72);
            // restore rsp LAST (switches to the catching frame's stack)
            e.load_reg_mem(Reg::rsp, Reg::r9, 48);
            e.jmp_reg(Reg::rax);
            // no handler: trap (unhandled throw -> host checkpoint)
            e.bind(no_handler);
            emit_trap(int(TrapReason::UnhandledThrow),
                      "unhandled throw (no enclosing try/catch)");
            break;
        }

        case ThinOp::LoadGlobal: {
            // dst = [globals_base + meta.addend] (with type-based load)
            const Type* ty = in.meta.type;
            const int32_t goff = int32_t(in.meta.addend);
            if (ty && (ty->is_slice || ty->is_lambda)) {
                // K2: a TOP-LEVEL slice global stores word0 globals-relative;
                // absolute-ize it. A lambda pair {slot, env_ptr} is verbatim
                // (lowering reads lambda globals as two scalar words anyway).
                e.mov_reg_imm64_external(Reg::r11, AbsFixup::GlobalsBase);
                e.load_reg_mem(Reg::rax, Reg::r11, goff);
                e.load_reg_mem(Reg::rdx, Reg::r11, goff + 8);
                if (ty->is_slice) e.add_reg_reg(Reg::rax, Reg::r11);
                record_dst_rax(in.dst, ty);
                if (in.meta.frame_off != 0) e.in_frame(Reg::rbp, in.meta.frame_off, 16);      // (the pair gets a home of the emitter's)
                home_pair_dst(in.dst, ty, 0);
            } else if (ty && ty->is_float()) {
                // Exact width: an f32 global reads 4 bytes (not 8 — a packed f32
                // at the end of the globals block must not read past it).
                e.mov_reg_imm64_external(Reg::r11, AbsFixup::GlobalsBase);
                if (ty->prim == Prim::F64) e.movsd_xmm_mem(Xmm::xmm0, Reg::r11, goff);
                else                       e.movss_xmm_mem(Xmm::xmm0, Reg::r11, goff);
                record_dst_rax(in.dst, ty);
                if (in.meta.frame_off != 0 && in.dst != 0) {
                    store_xmm0_to_rbp(e, in.meta.frame_off, ty);
                    vregs[in.dst].frame_off = in.meta.frame_off;
                }
            } else {
                // K3: read exactly the scalar's width (1/2/4/8), zero/sign-
                // extended, so a narrow field at the end of the globals block
                // never reads past it.
                const int w = global_scalar_width(ty, in.meta.width);
                e.mov_reg_imm64_external(Reg::r11, AbsFixup::GlobalsBase);
                e.load_elem_to_rax(Reg::r11, goff, w, ty && ty->is_int() && !ty->is_uint());
                normalize_rax(ty);
                record_dst_rax(in.dst, ty);
                // The spill pass gives LoadGlobal a frame slot (meta.frame_off)
                // so the value survives a later rax clobber; honor it.
                pin_int_dst(in.dst, in.meta, ty);
            }
            break;
        }
        case ThinOp::StoreGlobal: {
            // [globals_base + meta.addend] = src1
            const Type* ty = in.meta.type ? in.meta.type : vreg_type(in.src1);
            const int32_t goff = int32_t(in.meta.addend);
            // K2 / RC39: whether word0 is rebased (top-level slice global) is
            // a property of the STORE's own type. An untyped StoreGlobal of a
            // pair-typed source is ambiguous (thin_interp stores it absolute,
            // a typed LoadGlobal adds globals_base back); the lowering always
            // sets meta.type, so refuse it rather than guess (emit_arm64 too).
            if (!in.meta.type && ty && (ty->is_slice || ty->is_lambda))
                throw std::runtime_error(
                    "emit_x64: StoreGlobal of a slice/lambda value with no meta.type in fn '" +
                    thf.name + "' (ambiguous globals_base rebase)");
            if (ty && ty->is_float()) {
                load_float_vreg(in.src1);
                store_xmm0_to_global(e, goff, ty);  // movss (4) / movsd (8)
            } else if (ty && (ty->is_slice || ty->is_lambda)) {
                load_slice_vreg(in.src1);
                e.mov_reg_imm64_external(Reg::r11, AbsFixup::GlobalsBase);
                if (ty->is_slice) {
                    // K2: a top-level slice global stores word0 RELATIVE to
                    // globals_base (every LoadGlobal adds the base back). Storing
                    // the absolute pointer made a reassigned global slice point
                    // at abs + globals_base: a wild read/write that passes the
                    // bounds check. Wraparound arithmetic round-trips any
                    // absolute pointer (rodata/heap backing included).
                    e.sub_reg_reg(Reg::rax, Reg::r11);
                }
                e.store_reg_mem(Reg::r11, goff, Reg::rax);
                e.store_reg_mem(Reg::r11, goff + 8, Reg::rdx);
            } else {
                // K3: store exactly the scalar's width; an 8-byte store into a
                // packed i32/u8 field clobbers its neighbours (and an i32 at the
                // end of the globals block would write past it).
                const int w = global_scalar_width(ty, in.meta.width);
                load_int_vreg(in.src1);
                normalize_rax(ty);
                e.mov_reg_imm64_external(Reg::r11, AbsFixup::GlobalsBase);
                e.store_rax_elem(Reg::r11, goff, w);
            }
            rax_vreg = 0;
            break;
        }
        case ThinOp::CopyBytes: {
            // Copy meta.len bytes. Representation convention (set by the
            // copy_* helpers in thin_lower.cpp):
            //   meta.field_off = SOURCE offset
            //   meta.frame_off = DEST offset (0 when the dest is a vreg-held ptr)
            //   in.dst (vreg) != 0            -> dest = [vreg + 0] (a runtime ptr,
            //                                   e.g. the struct-return hidden ptr)
            //   meta.base_kind == GlobalsBase -> one side lives in the globals
            //                                   block; which side is disambiguated
            //                                   by the src1 sentinel (see below):
            //     in.dst != 0                 -> SOURCE is global (copy_global_vptr)
            //     in.dst == 0 && in.src1 != 0 -> DEST   is global (copy_frame_global)
            //     in.dst == 0 && in.src1 == 0 -> SOURCE is global (copy_global_frame)
            //   otherwise both sides are rbp-relative (copy_frame_frame /
            //   copy_frame_vptr). copy_bytes() touches only rax, so r10 (globals
            //   base) and r11 (vreg dest ptr) are safe as base registers here.
            const int32_t len = in.meta.len - (JIT_MUT(2) && in.meta.len > 8 ? 1 : 0);
            const bool dst_is_vreg  = (in.dst != 0);
            const bool global       = (in.meta.base_kind == AbsFixup::GlobalsBase);
            const bool src_is_global = global && (dst_is_vreg || in.src1 == 0);
            const bool dst_is_global = global && !dst_is_vreg && in.src1 != 0;

            Reg dst_base = Reg::rbp; int32_t dst_off = in.meta.frame_off;
            Reg src_base = Reg::rbp; int32_t src_off = in.meta.field_off;

            if (dst_is_vreg) {
                if (len > 0) check_place_access(in.dst, 0, len);
                load_int_vreg(in.dst);                // hidden ptr -> rax
                e.mov_reg_reg(Reg::r11, Reg::rax);    // r11 = dest ptr
                dst_base = Reg::r11; dst_off = 0;
            } else if (dst_is_global) {
                e.mov_reg_imm64_external(Reg::r10, AbsFixup::GlobalsBase);
                dst_base = Reg::r10; dst_off = in.meta.frame_off;
            }
            if (src_is_global) {
                e.mov_reg_imm64_external(Reg::r10, AbsFixup::GlobalsBase);
                src_base = Reg::r10; src_off = in.meta.field_off;
            }
            copy_bytes(dst_base, dst_off, src_base, src_off, len);
            // copy_bytes clobbers rax; reset the register tracking.
            rax_vreg = 0;
            break;
        }

        // ── integer arithmetic ──
        case ThinOp::Add:
        case ThinOp::Sub:
        case ThinOp::Mul:
        case ThinOp::And:
        case ThinOp::Or:
        case ThinOp::Xor:
        case ThinOp::Shl:
        case ThinOp::Shr:
            emit_int_binop(in);
            break;
        case ThinOp::Div:
            emit_int_divmod(in, false);
            break;
        case ThinOp::Mod:
            emit_int_divmod(in, true);
            break;
        case ThinOp::Neg: {
            load_int_vreg(in.src1);
            // neg rax: REX.W F7 /3 -> 48 F7 D8
            e.byte(0x48); e.byte(0xF7); e.byte(0xD8);
            normalize_rax(in.meta.type);
            record_dst_rax(in.dst, in.meta.type);
            pin_int_dst(in.dst, in.meta, in.meta.type);
            break;
        }
        case ThinOp::Not: {
            // logical not: rax = (rax == 0) ? 1 : 0
            load_int_vreg(in.src1);
            e.cmp_reg_imm32(Reg::rax, 0);
            e.byte(0x0F); e.byte(0x94); e.byte(0xC0); // sete al
            e.byte(0x48); e.byte(0x0F); e.byte(0xB6); e.byte(0xC0); // movzx rax,al
            record_dst_rax(in.dst, in.meta.type);
            pin_int_dst(in.dst, in.meta, in.meta.type);
            break;
        }
        case ThinOp::BitNot: {
            load_int_vreg(in.src1);
            // not rax: REX.W F7 /2 -> 48 F7 D0
            e.byte(0x48); e.byte(0xF7); e.byte(0xD0);
            normalize_rax(in.meta.type);
            record_dst_rax(in.dst, in.meta.type);
            pin_int_dst(in.dst, in.meta, in.meta.type);
            break;
        }

        // ── float arithmetic ──
        case ThinOp::FAdd:
        case ThinOp::FSub:
        case ThinOp::FMul:
        case ThinOp::FDiv:
        case ThinOp::FMod:
            emit_float_binop(in);
            break;

        // ── compare ──
        case ThinOp::Cmp:
            emit_cmp(in);
            break;

        // ── short-circuit logical ──
        case ThinOp::LAnd:
        case ThinOp::LOr:
            emit_logical(in);
            break;

        // ── cast ──
        case ThinOp::Cast:
            emit_cast(in);
            break;

        // ── calls ──
        case ThinOp::CallNative:
            if (const NativeIntrinsic k = intrinsic_of(in); k != NativeIntrinsic::None) { emit_inline_sample(in, k); break; }
            emit_call(in);
            break;
        case ThinOp::CallScript:
        case ThinOp::CallIndirect:
        case ThinOp::CallCrossModule:
            emit_call(in);
            break;

        // ── addresses / aggregates ──
        case ThinOp::FieldAddr: {
            // lea rax, [rbp + meta.frame_off + meta.field_off]
            const int32_t addr = field_place(in);
            e.byte(0x48); e.byte(0x8D); e.byte(0x85); e.imm32(addr); // lea rax, [rbp+addr]
            record_dst_rax(in.dst, in.meta.type);
            if (in.meta.frame_off != 0 && in.dst != 0) {
                store_rax_to_rbp(e, in.meta.frame_off);
                vregs[in.dst].frame_off = in.meta.frame_off;
            }
            if (in.dst != 0) vregs[in.dst].place = addr;
            break;
        }
        case ThinOp::IndexAddr: {
            // rax = base + index * width  (emit convention: src1=base, src2=index)
            int32_t width = in.meta.width;
            // materialize index into rax, scale by width, then SAVE it across the
            // base load (the base load clobbers rax). rcx holds index*width.
            if (in.src2 == 0) {
                // immediate index
                mov_imm64(Reg::rax, in.imm.i);
            } else {
                load_int_vreg(in.src2);
            }
            if (width > 1) {
                mov_imm64(Reg::rcx, int64_t(width));
                e.imul_reg_reg(Reg::rax, Reg::rcx);
            }
            e.mov_reg_reg(Reg::rcx, Reg::rax);  // rcx = index*width (saved across base load)
            // add base
            if (in.src1 != 0 && vreg_is_slice(in.src1)) {
                // slice base: ptr is in the slice VReg's frame slot or rax
                load_slice_vreg(in.src1);  // rax = ptr, rdx = len
                e.mov_reg_reg(Reg::r11, Reg::rax);
            } else if (in.src1 != 0) {
                load_int_vreg(in.src1);  // rax = base address
                e.mov_reg_reg(Reg::r11, Reg::rax);
            } else if (in.meta.base_kind == AbsFixup::GlobalsBase) {
                // global fixed-array base: globals_base + addend
                e.mov_reg_imm64_external(Reg::r11, AbsFixup::GlobalsBase);
                if (in.meta.addend != 0) {
                    mov_imm64(Reg::rax, int64_t(int32_t(in.meta.addend)));
                    e.add_reg_reg(Reg::r11, Reg::rax);
                }
            } else {
                // fixed array base at meta.frame_off (local). REX.R must be set
                // because the LEA destination is r11 (the old 0x48 prefix
                // encoded rbx, leaving r11 uninitialized and making StoreAddr
                // write through a garbage pointer).
                check_local_array(in);
                e.byte(0x4C); e.byte(0x8D); e.byte(0x9D); e.imm32(in.meta.frame_off); // lea r11, [rbp+frame_off]
            }
            e.add_reg_reg(Reg::r11, Reg::rcx);  // r11 = base + index*width
            e.mov_reg_reg(Reg::rax, Reg::r11);  // rax = element address
            // meta.frame_off identifies a local fixed-array BASE; it is not a
            // spill slot for the address result. Record as i64 and pin via a
            // temporary meta (frame_off=0) so regalloc can spill to ra_frame_off
            // without overwriting the array base. Without pin_int_dst, regalloc
            // may assign addr to a pool register that load_int_vreg reads before
            // checking rax_vreg, loading an uninitialized register.
            record_dst_rax(in.dst, &type_i64());
            { ThinMeta home{}; home.type = &type_i64(); home.width = 8;
              pin_int_dst(in.dst, home, &type_i64()); }
            break;
        }
        case ThinOp::BoundsCheck: {
            // materialize index into rcx; check against len (vreg or imm)
            if (in.src1 != 0) load_int_vreg(in.src1);
            e.mov_reg_reg(Reg::rcx, Reg::rax);
            const bool has_range_ops = dbg && in.args.size() == 3 && in.args[0] && in.args[1] && in.args[2];
            auto emit_range_trap = [&]() {
                rax_vreg = 0;
                load_int_vreg(in.args[0]); e.push(Reg::rax);
                load_int_vreg(in.args[1]); e.push(Reg::rax);
                load_int_vreg(in.args[2]); e.mov_reg_reg(Reg::r9, Reg::rax);
                e.pop(Reg::rcx);
                e.pop(Reg::r8);
                const TrapOps rops{Reg::r8, false, Reg::rcx, 0, TrapOpMode::Triple, Reg::r9};
                emit_trap(int(TrapReason::BoundsCheck), "bounds check: index out of range", &rops);
            };
            if (in.src2 != 0) {
                load_int_vreg(in.src2);
                if (has_range_ops) {
                    // r9 stays as it is: one of the three numbers the trap
                    // reports may live there (this check is its last use).
                    e.cmp_reg_reg(Reg::rcx, Reg::rax);
                    Label ok = e.alloc_label();
                    e.jcc(Cond::b, ok);
                    emit_range_trap();
                    e.bind(ok);
                } else {
                    e.mov_reg_reg(Reg::r9, Reg::rax);  // r9 = len
                    emit_bounds_check_reg(Reg::rcx, Reg::r9, !in.meta.range_check);
                }
            } else {
                if (has_range_ops) {
                    e.cmp_reg_imm32(Reg::rcx, int32_t(in.imm.i));
                    Label ok = e.alloc_label();
                    e.jcc(Cond::b, ok);
                    emit_range_trap();
                    e.bind(ok);
                } else {
                    emit_bounds_check_imm(Reg::rcx, in.imm.i, !in.meta.range_check);
                }
            }
            // Loading a vreg length into rax (and a taken trap call) means rax
            // no longer reliably contains the previously tracked value.
            rax_vreg = 0;
            break;
        }
        case ThinOp::DivOverflowCheck: {
            // The early signed-overflow check ahead of a signed Div/Mod (D3): the
            // dividend is MIN_w and the divisor is -1 at the operand width
            // (meta.width; 0 = an old IR blob that predates the width, 8). The
            // Div/Mod instruction itself is the authoritative trap; this is an
            // early duplicate that always reports DivOverflow (a stored
            // DivByZero reason from an old blob is ignored). src2 == 0 means
            // the divisor is the literal imm.i.
            int bits = in.meta.width ? in.meta.width * 8 : 64;
            if (bits > 64) bits = 64;
            if (in.meta.is_unsigned) break;
            if (in.src2 == 0) {
                int64_t d = in.imm.i;
                if (bits < 64) { const uint64_t m = (uint64_t(1) << bits) - 1; d = int64_t(uint64_t(d) & m);
                                 if ((uint64_t(d) >> (bits - 1)) & 1) d = int64_t(uint64_t(d) - (uint64_t(1) << bits)); }
                if (d != -1) break;                      // cannot overflow: no code
                if (in.src1 != 0) load_int_vreg(in.src1);
                sext_rax(bits);
                mov_imm64(Reg::rcx, -1);
            } else {
                if (in.src1 != 0) load_int_vreg(in.src1);
                e.push(Reg::rax);
                load_int_vreg(in.src2);
                e.mov_reg_reg(Reg::rcx, Reg::rax);
                e.pop(Reg::rax);
                sext_rax(bits); sext_rcx(bits);
            }
            emit_min_over_neg1_trap(bits);
            rax_vreg = 0;
            break;
        }
        case ThinOp::IntOverflowCheck: {
            // D2 (--debug): trap when the signed `a op b` does not fit meta.width.
            // dst = 0; src1 = lhs; src2 = rhs vreg or 0 (rhs = imm.i); meta.cmp =
            // checked::Op. Both operands are sign-extended at the width first, then
            // the 64-bit op is exact (width < 8) or sets OF (width 8). Only
            // rax/rcx/r11 are used; the op that follows reloads its own operands
            // (the vregs feeding a guard are never register-only, see
            // safe_next_use), so rax tracking is reset.
            int bits = (in.meta.width > 0 && in.meta.width <= 8) ? in.meta.width * 8 : 64;
            const bool is_neg = in.meta.cmp == uint8_t(checked::Op::Neg);
            Label ok = e.alloc_label();
            if (in.src1 != 0) load_int_vreg(in.src1);
            sext_rax(bits);
            if (is_neg) {
                mov_imm64(Reg::r11, bits >= 64 ? INT64_MIN : -(int64_t(1) << (bits - 1)));
                e.cmp_reg_reg(Reg::rax, Reg::r11);
                e.jcc(Cond::ne, ok);
                const TrapOps nops{Reg::rax, true, Reg::rax, 0, TrapOpMode::Single};
                emit_trap(int(TrapReason::IntegerOverflow), "signed integer overflow", &nops);
            } else {
                if (in.src2 == 0) {
                    mov_imm64(Reg::rcx, in.imm.i);
                } else {
                    e.push(Reg::rax);
                    load_int_vreg(in.src2);
                    e.mov_reg_reg(Reg::rcx, Reg::rax);
                    e.pop(Reg::rax);
                }
                sext_rcx(bits);
                switch (checked::Op(in.meta.cmp)) {
                    case checked::Op::Sub: e.sub_reg_reg(Reg::rax, Reg::rcx); break;
                    case checked::Op::Mul: e.imul_reg_reg(Reg::rax, Reg::rcx); break;
                    default:               e.add_reg_reg(Reg::rax, Reg::rcx); break;
                }
                if (bits >= 64) {
                    e.jcc(Cond::no, ok);
                } else {
                    e.mov_reg_reg(Reg::r11, Reg::rax);
                    e.byte(0x49); e.byte(0xC1); e.byte(0xE3); e.byte(uint8_t(64 - bits)); // shl r11, 64-bits
                    e.byte(0x49); e.byte(0xC1); e.byte(0xFB); e.byte(uint8_t(64 - bits)); // sar r11, 64-bits
                    e.cmp_reg_reg(Reg::r11, Reg::rax);
                    e.jcc(Cond::e, ok);
                }
                if (dbg) {
                    e.push(Reg::rcx);
                    rax_vreg = 0;
                    if (in.src1 != 0) load_int_vreg(in.src1);
                    sext_rax(bits);
                    e.pop(Reg::rcx);
                    const TrapOps oops{Reg::rax, false, Reg::rcx, 0, TrapOpMode::Pair};
                    emit_trap(int(TrapReason::IntegerOverflow), "signed integer overflow", &oops);
                } else {
                    emit_trap(int(TrapReason::IntegerOverflow), "signed integer overflow");
                }
            }
            e.bind(ok);
            rax_vreg = 0;
            break;
        }
        case ThinOp::MakeSlice: {
            // materialize slice {rax=ptr, rdx=len} from a backing array.
            //   LOCAL fixed array: ptr = lea rax, [rbp + meta.frame_off]
            //   GLOBAL fixed array: ptr = globals_base + meta.addend
            //     (the lowerer sets meta.base_kind = GlobalsBase +
            //      meta.addend = global_offset for a global-array ViewExpr;
            //      without this check MakeSlice always used the frame-relative
            //      lea, so g[..] pointed at a stack slot instead of the global —
            //      the C3 defect. Mirrors the IndexAddr GlobalsBase path above.)
            if (in.meta.base_kind == AbsFixup::GlobalsBase) {
                e.mov_reg_imm64_external(Reg::r11, AbsFixup::GlobalsBase);
                if (in.meta.addend != 0) {
                    mov_imm64(Reg::rax, int64_t(int32_t(in.meta.addend)));
                    e.add_reg_reg(Reg::r11, Reg::rax);
                }
                e.mov_reg_reg(Reg::rax, Reg::r11);
            } else {
                check_backing_array(in);
                e.byte(0x48); e.byte(0x8D); e.byte(0x85); e.imm32(in.meta.frame_off); // lea rax, [rbp+frame_off]
            }
            mov_imm64(Reg::rdx, int64_t(in.meta.len));
            record_dst_rax(in.dst, in.meta.type);
            // meta.frame_off is the BACKING array, not a home for the slice
            // value: home {ptr, len} in the emitter-owned slot right away (the
            // ConstInt that defines the companion len VReg clobbers rax next).
            home_pair_dst(in.dst, in.meta.type, 0);
            break;
        }
        case ThinOp::StructLitInit: {
            // store src1 (field value) at [rbp + meta.frame_off + meta.field_off]
            const int32_t addr = field_place(in);
            const Type* ft = in.meta.type;
            if (ft && ft->is_float()) {
                load_float_vreg(in.src1);
                store_xmm0_to_rbp(e, addr, ft);
            } else if (ft && (ft->is_slice || ft->is_lambda)) {
                load_slice_vreg(in.src1);
                e.store_reg_mem(Reg::rbp, addr, Reg::rax);
                e.store_reg_mem(Reg::rbp, addr + 8, Reg::rdx);
            } else {
                load_int_vreg(in.src1);
                // store with the field's byte width
                int32_t w = value_bytes(ft, structs());
                if (w < 8) {
                    e.store_rax_elem(Reg::rbp, addr, w);
                } else {
                    store_rax_to_rbp(e, addr);
                }
            }
            break;
        }
        case ThinOp::ArrayLitInit: {
            // store src1 (element value) at [rbp + meta.frame_off + meta.field_off]
            const int32_t addr = field_place(in);
            const Type* et = in.meta.type;
            if (et && et->is_float()) {
                load_float_vreg(in.src1);
                store_xmm0_to_rbp(e, addr, et);
            } else if (et && (et->is_slice || et->is_lambda)) {
                load_slice_vreg(in.src1);
                e.store_reg_mem(Reg::rbp, addr, Reg::rax);
                e.store_reg_mem(Reg::rbp, addr + 8, Reg::rdx);
            } else {
                load_int_vreg(in.src1);
                int32_t w = value_bytes(et, structs());
                if (w < 8) {
                    e.store_rax_elem(Reg::rbp, addr, w);
                } else {
                    store_rax_to_rbp(e, addr);
                }
            }
            break;
        }

        // ── guards (safety) ──
        case ThinOp::DepthCheck:
            emit_depth_check();
            // DepthCheck clobbers rax (loads max_depth/depth_ptr into eax/rax).
            // Clear rax_vreg so a subsequent load_int_vreg does not take the
            // stale-rax shortcut (the value that was in rax is now lost).
            rax_vreg = 0;
            break;
        case ThinOp::BudgetCheck:
            emit_budget_check(int64_t(in.imm.i), "budget exceeded");
            break;
        case ThinOp::CallTargetGuard:
            // The guard validates the handle in rax. Only an operand-carrying
            // guard (src1 = the handle VReg) is meaningful: the legacy
            // operand-less form would validate whatever rax happens to hold
            // (after CSE/GVN removes the handle's reload, an unrelated value →
            // a spurious BadCallTarget on a valid call). It is redundant anyway:
            // emit_call ALWAYS re-guards the real CallIndirect src1 at the
            // dispatch site, so the operand-less form is a no-op here.
            if (in.src1 != 0) {
                load_int_vreg(in.src1);
                emit_call_target_guard(in.call_allowlist_base);
            }
            break;
        }
    }

    // ─── integer binary op (push/pop across rhs, matching the tree-walker) ───
    void emit_int_binop_operands(const ThinInstr& in, Reg out_reg, bool skip_pin) {
        const Type* ty = in.meta.type;
        const bool is_unsigned = in.meta.is_unsigned != 0;
        if (in.src2 == 0) {
            const int64_t imm = in.imm.i;
            const bool imm32 = imm >= INT32_MIN && imm <= INT32_MAX;
            const Reg lhs = resolve_int_operand(in.src1, out_reg, /*allow_rax_fwd=*/out_reg == Reg::rax);
            if (out_reg != lhs) e.mov_reg_reg(out_reg, lhs);
            switch (in.op) {
            case ThinOp::Add:
                if (imm == 0) break;
                if (imm32) emit_alu_reg_imm(out_reg, 0, int32_t(imm));
                else { mov_imm64(Reg::rcx, imm); e.add_reg_reg(out_reg, Reg::rcx); }
                break;
            case ThinOp::Sub:
                if (imm == 0) break;
                if (imm32) emit_alu_reg_imm(out_reg, 5, int32_t(imm));
                else { mov_imm64(Reg::rcx, imm); e.sub_reg_reg(out_reg, Reg::rcx); }
                break;
            case ThinOp::Mul:
                if (imm32) emit_imul_reg_imm(out_reg, int32_t(imm));
                else { mov_imm64(Reg::rcx, imm); e.imul_reg_reg(out_reg, Reg::rcx); }
                break;
            case ThinOp::And:
                if (imm32) emit_alu_reg_imm(out_reg, 4, int32_t(imm));
                else { mov_imm64(Reg::rcx, imm); emit_alu_reg_reg(ThinOp::And, out_reg, Reg::rcx); }
                break;
            case ThinOp::Or:
                if (imm == 0) break;
                if (imm32) emit_alu_reg_imm(out_reg, 1, int32_t(imm));
                else { mov_imm64(Reg::rcx, imm); emit_alu_reg_reg(ThinOp::Or, out_reg, Reg::rcx); }
                break;
            case ThinOp::Xor:
                if (imm == 0) break;
                if (imm32) emit_alu_reg_imm(out_reg, 6, int32_t(imm));
                else { mov_imm64(Reg::rcx, imm); emit_alu_reg_reg(ThinOp::Xor, out_reg, Reg::rcx); }
                break;
            case ThinOp::Shl:
                if (imm == 0) break;
                if (imm >= 1 && imm <= 63) emit_shift_reg_imm(out_reg, 4, uint8_t(imm));
                else { mov_imm64(Reg::rcx, imm); emit_shift_reg_cl(out_reg, 4); }
                break;
            case ThinOp::Shr:
                if (imm == 0) break;
                if (imm >= 1 && imm <= 63) emit_shift_reg_imm(out_reg, is_unsigned ? 5 : 7, uint8_t(imm));
                else { mov_imm64(Reg::rcx, imm); emit_shift_reg_cl(out_reg, is_unsigned ? 5 : 7); }
                break;
            default: break;
            }
        } else {
            const bool is_shift = in.op == ThinOp::Shl || in.op == ThinOp::Shr;
            // The left side is read first. out_reg may be the register the right
            // side lives in (`x = a + x` with x promoted): then the left side
            // goes through rax, and out_reg is written only when both are read.
            const Reg lhs_tmp = int_resident_reg(in.src2) == out_reg && !JIT_MUT(1) ? Reg::rax : out_reg;
            Reg lhs = resolve_int_operand(in.src1, lhs_tmp, /*allow_rax_fwd=*/lhs_tmp == Reg::rax);
            Reg rhs = resolve_int_operand(in.src2, Reg::rcx, /*allow_rax_fwd=*/out_reg != Reg::rax && lhs != Reg::rax);
            if (is_shift) {
                if (lhs == Reg::rcx) { e.mov_reg_reg(Reg::rax, lhs); lhs = Reg::rax; }
                if (rhs != Reg::rcx) e.mov_reg_reg(Reg::rcx, rhs);
                if (out_reg != lhs) e.mov_reg_reg(out_reg, lhs);
                emit_shift_reg_cl(out_reg, in.op == ThinOp::Shl ? 4 : (is_unsigned ? 5 : 7));
            } else if (out_reg == rhs && out_reg != lhs) {
                // Avoid clobbering rhs when moving lhs into out_reg.
                if (lhs != Reg::rax) e.mov_reg_reg(Reg::rax, lhs);
                emit_alu_reg_reg(in.op, Reg::rax, rhs);
                e.mov_reg_reg(out_reg, Reg::rax);
            } else {
                if (out_reg != lhs) e.mov_reg_reg(out_reg, lhs);
                emit_alu_reg_reg(in.op, out_reg, rhs);
            }
        }
        if (out_reg == Reg::rax) {
            normalize_rax(ty);
            record_dst_rax(in.dst, ty);
            if (!skip_pin) {
                pin_int_dst(in.dst, in.meta, ty);
                if (in.dst != 0) set_rax_fwd(in.dst, ty);
            }
        } else {
            normalize_reg(out_reg, ty);
            rax_vreg = 0;
        }
    }
    void emit_int_binop(const ThinInstr& in) {
        if (ctx.audio.operands) { emit_int_binop_operands(in, Reg::rax, /*skip_pin=*/false); return; }
        const Type* ty = in.meta.type;
        bool is_unsigned = in.meta.is_unsigned != 0;
        // materialize src1 (lhs) into rax
        load_int_vreg(in.src1);
        if (in.src2 == 0) {
            // immediate form: op rax, imm.i
            int64_t imm = in.imm.i;
            switch (in.op) {
            case ThinOp::Add:
                if (imm >= INT32_MIN && imm <= INT32_MAX) {
                    // add rax, imm32: REX.W 81 /0 id (but we don't have add_reg_imm32;
                    // use the raw bytes)
                    e.byte(0x48); e.byte(0x81); e.byte(0xC0); e.imm32(int32_t(imm));
                } else {
                    mov_imm64(Reg::rcx, imm);
                    e.add_reg_reg(Reg::rax, Reg::rcx);
                }
                break;
            case ThinOp::Sub:
                if (imm >= INT32_MIN && imm <= INT32_MAX) {
                    e.byte(0x48); e.byte(0x81); e.byte(0xE8); e.imm32(int32_t(imm)); // sub rax, imm32
                } else {
                    mov_imm64(Reg::rcx, imm);
                    e.sub_reg_reg(Reg::rax, Reg::rcx);
                }
                break;
            case ThinOp::Mul:
                mov_imm64(Reg::rcx, imm);
                e.imul_reg_reg(Reg::rax, Reg::rcx);
                break;
            case ThinOp::And:
                mov_imm64(Reg::rcx, imm);
                e.byte(0x48); e.byte(0x21); e.byte(0xC8); // and rax,rcx
                break;
            case ThinOp::Or:
                mov_imm64(Reg::rcx, imm);
                e.byte(0x48); e.byte(0x09); e.byte(0xC8); // or rax,rcx
                break;
            case ThinOp::Xor:
                mov_imm64(Reg::rcx, imm);
                e.byte(0x48); e.byte(0x31); e.byte(0xC8); // xor rax,rcx
                break;
            case ThinOp::Shl:
                if (imm >= 1 && imm <= 63) {
                    // shl rax, imm8: REX.W C1 /4 ib (4 bytes — the short form)
                    e.byte(0x48); e.byte(0xC1); e.byte(0xE0); e.byte(uint8_t(imm));
                } else {
                    mov_imm64(Reg::rcx, imm);
                    e.byte(0x48); e.byte(0xD3); e.byte(0xE0); // shl rax,cl
                }
                break;
            case ThinOp::Shr:
                if (imm >= 1 && imm <= 63) {
                    // shr/sar rax, imm8: REX.W C1 /5|/7 ib (4 bytes — the short form)
                    e.byte(0x48); e.byte(0xC1);
                    e.byte(is_unsigned ? 0xE8 : 0xF8);
                    e.byte(uint8_t(imm));
                } else {
                    mov_imm64(Reg::rcx, imm);
                    e.byte(0x48); e.byte(0xD3); e.byte(is_unsigned ? 0xE8 : 0xF8); // shr/sar rax,cl
                }
                break;
            default: break;
            }
        } else {
            // VReg form: push rax (lhs); load src2 (rhs); mov rcx; pop rax; op
            e.push(Reg::rax);
            load_int_vreg(in.src2);
            e.mov_reg_reg(Reg::rcx, Reg::rax);  // rcx = rhs
            e.pop(Reg::rax);                     // rax = lhs
            switch (in.op) {
            case ThinOp::Add: e.add_reg_reg(Reg::rax, Reg::rcx); break;
            case ThinOp::Sub: e.sub_reg_reg(Reg::rax, Reg::rcx); break;
            case ThinOp::Mul: e.imul_reg_reg(Reg::rax, Reg::rcx); break;
            case ThinOp::And: e.byte(0x48); e.byte(0x21); e.byte(0xC8); break; // and rax,rcx
            case ThinOp::Or:  e.byte(0x48); e.byte(0x09); e.byte(0xC8); break; // or rax,rcx
            case ThinOp::Xor: e.byte(0x48); e.byte(0x31); e.byte(0xC8); break; // xor rax,rcx
            case ThinOp::Shl: e.byte(0x48); e.byte(0xD3); e.byte(0xE0); break; // shl rax,cl
            case ThinOp::Shr: e.byte(0x48); e.byte(0xD3); e.byte(is_unsigned ? 0xE8 : 0xF8); break;
            default: break;
            }
        }
        normalize_rax(ty);
        record_dst_rax(in.dst, ty);
        pin_int_dst(in.dst, in.meta, ty);
    }

    // ─── integer div/mod (emit_integer_divmod with src materialization) ───
    void emit_int_divmod(const ThinInstr& in, bool want_mod) {
        bool is_unsigned = in.meta.is_unsigned != 0;
        // rax = dividend (src1), rcx = divisor (src2 or imm)
        load_int_vreg(in.src1);
        if (in.src2 == 0) {
            mov_imm64(Reg::rcx, in.imm.i);
        } else {
            // need to preserve rax (dividend) while loading src2 into rcx.
            // push rax; load src2; mov rcx, rax; pop rax.
            e.push(Reg::rax);
            load_int_vreg(in.src2);
            e.mov_reg_reg(Reg::rcx, Reg::rax);
            e.pop(Reg::rax);
        }
        emit_integer_divmod(want_mod, is_unsigned,
                            in.meta.type && in.meta.type->is_int() ? int_bits(in.meta.type) : 64);
        normalize_rax(in.meta.type);
        record_dst_rax(in.dst, in.meta.type);
        pin_int_dst(in.dst, in.meta, in.meta.type);
    }

    // ─── float binary op (sub rsp,8 / movsd + SSE op, matching the tree-walker) ───
    void emit_float_binop(const ThinInstr& in) {
        bool f64 = !in.meta.is_f32;
        if (ctx.audio.regs && in.op != ThinOp::FMod) {
            const Xmm target = ra_fp_in_reg(in.dst) ? ra_fp_reg(in.dst) : Xmm::xmm0;
            emit_fp_binop_operands(in, target, /*skip_pin=*/false);
            return;
        }
        // eval lhs (src1) -> xmm0; sub rsp,8; save xmm0; eval rhs (src2) -> xmm0; reload lhs to xmm1
        load_float_vreg(in.src1);
        e.sub_reg_imm32(Reg::rsp, 8);
        if (f64) e.movsd_mem_xmm(Reg::rsp, 0, Xmm::xmm0); else e.movss_mem_xmm(Reg::rsp, 0, Xmm::xmm0);
        if (in.src2 == 0) {
            // immediate float
            if (f64) {
                uint64_t bits; std::memcpy(&bits, &in.imm.f, 8);
                mov_imm64(Reg::rax, int64_t(bits));
                e.byte(0x66); e.byte(0x48); e.byte(0x0F); e.byte(0x6E); e.byte(0xC0); // movq xmm0,rax
            } else {
                float fv = float(in.imm.f); uint32_t bits; std::memcpy(&bits, &fv, 4);
                mov_imm64(Reg::rax, int64_t(int32_t(bits)));
                e.byte(0x66); e.byte(0x0F); e.byte(0x6E); e.byte(0xC0); // movd xmm0,eax
            }
        } else {
            load_float_vreg(in.src2);
        }
        if (f64) e.movsd_xmm_mem(Xmm::xmm1, Reg::rsp, 0); else e.movss_xmm_mem(Xmm::xmm1, Reg::rsp, 0);
        e.add_reg_imm32(Reg::rsp, 8);
        switch (in.op) {
        case ThinOp::FAdd:
            if (f64) e.addsd_xmm(Xmm::xmm0, Xmm::xmm1); else e.addss_xmm(Xmm::xmm0, Xmm::xmm1);
            break;
        case ThinOp::FMul:
            if (f64) e.mulsd_xmm(Xmm::xmm0, Xmm::xmm1); else e.mulss_xmm(Xmm::xmm0, Xmm::xmm1);
            break;
        case ThinOp::FSub:
            if (f64) { e.subsd_xmm(Xmm::xmm1, Xmm::xmm0); e.movsd_xmm_xmm(Xmm::xmm0, Xmm::xmm1); }
            else     { e.subss_xmm(Xmm::xmm1, Xmm::xmm0); e.movss_xmm_xmm(Xmm::xmm0, Xmm::xmm1); }
            break;
        case ThinOp::FDiv:
            if (f64) { e.divsd_xmm(Xmm::xmm1, Xmm::xmm0); e.movsd_xmm_xmm(Xmm::xmm0, Xmm::xmm1); }
            else     { e.divss_xmm(Xmm::xmm1, Xmm::xmm0); e.movss_xmm_xmm(Xmm::xmm0, Xmm::xmm1); }
            break;
        case ThinOp::FMod: {
            // float modulo (sema accepts `%` on same-type floats; ARM64 and the
            // WASM interpreter compute C fmod/fmodf). Call the host helper with
            // the dividend in xmm0 and the divisor in xmm1 (identical in Win64
            // and SysV for two FP args; the result returns in xmm0). Currently
            // xmm1 = lhs, xmm0 = rhs, so swap through xmm2 (volatile, unused).
            if (f64) {
                e.movsd_xmm_xmm(Xmm::xmm2, Xmm::xmm0);
                e.movsd_xmm_xmm(Xmm::xmm0, Xmm::xmm1);
                e.movsd_xmm_xmm(Xmm::xmm1, Xmm::xmm2);
            } else {
                e.movss_xmm_xmm(Xmm::xmm2, Xmm::xmm0);
                e.movss_xmm_xmm(Xmm::xmm0, Xmm::xmm1);
                e.movss_xmm_xmm(Xmm::xmm1, Xmm::xmm2);
            }
            if (is_sysv) {
                const int32_t call_frame = e.sysv_call_frame_size(0);
                if (call_frame > 0) e.sub_reg_imm32(Reg::rsp, call_frame);
                mov_imm64(Reg::r11, f64
                    ? host_address(ctx, reinterpret_cast<const void*>(&ember_thin_fmod_sysv_f64), "fmod_sysv_f64")
                    : host_address(ctx, reinterpret_cast<const void*>(&ember_thin_fmod_sysv_f32), "fmod_sysv_f32"));
                e.mov_eax_imm32(2);
                e.require_win64_call_alignment();
                e.call_reg(Reg::r11);
                if (call_frame > 0) e.add_reg_imm32(Reg::rsp, call_frame);
            } else {
                const int32_t call_frame = e.win64_call_frame_size(32);
                e.sub_reg_imm32(Reg::rsp, call_frame);
                mov_imm64(Reg::rax, f64
                    ? host_address(ctx, reinterpret_cast<const void*>(&ember_thin_fmod_f64), "fmod_f64")
                    : host_address(ctx, reinterpret_cast<const void*>(&ember_thin_fmod_f32), "fmod_f32"));
                e.require_win64_call_alignment();
                e.call_reg(Reg::rax);
                e.add_reg_imm32(Reg::rsp, call_frame);
            }
            if (non_serializable_reason.empty())
                non_serializable_reason = "float % calls a process-local fmod helper";
            rax_vreg = 0;
            break;
        }
        default: break;
        }
        record_dst_rax(in.dst, in.meta.type);
        pin_fp_dst(in.dst, in.meta, in.meta.type);
    }

    // ─── compare (cmp + setcc + movzx) ───
    // ─── audio.* helpers ───
    static bool is_int_binop(ThinOp op) {
        switch (op) {
        case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul:
        case ThinOp::And: case ThinOp::Or:  case ThinOp::Xor:
        case ThinOp::Shl: case ThinOp::Shr:
            return true;
        default: return false;
        }
    }
    // audio.direct: skip a single-use local scalar LoadFrame when no intervening
    // instruction in the same block can overwrite its slot.
    bool try_skip_direct_load(const ThinBlock& blk, size_t ii) {
        const ThinInstr& in = blk.instrs[ii];
        if (in.op != ThinOp::LoadFrame || in.src1 != 0 || in.dst == 0 || in.meta.frame_off == 0) return false;
        const Type* ty = in.meta.type;
        if (!ty || ty->is_slice || ty->is_lambda || ty->array_len != 0 || !ty->struct_name.empty() || ty->is_fn_handle)
            return false;
        if (!(ty->is_int() || ty->prim == Prim::Bool)) return false;
        if (ra_in_reg(in.dst) || is_emitter_slot(in.meta.frame_off)) return false;
        if (private_home.count(in.dst) || scalar_home_slot.count(in.dst)) return false;
        if (use_count(in.dst) != 1) return false;
        const bool promoted = ra_promoted_frame(in.meta.frame_off);
        auto uses_vreg = [](const ThinInstr& x, VReg v) {
            if (x.src1 == v || x.src2 == v) return true;
            if (x.op == ThinOp::CopyBytes && x.dst == v) return true;
            for (VReg a : x.args) if (a == v) return true;
            return false;
        };
        auto safe_intervening = [&](const ThinInstr& x) {
            if (promoted)
                return !(x.op == ThinOp::StoreFrame && x.src2 == 0 && x.meta.frame_off == in.meta.frame_off);
            switch (x.op) {
            case ThinOp::LoadFrame: case ThinOp::ConstInt: case ThinOp::ConstBool:
            case ThinOp::ConstFloat: case ThinOp::Move: case ThinOp::LoadGlobal:
            case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul:
            case ThinOp::And: case ThinOp::Or:  case ThinOp::Xor:
            case ThinOp::Shl: case ThinOp::Shr:
            case ThinOp::Neg: case ThinOp::Not: case ThinOp::BitNot:
            case ThinOp::Cmp: case ThinOp::Cast:
                return true;
            default:
                return false;
            }
        };
        bool found = false;
        for (size_t j = ii + 1; j < blk.instrs.size(); ++j) {
            const ThinInstr& nx = blk.instrs[j];
            if (uses_vreg(nx, in.dst)) { found = true; break; }
            if (!safe_intervening(nx)) return false;
        }
        if (!found) {
            if (blk.term.cond == in.dst || blk.term.ret == in.dst) found = true;
        }
        if (!found) return false;
        require_no_saved_reg_bytes(in.dst, in.meta.frame_off, home_value_bytes(ty), "load");
        vregs[in.dst].frame_off = in.meta.frame_off;
        vregs[in.dst].type = ty;
        return true;
    }
    // audio.regs (GA-PERF-04): skip a single-use local float LoadFrame when no
    // intervening instruction in the same block can overwrite its slot.
    bool try_skip_direct_fp_load(const ThinBlock& blk, size_t ii) {
        const ThinInstr& in = blk.instrs[ii];
        if (in.op != ThinOp::LoadFrame || in.src1 != 0 || in.dst == 0 ||
            in.meta.frame_off == 0 || in.meta.field_off != 0) return false;
        const Type* ty = in.meta.type;
        if (!ty || ty->is_slice || ty->is_lambda || ty->array_len != 0 ||
            !ty->struct_name.empty() || ty->is_fn_handle) return false;
        if (ty->prim != Prim::F32 && ty->prim != Prim::F64) return false;
        if (ra_fp_in_reg(in.dst) || is_emitter_slot(in.meta.frame_off)) return false;
        if (private_home.count(in.dst) || scalar_home_slot.count(in.dst)) return false;
        if (use_count(in.dst) != 1) return false;
        const bool promoted = ra_fp_promoted_frame(in.meta.frame_off);
        if (promoted && ra_fp_frame(in.meta.frame_off).is_f64 != (ty->prim == Prim::F64))
            return false;
        auto uses_vreg = [](const ThinInstr& x, VReg v) {
            if (x.src1 == v || x.src2 == v) return true;
            if (x.op == ThinOp::CopyBytes && x.dst == v) return true;
            for (VReg a : x.args) if (a == v) return true;
            return false;
        };
        auto safe_intervening = [&](const ThinInstr& x) {
            if (promoted)
                return !(x.op == ThinOp::StoreFrame && x.src2 == 0 && x.meta.field_off == 0 &&
                         x.meta.frame_off == in.meta.frame_off);
            switch (x.op) {
            case ThinOp::LoadFrame: case ThinOp::ConstInt: case ThinOp::ConstBool:
            case ThinOp::ConstFloat: case ThinOp::Move: case ThinOp::LoadGlobal:
            case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul:
            case ThinOp::And: case ThinOp::Or:  case ThinOp::Xor:
            case ThinOp::Shl: case ThinOp::Shr:
            case ThinOp::FAdd: case ThinOp::FSub: case ThinOp::FMul: case ThinOp::FDiv:
            case ThinOp::Neg: case ThinOp::Not: case ThinOp::BitNot:
            case ThinOp::Cmp: case ThinOp::Cast:
                return true;
            default:
                return false;
            }
        };
        bool found = false;
        for (size_t j = ii + 1; j < blk.instrs.size(); ++j) {
            const ThinInstr& nx = blk.instrs[j];
            if (uses_vreg(nx, in.dst)) { found = true; break; }
            if (!safe_intervening(nx)) return false;
        }
        if (!found) {
            if (blk.term.cond == in.dst || blk.term.ret == in.dst) found = true;
        }
        if (!found) return false;
        if (!promoted)
            require_no_saved_reg_bytes(in.dst, in.meta.frame_off, ty->prim == Prim::F32 ? 4 : 8, "float");
        vregs[in.dst].frame_off = in.meta.frame_off;
        vregs[in.dst].type = ty;
        return true;
    }
    // audio.regs (GA-PERF-04): fuse a single-use float binop directly into an
    // immediately following plain scalar float StoreFrame.
    bool try_fuse_fp_binop_store(const ThinInstr& in, const ThinInstr& st) {
        if (in.op != ThinOp::FAdd && in.op != ThinOp::FSub &&
            in.op != ThinOp::FMul && in.op != ThinOp::FDiv) return false;
        if (in.dst == 0 || use_count(in.dst) != 1) return false;
        if (st.op != ThinOp::StoreFrame || st.src1 != in.dst || st.src2 != 0 ||
            st.meta.field_off != 0 || st.meta.frame_off == 0) return false;
        if (private_home.count(in.dst) || scalar_home_slot.count(in.dst)) return false;
        const bool f64 = !in.meta.is_f32;
        const Type* sty = st.meta.type ? st.meta.type : in.meta.type;
        if (!sty || !sty->is_float() || (sty->prim == Prim::F64) != f64) return false;
        check_unwritten_home(in);
        if (ra_fp_promoted_frame(st.meta.frame_off)) {
            const auto fp = ra_fp_frame(st.meta.frame_off);
            if (fp.is_f64 != f64) return false;
            emit_fp_binop_operands(in, Xmm(fp.reg_id), /*skip_pin=*/true);
            xmm0_vreg = 0;
            return true;
        }
        emit_fp_binop_operands(in, Xmm::xmm0, /*skip_pin=*/true);
        store_xmm0_to_rbp(e, st.meta.frame_off, sty);
        xmm0_vreg = 0;
        return true;
    }
    // audio.operands / audio.direct: fuse a single-use 64-bit integer binop
    // directly into an immediately following scalar StoreFrame.
    bool try_fuse_int_binop_store(const ThinInstr& in, const ThinInstr& st) {
        if (!is_int_binop(in.op) || in.dst == 0 || use_count(in.dst) != 1) return false;
        if (st.op != ThinOp::StoreFrame || st.src1 != in.dst || st.src2 != 0 ||
            st.meta.field_off != 0 || st.meta.frame_off == 0) return false;
        if (private_home.count(in.dst) || scalar_home_slot.count(in.dst)) return false;
        const Type* ty = in.meta.type;
        const Type* sty = st.meta.type ? st.meta.type : ty;
        if (!ty || !sty || ty->is_float() || sty->is_float() || is_pair_type(ty) || is_pair_type(sty)) return false;
        if (needs_int_norm(ty) || needs_int_norm(sty)) return false;
        check_unwritten_home(in);
        if (ra_promoted_frame(st.meta.frame_off)) {
            const Reg dst_r = ra_frame_reg(st.meta.frame_off);
            if (in.op == ThinOp::Shl || in.op == ThinOp::Shr) {
                emit_int_binop_operands(in, Reg::rax, /*skip_pin=*/true);
                e.mov_reg_reg(dst_r, Reg::rax);
                rax_vreg = 0;
            } else {
                emit_int_binop_operands(in, dst_r, /*skip_pin=*/true);
            }
        } else {
            emit_int_binop_operands(in, Reg::rax, /*skip_pin=*/true);
            store_rax_to_rbp(e, st.meta.frame_off);
        }
        return true;
    }
    // audio.boolbr: fuse integer Cmp [+ ConstInt/ConstBool 0] + (Not | Cmp eq/ne 0) + Branch
    bool try_fuse_bool_branch(const ThinBlock& blk, size_t ii, uint32_t next_id) {
        const ThinInstr& p = blk.instrs[ii];
        const size_t n = blk.instrs.size();
        if (p.dst == 0 || use_count(p.dst) != 1) return false;
        if (p.meta.is_f32 != 0 || (p.meta.type && p.meta.type->is_float())) return false;
        bool invert = false;
        if (ii + 1 == n) {
            if (p.dst != blk.term.cond) return false;
        } else {
            const ThinInstr& f = blk.instrs[n - 1];
            if (f.dst == 0 || f.dst != blk.term.cond || use_count(f.dst) != 1 || f.src1 != p.dst) return false;
            VReg zero_vreg = 0;
            for (size_t k = ii + 1; k + 1 < n; ++k) {
                const ThinInstr& m = blk.instrs[k];
                if ((m.op == ThinOp::ConstInt || m.op == ThinOp::ConstBool) &&
                    m.imm.i == 0 && m.dst != 0 && m.dst != p.dst && m.dst == f.src2 && use_count(m.dst) == 1 &&
                    !private_home.count(m.dst) && !scalar_home_slot.count(m.dst) &&
                    !(m.meta.type && m.meta.type->is_float())) {
                    zero_vreg = m.dst;
                    continue;
                }
                return false;
            }
            if (f.op == ThinOp::Not) {
                invert = true;
            } else if (f.op == ThinOp::Cmp && (f.meta.cmp == 0 || f.meta.cmp == 1)) {
                if (f.meta.is_f32 != 0 || (f.meta.type && f.meta.type->is_float())) return false;
                if (f.src2 == 0) {
                    if (f.imm.i != 0) return false;
                } else {
                    if (zero_vreg == 0 || f.src2 != zero_vreg) return false;
                }
                invert = (f.meta.cmp == 0);
            } else {
                return false;
            }
        }
        for (size_t k = ii; k < n; ++k) check_unwritten_home(blk.instrs[k]);
        uint8_t cc = emit_int_cmp_flags(p);
        if (invert) cc ^= 1;
        emit_branch_cc(cc, blk.term, next_id);
        rax_vreg = 0; xmm0_vreg = 0;
        return true;
    }
    std::unordered_map<VReg, int> uses_;
    void compute_use_counts() {
        auto add = [&](VReg v) { if (v != 0) ++uses_[v]; };
        for (const auto& blk : thf.blocks) {
            for (const auto& in : blk.instrs) {
                add(in.src1); add(in.src2);
                for (VReg a : in.args) add(a);
                if (in.op == ThinOp::CopyBytes) add(in.dst);
            }
            add(blk.term.cond); add(blk.term.ret);
        }
    }
    int use_count(VReg v) const { auto it = uses_.find(v); return it == uses_.end() ? 0 : it->second; }

    NativeIntrinsic intrinsic_of(const ThinInstr& in) const {
        if (!ctx.audio.inline_samples || in.op != ThinOp::CallNative || !ctx.natives || in.meta.native_name.empty())
            return NativeIntrinsic::None;
        auto it = ctx.natives->find(in.meta.native_name);
        if (it == ctx.natives->end()) return NativeIntrinsic::None;
        const NativeIntrinsic k = it->second.intrinsic;
        if (k == NativeIntrinsic::None || is_math_intrinsic(k)) return NativeIntrinsic::None;   // the math ones are the ARM64 emitter's
        const bool store = k == NativeIntrinsic::AudioStoreF32 || k == NativeIntrinsic::AudioStoreF64;
        const bool f32 = k == NativeIntrinsic::AudioLoadF32 || k == NativeIntrinsic::AudioStoreF32;
        if (in.args.size() != (store ? 4u : 3u) || in.arg_types.size() != in.args.size()) return NativeIntrinsic::None;
        for (size_t i = 0; i < 3; ++i)
            if (!in.arg_types[i] || in.arg_types[i]->prim != Prim::I64 || !in.arg_types[i]->struct_name.empty()) return NativeIntrinsic::None;
        if (store) {
            const Type* vt = in.arg_types[3];
            if (!vt || vt->prim != (f32 ? Prim::F32 : Prim::F64)) return NativeIntrinsic::None;
        } else if (!in.ret_type || in.ret_type->prim != (f32 ? Prim::F32 : Prim::F64)) {
            return NativeIntrinsic::None;
        }
        return k;
    }

    // audio_load_sample / audio_store_sample (+_f64) inline, with the native's own guards (see emit_inline_sample in the
    // ARM64 emitter): a null context, wrong precision, channel or index out of range, or a missing buffer / channel pointer
    // gives 0 (load) or no store. Scratch: rax, rcx, rdx, r10 (none is a regalloc pool register).
    void emit_inline_sample(const ThinInstr& in, NativeIntrinsic k) {
        const bool store = k == NativeIntrinsic::AudioStoreF32 || k == NativeIntrinsic::AudioStoreF64;
        const bool f32 = k == NativeIntrinsic::AudioLoadF32 || k == NativeIntrinsic::AudioStoreF32;
        if (store) load_float_vreg(in.args[3]);                 // xmm0 = value
        load_int_vreg(in.args[2]); e.mov_reg_reg(Reg::rdx, Reg::rax);   // index
        load_int_vreg(in.args[1]); e.mov_reg_reg(Reg::rcx, Reg::rax);   // channel
        load_int_vreg(in.args[0]);                                       // context pointer
        Label skip = e.alloc_label(), done = e.alloc_label();
        e.cmp_reg_imm32(Reg::rax, 0);
        e.jcc(Cond::e, skip);
        e.load_reg_mem(Reg::r10, Reg::rax, int32_t(audio_abi::kSamplePrecision));
        e.cmp_reg_imm32(Reg::r10, f32 ? 32 : 64);
        e.jcc(Cond::ne, skip);
        e.load_reg_mem(Reg::r10, Reg::rax, int32_t(store ? audio_abi::kNumOutputChannels : audio_abi::kNumInputChannels));
        e.cmp_reg_reg(Reg::rcx, Reg::r10);
        e.jcc(Cond::ae, skip);
        e.load_reg_mem(Reg::r10, Reg::rax, int32_t(audio_abi::kBlockSize));
        e.cmp_reg_reg(Reg::rdx, Reg::r10);
        e.jcc(Cond::ae, skip);
        e.load_reg_mem(Reg::rax, Reg::rax, int32_t(store ? audio_abi::kOutputBufferPtr : audio_abi::kInputBufferPtr));
        e.cmp_reg_imm32(Reg::rax, 0);
        e.jcc(Cond::e, skip);
        e.lea_reg_mem_sib(Reg::rax, Reg::rax, Reg::rcx, 3);
        e.load_reg_mem(Reg::rax, Reg::rax, 0);                  // channels[channel]
        e.cmp_reg_imm32(Reg::rax, 0);
        e.jcc(Cond::e, skip);
        e.lea_reg_mem_sib(Reg::rax, Reg::rax, Reg::rdx, f32 ? 2 : 3);
        if (store) {
            if (f32) e.movss_mem_xmm(Reg::rax, 0, Xmm::xmm0); else e.movsd_mem_xmm(Reg::rax, 0, Xmm::xmm0);
            e.bind(skip);
        } else {
            if (f32) e.movss_xmm_mem(Xmm::xmm0, Reg::rax, 0); else e.movsd_xmm_mem(Xmm::xmm0, Reg::rax, 0);
            e.jmp(done);
            e.bind(skip);
            mov_imm64(Reg::rax, 0);
            e.byte(0x66); e.byte(0x48); e.byte(0x0F); e.byte(0x6E); e.byte(0xC0);   // movq xmm0, rax (0.0 in both widths)
            e.bind(done);
        }
        rax_vreg = 0;
        xmm0_vreg = 0;
        if (!store && in.dst != 0) {
            record_dst_rax(in.dst, in.ret_type);
            pin_fp_dst(in.dst, in.meta, in.ret_type);
        }
    }

    // The integer compare of `in`: sets the flags (lhs - rhs) and returns the x64 condition-code nibble for its predicate.
    uint8_t emit_int_cmp_flags(const ThinInstr& in) {
        bool is_unsigned = in.meta.is_unsigned != 0;
        uint8_t cmp_pred = in.meta.cmp;
        if (ctx.audio.operands) {
            const Reg lhs = resolve_int_operand(in.src1, Reg::rax, /*allow_rax_fwd=*/true);
            if (in.src2 == 0) {
                const int64_t imm = in.imm.i;
                if (imm >= INT32_MIN && imm <= INT32_MAX) {
                    emit_alu_reg_imm(lhs, 7 /*cmp*/, int32_t(imm));
                } else {
                    mov_imm64(Reg::rcx, imm);
                    e.cmp_reg_reg(lhs, Reg::rcx);
                }
            } else {
                const Reg rhs = resolve_int_operand(in.src2, Reg::rcx, /*allow_rax_fwd=*/lhs != Reg::rax);
                e.cmp_reg_reg(lhs, rhs);
            }
        } else {
            load_int_vreg(in.src1);
            if (in.src2 == 0) {
                // immediate
                int64_t imm = in.imm.i;
                if (imm >= INT32_MIN && imm <= INT32_MAX) {
                    e.cmp_reg_imm32(Reg::rax, int32_t(imm));
                } else {
                    // imm doesn't fit in int32: materialize into rcx, compare reg-reg
                    mov_imm64(Reg::rcx, imm);
                    e.cmp_reg_reg(Reg::rax, Reg::rcx);  // cmp lhs(rax), rhs(rcx)
                }
            } else {
                e.push(Reg::rax);
                load_int_vreg(in.src2);
                e.mov_reg_reg(Reg::rcx, Reg::rax);
                e.pop(Reg::rax);
                e.cmp_reg_reg(Reg::rax, Reg::rcx);  // cmp lhs(rax), rhs(rcx)
            }
        }
        uint8_t cc = 0;
        switch (cmp_pred) {
        case 0: cc = 0x4; break;  // Eq (sete)
        case 1: cc = 0x5; break;  // Neq (setne)
        case 2: cc = is_unsigned ? 0x2 : 0xC; break;  // Lt (setb/setl)
        case 3: cc = is_unsigned ? 0x6 : 0xE; break;  // Le (setbe/setle)
        case 4: cc = is_unsigned ? 0x7 : 0xF; break;  // Gt (seta/setg)
        case 5: cc = is_unsigned ? 0x3 : 0xD; break;  // Ge (setae/setge)
        }
        return cc;
    }

    void emit_cmp(const ThinInstr& in) {
        // result is bool (0/1). predicate in meta.cmp (0=Eq..5=Ge).
        const Type* ty = in.meta.type;  // the operand type (for signed/unsigned)
        bool is_float = (in.meta.is_f32 != 0) || (ty && ty->is_float());
        [[maybe_unused]] bool is_unsigned = in.meta.is_unsigned != 0;
        uint8_t cmp_pred = in.meta.cmp;  // 0=Eq,1=Neq,2=Lt,3=Le,4=Gt,5=Ge

        if (is_float) {
            bool f64 = !in.meta.is_f32;
            const bool swap = (cmp_pred == 2 || cmp_pred == 3);
            if (ctx.audio.regs) {
                Xmm lhs = resolve_fp_operand(in.src1, Xmm::xmm1, f64);
                Xmm rhs = Xmm::xmm0;
                if (in.src2 == 0) load_fp_imm(Xmm::xmm0, f64, in.imm.f);
                else              rhs = resolve_fp_operand(in.src2, Xmm::xmm0, f64);
                if (swap) {
                    if (f64) e.ucomisd_xmm(rhs, lhs); else e.ucomiss_xmm(rhs, lhs);
                } else {
                    if (f64) e.ucomisd_xmm(lhs, rhs); else e.ucomiss_xmm(lhs, rhs);
                }
                xmm0_vreg = 0;
            } else {
                load_float_vreg(in.src1);
                e.sub_reg_imm32(Reg::rsp, 8);
                if (f64) e.movsd_mem_xmm(Reg::rsp, 0, Xmm::xmm0); else e.movss_mem_xmm(Reg::rsp, 0, Xmm::xmm0);
                if (in.src2 == 0) {
                    if (f64) {
                        uint64_t bits; std::memcpy(&bits, &in.imm.f, 8);
                        mov_imm64(Reg::rax, int64_t(bits));
                        e.byte(0x66); e.byte(0x48); e.byte(0x0F); e.byte(0x6E); e.byte(0xC0);
                    } else {
                        float fv = float(in.imm.f); uint32_t bits; std::memcpy(&bits, &fv, 4);
                        mov_imm64(Reg::rax, int64_t(int32_t(bits)));
                        e.byte(0x66); e.byte(0x0F); e.byte(0x6E); e.byte(0xC0);
                    }
                } else {
                    load_float_vreg(in.src2);
                }
                if (f64) e.movsd_xmm_mem(Xmm::xmm1, Reg::rsp, 0); else e.movss_xmm_mem(Xmm::xmm1, Reg::rsp, 0);
                e.add_reg_imm32(Reg::rsp, 8);
                // IEEE-754 ordered semantics: an unordered compare (either operand
                // NaN) sets ZF=PF=CF=1, so a bare sete/setb/setbe would report NaN
                // as ==, <, <= and setne as NOT !=. Use only predicates that are
                // false when unordered (seta/setae after ordering the operands so
                // the wanted relation is "above"), and fold PF in for ==/!=.
                //   Lt: ucomi rhs, lhs; seta      Le: ucomi rhs, lhs; setae
                //   Gt: ucomi lhs, rhs; seta      Ge: ucomi lhs, rhs; setae
                //   Eq: ucomi lhs, rhs; sete al; setnp cl; and al, cl
                //   Ne: ucomi lhs, rhs; setne al; setp cl; or al, cl
                // rcx is a scratch here (the integer path clobbers it too; it is
                // not a regalloc pool register). xmm1 = lhs, xmm0 = rhs.
                if (swap) {
                    if (f64) e.ucomisd_xmm(Xmm::xmm0, Xmm::xmm1); else e.ucomiss_xmm(Xmm::xmm0, Xmm::xmm1);
                } else {
                    if (f64) e.ucomisd_xmm(Xmm::xmm1, Xmm::xmm0); else e.ucomiss_xmm(Xmm::xmm1, Xmm::xmm0);
                }
            }
            switch (cmp_pred) {
            case 0:  // Eq: ZF=1 && PF=0
                e.byte(0x0F); e.byte(0x94); e.byte(0xC0);   // sete al
                e.byte(0x0F); e.byte(0x9B); e.byte(0xC1);   // setnp cl
                e.byte(0x20); e.byte(0xC8);                 // and al, cl
                break;
            case 1:  // Neq: ZF=0 || PF=1
                e.byte(0x0F); e.byte(0x95); e.byte(0xC0);   // setne al
                e.byte(0x0F); e.byte(0x9A); e.byte(0xC1);   // setp cl
                e.byte(0x08); e.byte(0xC8);                 // or al, cl
                break;
            case 2: case 4:  // Lt (swapped) / Gt: seta (CF=0 && ZF=0)
                e.byte(0x0F); e.byte(0x97); e.byte(0xC0);
                break;
            case 3: case 5:  // Le (swapped) / Ge: setae (CF=0)
                e.byte(0x0F); e.byte(0x93); e.byte(0xC0);
                break;
            default:
                throw std::runtime_error("emit_x64: invalid float compare predicate");
            }
            e.byte(0x48); e.byte(0x0F); e.byte(0xB6); e.byte(0xC0);     // movzx rax,al
        } else {
            const uint8_t cc = emit_int_cmp_flags(in);
            e.byte(0x0F); e.byte(0x90 | cc); e.byte(0xC0);              // setcc al
            e.byte(0x48); e.byte(0x0F); e.byte(0xB6); e.byte(0xC0);     // movzx rax,al
        }
        // result is bool (no normalize needed; setcc+movzx yields 0/1)
        record_dst_int_result(in.dst, in.meta.type ? in.meta.type : &type_bool());
        pin_int_dst(in.dst, in.meta, in.meta.type ? in.meta.type : &type_bool());
    }

    // ─── short-circuit logical (LAnd / LOr) ───
    void emit_logical(const ThinInstr& in) {
        bool is_and = (in.op == ThinOp::LAnd);
        Label false_l = e.alloc_label(), end_l = e.alloc_label();
        load_int_vreg(in.src1);
        e.cmp_reg_imm32(Reg::rax, 0);
        if (is_and) e.jcc(Cond::e, false_l);   // LAnd: lhs false -> result false
        else        e.jcc(Cond::ne, end_l);    // LOr: lhs true -> result true
        load_int_vreg(in.src2);
        e.cmp_reg_imm32(Reg::rax, 0);
        e.jcc(Cond::ne, end_l);  // rhs true -> 1
        e.bind(false_l);
        mov_imm64(Reg::rax, 0);
        e.bind(end_l);
        // normalize: rax = (rax != 0) ? 1 : 0
        e.cmp_reg_imm32(Reg::rax, 0);
        Label done = e.alloc_label();
        mov_imm64(Reg::rax, 0); e.jcc(Cond::e, done);
        mov_imm64(Reg::rax, 1); e.bind(done);
        record_dst_int_result(in.dst, in.meta.type ? in.meta.type : &type_bool());
        pin_int_dst(in.dst, in.meta, in.meta.type ? in.meta.type : &type_bool());
    }

    // ─── cast (int<->int width, int<->float, f32<->f64) ───
    void emit_cast(const ThinInstr& in) {
        const Type* from = vreg_type(in.src1);
        const Type* to = in.meta.type;
        if (!from) from = in.meta.type;  // best-effort if src type unknown
        const bool plain_from_int = from && from->is_int() && !from->is_fn_handle && from->struct_name.empty();
        const bool plain_to_int = to && to->is_int() && !to->is_fn_handle && to->struct_name.empty();

        if (from && to && from->same(*to)) {
            // same-type: just move (a float travels through xmm0, not rax)
            if (to->is_float()) {
                load_float_vreg(in.src1);
                record_dst_rax(in.dst, to);
                pin_fp_dst(in.dst, in.meta, to);
                return;
            }
            load_int_vreg(in.src1);
            record_dst_rax(in.dst, to);
            pin_int_dst(in.dst, in.meta, to);
            return;
        }
        if (plain_from_int && plain_to_int) {
            load_int_vreg(in.src1);
            normalize_rax(to);
            record_dst_rax(in.dst, to);
            pin_int_dst(in.dst, in.meta, to);
            return;
        }
        if (from && to && from->is_float() && to->is_float()) {
            if (ra_fp_in_reg(in.dst)) {
                const bool from_f64 = (from->prim == Prim::F64);
                const Xmm src_r = resolve_fp_operand(in.src1, Xmm::xmm0, from_f64);
                const Xmm dst_r = ra_fp_reg(in.dst);
                emit_cvt_fp(from_f64, dst_r, src_r);
                VRegInfo info; info.type = to;
                vregs[in.dst] = info;
                xmm0_vreg = 0;
                return;
            }
            load_float_vreg(in.src1);
            if (from->prim == Prim::F32 && to->prim == Prim::F64)
                { e.byte(0xF3); e.byte(0x0F); e.byte(0x5A); e.byte(0xC0); } // cvtss2sd
            else if (from->prim == Prim::F64 && to->prim == Prim::F32)
                { e.byte(0xF2); e.byte(0x0F); e.byte(0x5A); e.byte(0xC0); } // cvtsd2ss
            record_dst_rax(in.dst, to);
            if (in.meta.frame_off != 0 && in.dst != 0) {
                store_xmm0_to_rbp(e, in.meta.frame_off, to);
                vregs[in.dst].frame_off = in.meta.frame_off;
            }
            return;
        }
        if (plain_from_int && to && to->is_float()) {
            load_int_vreg(in.src1);
            normalize_rax(from);
            x64conv::emit_i2f(e, from->is_uint() && int_bits(from) == 64, to->prim == Prim::F64);
            record_dst_rax(in.dst, to);
            pin_fp_dst(in.dst, in.meta, to);
            return;
        }
        if (from && from->is_float() && plain_to_int) {
            // D4: saturating at the target width, signed and unsigned; the one
            // shared sequence (x64_numconv_emit.hpp) also used by the tree-walker.
            load_float_vreg(in.src1);
            x64conv::emit_f2i_sat(e, from->prim == Prim::F64, int_bits(to), to->is_uint());
            record_dst_rax(in.dst, to);
            pin_int_dst(in.dst, in.meta, to);
            return;
        }
        // unknown cast: trap (mirrors the tree-walker's assert)
        emit_trap(int(TrapReason::IllegalInstruction), "internal: invalid cast reached emit");
    }

    // ─── call emission (all 4 call kinds share the arg-stash) ───
    void emit_call(const ThinInstr& in) {
        bool is_indirect = (in.op == ThinOp::CallIndirect);
        bool ret_struct = call_returns_struct_by_ptr(in.ret_type);

        // Decode the hidden dest for a struct-by-ptr return call. lower_call
        // encodes it as args[0]: either a vreg (hidden_dest_vreg != 0, with
        // arg_frame_offs[0] == -1 — a forward-return forwarding the incoming
        // hidden ptr, or a computed dest address) or a sentinel (args[0] == 0,
        // with arg_frame_offs[0] = the dest frame slot offset). We must NOT use
        // thf.frame.struct_ret_ptr_offset here — that is THIS function's own
        // incoming hidden ptr, which is only the right dest for a forward-
        // returning call (and that case is already encoded in args[0] as the
        // loaded-ptr vreg).
        VReg hidden_dest_vreg = 0;
        int32_t hidden_dest_off = 0;
        if (ret_struct) {
            VReg a0 = in.args.empty() ? 0 : in.args[0];
            int32_t afo0 = in.arg_frame_offs.empty() ? -1 : in.arg_frame_offs[0];
            if (a0 != 0 && afo0 == -1) {
                hidden_dest_vreg = a0;  // dest ptr is in this vreg
            } else {
                hidden_dest_off = afo0;  // dest is a frame slot
            }
        }

        // For indirect calls: materialize the target handle into rax + guard BEFORE the stash.
        // src1 = the handle VReg for CallIndirect.
        if (is_indirect) {
            load_int_vreg(in.src1);
            emit_call_target_guard(in.call_allowlist_base);
        }

        // Build operand layout (skip args[0] = hidden dest when ret_struct)
        std::vector<CallArg> ops = build_call_args(in, ret_struct);

        // Emit arg stash + ABI reg reload (handles sub rsp, stash, reg load, outgoing)
        emit_call_arg_stash(in, ops, ret_struct, hidden_dest_vreg, hidden_dest_off, is_indirect);

        // The actual call instruction
        switch (in.op) {
        case ThinOp::CallNative:
            emit_native_call(in);
            break;
        case ThinOp::CallScript:
            emit_script_call(in);
            break;
        case ThinOp::CallCrossModule:
            emit_cross_module_call(in);
            break;
        case ThinOp::CallIndirect:
            emit_indirect_call(in);
            break;
        default: break;
        }

        // add rsp, total (balance the sub rsp from the stash)
        if (last_call_total > 0) e.add_reg_imm32(Reg::rsp, last_call_total);

        // A native may have raised a pending trap or exhausted the budget: trap here, at the call site
        // (before the result is recorded), not at the next budget check. rax/rdx/xmm0/xmm1 survive.
        if (in.op == ThinOp::CallNative) emit_native_budget_recheck(in);

        // Any call clobbers rax / xmm0; reset the register tracking
        // so a subsequent load_int_vreg does not take the stale-rax shortcut.
        rax_vreg = 0;
        xmm0_vreg = 0;

        // Record the result
        if (ret_struct) {
            if (is_sysv && in.op == ThinOp::CallNative) {
                SysVRetClass rcls = classify_sysv_return(in.ret_type, structs());
                if (rcls.kind == SysVRetClass::Kind::DirectRegs) {
                    // Save GP return regs before load_int_vreg(hidden_dest_vreg)
                    // (which only clobbers rax; r8/r9/xmm0/xmm1 survive).
                    e.mov_reg_reg(Reg::r8, Reg::rax);
                    e.mov_reg_reg(Reg::r9, Reg::rdx);
                    Reg dest_base = Reg::rbp;
                    int32_t dest_off = hidden_dest_off;
                    if (hidden_dest_vreg != 0) {
                        load_int_vreg(hidden_dest_vreg);
                        e.mov_reg_reg(Reg::r11, Reg::rax);
                        dest_base = Reg::r11;
                        dest_off = 0;
                    }
                    for (const auto& s : rcls.slots) {
                        const int32_t off = dest_off + s.byte_offset;
                        if (s.kind == SysVSlot::Kind::GpReg) {
                            const Reg src_r = (s.reg_index == 0) ? Reg::r8 : Reg::r9;
                            if (s.byte_width == 8) {
                                e.store_reg_mem(dest_base, off, src_r);
                            } else {
                                e.mov_reg_reg(Reg::rax, src_r);
                                store_rax_bytes(dest_base, off, s.byte_width);
                            }
                        } else {
                            const Xmm src_x = (s.reg_index == 0) ? Xmm::xmm0 : Xmm::xmm1;
                            if (s.byte_width == 4) {
                                e.movss_mem_xmm(dest_base, off, src_x);
                            } else if (s.byte_width == 8) {
                                e.movsd_mem_xmm(dest_base, off, src_x);
                            } else {
                                const uint8_t xr = uint8_t(src_x);
                                e.byte(0x66);
                                e.byte(uint8_t(0x48 | ((xr & 8) ? 4 : 0)));
                                e.byte(0x0F); e.byte(0x7E);
                                e.byte(uint8_t(0xC0 | ((xr & 7) << 3))); // movq rax, xmmN
                                store_rax_bytes(dest_base, off, s.byte_width);
                            }
                        }
                    }
                    rax_vreg = 0;
                    xmm0_vreg = 0;
                }
            } else if (!is_sysv && native_struct_ret_in_rax(in)) {
                // Win64: a 1/2/4/8-byte aggregate result comes back in RAX (no
                // hidden pointer was passed): store exactly its bytes into the
                // destination the lowering allocated.
                const int32_t sz = registered_struct_size(in.ret_type);
                e.mov_reg_reg(Reg::r10, Reg::rax);
                if (hidden_dest_vreg != 0) {
                    load_int_vreg(hidden_dest_vreg);
                    e.mov_reg_reg(Reg::r11, Reg::rax);
                    e.mov_reg_reg(Reg::rax, Reg::r10);
                    store_rax_bytes(Reg::r11, 0, sz);
                } else {
                    e.mov_reg_reg(Reg::rax, Reg::r10);
                    store_rax_bytes(Reg::rbp, hidden_dest_off, sz);
                }
                rax_vreg = 0;
            }
        } else if (in.dst != 0) {
            // normalize narrow integer returns at the call boundary
            if (in.ret_type && in.ret_type->is_int()) normalize_rax(in.ret_type);
            record_dst_rax(in.dst, in.ret_type);
            if (in.ret_type && in.ret_type->is_float()) {
                pin_fp_dst(in.dst, in.meta, in.ret_type);
            } else if (in.ret_type && (in.ret_type->is_slice || in.ret_type->is_lambda)) {
                // pair result {rax, rdx}: home it immediately (K4). A slice
                // call's meta.frame_off is a lowering 16-byte home; a lambda
                // call's is used only when it is the lowering's rooted pair
                // home under gc_env (RC24), otherwise the emitter home.
                home_pair_dst(in.dst, in.ret_type,
                              (in.ret_type->is_slice || rooted_lambda_home(in, in.ret_type))
                                  ? in.meta.frame_off : 0);
            } else {
                // int/bool result: pin to regalloc home (register or frame slot)
                pin_int_dst(in.dst, in.meta, in.ret_type);
            }
        }
    }

    // ─── tail-call emission (the tailcall IR pass's counterpart) ───
    // Emit a marked tail CallScript as one tail-emission unit: marshal the
    // register-only arguments with the existing ABI stash machinery, balance
    // the temporary stash allocation, restore every regalloc-used callee-saved
    // register plus rbx, tear down rsp/rbp, and emit an indirect JMP to the
    // resolved CallScript dispatch target — with no CALL, no result spill, no
    // depth-leave, no RET, and no return-value normalization. The callee
    // returns directly to this function's caller.
    //
    // Eligibility (enforced by the pass) guarantees: a direct same-module
    // CallScript, a register-only argument ABI of at most four Win64 words
    // with no slice/lambda/struct/hidden-return/unknown/stack operands, and
    // compatible primitive scalar return types. So ret_struct is false, there
    // are no outgoing stack args, and the arg registers (rcx/rdx/r8/r9,
    // xmm0-xmm3) — all caller-saved/volatile — survive the callee-saved
    // restore and the rsp/rbp teardown. The resolved target (r11) also
    // survives: restoring rbx/rsi/rdi/r12/r13/r15 and `mov rsp, rbp; pop rbp`
    // do not touch r11.
    //
    // Keyed same-module dispatch: emit_call_arg_stash already ran
    // emit_keyed_resolve_thin, so r11 holds the resolved target → jmp_reg(r11).
    // Identity (non-keyed) dispatch: load the dispatch-table base into r11 and
    // jmp_mem(r11, slot*8) — the JMP form of emit_script_call's call_mem.
    void emit_tail_call(const ThinInstr& in) {
        const uint8_t body_parity = e.rsp_mod16();
        // Precise GC: unlink this frame's GcFrameRecord FIRST, exactly as
        // emit_epilogue does. The tail callee recreates the same rbp and keeps
        // its record at the same rbp offset, so a still-linked record would make
        // the callee's prologue store prev = head = &its own record (a self-loop
        // the collector spins on forever) and drop every outer frame's roots.
        // Unlinking before the arg stash keeps r10/r11 free (the keyed path
        // leaves the resolved target in r11) and is safe: tail-eligible args are
        // scalar-only and nothing between here and the JMP allocates.
        emit_gc_frame_record_epilogue();
        // The pass rejects aggregate returns (dst==0 / struct ret_type), so
        // ret_struct is always false here. Compute it defensively anyway.
        const bool ret_struct = call_returns_struct_by_ptr(in.ret_type);
        // Build the operand layout (no hidden dest since ret_struct is false).
        std::vector<CallArg> ops = build_call_args(in, ret_struct);
        // Marshal args: sub rsp, total; stash; load into ABI registers; (keyed
        // resolve → r11 = target when keyed_same_module()). No stack args are
        // possible (eligibility capped the ABI at four register words).
        emit_call_arg_stash(in, ops, ret_struct, /*hidden_dest_vreg=*/0,
                            /*hidden_dest_off=*/0, /*is_indirect=*/false);
        // Balance the temporary stash allocation (the JMP never returns, so the
        // matching add rsp must precede it). rsp is now back at the frame base.
        if (last_call_total > 0) e.add_reg_imm32(Reg::rsp, last_call_total);
        // The stash/resolve clobbered rax (and rcx/rdx/r8 for keyed); the args
        // now live in the ABI registers. Reset the result-register tracking so
        // no later materialization takes a stale-rax shortcut (there is no
        // later instruction — the JMP ends the block — but keep the tracker
        // consistent in case emit() extends the block in the future).
        rax_vreg = 0;
        xmm0_vreg = 0;
        // Restore every regalloc-used callee-saved register (mirrors
        // emit_epilogue, minus rbx which is restored next). These are saved at
        // rbp-relative offsets, so they must be read BEFORE `pop rbp`. None of
        // them (rbx/rsi/rdi/r12/r13/r15) is an argument register, so the args
        // in rcx/rdx/r8/r9/xmm0-xmm3 survive.
        if (ra && ra->enabled) {
            for (size_t i = 0; i < ra->used_reg_ids.size(); ++i) {
                Reg r = Reg(ra->used_reg_ids[i]);
                if (r == Reg::rbx) continue;  // restored below
                e.load_reg_mem(r, Reg::rbp, ra->save_offsets[i]);
            }
        }
        // Restore rbx (when saved by the prologue at rbx_save_offset).
        if (need_rbx_save())
            e.load_reg_mem(Reg::rbx, Reg::rbp, thf.frame.rbx_save_offset);
        // Tear down the frame: mov rsp, rbp ; pop rbp. The callee now sees the
        // return address (this function's caller's return address) on top of
        // the stack — exactly the layout a normal RET would have left, so the
        // callee's prologue/epilogue behave as if it were CALLed.
        e.mov_reg_reg(Reg::rsp, Reg::rbp);
        e.pop(Reg::rbp);
        // Resolve the CallScript dispatch target and JMP (no CALL, no RET).
        if (keyed_same_module()) {
            // r11 already holds the resolved target (emit_call_arg_stash ran
            // emit_keyed_resolve_thin before arg placement).
            e.jmp_reg(Reg::r11);
        } else {
            // Identity dispatch: load the table base and jmp [r11 + slot*8].
            // This is the JMP form of emit_script_call's call_mem — same
            // mov_reg_imm64_external(DispatchTableBase) preamble, jmp_mem
            // instead of call_mem.
            e.mov_reg_imm64_external(Reg::r11, AbsFixup::DispatchTableBase);
            e.jmp_mem(Reg::r11, int32_t(in.meta.slot) * 8);
        }
        restore_parity_after_transfer(body_parity);
    }
};

} // anon namespace

CompiledFn emit_x64(const ThinFunction& thf, const CodeGenCtx& ctx) {
    EmitCtx ec(thf, ctx);
    return ec.emit();
}

} // namespace ember
