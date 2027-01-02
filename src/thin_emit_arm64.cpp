// thin_emit_arm64.cpp — Phase 4 (plan_MACOS_ARM64.md): the ThinFunction ->
// AArch64 (ARM64) emit pass.
//
// emit_arm64(thf, ctx) consumes a lowered ThinFunction and emits ARM64 bytes
// whose JIT'd EXECUTION is value-equivalent to emit_x64 for the supported
// subset. See thin_emit.hpp for the contract + thin_ir.hpp for the IR.
//
// ARM64 JIT ABI CONTRACT (the emit + the host thunks agree):
//   • The host thunk installs x19 = context_t* and calls the entry with the
//     first script arg in x0 (AAPCS64). The entry is a standard AAPCS64 fn:
//     int/ptr args in x0-x7, float args in v0-v7, return in x0 (int/ptr) / v0
//     (float).
//   • x19 = context_t* (callee-saved; the r14 role on Win64). Reserved — do NOT
//     use as scratch. NEVER use x18 (Apple platform register).
//   • Frame pointer = x29 (FP); link register = x30 (LR). Frame plan offsets
//     are ABSOLUTE frame-pointer-NEGATIVE offsets (same semantics as rbp-
//     negative on x86) — used verbatim with ldur/stur.
//   • Scratch (caller-saved): x9, x10, x11, x12 (+ x0-x8). x9/x10 are the
//     primary scratch pair (the rax/rcx roles).
//   • "rbx role" (callee-saved temp): x20. Saved in the prologue to
//     thf.frame.rbx_save_offset (=-8), restored in the epilogue.
//
// STAGE 3 REGALLOC: when thf.ra.enabled, emit_arm64 consumes the AAPCS64
// callee-saved register assignments (x20..x24 catch-saved in catch_bufs[0]
// [48..79], plus x25..x28 for leaf functions; x19=ctx avoided, x20 already
// saved at rbx_save_offset) and promoted scalar frame slots (frame_reg_map).
// When thf.ra.enabled == false, emit_arm64 uses the all-frame-slot path.
// Every VReg materializes from its frame slot to x9 (int) / v0 (float); every
// def computes the result in x9 / v0 then stores to the dst frame slot. Scalar
// frame slots are 8 bytes (mirrors emit_x64: store_rax_to_rbp is an 8-byte
// store; narrow ints are normalized in the register via lsl+asr/lsr, then
// stored as 8 bytes, and loaded as 8 bytes + normalized). Narrow PARAM spills
// store the full 8-byte arg reg (upper bits may be garbage); the use-site
// normalize fixes them — exactly as emit_x64's spill_word + normalize_rax.
//
// Unsupported ThinOp variants (float, slice, struct-by-value, try/catch, obf,
// indirect/cross-module calls) throw std::runtime_error("emit_arm64: <op> not
// yet supported") — NEVER silently miscompile.

#include "thin_emit.hpp"
#include "call_layout.hpp"
#include "codegen.hpp"    // CodeGenCtx
#include "engine.hpp"     // CompiledFn, CompiledNativeBinding
#include "context.hpp"    // TrapReason, context_offsets
#include "arm64_emitter.hpp"
#include "thin_ir.hpp"
#include "checked_arith.hpp"
#include "audio_abi.hpp"
#include "ast.hpp"
#include "aapcs64_classify.hpp"   // classify_aapcs64_arg / classify_aapcs64_return

#include <cassert>
#include <cstring>
#include <cmath>      // std::fmod, std::fmodf (FMod host-native call)
#include <algorithm>
#include <array>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include "load_timing.hpp"
#include <stdexcept>
#include <memory>
#include "trap_detail_intern.hpp"  // intern_native_budget_detail
#include "trap_locs.hpp"  // GA-DIAG-04: FnDebugLocs, debug_trap_capture_fn
#include <string>
#include <cstdio>     // tmp debug dump
#include <cstdlib>    // getenv (tmp debug dump)

// Deliberate faults for the control of tests/emit_places_test.cpp, compiled in only for emit_places_test_mut: each leaves out one of the checks that
// a stack place lies inside the frame (1 a load that makes no code, 2 a constant made at its use, 3 a value kept in a register, 4 a field address,
// 5 the base of a local array, 6 the array behind a slice, 7 a compare fused with its branch, 8 a bool fused with its branch, 9 an access through a
// field address, 10 a store of 8 bytes checked as 4, 11 the payload a catch saves, 12 a struct argument's place).
#ifdef EMBER_ARM64_PLACE_FAULTS
namespace ember { int g_arm64_place_fault = 0; }
#define PLACE_FAULT(n) (::ember::g_arm64_place_fault == (n))
#else
#define PLACE_FAULT(n) false
#endif

namespace ember {

namespace {

// ─── helpers (mirrors of thin_emit.cpp's file-scope helpers) ───

static int int_bits(const Type* t) {
    if (!t) return 64;
    switch (t->prim) {
    case Prim::Bool: case Prim::I8: case Prim::U8: return 8;
    case Prim::I16: case Prim::U16: return 16;
    case Prim::I32: case Prim::U32: return 32;
    default: return 64;
    }
}

// A by-value struct type is always Prim::Void + a struct name (sema's
// resolve_type / bind_struct / StructLit); an opaque host handle such as
// `string` is Prim::I64 with a struct_name. Classify by BOTH (mirrors sema's
// is_registered_struct, F32/TC5) so a handle type can never take the
// by-value struct layout / calling convention because a layout of the same
// name exists - also for .em-deserialized IR, whose types the loader builds.
static bool is_byvalue_struct_type(const Type* t) {
    return t && t->prim == Prim::Void && !t->struct_name.empty() && !t->is_slice &&
           !t->is_lambda && !t->is_fn_handle && t->array_len == 0;
}
static bool is_registered_struct(const Type* t, const StructLayoutTable* structs) {
    return is_byvalue_struct_type(t) && structs && structs->count(t->struct_name) != 0;
}

// Byte size of a value type (mirrors codegen.cpp's value_bytes). Used for
// narrow element stores/loads + struct-by-value copy widths.
static int32_t value_bytes(const Type* t, const StructLayoutTable* structs) {
    if (!t) return 8;
    if (t->is_slice || t->is_lambda) return 16;
    if (t->array_len > 0)
        return int32_t(t->array_len) * value_bytes(t->elem.get(), structs);
    if (is_byvalue_struct_type(t) && structs) {
        auto it = structs->find(t->struct_name);
        if (it != structs->end()) return it->second.size;
    }
    switch (t->prim) {
    case Prim::Bool: case Prim::I8: case Prim::U8: return 1;
    case Prim::I16: case Prim::U16: return 2;
    case Prim::I32: case Prim::U32: case Prim::F32: return 4;
    default: return 8;
    }
}

// AAPCS64 argument registers. GP args -> x0-x7 and FP args -> v0-v7 are
// INDEPENDENT streams (a float arg does NOT consume a GP slot). Slice = 2 GP
// words (consecutive x regs). Arguments past x7 / v7 go on the stack
// (GA-PLAT-01, classify_aapcs64_arg with an Aapcs64State).
static const XReg kGpArgRegs[8] = {
    XReg::x0, XReg::x1, XReg::x2, XReg::x3,
    XReg::x4, XReg::x5, XReg::x6, XReg::x7,
};
static const ArmVReg kFpArgRegs[8] = {
    ArmVReg::v0, ArmVReg::v1, ArmVReg::v2, ArmVReg::v3,
    ArmVReg::v4, ArmVReg::v5, ArmVReg::v6, ArmVReg::v7,
};

// A table keyed by a small unsigned id (a VReg, or a frame offset): a plain array while the ids stay near the size of the function (no hashing,
// no node allocation) and a hash table for ids far out (hand-made or hostile IR with sparse numbers), so the cost of such IR is what it always
// was. The arrays live in one pool per thread and per Tag and are emptied by a generation number (an entry is live when its stamp is the
// table's), so making a table for the next function costs nothing: no allocation, no clearing. Addresses of entries stay valid: the array never
// grows while a table uses it. Each table of one emission has a Tag of its own. Not an ordered container: nothing iterates it.
template <class T, int Tag>
class VTab {
public:
    struct E { T second; uint32_t gen; };
    VTab() = default;
    explicit VTab(uint32_t dense_n) { init(dense_n); }
    VTab(const VTab&) = delete;
    VTab& operator=(const VTab&) = delete;
    void init(uint32_t dense_n) {
        sp_.clear();
        n_ = 0;
        dn_ = dense_n;
        if (dense_n == 0) { d_ = nullptr; return; }
        if (dense_n <= kPoolMax) {
            Pool& p = pool();
            if (p.v.size() < dense_n) p.v.resize(dense_n);   // new entries are value-initialised: stamp 0, never live
            if (++p.cur == 0) {   // the stamp wrapped: forget every old stamp
                for (E& e : p.v) e.gen = 0;
                p.cur = 1;
            }
            d_ = p.v.data();
            cur_ = p.cur;
        } else {   // a function too large to keep an array for
            own_.assign(dense_n, E());
            d_ = own_.data();
            cur_ = 1;
        }
    }
    const E* find(uint32_t k) const {
        if (k < dn_) return d_[k].gen == cur_ ? &d_[k] : nullptr;
        if (sp_.empty()) return nullptr;
        auto it = sp_.find(k);
        return it != sp_.end() ? &it->second : nullptr;
    }
    E* find(uint32_t k) { return const_cast<E*>(static_cast<const VTab*>(this)->find(k)); }
    static const E* end() { return nullptr; }
    size_t count(uint32_t k) const { return find(k) ? 1 : 0; }
    bool empty() const { return n_ == 0; }
    T& operator[](uint32_t k) {
        if (k < dn_) {
            E& e = d_[k];
            if (e.gen != cur_) { e.gen = cur_; e.second = T{}; ++n_; }
            return e.second;
        }
        auto r = sp_.try_emplace(k);
        if (r.second) { r.first->second.gen = 1; r.first->second.second = T{}; ++n_; }
        return r.first->second.second;
    }
    void reset(uint32_t k) {   // as if never set
        if (k < dn_) { if (d_[k].gen == cur_) { d_[k].gen = 0; --n_; } return; }
        if (sp_.erase(k)) --n_;
    }
private:
    static constexpr uint32_t kPoolMax = 1u << 18;
    struct Pool { std::vector<E> v; uint32_t cur = 0; };
    static Pool& pool() { static thread_local Pool p; return p; }
    E* d_ = nullptr;
    uint32_t dn_ = 0, cur_ = 1;
    std::vector<E> own_;
    std::unordered_map<uint32_t, E> sp_;
    size_t n_ = 0;
};
// the tags: one per table that can be alive at the same time
enum VTabTag { kVtVregs, kVtExtHome, kVtPrivHome, kVtTempReg, kVtKonst, kVtDefCount, kVtUses, kVtSlotRefs, kVtDefsOf, kVtReadsTotal, kVtSpan, kVtReadsHere, kVtFrameUse, kVtStTypes };

// ─── the emit context ───
struct EmitCtx {
    Arm64Emitter e;
    const ThinFunction& thf;
    const CodeGenCtx& ctx;

    // GA-DIAG-04: the pc -> (line, col) table, only under --debug
    // (CodeGenCtx::debug_trap_locs); null keeps release output untouched.
    std::shared_ptr<FnDebugLocs> dbg;
    // Bounds-check / div / overflow / slice-range operands for the debug capture call.
    struct TrapOpsA64 {
        XReg idx; bool len_imm; XReg len; int64_t len_v;
        TrapOpMode mode = TrapOpMode::Pair;
        XReg op2 = XReg::x9;
    };

    // VReg -> storage info. Frame-only: every used VReg has a frame slot
    // (frame_off != 0). The "live in x9" track is a best-effort fallback for
    // VRegs the lowering left in x9 without a frame slot (rare; a well-formed
    // lowering frame-backs every live value).
    struct VRegInfo {
        int32_t frame_off = 0;   // 0 = not frame-backed
        const Type* type = nullptr;
        int8_t reg = -1;         // audio.regs: the spare register that holds the value (x4-x7, x16, x17, or d17-d31 for a float); -1 = none
        int32_t place = 0;       // a FieldAddr: the value is the address x29 + place (0: not such a value)
    };
    VTab<VRegInfo, kVtVregs> vregs;
    VReg x9_vreg = 0;    // which VReg's int value is currently in x9 (0 = unknown)
    VReg v0_vreg = 0;    // which VReg's float value is currently in v0 (0 = unknown)
    // Register-residency soundness: x9_vreg / v0_vreg may only survive past
    // the instruction that DEFINED them into x9 / v0. emit_instr() clears the
    // flags before each instruction and drops the residency claim afterwards
    // unless this instruction recorded a dst there (record_dst_* / pin_*_dst).
    // Any helper that used x9/v0 as a scratch (budget/depth checks, float
    // immediates, libc calls, ...) therefore can never leave a stale claim.
    bool x9_def_this_instr = false;
    bool v0_def_this_instr = false;
    // Emitter-allocated 16-byte homes for slice/lambda results the lowering
    // left without a frame slot (MakeSlice — whose meta.frame_off is the
    // BACKING array, not a result slot — and slice-returning calls /
    // computed loads / global loads with meta.frame_off == 0). Allocated BELOW
    // the lowering's frame (offsets < -thf.frame.frame_size) by plan_frame()
    // before the prologue, so every defined slice VReg is frame-backed and
    // load_slice_vreg_into never has to trust {x0,x1} (K4).
    VTab<int32_t, kVtExtHome> ext_slice_home;   // (also 8-byte homes for scalars, see plan_frame)
    // Private 8/16-byte homes (F121) for values whose natural home slot is
    // overwritten while they are live — see plan_frame().
    VTab<int32_t, kVtPrivHome> private_home;
    int32_t frame_total = 0;   // thf.frame.frame_size + emitter extension (round16)
    int32_t out_area_bytes = 0; // GA-PLAT-01: outgoing call area at the frame bottom (in frame_total)

    std::vector<Label> block_labels;

    // pending native bindings (for CompiledNativeBinding + JIT-time ptr fill)
    struct PendingNative {
        CompiledNativeBinding binding;
        void* target = nullptr;
    };
    std::vector<PendingNative> pending_natives;

    std::string non_serializable_reason;

    // Precise GC: the compile-time GcFrameMap built from
    // thf.frame.gc_ptr_frame_offs; its ADDRESS is baked into the prologue's
    // frame-record link. The prologue links a GcFrameRecord (in the frame's
    // reserved 24-byte region) onto context_t::gc_frame_head; the epilogue
    // unlinks it. gc_rec_off / gc_rec_base_off / gc_rec_map_off are the
    // x29-relative field offsets (from thf.frame). Mirrors emit_x64
    // (thin_emit.cpp:155-165, 687-727).
    std::shared_ptr<gc::GcFrameMap> gc_map;
    bool gc_active() const { return ctx.use_gc_env; }
    const RegAllocResult* ra = nullptr;  // Stage 3: linear-scan regalloc (&thf.ra)

    EmitCtx(const ThinFunction& f, const CodeGenCtx& c) : thf(f), ctx(c), ra(&f.ra) {
        if (c.debug_trap_locs) {
            dbg = std::make_shared<FnDebugLocs>();
            dbg->fn = f.report_name();
            dbg->smap = c.debug_source_map;
        }
    }

    const StructLayoutTable* structs() const { return ctx.structs; }

    static bool is_arm64_pool_reg(int32_t rid) {
        return rid >= int32_t(XReg::x20) && rid <= int32_t(XReg::x28);
    }
    bool is_emitter_slot(int32_t off) const {
        return off < 0 && -int64_t(off) > int64_t(thf.frame.frame_size);
    }
    const RegAllocResult::Assign* ra_get(VReg v) const {
        if (!ra || !ra->enabled || v == 0) return nullptr;
        auto it = ra->map.find(v);
        return it != ra->map.end() ? &it->second : nullptr;
    }
    bool ra_in_reg(VReg v) const {
        const auto* a = ra_get(v);
        return a && a->in_reg;
    }
    XReg ra_reg(VReg v) const {
        const auto* a = ra_get(v);
        return (a && a->in_reg) ? XReg(a->reg_id) : XReg::x9;
    }
    int32_t ra_frame_off(VReg v) const {
        const auto* a = ra_get(v);
        return (a && !a->in_reg) ? a->frame_off : 0;
    }
    bool ra_promoted_frame(int32_t off) const {
        return ra && ra->enabled && !is_emitter_slot(off) &&
               ra->frame_reg_map.find(off) != ra->frame_reg_map.end();
    }
    XReg ra_frame_reg(int32_t off) const {
        auto it = ra->frame_reg_map.find(off);
        return it != ra->frame_reg_map.end() ? XReg(it->second) : XReg::x9;
    }
    void require_no_saved_reg_bytes(VReg v, int64_t off, int64_t span, const char* what) const {
        auto overlaps = [&](int64_t slot) { return off < slot + 8 && slot < off + span; };
        bool bad = off + span > 0 || overlaps(int64_t(thf.frame.rbx_save_offset));
        if (!bad && ra && ra->enabled) {
            for (int32_t s : ra->save_offsets) {
                if (overlaps(int64_t(s))) { bad = true; break; }
            }
        }
        if (!bad) return;
        throw std::runtime_error(
            std::string("emit_arm64: ") + what + " reload of vreg v" + std::to_string(v) +
            " in fn '" + thf.name + "' reads [x29" + std::to_string(off) + ", x29" +
            std::to_string(off + span) + "), which reaches a callee-saved register's save slot "
            "or the saved x29/x30 pair");
    }

    // Stage B rebind: resolve a CallNative target by name from ctx.natives.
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

    // ─── frame access helpers (x29 = FP; offsets are negative) ───
    // ldur/stur cover [-256, 255]. Frame offsets can be more negative; for
    // out-of-range offsets, materialize the slot address in x10 (sub_reg_imm
    // if the magnitude fits 12 bits, else mov_reg_imm64 + sub_reg) and use a
    // zero-offset scaled ldr/str. x10 is the secondary scratch — safe to
    // clobber around a single frame access (callers reload values they need).
    //
    // Every x29-relative DATA access must stay inside this function's
    // allocated frame [x29 - frame_total, x29): [x29+0]/[x29+8] hold the
    // saved x29/x30 (a write there is a return-address overwrite) and
    // anything above is the caller's frame; below x29 - frame_total is
    // unallocated stack. The loader validates loaded IR spans, but the
    // emitter must not trust IR it is handed (JIT / pass / mutation bugs):
    // fail the compile instead (RC23 defence in depth). The full span is
    // checked, not just the base: an 8-byte store at -1 reaches [x29+0].
    // (The prologue/epilogue's own x20 save slot is written directly, not
    // through these helpers, but plan_frame grows frame_total to cover it
    // and the prologue/epilogue check its span here too: R2-1 / RC51.)
    // The x20 save slot itself lies INSIDE [-frame_total, 0), so this check
    // does not keep data accesses off it. For loaded IR that is the
    // loader's job (validate_thin_function rejects any modelled frame
    // access overlapping [rbx_save_offset, +8), RC51 / RX2(b), round 3), and
    // the Darwin host->JIT thunks restore the host's x20 regardless (RX3).
    // An instruction that only MAKES an address of the frame (FieldAddr, the
    // base of a local array in IndexAddr, the backing array of a local
    // MakeSlice) is checked where it makes it, at every level: nothing later
    // would be (RV10). Where a FieldAddr's address is then loaded, stored or
    // copied through, the place is still known and the whole access is checked
    // (check_place_access); an address computed from an index is guarded by the
    // BoundsCheck in front of it. What an address inside the frame may be used
    // for (the x20 save slot, another value's slot) is the question of the
    // memory check of loaded modules (thin_ir_memory.cpp), not of this one.
    void check_frame_span(int64_t off, int64_t span, const char* what) const {
        if (span < 0 || off >= 0 || off + span > 0 || off < -int64_t(frame_total))
            throw std::runtime_error(
                std::string("emit_arm64: ") + what + " frame access [x29" +
                std::to_string(off) + ", +" + std::to_string(span) + ") in fn '" + thf.name +
                "' is outside the allocated frame [-" + std::to_string(frame_total) + ", 0)");
    }
    // The place an instruction names by two numbers (a field of an aggregate), summed in 64 bits: a pair that wraps around 32 bits must
    // not pass as a place inside the frame.
    int32_t field_place(const ThinInstr& in, const char* what) const {
        const int64_t at = int64_t(in.meta.frame_off) + int64_t(in.meta.field_off);
        if (!PLACE_FAULT(4)) check_frame_span(at, 1, what);
        return int32_t(at);
    }
    // the place of element `i` of a local array (saturated: an index far out must not wrap back into the frame)
    static int64_t element_place(int32_t base, int64_t i, int32_t width) {
        const int64_t w = width > 1 ? width : 1, far = int64_t(1) << 40;
        if (i > far / w || i < -(far / w)) return i > 0 ? far : -far;
        return int64_t(base) + i * w;
    }
    // MakeSlice over a local array: `len` elements from frame_off on.
    void check_backing_array(const ThinInstr& in) const {
        const Type* t = in.meta.type;
        const Type* el = t && t->elem ? t->elem.get() : nullptr;
        const int64_t each = el ? std::max<int64_t>(value_bytes(el, structs()), 0) : 1;
        if (in.meta.len < 0) check_frame_span(in.meta.frame_off, -1, "the array behind a slice");   // no such length: refused
        check_frame_span(in.meta.frame_off, std::max<int64_t>(each * in.meta.len, 1), "the array behind a slice");
    }
    // An access of `span` bytes at [base + disp] where `base` is an address a FieldAddr made: as if the access named the place itself.
    void check_place_access(VReg base, int64_t disp, int64_t span, const char* what) const {
        const auto it = vregs.find(base);
        if (it != vregs.end() && it->second.place != 0 && !PLACE_FAULT(9)) check_frame_span(int64_t(it->second.place) + disp, span, what);
    }
    // The bytes a computed load or store moves for a value of type `ty` (meta.width for a whole number).
    static int64_t access_bytes(const Type* ty, int32_t width) {
        if (ty && ty->is_float()) return ty->prim == Prim::F32 ? 4 : 8;
        if (ty && (ty->is_slice || ty->is_lambda)) return 16;
        return width > 0 ? width : 1;
    }
    // CodeGenCtx::audio.frame_sp: SP is fixed after the prologue and x29 == SP + frame_total, so a home further than
    // ldur reaches is one scaled access off SP (imm12 * size) instead of an address computation and an access.
    bool sp_slot(int32_t off, int32_t size, uint32_t& imm12) const {
        if (!ctx.audio.frame_sp || off >= -256) return false;
        const int64_t d = int64_t(frame_total) + int64_t(off);
        if (d < 0 || d % size != 0 || d / size > 0xFFF) return false;
        imm12 = uint32_t(d / size);
        return true;
    }
    void frame_load64(XReg t, int32_t off) {
        check_frame_span(off, 8, "load");
        uint32_t i12;
        if (off >= -256 && off <= 255) {
            e.ldur64(t, XReg::x29, off);
        } else if (sp_slot(off, 8, i12)) {
            e.ldr64(t, XReg::sp, i12);
        } else {
            materialize_frame_addr(XReg::x10, off);
            e.ldr64(t, XReg::x10, 0);
        }
    }
    void frame_store64(XReg t, int32_t off) {
        check_frame_span(off, PLACE_FAULT(10) ? 4 : 8, "store");
        uint32_t i12;
        if (off >= -256 && off <= 255) {
            e.stur64(t, XReg::x29, off);
        } else if (sp_slot(off, 8, i12)) {
            e.str64(t, XReg::sp, i12);
        } else {
            materialize_frame_addr(XReg::x10, off);
            e.str64(t, XReg::x10, 0);
        }
    }
    // FP frame access — mirrors frame_load64/frame_store64 but uses the
    // ldur_f32/f64 / stur_f32/f64 unscaled loads/stores (verified byte-exact
    // against clang). Out-of-range offsets (beyond ldur's ±256 imm9) are
    // materialized in x10 and accessed at [x10, 0]. x10 is a scratch — safe to
    // clobber around a single FP frame access (the FP operand stays in its
    // ArmVReg, untouched by the address materialization).
    void frame_load_f32(ArmVReg t, int32_t off) {
        check_frame_span(off, 4, "f32 load");
        uint32_t i12;
        if (off >= -256 && off <= 255) e.ldur_f32(t, XReg::x29, off);
        else if (sp_slot(off, 4, i12)) e.ldr_f32(t, XReg::sp, i12);
        else { materialize_frame_addr(XReg::x10, off); e.ldr_f32(t, XReg::x10, 0); }
    }
    void frame_load_f64(ArmVReg t, int32_t off) {
        check_frame_span(off, 8, "f64 load");
        uint32_t i12;
        if (off >= -256 && off <= 255) e.ldur_f64(t, XReg::x29, off);
        else if (sp_slot(off, 8, i12)) e.ldr_f64(t, XReg::sp, i12);
        else { materialize_frame_addr(XReg::x10, off); e.ldr_f64(t, XReg::x10, 0); }
    }
    void frame_store_f32(ArmVReg t, int32_t off) {
        check_frame_span(off, 4, "f32 store");
        uint32_t i12;
        if (off >= -256 && off <= 255) e.stur_f32(t, XReg::x29, off);
        else if (sp_slot(off, 4, i12)) e.str_f32(t, XReg::sp, i12);
        else { materialize_frame_addr(XReg::x10, off); e.str_f32(t, XReg::x10, 0); }
    }
    void frame_store_f64(ArmVReg t, int32_t off) {
        check_frame_span(off, 8, "f64 store");
        uint32_t i12;
        if (off >= -256 && off <= 255) e.stur_f64(t, XReg::x29, off);
        else if (sp_slot(off, 8, i12)) e.str_f64(t, XReg::sp, i12);
        else { materialize_frame_addr(XReg::x10, off); e.str_f64(t, XReg::x10, 0); }
    }
    void materialize_frame_addr(XReg dst, int32_t off) {
        // dst = x29 + off (off negative)
        if (off == 0) { e.mov_reg(dst, XReg::x29); return; }
        int32_t mag = -off;  // positive magnitude (off is negative)
        if (mag > 0 && mag <= 0xFFF) {
            e.sub_reg_imm(dst, XReg::x29, uint32_t(mag));
        } else {
            e.mov_reg_imm64(dst, int64_t(off));
            e.add_reg(dst, XReg::x29, dst);
        }
    }

    // ─── narrow element load/store at [base + off] (off any int32) ───
    // Load a narrow int element from [base + off] into x9, sign/zero-extended
    // to 64 bits (mirrors emit_x64's load_elem_to_rax). width = 1/2/4/8.
    // signed = true → sign-extend (ldursb/ldursh/ldursw); false → zero-extend
    // (ldurb/ldurh/ldur32). For width 8 → ldur64. off outside ±256 is
    // materialized in x10 (a scratch — the value stays in x9, untouched).
    // Only the machine widths exist. A 3/5/6/7-byte (or <= 0) width used to
    // fall into the 1-byte arm, silently truncating the value (K3-N1: odd
    // struct tails reached the callee as 1 byte + stale frame bytes). Callers
    // with an arbitrary byte count use load_bytes_zext / store_bytes_x9.
    static void check_elem_width(int32_t width) {
        if (width <= 0 || width == 3 || width == 5 || width == 6 || width == 7)
            throw std::runtime_error(
                "emit_arm64: internal: narrow load/store of unsupported width " +
                std::to_string(width) + " (expected 1/2/4/8)");
    }
    void load_elem_x9(XReg base, int32_t off, int32_t width, bool signed_) {
        check_elem_width(width);
        if (base == XReg::x29) check_frame_span(off, width, "narrow load");
        if (width >= 8) {
            if (off >= -256 && off <= 255) e.ldur64(XReg::x9, base, off);
            else { materialize_off(XReg::x10, base, off); e.ldr64(XReg::x9, XReg::x10, 0); }
        } else if (width == 4) {
            if (off >= -256 && off <= 255) {
                if (signed_) e.ldursw(XReg::x9, base, off);
                else         e.ldur32(XReg::x9, base, off);
            } else {
                materialize_off(XReg::x10, base, off);
                if (signed_) e.ldur32(XReg::x9, XReg::x10, 0);  // ldr w (zero-extend) then sxtw
                else         e.ldr32(XReg::x9, XReg::x10, 0);
                // ldr32 zero-extends; for signed we need sign-extend of the low32.
                // Use ldursw path instead via a temp: simpler to sxtw.
            }
            // For the out-of-range signed-32 case, sign-extend w9->x9.
            if (signed_ && (off < -256 || off > 255)) {
                // x9 = sign-extend of w9: lsl 32 + asr 32
                e.lsl_imm(XReg::x9, XReg::x9, 32);
                e.asr_imm(XReg::x9, XReg::x9, 32);
            }
        } else if (width == 2) {
            if (off >= -256 && off <= 255) {
                if (signed_) e.ldursh64(XReg::x9, base, off);
                else         e.ldurh(XReg::x9, base, off);
            } else {
                materialize_off(XReg::x10, base, off);
                if (signed_) e.ldursh64(XReg::x9, XReg::x10, 0);
                else         e.ldurh(XReg::x9, XReg::x10, 0);
            }
        } else {  // width == 1
            if (off >= -256 && off <= 255) {
                if (signed_) e.ldursb64(XReg::x9, base, off);
                else         e.ldurb(XReg::x9, base, off);
            } else {
                materialize_off(XReg::x10, base, off);
                if (signed_) e.ldursb64(XReg::x9, XReg::x10, 0);
                else         e.ldurb(XReg::x9, XReg::x10, 0);
            }
        }
    }
    // Store x9 (a narrow int) to [base + off] at the given byte width
    // (1/2/4/8). Mirrors emit_x64's store_rax_elem. off outside ±256 is
    // materialized in x10 — but x10 may collide if base == x10; callers pass
    // base != x10 (the base is a frame/global/computed ptr in x11/x29/etc).
    void store_x9_elem(XReg base, int32_t off, int32_t width) {
        check_elem_width(width);
        if (base == XReg::x29) check_frame_span(off, width, "narrow store");
        if (width >= 8) {
            if (off >= -256 && off <= 255) e.stur64(XReg::x9, base, off);
            else { XReg a = (base == XReg::x10) ? XReg::x12 : XReg::x10;
                   materialize_off(a, base, off); e.str64(XReg::x9, a, 0); }
        } else if (width == 4) {
            if (off >= -256 && off <= 255) e.stur32(XReg::x9, base, off);
            else { XReg a = (base == XReg::x10) ? XReg::x12 : XReg::x10;
                   materialize_off(a, base, off); e.str32(XReg::x9, a, 0); }
        } else if (width == 2) {
            if (off >= -256 && off <= 255) e.sturh(XReg::x9, base, off);
            else { XReg a = (base == XReg::x10) ? XReg::x12 : XReg::x10;
                   materialize_off(a, base, off); e.strh(XReg::x9, a, 0); }
        } else {  // width == 1
            if (off >= -256 && off <= 255) e.sturb(XReg::x9, base, off);
            else { XReg a = (base == XReg::x10) ? XReg::x12 : XReg::x10;
                   materialize_off(a, base, off); e.strb(XReg::x9, a, 0); }
        }
    }
    // Exact-width little-endian transfer of n (0..8) bytes between memory and
    // a GP register, for the partial last word of a <= 16-byte by-value
    // struct (AAPCS64 passes it "as if loaded by LDR": byte k in bits
    // 8k..8k+7). Composed from 4/2/1-byte pieces, low address first, so it
    // never reads or writes a byte outside [off, off+n).
    //
    // load_bytes_zext: dst = zero-extended value. Uses x9 (piece) and x10
    // (out-of-range address), so dst and base must be neither.
    void load_bytes_zext(XReg dst, XReg base, int32_t off, int32_t n) {
        if (dst == XReg::x9 || dst == XReg::x10 || base == XReg::x9 || base == XReg::x10)
            throw std::runtime_error("emit_arm64: internal: load_bytes_zext register collision");
        if (n <= 0) { e.mov_reg_imm64(dst, 0); return; }
        int32_t k = 0;
        while (k < n) {
            const int32_t rem = n - k;
            const int32_t c = rem >= 8 ? 8 : rem >= 4 ? 4 : rem >= 2 ? 2 : 1;
            load_elem_x9(base, off + k, c, /*signed_=*/false);
            if (k == 0) {
                e.mov_reg(dst, XReg::x9);
            } else {
                e.lsl_imm(XReg::x9, XReg::x9, uint8_t(8 * k));
                e.orr_reg(dst, dst, XReg::x9);
            }
            k += c;
        }
    }
    // store_bytes_x9: store the low n bytes of x9 to [base+off]. Consumes
    // x9 (shifted right as pieces are written); x10/x12 address scratch.
    void store_bytes_x9(XReg base, int32_t off, int32_t n) {
        if (base == XReg::x9)
            throw std::runtime_error("emit_arm64: internal: store_bytes_x9 register collision");
        int32_t k = 0;
        while (k < n) {
            const int32_t rem = n - k;
            const int32_t c = rem >= 8 ? 8 : rem >= 4 ? 4 : rem >= 2 ? 2 : 1;
            store_x9_elem(base, off + k, c);
            k += c;
            if (k < n) e.lsr_imm(XReg::x9, XReg::x9, uint8_t(8 * c));
        }
    }
    // dst = base + off (off any int32). Used to materialize a computed element
    // address. dst must differ from base when off is out of the add_reg_imm
    // 12-bit range (the mov_reg_imm64 path writes dst before reading base).
    void materialize_off(XReg dst, XReg base, int32_t off) {
        if (off == 0) { if (dst != base) e.mov_reg(dst, base); return; }
        if (off > 0 && off <= 0xFFF) {
            e.add_reg_imm(dst, base, uint32_t(off));
        } else if (off < 0 && -off <= 0xFFF) {
            e.sub_reg_imm(dst, base, uint32_t(-off));
        } else {
            e.mov_reg_imm64(dst, int64_t(off));
            e.add_reg(dst, base, dst);
        }
    }
    // The two words of a slice or lambda between x0 / x1 and [base + off], [base + off + 8]. Both words must be in reach of the short form, else
    // the address goes into x10 (ldr64 and str64 count in words: the second one is word 1).
    void pair_at(bool load, XReg base, int32_t off) {
        XReg b = base;
        int32_t at = off;
        if (off < -256 || off > 255 - 8) { materialize_off(XReg::x10, base, off); b = XReg::x10; at = 0; }
        if (b == XReg::x10) {
            if (load) { e.ldr64(XReg::x0, b, 0); e.ldr64(XReg::x1, b, 1); }
            else      { e.str64(XReg::x0, b, 0); e.str64(XReg::x1, b, 1); }
        } else if (load) { e.ldur64(XReg::x0, b, at); e.ldur64(XReg::x1, b, at + 8); }
        else             { e.stur64(XReg::x0, b, at); e.stur64(XReg::x1, b, at + 8); }
    }
    // dst = x29 + (frame_off + field_off). Used by FieldAddr + StructLitInit /
    // ArrayLitInit (packed aggregate field addresses). The combined offset can
    // be more negative than the add_reg_imm 12-bit range; materialize via
    // mov_reg_imm64 + add in that case.
    void materialize_frame_field_addr(XReg dst, int32_t frame_off, int32_t field_off) {
        int32_t addr = frame_off + field_off;
        materialize_frame_addr(dst, addr);
    }
    // memcpy-like forward byte copy from [src_base + src_off] to
    // [dst_base + dst_off], total_bytes bytes. Forward copy (ember struct /
    // array temps are non-overlapping; mirrors emit_x64's copy_bytes). Chunks
    // of 8/4/2/1 like emit_x64. For large copies a small loop is used (>32
    // bytes) to keep code size bounded; small copies are unrolled.
    //
    // Register contract: copy_bytes (and the load_elem_x9 / store_x9_elem /
    // materialize_off helpers it calls) uses ONLY x9 (chunk transfer), x10 and
    // x12 (out-of-range address scratch / loop cursors) and x11 (loop byte
    // counter). The base registers must be DISJOINT from that set — otherwise
    // a mid-copy scratch write silently retargets the copy (e.g. a globals
    // base in x10 overwritten by an x29-relative address turns a global store
    // into a stack store over saved FP/LR). Callers use x29 (frame), x13 (vreg
    // dest ptr), x14 / x15 (globals base). Fail closed if that is violated.
    static bool copy_bytes_scratch(XReg r) {
        return r == XReg::x9 || r == XReg::x10 || r == XReg::x11 || r == XReg::x12;
    }
    void copy_bytes(XReg dst_base, int32_t dst_off, XReg src_base, int32_t src_off,
                    int32_t total_bytes) {
        if (copy_bytes_scratch(dst_base) || copy_bytes_scratch(src_base))
            throw std::runtime_error(
                "emit_arm64: internal: copy_bytes base register collides with its scratch set");
        if (total_bytes <= 0) return;
        // x29-relative sides must lie wholly inside the frame (RC23); the
        // loop path below never goes through the checked helpers.
        if (dst_base == XReg::x29) check_frame_span(dst_off, total_bytes, "copy destination");
        if (src_base == XReg::x29) check_frame_span(src_off, total_bytes, "copy source");
        if (total_bytes <= 32) {
            // unrolled chunk copy
            int32_t done = 0;
            while (done < total_bytes) {
                int32_t remaining = total_bytes - done;
                int chunk = remaining >= 8 ? 8 : remaining >= 4 ? 4 : remaining >= 2 ? 2 : 1;
                load_elem_x9(src_base, src_off + done, chunk, /*signed_=*/false);
                store_x9_elem(dst_base, dst_off + done, chunk);
                done += chunk;
            }
            return;
        }
        // loop: copy 8 bytes per iteration. x11 = remaining byte counter.
        // The cursors are ALWAYS fresh copies (dreg = x10 = dst_base+dst_off,
        // sreg = x12 = src_base+src_off) so the loop never advances a caller's
        // base register (x29 / a globals base) in place.
        e.mov_reg_imm64(XReg::x11, int64_t(total_bytes));
        const XReg dreg = XReg::x10, sreg = XReg::x12;
        materialize_off(dreg, dst_base, dst_off);
        materialize_off(sreg, src_base, src_off);
        Label loop = e.alloc_label(), tail = e.alloc_label();
        e.bind(loop);
        // if (x11 < 8) goto tail
        e.cmp_reg_imm(XReg::x11, 8);
        e.b_cond(ArmCond::cc, tail);   // unsigned < 8
        // copy 8 bytes: x9 = [sreg]; [dreg] = x9
        e.ldur64(XReg::x9, sreg, 0);
        e.stur64(XReg::x9, dreg, 0);
        // advance base pointers by 8
        e.add_reg_imm(sreg, sreg, 8);
        e.add_reg_imm(dreg, dreg, 8);
        e.sub_reg_imm(XReg::x11, XReg::x11, 8);
        e.b(loop);
        e.bind(tail);
        // tail: x11 = remaining bytes (0..7). copy narrow chunks via the
        // (now-advanced) base pointers at [reg + 0].
        Label no4 = e.alloc_label();
        e.cmp_reg_imm(XReg::x11, 4);
        e.b_cond(ArmCond::cc, no4);
        e.ldur32(XReg::x9, sreg, 0);
        e.stur32(XReg::x9, dreg, 0);
        e.add_reg_imm(sreg, sreg, 4);
        e.add_reg_imm(dreg, dreg, 4);
        e.sub_reg_imm(XReg::x11, XReg::x11, 4);
        e.bind(no4);
        Label no2 = e.alloc_label();
        e.cmp_reg_imm(XReg::x11, 2);
        e.b_cond(ArmCond::cc, no2);
        e.ldurh(XReg::x9, sreg, 0);
        e.sturh(XReg::x9, dreg, 0);
        e.add_reg_imm(sreg, sreg, 2);
        e.add_reg_imm(dreg, dreg, 2);
        e.sub_reg_imm(XReg::x11, XReg::x11, 2);
        e.bind(no2);
        Label no1 = e.alloc_label();
        e.cmp_reg_imm(XReg::x11, 1);
        e.b_cond(ArmCond::cc, no1);
        e.ldurb(XReg::x9, sreg, 0);
        e.sturb(XReg::x9, dreg, 0);
        e.bind(no1);
    }

    // ─── normalize x9 to a type's int width (mirrors CG::normalize_rax) ───
    // Narrow ints: shift left (64-bits), then arithmetic (signed) or logical
    // (unsigned) shift right by the same amount. 64-bit + non-int: no-op.
    // A plain bool is a 1-byte value: zero-extend its low byte. Without this
    // an 8-byte frame read of a packed bool struct field (the ordinary
    // LoadFrame path, and every reload of a VReg homed at the field) pulled
    // the 7 neighbouring bytes — the next fields, or the callee-saved
    // register save slot — into the bool, so `s.f == true`, `!s.f` and
    // `if (s.f)` disagreed with the stored value (K3-N2).
    static bool is_plain_bool(const Type* t) {
        return t && t->prim == Prim::Bool && !t->is_slice && !t->is_lambda &&
               t->array_len == 0 && t->struct_name.empty() && !t->is_fn_handle;
    }
    // audio.norm: the width and signedness a normalisation works at (0: none; bits, plus 256 when signed)
    static uint32_t norm_key(const Type* t) {
        if (is_plain_bool(t)) return 8;
        if (!t || !t->is_int() || t->is_fn_handle || !t->struct_name.empty()) return 0;
        const int bits = int_bits(t);
        return bits >= 64 ? 0u : (uint32_t(bits) | (t->is_uint() ? 0u : 256u));
    }
    // x9 holds a value normalised to `key` and nothing was emitted or bound since (a label here may be reached with another x9)
    size_t norm_pc_ = SIZE_MAX, norm_labels_ = 0; uint32_t norm_key_ = 0;
    void x9_is_normal(uint32_t key) { norm_pc_ = e.code.size(); norm_labels_ = e.resolved_labels_view().size(); norm_key_ = key; }
    bool x9_just_normal(uint32_t key) const { return norm_pc_ == e.code.size() && norm_labels_ == e.resolved_labels_view().size() && norm_key_ == key; }
    void normalize_reg(XReg d, const Type* t) {
        if (ctx.audio.norm) {
            const uint32_t k = norm_key(t);
            if (k == 0) return;
            if (d == XReg::x9 && x9_just_normal(k)) return;
            // sbfx / ubfx d, d, #0, #bits  (sxtb, sxth, sxtw, or the zero extension): the value the shift pair gives
            e.insn(((k & 256u) ? 0x93400000u : 0xD3400000u) | (((k & 255u) - 1) << 10) | (uint32_t(d) << 5) | uint32_t(d));
            if (d == XReg::x9) x9_is_normal(k);
            return;
        }
        if (is_plain_bool(t)) {
            e.lsl_imm(d, d, 56);
            e.lsr_imm(d, d, 56);
            return;
        }
        if (!t || !t->is_int() || t->is_fn_handle || !t->struct_name.empty()) return;
        int bits = int_bits(t);
        if (bits >= 64) return;
        uint8_t sh = uint8_t(64 - bits);
        e.lsl_imm(d, d, sh);
        if (t->is_uint()) e.lsr_imm(d, d, sh);
        else              e.asr_imm(d, d, sh);
    }
    void normalize_x9(const Type* t) { normalize_reg(XReg::x9, t); }
    // A scalar home read and normalised for `t`. With audio.norm and a home within the short-offset range, one load of the
    // value's own width (it is little endian, so the low bytes of the slot are the value) that extends as it loads; the
    // rest of the slot is not read. Otherwise the load of the whole slot and the normalisation.
    void frame_load_norm(XReg d, int32_t off, const Type* t) {
        const uint32_t k = ctx.audio.norm ? norm_key(t) : 0;
        if (k != 0 && off >= -256 && off <= 255) {
            check_frame_span(off, 8, "load");
            const uint32_t bits = k & 255u, sz = bits == 8 ? 0u : bits == 16 ? 1u : 2u;
            // ldurb / ldurh / ldur w (zero extend), or ldursb / ldursh / ldursw into x (sign extend)
            e.insn((sz << 30) | 0x38000000u | (((k & 256u) ? 2u : 1u) << 22) | ((uint32_t(off) & 0x1FFu) << 12) | (29u << 5) | uint32_t(d));
            if (d == XReg::x9) x9_is_normal(k);
            return;
        }
        frame_load64(d, off);
        normalize_reg(d, t);
    }
    // true when normalize_reg would emit nothing for `t`
    static bool normalize_is_noop(const Type* t) {
        if (is_plain_bool(t)) return false;
        if (!t || !t->is_int() || t->is_fn_handle || !t->struct_name.empty()) return true;
        return int_bits(t) >= 64;
    }

    // ─── VReg materialization (frame-only) ───
    [[noreturn]] void fail_unhomed(const char* kind, VReg v) const {
        throw std::runtime_error(
            std::string("emit_arm64: ") + kind + " vreg v" + std::to_string(v) +
            " in fn '" + thf.name + "' has no frame home and is not live in a "
            "register (refusing to read a stale register)");
    }
    // RV-arm64loader-5 (round 3b): an ordinary LoadFrame homes its dst AT
    // the variable's slot (vregs[dst] = {frame_off, type}), and that slot's
    // bytes beyond the type's width belong to neighbours: honest lowering
    // packs a bool / u8 struct field right under the x20 save slot (a bool
    // at -9 shares a qword with [-8, 0)). load_int_vreg re-normalizes such a
    // home by its recorded type, but the float and pair reloads read the
    // home raw (8 bytes, or 4 for an f32), so a narrow-int home reused as an
    // f64 or as a pair word exposed up to 7 bytes of the caller's x20. A raw
    // reload may only read a home whose recorded type is at least that wide;
    // anything narrower is a type confusion in the IR and fails closed.
    // (Widths: plain int / bool by prim; a float by prim; a pair, handle,
    // array, struct-named or untyped value is a full word.)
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
            std::string("emit_arm64: ") + what + " reload of vreg v" + std::to_string(v) +
            " in fn '" + thf.name + "' reads " + std::to_string(read_bytes) +
            " raw bytes from a home holding a " + std::to_string(home_value_bytes(home_ty)) +
            "-byte " + (home_ty ? home_ty->to_string() : std::string("value")) +
            " (the rest of the slot is neighbouring frame data)");
    }
    // Load a scalar int VReg's value into x9. Priority: frame slot (with
    // normalize) > x9_vreg (defined into x9 by the previous instruction).
    // Anything else FAILS CLOSED: the old best-effort "trust x9" fallback
    // turned an unhomed/undefined VReg into whatever x9 happened to hold
    // (a script-chosen value in several F21/F22 shapes).
    // audio.regs: the spare register that holds v's value, or none
    int8_t temp_reg_of(VReg v) const {   // the whole-number register, or -1 (a float register is 64 + its number: not read as a whole number)
        auto it = vregs.find(v);
        return it != vregs.end() && it->second.reg >= 0 && it->second.reg < 64 ? it->second.reg : int8_t(-1);
    }
    void load_int_vreg(VReg v) {
        if (!konst_.empty()) if (auto kk = konst_.find(v); kk != konst_.end() && !kk->second.fp) {
            make_konst_int(XReg::x9, v, kk->second);
            x9_vreg = v;
            return;
        }
        if (const int8_t tr = temp_reg_of(v); tr >= 0) {
            e.mov_reg(XReg::x9, XReg(tr));      // kept normalised when it was defined
            if (ctx.audio.norm) if (const uint32_t k = norm_key(vreg_type(v))) x9_is_normal(k);
            x9_vreg = v;
            return;
        }
        if (ra_in_reg(v)) {
            e.mov_reg(XReg::x9, ra_reg(v));
            normalize_x9(vreg_type(v));
            x9_vreg = v;
            return;
        }
        auto it = vregs.find(v);
        int32_t off = (it != vregs.end()) ? it->second.frame_off : 0;
        if (!is_emitter_slot(off) && ra && ra->enabled) {
            int32_t ro = ra_frame_off(v);
            if (ro != 0) off = ro;
        }
        if (off != 0) {
            if (ra_promoted_frame(off)) {
                e.mov_reg(XReg::x9, ra_frame_reg(off));
                normalize_x9(it != vregs.end() ? it->second.type : vreg_type(v));
            } else {
                frame_load_norm(XReg::x9, off, it != vregs.end() ? it->second.type : vreg_type(v));
            }
            x9_vreg = v;
        } else if (v != 0 && v == x9_vreg) {
            // already in x9
        } else {
            fail_unhomed("int", v);
        }
    }
    // load_int_vreg for a destination other than x9 (audio.operands). Same sources and the same normalization; the
    // x9/x9_vreg bookkeeping is untouched because x9 is not written.
    void load_int_vreg_into(XReg dst, VReg v) {
        if (dst == XReg::x9) { load_int_vreg(v); return; }
        if (!konst_.empty()) if (auto kk = konst_.find(v); kk != konst_.end() && !kk->second.fp) { make_konst_int(dst, v, kk->second); return; }
        if (const int8_t tr = temp_reg_of(v); tr >= 0) { e.mov_reg(dst, XReg(tr)); return; }
        if (ra_in_reg(v)) {
            e.mov_reg(dst, ra_reg(v));
            normalize_reg(dst, vreg_type(v));
            return;
        }
        auto it = vregs.find(v);
        int32_t off = (it != vregs.end()) ? it->second.frame_off : 0;
        if (!is_emitter_slot(off) && ra && ra->enabled) {
            int32_t ro = ra_frame_off(v);
            if (ro != 0) off = ro;
        }
        if (off != 0) {
            if (ra_promoted_frame(off)) { e.mov_reg(dst, ra_frame_reg(off)); normalize_reg(dst, it != vregs.end() ? it->second.type : vreg_type(v)); }
            else                        frame_load_norm(dst, off, it != vregs.end() ? it->second.type : vreg_type(v));
        } else if (v != 0 && v == x9_vreg) {
            e.mov_reg(dst, XReg::x9);
        } else {
            fail_unhomed("int", v);
        }
    }
    // The register to read int VReg `v` from. A register-allocated 64-bit value is used where it lives; anything else is
    // loaded (and normalized) into `scratch`. With audio.forward, a value the previous instruction left in x9 is not
    // reloaded, but only when `first` says this is the instruction's first use of x9 (so x9 still holds it).
    XReg int_operand(VReg v, XReg scratch, bool first) {
        if (const int8_t tr = temp_reg_of(v); tr >= 0) return XReg(tr);   // read-only use by every caller; the value is normalised
        if (ra_in_reg(v) && normalize_is_noop(vreg_type(v))) return ra_reg(v);
        if (scratch == XReg::x9) {
            load_int_vreg_first(v, first);
            return XReg::x9;
        }
        load_int_vreg_into(scratch, v);
        return scratch;
    }
    // load_int_vreg(v), skipping the load when audio.forward is on, this is the instruction's first access to x9, and the
    // previous instruction left v there (x9_vreg is only kept across an instruction that defined its dst in x9).
    void load_int_vreg_first(VReg v, bool first) {
        if (first && ctx.audio.forward && v != 0 && v == x9_vreg) {
            auto it = vregs.find(v);
            normalize_x9(it != vregs.end() ? it->second.type : vreg_type(v));
            return;
        }
        load_int_vreg(v);
    }
    // Same for the float scratch v0.
    void load_float_vreg_first(VReg v, bool first) {
        if (first && ctx.audio.forward && v != 0 && v == v0_vreg) return;
        load_float_vreg(v);
    }

    // Load a float VReg's value into v0 (the primary FP scratch, the
    // "xmm0" role). f32 slots load via ldur_f32; f64 via ldur_f64. If the
    // VReg is already in v0 (v0_vreg == v), no-op. Best-effort trust v0 if
    // the VReg has no frame slot (well-formed lowering frame-backs floats).
    void load_float_vreg(VReg v) {
        load_float_vreg_into(ArmVReg::v0, v);
    }
    // Load a float VReg's value into a SPECIFIED ArmVReg (e.g. v1 for a
    // binary op's second operand). Updates v0_vreg only when dst == v0.
    void load_float_vreg_into(ArmVReg dst, VReg v) {
        if (!konst_.empty()) if (auto kk = konst_.find(v); kk != konst_.end() && kk->second.fp) {
            load_float_imm_into(dst, kk->second.f, kk->second.f32);   // clobbers x9: the readers allowed for a float constant hold nothing in it
            x9_vreg = 0;
            if (dst == ArmVReg::v0) v0_vreg = v;
            return;
        }
        auto it = vregs.find(v);
        if (it != vregs.end() && it->second.reg >= 64) {
            const bool is_f32 = it->second.type && it->second.type->prim == Prim::F32;
            if (is_f32) e.fmov_f32(dst, ArmVReg(it->second.reg - 64));
            else        e.fmov_f64(dst, ArmVReg(it->second.reg - 64));
            if (dst == ArmVReg::v0) v0_vreg = v;
        } else if (it != vregs.end() && it->second.frame_off != 0) {
            bool is_f32 = it->second.type && it->second.type->prim == Prim::F32;
            require_raw_home_bytes(v, it->second.type, is_f32 ? 4 : 8, "float");
            if (is_f32) frame_load_f32(dst, it->second.frame_off);
            else        frame_load_f64(dst, it->second.frame_off);
            if (dst == ArmVReg::v0) v0_vreg = v;
        } else if (v != 0 && v == v0_vreg) {
            // live in v0 (defined there by the previous instruction). Copy it
            // when the caller wants another register (the old code silently
            // "trusted" the dst register, i.e. read garbage, here).
            if (dst != ArmVReg::v0) {
                bool is_f32 = it != vregs.end() && it->second.type &&
                              it->second.type->prim == Prim::F32;
                if (is_f32) e.fmov_f32(dst, ArmVReg::v0);
                else        e.fmov_f64(dst, ArmVReg::v0);
            }
        } else {
            fail_unhomed("float", v);
        }
    }
    // Materialize an immediate double/float constant into a specified ArmVReg
    // via a GP-reg bit-cast then fmov_int_to_fp (no direct FP-imm load in the
    // emitter; mirrors the VALUE of emit_x64's ConstFloat rodata/movq path).
    void load_float_imm_into(ArmVReg dst, double f, bool is_f32) {
        if (is_f32) {
            float fv = float(f);
            uint32_t bits; std::memcpy(&bits, &fv, 4);
            e.mov_reg_imm64(XReg::x9, int64_t(int32_t(bits)));
            e.fmov_int_to_fp_f32(dst, XReg::x9);   // w9 -> s_dst
        } else {
            uint64_t bits; std::memcpy(&bits, &f, 8);
            e.mov_reg_imm64(XReg::x9, int64_t(bits));
            e.fmov_int_to_fp_f64(dst, XReg::x9);   // x9 -> d_dst
        }
    }
    // Record a dst float VReg's production. The result is in v0. If
    // meta.frame_off is set, store v0 to the frame slot and mark frame-backed.
    //
    // Every def REPLACES the VReg's whole tracking entry (frame_off reset to
    // 0 unless this def stores to a home). Only updating .type let a
    // register-resident result inherit a stale frame_off — e.g. a parameter's
    // slot that emit_param_spills used to pre-seed — so the next load read the
    // parameter's (script-chosen) value instead of the computed address
    // (F21/F23/F26). Mirrors emit_x64's record_dst_rax.
    void pin_float_dst(VReg dst, const ThinMeta& meta, const Type* ty) {
        if (dst == 0) return;
        int32_t off = meta.frame_off != 0 ? meta.frame_off : ext_home_for(dst);
        vregs[dst] = VRegInfo{0, ty};
        const bool is_f32 = ty && ty->prim == Prim::F32;
        if (auto tr = temp_reg_.find(dst); tr != temp_reg_.end()) {
            // audio.regs: the value stays in a register; the home is not written (but it must still be a place inside the frame)
            if (tr->second < 64) throw std::runtime_error("emit_arm64: internal: a float defined into a whole-number register (fn '" + thf.name + "')");
            const int8_t fr = int8_t(tr->second - 64);
            if (!PLACE_FAULT(3)) check_frame_span(off, is_f32 ? 4 : 8, "store");
            if (is_f32) e.fmov_f32(ArmVReg(fr), ArmVReg::v0);
            else        e.fmov_f64(ArmVReg(fr), ArmVReg::v0);
            vregs[dst].reg = tr->second;
            v0_vreg = dst;
            v0_def_this_instr = true;
            return;
        }
        if (off != 0) {
            if (is_f32) frame_store_f32(ArmVReg::v0, off);
            else        frame_store_f64(ArmVReg::v0, off);
            vregs[dst].frame_off = off;
        }
        if (int32_t ph = private_home_for(dst)) {
            if (is_f32) frame_store_f32(ArmVReg::v0, ph);
            else        frame_store_f64(ArmVReg::v0, ph);
            vregs[dst].frame_off = ph;
        }
        v0_vreg = dst;
        v0_def_this_instr = true;
    }
    // Record a dst float VReg whose value is in v0 (no frame store). Used by
    // call results (the float result arrives in v0 from AAPCS64 anyway) and
    // cast paths that land in v0. Resets the whole entry (see above).
    void record_dst_v0(VReg dst, const Type* ty) {
        if (dst == 0) return;
        vregs[dst] = VRegInfo{0, ty};
        v0_vreg = dst;
        v0_def_this_instr = true;
    }
    // Load a slice VReg's {ptr, len} into {x0, x1} (AAPCS64 two-word; mirrors
    // the {rax, rdx} slice ABI on x86). The slice VReg v is the ptr VReg;
    // v+1 is the len VReg. If frame-backed, load from [x29+off] and
    // [x29+off+8]. Uses x0/x1 (the AAPCS64 slice arg pair). A variant loads
    // into a SPECIFIED pair (for marshaling into consecutive GP arg regs).
    void load_slice_vreg(VReg v) {
        load_slice_vreg_into(XReg::x0, XReg::x1, v);
    }
    // A slice VReg is ALWAYS frame-backed here: the lowering's slot, or an
    // emitter-allocated home (ext_slice_home) for MakeSlice / call results /
    // computed loads the lowering left unhomed. A slice VReg with no home is
    // undefined (malformed or hand-built IR) — FAIL CLOSED instead of
    // "assuming ptr_reg/len_reg already hold {ptr,len}". That assumption
    // marshalled a {ptr,len} pair out of stale x2/x3 (or x0/x1 clobbered by a
    // later argument's call) into the callee, whose bounds checks then
    // validated against a script-chosen length (F22 / K4).
    //
    // The second word is read from v+1's OWN home: a genuine slice def homes
    // both words contiguously (home(v+1) == home(v)+8), but a pair can also
    // be two independently-defined scalars (the lambda {slot, env} words, as
    // forwarded by the forward pass), whose homes are unrelated.
    void load_pair_word_into(XReg dst, VReg w, const char* what) {
        if (!konst_.empty()) if (auto kk = konst_.find(w); kk != konst_.end() && !kk->second.fp) { make_konst_int(dst, w, kk->second); return; }
        if (const int8_t tr = temp_reg_of(w); tr >= 0) { e.mov_reg(dst, XReg(tr)); return; }
        if (ra_in_reg(w)) {
            e.mov_reg(dst, ra_reg(w));
            return;
        }
        auto it = vregs.find(w);
        int32_t off = (it != vregs.end()) ? it->second.frame_off : 0;
        if (!is_emitter_slot(off) && ra && ra->enabled) {
            int32_t ro = ra_frame_off(w);
            if (ro != 0) off = ro;
        }
        if (off == 0) fail_unhomed(what, w);
        if (ra_promoted_frame(off)) {
            e.mov_reg(dst, ra_frame_reg(off));
            return;
        }
        require_raw_home_bytes(w, it != vregs.end() ? it->second.type : nullptr, 8, what);
        require_no_saved_reg_bytes(w, off, 8, what);
        frame_load64(dst, off);
    }
    void load_slice_vreg_into(XReg ptr_reg, XReg len_reg, VReg v) {
        load_pair_word_into(ptr_reg, v, "pair first-word");
        load_pair_word_into(len_reg, v + 1, "pair second-word");
    }
    // Record a dst slice VReg's production. The result is {ptr_reg, len_reg}
    // (default x0/x1). Store both words to the dst's home — meta.frame_off,
    // else the emitter-allocated home — (ptr at off, len at off+8) and mark
    // the slice + companion len VReg frame-backed. Both entries are reset
    // first (no stale frame_off can survive a redefinition).
    void pin_slice_dst(VReg dst, const ThinMeta& meta, const Type* ty,
                       XReg ptr_reg = XReg::x0, XReg len_reg = XReg::x1) {
        if (dst == 0) return;
        pin_slice_home(dst, meta.frame_off != 0 ? meta.frame_off : ext_home_for(dst),
                       ty, ptr_reg, len_reg);
    }
    void pin_slice_home(VReg dst, int32_t off, const Type* ty, XReg ptr_reg, XReg len_reg) {
        vregs[dst] = VRegInfo{0, ty};
        vregs[dst + 1] = VRegInfo{0, ty};
        if (int32_t ph = private_home_for(dst)) {
            // the natural slot is rewritten while this value is live (F121):
            // keep the def's own store, but home the value privately
            if (off != 0) { frame_store64(ptr_reg, off); frame_store64(len_reg, off + 8); }
            off = ph;
        }
        if (off != 0) {
            frame_store64(ptr_reg, off);
            frame_store64(len_reg, off + 8);
            vregs[dst].frame_off = off;
            vregs[dst + 1].frame_off = off + 8;
        }
    }
    int32_t ext_home_for(VReg dst) const {
        auto it = ext_slice_home.find(dst);
        return it != ext_slice_home.end() ? it->second : 0;
    }
    // StoreFrame of src -> slot `off`: the slot may become src's home ONLY if
    // src has none yet (K4 / F121). Moving an existing home onto the stored
    // local's mutable slot made the SSA value change when that local was
    // written later (`(a = 5) + (a = 7)` == 14; cse/gvn reusing a load).
    bool slot_overlaps_gc_root(int32_t off, int64_t bytes) const {
        if (!gc_active()) return false;
        const int64_t lo = off, hi = int64_t(off) + bytes;
        for (int32_t r : thf.frame.gc_ptr_frame_offs)
            if (lo < int64_t(r) + 8 && int64_t(r) < hi) return true;
        return false;
    }
    void adopt_home_if_unhomed(VReg src, int32_t off, const Type* ty, bool two_word) {
        if (src == 0 || off == 0) return;
        // R1 (docs/spec/MEMORY_AND_GC.md): never adopt a GC-rooted value or a
        // GC-root frame slot as an SSA value's home.
        if (gc_active() && ((ty && (ty->is_gc_ref || ty->is_lambda)) ||
                            slot_overlaps_gc_root(off, two_word ? 16 : 8)))
            return;
        auto it = vregs.find(src);
        if (it != vregs.end() && (it->second.frame_off != 0 || it->second.reg >= 0)) return;
        const int32_t place = it != vregs.end() ? it->second.place : 0;   // still the same value: an address of the frame stays one
        vregs[src] = VRegInfo{off, ty};
        vregs[src].place = place;
        if (two_word) vregs[src + 1] = VRegInfo{off + 8, ty};
    }

    // Record a dst int VReg's production. The result is in x9. If meta.frame_off
    // is set, normalize + store to the frame slot and mark frame-backed. The
    // entry is reset first (see pin_float_dst).
    void pin_int_dst(VReg dst, const ThinMeta& meta, const Type* ty) {
        if (dst == 0) return;
        if (ra_in_reg(dst)) {
            vregs[dst] = VRegInfo{0, ty};
            normalize_x9(ty);
            e.mov_reg(ra_reg(dst), XReg::x9);
            x9_vreg = dst;
            x9_def_this_instr = true;
            return;
        }
        int32_t ra_off = (ra && ra->enabled) ? ra_frame_off(dst) : 0;
        int32_t off = meta.frame_off != 0 ? meta.frame_off
                    : (ra_off != 0 ? ra_off : ext_home_for(dst));
        vregs[dst] = VRegInfo{0, ty};
        if (auto tr = temp_reg_.find(dst); tr != temp_reg_.end()) {
            // audio.regs: the value stays in a register; the home is not written (but it must still be a place inside the frame)
            if (tr->second >= 64) throw std::runtime_error("emit_arm64: internal: a whole number defined into a float register (fn '" + thf.name + "')");
            if (!PLACE_FAULT(3)) check_frame_span(off, 8, "store");
            normalize_x9(ty);
            e.mov_reg(XReg(tr->second), XReg::x9);
            vregs[dst].reg = tr->second;
            x9_vreg = dst;
            x9_def_this_instr = true;
            return;
        }
        const int32_t ph = private_home_for(dst);
        if (off != 0 || ph != 0) normalize_x9(ty);
        if (off != 0) {
            frame_store64(XReg::x9, off);
            vregs[dst].frame_off = off;
        }
        if (ph != 0) {
            frame_store64(XReg::x9, ph);
            vregs[dst].frame_off = ph;
        }
        x9_vreg = dst;
        x9_def_this_instr = true;
    }
    // Record a dst without a frame store (result left in x9). Resets the
    // whole entry: a register-resident result must never keep a stale home.
    void record_dst_x9(VReg dst, const Type* ty) {
        if (dst == 0) return;
        vregs[dst] = VRegInfo{0, ty};
        x9_vreg = dst;
        x9_def_this_instr = true;
    }

    // ─── trap / safety guards ───
    // emit_trap: if ctx.trap_stub is set, marshal (ctx, reason, detail) into
    // x0/x1/x2 and blr the stub; else emit udf (the hard-fault fallback). The
    // stub never returns (it longjmps); the udf path traps in place.
    //
    // AAPCS64: args in x0-x7, no shadow space needed. The stub is a C fn
    // `void(*)(context_t*, TrapReason, const char*)`. ctx is x19 when
    // use_context_reg, else the baked ctx.trap_ctx. detail is a string literal
    // address (mov_reg_imm64).
    void emit_debug_capture(const TrapOpsA64* ops) {
        if (!dbg) return;
        const bool is_ex = ops && trap_op_mode_is_ex(ops->mode);
        const void* cap = is_ex
            ? debug_trap_capture_ex_fn(TrapCaptureAbi::Native)
            : debug_trap_capture_fn(TrapCaptureAbi::Native, ops != nullptr);
        if (!cap) return;
        if (ops) {
            auto staging = [&](XReg r) {
                return r == XReg::x0 || r == XReg::x1 || r == XReg::x2 || r == XReg::x3 || r == XReg::x11 ||
                       (is_ex && (r == XReg::x4 || r == XReg::x5));
            };
            if (staging(ops->idx) || (!ops->len_imm && ops->mode != TrapOpMode::Single && staging(ops->len)) ||
                (ops->mode == TrapOpMode::Triple && staging(ops->op2)))
                throw std::logic_error("emit_trap: trap operand lives in a capture staging register");
            e.mov_reg(XReg::x2, ops->idx);
            if (ops->mode == TrapOpMode::Single) e.mov_reg_imm64(XReg::x3, 0);
            else if (ops->len_imm)               e.mov_reg_imm64(XReg::x3, ops->len_v);
            else                                 e.mov_reg(XReg::x3, ops->len);
            if (is_ex) {
                if (ops->mode == TrapOpMode::Triple) e.mov_reg(XReg::x4, ops->op2);
                else                                 e.mov_reg_imm64(XReg::x4, 0);
                e.mov_reg_imm64(XReg::x5, int64_t(ops->mode));
            }
        }
        if (ctx.use_context_reg) e.mov_reg(XReg::x0, XReg::x19);
        else                     e.mov_reg_imm64(XReg::x0, int64_t(ctx.trap_ctx));
        e.mov_reg(XReg::x1, XReg::x29);
        e.mov_reg_imm64(XReg::x11, host_address(ctx, cap, "debug_trap_capture"));
        e.blr(XReg::x11);
    }
    // reason_from_ctx: the reason is loaded from context_t::pending_trap_flag AFTER the debug-location
    // capture (the capture call clobbers x0-x3 and x11); reason_ord is then ignored.
    void emit_trap(int reason_ord, const char* detail, const TrapOpsA64* ops = nullptr, bool reason_from_ctx = false) {
        if (ctx.trap_stub) {
            if (non_serializable_reason.empty())
                non_serializable_reason = "trap stub/context/detail pointers require a host runtime binding";
            emit_debug_capture(ops);
            // x0 = ctx (x19 if use_context_reg, else baked trap_ctx)
            if (ctx.use_context_reg) {
                e.mov_reg(XReg::x0, XReg::x19);
            } else {
                e.mov_reg_imm64(XReg::x0, int64_t(ctx.trap_ctx));
            }
            // x1 = reason ordinal
            if (reason_from_ctx) e.ldrb(XReg::x1, XReg::x19, uint32_t(context_offsets::pending_trap_flag()));
            else                 e.mov_reg_imm64(XReg::x1, int64_t(reason_ord));
            // x2 = detail string literal address
            e.mov_reg_imm64(XReg::x2, host_address(ctx, detail, detail));
            // x11 = trap_stub fn ptr (relocatable-by-name not needed; bake the ptr)
            e.mov_reg_imm64(XReg::x11, int64_t(ctx.trap_stub));
            e.blr(XReg::x11);
            // stub does not return; emit udf as a safety net
            e.udf(0);
        } else {
            e.udf(uint16_t(reason_ord & 0xFFFF));
        }
    }

    // audio.cold: a trap path is not written where the check is. The check branches to a label; the trap sequence (with the
    // line and column of the instruction that asked for it) is written after the last block. Registers hold what they held at
    // the check, so the operands of a bounds trap are still where they were.
    struct ColdTrap { Label at; int reason; const char* detail; bool has_ops; TrapOpsA64 ops; bool from_ctx; uint32_t line, col; };
    std::vector<ColdTrap> cold_;
    uint32_t cur_line_ = 0, cur_col_ = 0, first_line_ = 0, first_col_ = 0;   // first_*: what a trap before the first instruction reports
    Label cold_trap(int reason, const char* detail, const TrapOpsA64* ops = nullptr, bool from_ctx = false) {
        Label l = e.alloc_label();
        cold_.push_back({l, reason, detail, ops != nullptr, ops ? *ops : TrapOpsA64{XReg::x9, true, XReg::x10, 0}, from_ctx, cur_line_, cur_col_});
        return l;
    }
    void flush_cold() {
        for (size_t i = 0; i < cold_.size(); ++i) {
            const ColdTrap c = cold_[i];
            e.bind(c.at);
            if (dbg) dbg->note(uint32_t(e.code.size()), c.line ? c.line : first_line_, c.line ? c.col : first_col_);
            emit_trap(c.reason, c.detail, c.has_ops ? &c.ops : nullptr, c.from_ctx);
        }
        cold_.clear();
    }

    // CodeGenCtx::native_budget_recheck: right after a CallNative returns, deliver a pending trap, else
    // trap BudgetExceeded when the native left the budget at or below 0. Scratch x9 only: x0, x1, x8
    // and v0-v3 (the native's result) survive.
    void emit_native_budget_recheck(const ThinInstr& in) {
        if (!ctx.native_budget_recheck || !ctx.emit_budget_checks || !ctx.trap_stub || !ctx.use_context_reg) return;
        if (ctx.audio.cold) {
            // The pending flag first, then the budget, as below. (A trap carried over from a joined thread does not zero the
            // budget, so the flag cannot be left out.)
            e.ldrb(XReg::x9, XReg::x19, uint32_t(context_offsets::pending_trap_flag()));
            e.cbnz32(XReg::x9, cold_trap(int(TrapReason::BudgetExceeded), "pending trap", nullptr, /*from_ctx=*/true));
            e.ldr64(XReg::x9, XReg::x19, uint32_t(context_offsets::budget() / 8));
            e.cmp_reg_imm(XReg::x9, 0);
            e.b_cond(ArmCond::le, cold_trap(int(TrapReason::BudgetExceeded), intern_native_budget_detail(in.meta.native_name)));
            return;
        }
        Label pending = e.alloc_label(), budget = e.alloc_label(), cont = e.alloc_label();
        e.ldrb(XReg::x9, XReg::x19, uint32_t(context_offsets::pending_trap_flag()));
        e.cbnz32(XReg::x9, pending);
        const int32_t boff = context_offsets::budget();
        if (boff >= -256 && boff <= 255) e.ldur64(XReg::x9, XReg::x19, boff);
        else { materialize_ctx_addr(XReg::x9, boff); e.ldr64(XReg::x9, XReg::x9, 0); }
        e.cmp_reg_imm(XReg::x9, 0);
        e.b_cond(ArmCond::le, budget);
        e.b(cont);
        e.bind(pending);
        emit_trap(int(TrapReason::BudgetExceeded), "pending trap", nullptr, /*reason_from_ctx=*/true);
        e.bind(budget);
        emit_trap(int(TrapReason::BudgetExceeded), intern_native_budget_detail(in.meta.native_name));
        e.bind(cont);
    }

    // Budget check (mirrors emit_x64's emit_budget_check, ARM64 + [x19+off]).
    // Compare-then-subtract so a very negative counter cannot wrap positive.
    void emit_budget_check(int64_t body_cost, const char* detail) {
        if (!ctx.emit_budget_checks || body_cost <= 0) return;
        const int32_t encoded_cost = body_cost > std::numeric_limits<int32_t>::max()
            ? std::numeric_limits<int32_t>::max() : int32_t(body_cost);
        if (!ctx.use_context_reg && !ctx.budget_ptr) return;
        if (!ctx.use_context_reg && non_serializable_reason.empty())
            non_serializable_reason = "instruction-budget storage is process-local";
        if (ctx.audio.cold && ctx.use_context_reg && context_offsets::budget() % 8 == 0 && context_offsets::budget() >= 0 &&
            context_offsets::budget() / 8 <= 0xFFF) {
            const Label bad = cold_trap(int(TrapReason::BudgetExceeded), detail);
            const uint32_t slot = uint32_t(context_offsets::budget() / 8);
            e.ldr64(XReg::x9, XReg::x19, slot);
            // The trap is taken when budget <= cost. cost > 0, so one signed compare of (budget - cost) with 0 also covers a
            // budget <= 0; the flags of subs are exact when the subtraction wraps (a very negative budget).
            if (encoded_cost <= 0xFFF) e.insn(0xF1000000u | (uint32_t(encoded_cost) << 10) | (9u << 5) | 9u);                // subs x9, x9, #cost
            else { e.mov_reg_imm64(XReg::x10, int64_t(encoded_cost)); e.subs_reg(XReg::x9, XReg::x9, XReg::x10); }
            e.b_cond(ArmCond::le, bad);
            e.str64(XReg::x9, XReg::x19, slot);
            return;
        }
        // x9 = budget_remaining
        if (ctx.use_context_reg) {
            int32_t off = context_offsets::budget();
            if (off >= -256 && off <= 255) e.ldur64(XReg::x9, XReg::x19, off);
            else { materialize_ctx_addr(XReg::x9, off); e.ldr64(XReg::x9, XReg::x9, 0); }
        } else {
            e.mov_reg_imm64(XReg::x11, int64_t(ctx.budget_ptr));
            e.ldr64(XReg::x9, XReg::x11, 0);
        }
        Label cont = e.alloc_label(), trap = e.alloc_label();
        // if (budget <= 0) trap
        e.cmp_reg_imm(XReg::x9, 0);
        e.b_cond(ArmCond::le, trap);
        // if (budget <= cost) trap  (unsigned cmp after positivity: use ls)
        // cmp/sub immediates are imm12 (<= 4095); a larger cost (up to
        // INT32_MAX) is materialized in x10 and compared/subtracted by reg.
        if (encoded_cost <= 0xFFF) {
            e.cmp_reg_imm(XReg::x9, uint32_t(encoded_cost));
            e.b_cond(ArmCond::ls, trap);
            // budget -= cost
            e.sub_reg_imm(XReg::x9, XReg::x9, uint32_t(encoded_cost));
        } else {
            e.mov_reg_imm64(XReg::x10, int64_t(encoded_cost));
            e.cmp_reg(XReg::x9, XReg::x10);
            e.b_cond(ArmCond::ls, trap);
            e.sub_reg(XReg::x9, XReg::x9, XReg::x10);
        }
        if (ctx.use_context_reg) {
            int32_t off = context_offsets::budget();
            if (off >= -256 && off <= 255) e.stur64(XReg::x9, XReg::x19, off);
            else { materialize_ctx_addr(XReg::x11, off); e.str64(XReg::x9, XReg::x11, 0); }
        } else {
            e.mov_reg_imm64(XReg::x11, int64_t(ctx.budget_ptr));
            e.str64(XReg::x9, XReg::x11, 0);
        }
        e.b(cont);
        e.bind(trap);
        emit_trap(int(TrapReason::BudgetExceeded), detail);
        e.bind(cont);
    }

    // GA-SAFE-06: sp below context_t::stack_limit (an address; 0 = no limit) branches to `bad`, the depth check's own trap. Scratch x9, x10.
    void emit_stack_limit_check(const Label& bad) {
        if (!ctx.use_context_reg || !ctx.emit_stack_limit_check) return;
        e.add_reg_imm(XReg::x9, XReg::sp, 0);   // mov x9, sp
        e.ldr64(XReg::x10, XReg::x19, uint32_t(context_offsets::stack_limit() / 8));
        e.cmp_reg(XReg::x9, XReg::x10);
        e.b_cond(ArmCond::cc, bad);
    }
    // Depth check (mirrors emit_x64's emit_depth_check). 32-bit counter.
    void emit_depth_check() {
        if (!ctx.emit_depth_checks) return;
        if (!ctx.use_context_reg && !ctx.depth_ptr) return;
        if (!ctx.use_context_reg && non_serializable_reason.empty())
            non_serializable_reason = "call-depth storage is process-local";
        if (ctx.audio.cold && ctx.use_context_reg && context_offsets::max_depth() == context_offsets::depth() + 4 &&
            context_offsets::depth() % 4 == 0 && context_offsets::depth() >= 0 && context_offsets::depth() / 4 <= 0xFFF) {
            // The same test as below with one load of both counters: w9 = call_depth and w10 = max_call_depth, both zero
            // extended, then depth >= max - 1 as a signed 64-bit compare. (The test for a negative depth below can never fire
            // on a zero extended value; it is not needed here.)
            const Label bad = cold_trap(int(TrapReason::StackOverflow), "stack overflow: call depth exceeded");
            emit_stack_limit_check(bad);
            const uint32_t slot = uint32_t(context_offsets::depth() / 4);
            if (slot > 63) {
                e.ldr32(XReg::x9, XReg::x19, slot);
                e.ldr32(XReg::x10, XReg::x19, slot + 1);
            } else {
                e.insn(0x29400000u | (slot << 15) | (10u << 10) | (19u << 5) | 9u);                                           // ldp w9, w10, [x19, #depth]
            }
            e.sub_reg_imm(XReg::x10, XReg::x10, 1);
            e.cmp_reg(XReg::x9, XReg::x10);
            e.b_cond(ArmCond::ge, bad);
            e.add_reg_imm(XReg::x9, XReg::x9, 1);
            e.str32(XReg::x9, XReg::x19, slot);
            return;
        }
        Label ok = e.alloc_label(), trap = e.alloc_label(), after = e.alloc_label();
        emit_stack_limit_check(trap);   // shares the trap below (no stub of its own)
        // w9 = call_depth; w10 = max_call_depth - 1
        if (ctx.use_context_reg) {
            int32_t doff = context_offsets::depth();
            int32_t moff = context_offsets::max_depth();
            if (doff >= -256 && doff <= 255) e.ldur32(XReg::x9, XReg::x19, doff);
            else { materialize_ctx_addr(XReg::x10, doff); e.ldr32(XReg::x9, XReg::x10, 0); }
            if (moff >= -256 && moff <= 255) e.ldur32(XReg::x10, XReg::x19, moff);
            else { materialize_ctx_addr(XReg::x11, moff); e.ldr32(XReg::x10, XReg::x11, 0); }
        } else {
            e.mov_reg_imm64(XReg::x11, int64_t(ctx.depth_ptr));
            e.ldr32(XReg::x9, XReg::x11, 0);
            e.mov_reg_imm64(XReg::x10, int64_t(ctx.max_call_depth));
        }
        e.sub_reg_imm(XReg::x10, XReg::x10, 1);
        // if (depth < 0) trap (corruption)
        e.cmp_reg_imm(XReg::x9, 0);
        e.b_cond(ArmCond::lt, trap);
        // if (depth >= max-1) trap
        e.cmp_reg(XReg::x9, XReg::x10);
        e.b_cond(ArmCond::lt, ok);
        e.b(trap);
        e.bind(ok);
        // depth += 1
        e.add_reg_imm(XReg::x9, XReg::x9, 1);
        if (ctx.use_context_reg) {
            int32_t doff = context_offsets::depth();
            if (doff >= -256 && doff <= 255) e.stur32(XReg::x9, XReg::x19, doff);
            else { materialize_ctx_addr(XReg::x11, doff); e.str32(XReg::x9, XReg::x11, 0); }
        } else {
            e.mov_reg_imm64(XReg::x11, int64_t(ctx.depth_ptr));
            e.str32(XReg::x9, XReg::x11, 0);
        }
        e.b(after);
        e.bind(trap);
        emit_trap(int(TrapReason::StackOverflow), "stack overflow: call depth exceeded");
        e.bind(after);
    }
    // Decrement call_depth after a normal call return (mirrors emit_depth_leave).
    void emit_depth_leave() {
        if (!ctx.emit_depth_checks) return;
        if (!ctx.use_context_reg && !ctx.depth_ptr) return;
        if (ctx.use_context_reg) {
            int32_t doff = context_offsets::depth();
            if (doff >= -256 && doff <= 255) {
                e.ldur32(XReg::x9, XReg::x19, doff);
                e.sub_reg_imm(XReg::x9, XReg::x9, 1);
                e.stur32(XReg::x9, XReg::x19, doff);
            } else {
                materialize_ctx_addr(XReg::x11, doff);
                e.ldr32(XReg::x9, XReg::x11, 0);
                e.sub_reg_imm(XReg::x9, XReg::x9, 1);
                e.str32(XReg::x9, XReg::x11, 0);
            }
        } else {
            e.mov_reg_imm64(XReg::x11, int64_t(ctx.depth_ptr));
            e.ldr32(XReg::x9, XReg::x11, 0);
            e.sub_reg_imm(XReg::x9, XReg::x9, 1);
            e.str32(XReg::x9, XReg::x11, 0);
        }
    }

    // CallTargetGuard (function-ref provenance). The handle is in x9 (loaded by
    // the caller: the CallTargetGuard op loads its src1, emit_indirect_call
    // loads the CallIndirect src1). Validates it against the allowlist bitset
    // before dispatch.
    //
    // v1.0 Tier 2 cross-module handles (plan_MACOS_ARM64.md Phase 8): if the
    // per-module records table is configured, a handle with bit 63 set is a
    // cross-module handle — it is NOT validated here (this is the INTRA-module
    // allowlist). The cross-module validation + dispatch happens at the call
    // site (emit_indirect_call, below) which reads the target module's own
    // allowlist from the records table. Skip the intra range / bit checks for a
    // cross-module handle so a valid `&mod::fn` (a huge value with bit 63 set)
    // does not wrongly fail THIS module's range check. Mirrors the tree-walker's
    // emit_call_target_guard cross_aware path (codegen.cpp). When the records
    // table is NOT configured, no bit-63 test is emitted — a cross-module handle
    // (huge) fails the intra range check below and traps, which is correct.
    //
    // The range check (handle < fn_slot_count) is emitted whenever the slot
    // count is known; the allowlist bit test only when the allowlist base is
    // configured (that base is process-local -> non-serializable).
    void emit_call_target_guard(int64_t allowlist_override = 0) {
        if (ctx.fn_slot_count <= 0) return;
        const int64_t allowlist_base = allowlist_override ? allowlist_override : ctx.fn_allowlist_base;
        const bool have_allowlist = (allowlist_base != 0);
        if (have_allowlist && non_serializable_reason.empty())
            non_serializable_reason = "function-reference allowlist storage is process-local";
        Label trap = e.alloc_label();
        // v1.0 Tier 2: if the records table is configured, test bit 63 of the
        // handle. A cross-module handle (bit 63 set) skips the intra guard —
        // the cross-module validation + dispatch is emit_indirect_call's job.
        // lsr x10, x9, 63 ; cbnz x10, cross_skip  (bit 63 -> 1 -> cross).
        const bool cross_aware = (ctx.module_handle_records_base != 0);
        Label cross_skip;
        if (cross_aware) {
            cross_skip = e.alloc_label();
            e.lsr_imm(XReg::x10, XReg::x9, 63);
            e.cbnz64(XReg::x10, cross_skip);
        }
        // if (handle >= fn_slot_count) trap  (unsigned)
        e.mov_reg_imm64(XReg::x10, int64_t(ctx.fn_slot_count));
        e.cmp_reg(XReg::x9, XReg::x10);
        e.b_cond(ArmCond::cs, trap);  // handle >= fn_slot_count -> out of range (cs = unsigned >=, same as hs)
        if (have_allowlist) {
            // x11 = allowlist_base + (handle >> 3)
            e.mov_reg_imm64(XReg::x11, allowlist_base);
            e.mov_reg(XReg::x12, XReg::x9);
            e.lsr_imm(XReg::x12, XReg::x12, 3);
            e.add_reg(XReg::x11, XReg::x11, XReg::x12);
            // x10 = handle & 7  (low 3 bits). ARM64 and-imm isn't exposed by the
            // emitter, so synthesize via lsl+lsr (drop high bits, then zero-extend
            // the low 3 back).
            e.mov_reg(XReg::x10, XReg::x9);
            e.lsl_imm(XReg::x10, XReg::x10, 61);
            e.lsr_imm(XReg::x10, XReg::x10, 61);
            // test bit: x12 = [x11]; (x12 >> x10) & 1
            e.ldurb(XReg::x12, XReg::x11, 0);
            e.lsr_reg(XReg::x12, XReg::x12, XReg::x10);
            // isolate bit 0: (byte >> bit) & 1. Without this mask a set HIGHER bit
            // in the same byte would make cbz skip the trap + authorize a slot
            // whose own bit is clear (call-target-provenance bypass). lsl 63 then
            // lsr 63 keeps only bit 0 (the same idiom used above for & 7).
            e.lsl_imm(XReg::x12, XReg::x12, 63);
            e.lsr_imm(XReg::x12, XReg::x12, 63);
            // if bit == 0 -> trap (cbz x12)
            e.cbz64(XReg::x12, trap);
        }
        Label after = e.alloc_label();
        e.b(after);
        e.bind(trap);
        emit_trap(int(TrapReason::BadCallTarget),
                  "call-target provenance: handle is not a registered function");
        e.bind(after);
        if (cross_aware)
            e.bind(cross_skip);  // cross handle's skip target lands here (past the intra guard)
    }

    // Bounds check (index < len). idx in x9, len in x10 (reg) or imm.
    void emit_bounds_check_reg(XReg idx_reg, XReg len_reg, bool report_ops = true) {
        e.cmp_reg(idx_reg, len_reg);
        if (ctx.audio.cold) {
            const TrapOpsA64 cops{idx_reg, false, len_reg, 0};
            e.b_cond(ArmCond::cs, cold_trap(int(TrapReason::BoundsCheck), "bounds check: index out of range", report_ops ? &cops : nullptr));
            return;
        }
        Label ok = e.alloc_label();
        e.b_cond(ArmCond::cc, ok);
        const TrapOpsA64 ops{idx_reg, false, len_reg, 0};
        emit_trap(int(TrapReason::BoundsCheck), "bounds check: index out of range", report_ops ? &ops : nullptr);
        e.bind(ok);
    }
    void emit_bounds_check_imm(XReg idx_reg, int64_t len, bool report_ops = true) {
        // cmp idx, #len (len must fit imm12; else materialize). Use unsigned.
        if (len >= 0 && len <= 0xFFF) {
            e.cmp_reg_imm(idx_reg, uint32_t(len));
        } else {
            e.mov_reg_imm64(XReg::x10, len);
            e.cmp_reg(idx_reg, XReg::x10);
        }
        if (ctx.audio.cold) {
            const TrapOpsA64 cops{idx_reg, true, XReg::x10, len};
            e.b_cond(ArmCond::cs, cold_trap(int(TrapReason::BoundsCheck), "bounds check: index out of range", report_ops ? &cops : nullptr));
            return;
        }
        Label ok = e.alloc_label();
        e.b_cond(ArmCond::cc, ok);
        const TrapOpsA64 ops{idx_reg, true, XReg::x10, len};
        emit_trap(int(TrapReason::BoundsCheck), "bounds check: index out of range", report_ops ? &ops : nullptr);
        e.bind(ok);
    }

    // Integer div/mod with div-by-zero + signed-overflow guards (mirrors
    // emit_x64's emit_integer_divmod). On entry: x9 = dividend, x10 = divisor.
    // ARM64 has sdiv/udiv + msub (Mod = dividend - (div*quotient)). The full
    // implementation is emit_int_divmod_instr (operand load + guards + divide
    // + msub for mod).

    // materialize a context_t field address into dst (for out-of-ldur-range
    // offsets). dst = x19 + off.
    void materialize_ctx_addr(XReg dst, int32_t off) {
        if (off == 0) { e.mov_reg(dst, XReg::x19); return; }
        if (off > 0 && off <= 0xFFF) {
            e.add_reg_imm(dst, XReg::x19, uint32_t(off));
        } else if (off < 0 && -off <= 0xFFF) {
            e.sub_reg_imm(dst, XReg::x19, uint32_t(-off));
        } else {
            e.mov_reg_imm64(dst, int64_t(off));
            e.add_reg(dst, XReg::x19, dst);
        }
    }
    // Load/store a context_t field (32 or 64 bit) via [x19 + off], handling
    // offsets outside the ldur/stur imm9 range (±256) by materializing the addr.
    // dst is a scratch (x9/x10/x11) — not x19. plan_MACOS_ARM64.md Phase 5.
    void ld_ctx64(XReg dst, int32_t off) {
        if (off >= -256 && off <= 255) e.ldur64(dst, XReg::x19, off);
        else { materialize_ctx_addr(dst, off); e.ldr64(dst, dst, 0); }
    }
    void ld_ctx32(XReg dst, int32_t off) {
        if (off >= -256 && off <= 255) e.ldur32(dst, XReg::x19, off);
        else { materialize_ctx_addr(dst, off); e.ldr32(dst, dst, 0); }
    }
    void st_ctx64(XReg src, int32_t off) {
        if (off >= -256 && off <= 255) e.stur64(src, XReg::x19, off);
        else { XReg a = (src == XReg::x11) ? XReg::x12 : XReg::x11;
               materialize_ctx_addr(a, off); e.str64(src, a, 0); }
    }
    void st_ctx32(XReg src, int32_t off) {
        if (off >= -256 && off <= 255) e.stur32(src, XReg::x19, off);
        else { XReg a = (src == XReg::x11) ? XReg::x12 : XReg::x11;
               materialize_ctx_addr(a, off); e.str32(src, a, 0); }
    }

    // Dynamic byte copy: x10 = dst, x12 = src, x11 = byte count (0..MAX).
    // Uses x9 as scratch; preserves x19, x29, x20, x21..x24, x30, sp.
    void emit_copy_dyn_bytes() {
        Label loop8 = e.alloc_label(), loop1 = e.alloc_label(), done = e.alloc_label();
        e.bind(loop8);
        e.cmp_reg_imm(XReg::x11, 8);
        e.b_cond(ArmCond::cc, loop1);
        e.ldur64(XReg::x9, XReg::x12, 0);
        e.stur64(XReg::x9, XReg::x10, 0);
        e.add_reg_imm(XReg::x12, XReg::x12, 8);
        e.add_reg_imm(XReg::x10, XReg::x10, 8);
        e.sub_reg_imm(XReg::x11, XReg::x11, 8);
        e.b(loop8);
        e.bind(loop1);
        e.cbz64(XReg::x11, done);
        e.ldurb(XReg::x9, XReg::x12, 0);
        e.sturb(XReg::x9, XReg::x10, 0);
        e.add_reg_imm(XReg::x12, XReg::x12, 1);
        e.add_reg_imm(XReg::x10, XReg::x10, 1);
        e.sub_reg_imm(XReg::x11, XReg::x11, 1);
        e.b(loop1);
        e.bind(done);
    }

    // ─── prologue / epilogue ───
    // AAPCS64: stp x29,x30,[sp,-16]! ; mov x29,sp ; sub sp,sp,frame_size ;
    // stur x20,[x29,rbx_save_offset]. frame_size is round16 so sp stays
    // 16-byte aligned. x19 (ctx) is callee-saved + installed by the thunk; we
    // do NOT clobber it, so we do not save it (preserved implicitly).
    //
    // Precise GC: shadow-stack frame-record maintenance. The prologue links a
    // GcFrameRecord (in the frame's reserved 24-byte region at gc_rec_off)
    // onto context_t::gc_frame_head; the epilogue unlinks it. The collector
    // walks the chain from the head. Emitted only when gc_active() (use_gc_env)
    // AND a record region was reserved (gc_rec_off != 0) AND a gc_map was built.
    // The head is addressed via [x19 + off] when use_context_reg, else via the
    // baked gc_frame_head_ptr. CRITICAL: the epilogue must NOT clobber x0 (the
    // i64 return value) — uses x10 as the scratch (volatile, not x0). Mirrors
    // emit_x64 (thin_emit.cpp:692-727).
    void emit_load_gc_head(XReg dst) {
        if (ctx.use_context_reg) {
            int32_t off = context_offsets::gc_frame_head();
            if (off >= -256 && off <= 255) e.ldur64(dst, XReg::x19, off);
            else { materialize_off(dst, XReg::x19, off); e.ldr64(dst, dst, 0); }
        } else {
            e.mov_reg_imm64(dst, reinterpret_cast<int64_t>(ctx.gc_frame_head_ptr));
            e.ldr64(dst, dst, 0);
        }
    }
    void emit_store_gc_head(XReg src) {
        if (ctx.use_context_reg) {
            int32_t off = context_offsets::gc_frame_head();
            if (off >= -256 && off <= 255) e.stur64(src, XReg::x19, off);
            else { materialize_off(XReg::x10, XReg::x19, off); e.str64(src, XReg::x10, 0); }
        } else {
            XReg scratch = (src == XReg::x10) ? XReg::x11 : XReg::x10;
            e.mov_reg_imm64(scratch, reinterpret_cast<int64_t>(ctx.gc_frame_head_ptr));
            e.str64(src, scratch, 0);
        }
    }
    void emit_gc_frame_record_prologue() {
        if (!gc_active() || thf.frame.gc_rec_off == 0 || !gc_map) return;
        // Zero all mapped GC pointer slots BEFORE linking the record so an
        // early collect never observes stale stack bytes (uses xzr + x10 only,
        // preserving all incoming AAPCS64 argument registers x0-x7).
        for (int32_t off : gc_map->offs) frame_store64(XReg::xzr, off);
        // prev = head  (store the current head into [x29 + gc_rec_off])
        emit_load_gc_head(XReg::x9);
        frame_store64(XReg::x9, thf.frame.gc_rec_off);
        // frame_base = x29  (store the frame pointer into [x29 + gc_rec_base_off])
        frame_store64(XReg::x29, thf.frame.gc_rec_base_off);
        // map = gc_map.get()  (store the map ptr into [x29 + gc_rec_map_off])
        e.mov_reg_imm64(XReg::x9, reinterpret_cast<int64_t>(gc_map.get()));
        frame_store64(XReg::x9, thf.frame.gc_rec_map_off);
        // head = &record  (x29 + gc_rec_off)
        materialize_frame_addr(XReg::x9, thf.frame.gc_rec_off);
        emit_store_gc_head(XReg::x9);
    }
    void emit_gc_frame_record_epilogue() {
        if (!gc_active() || thf.frame.gc_rec_off == 0 || !gc_map) return;
        // head = prev  (load prev from [x29 + gc_rec_off] into x10 — NOT x0)
        frame_load64(XReg::x10, thf.frame.gc_rec_off);
        emit_store_gc_head(XReg::x10);
    }
    void emit_prologue() {
        // stp x29, x30, [sp, -16]!  — pre-indexed store pair.
        // Encoding: STP X-reg pre-indexed: 0xA9BF0000 | (Rm=30<<(15+10)) ...
        // The Arm64Emitter does not expose stp/ldp; emit the raw encoding.
        // STP <Xt1>, <Xt2>, [<Xn|SP>, #imm]!  (pre-index, 64-bit, imm=-16/8=-2)
        //   encoding: 1 0 1 0 1 0 0 1 0 0 imm7 Rt2 Rn Rt  (pre-index L=0)
        //   base = 0xA9800000 (pre-index, 64-bit, store); imm7 = offset/8 = -2
        //   imm7 is signed 7-bit at bits[21:15]; -2 = 0x7E.
        // Rt2=x30(30)<<10, Rn=sp(31)<<5, Rt=x29(29)
        e.insn(0xA9800000u | (uint32_t(-2 & 0x7F) << 15)
               | (uint8_t(XReg::x30) << 10) | (uint8_t(XReg::sp) << 5)
               | uint8_t(XReg::x29));
        // mov x29, sp  — ADD-based (mov_reg uses ORR, which treats reg 31 as
        // XZR, so it cannot read/write SP). add x29, sp, #0 is the canonical
        // alias of `mov x29, sp` and uses SP for both Rd and Rn.
        e.add_reg_imm(XReg::x29, XReg::sp, 0);
        // sub sp, sp, frame_size  (frame_size round16).
        // CRITICAL: the register-form sub (0xCB000000, "Subtract (shifted
        // register)") treats R31 as XZR, NOT SP — so `sub_reg(sp, sp, x9)`
        // silently encodes `sub xzr, xzr, x9` (a discarded subtraction) and
        // NEVER decrements SP. For frame_size > 0xFFF the prior code hit this
        // path and left SP unchanged, so every frame store (stur to [x29 +
        // negative offset]) wrote BELOW the real stack into the caller's frame /
        // redzone / unmapped memory — miscompiling any function whose rounded
        // frame exceeds 4096 bytes (e.g. self-hosted keyword_kind=4112,
        // lex=6064). The bug is context-dependent: only large functions
        // trigger it, so small standalone repros compiled correctly.
        //
        // Fix: use the IMMEDIATE-form sub (0xD1000000, "Subtract (immediate)"),
        // which IS SP-aware (R31 = SP). It encodes a 12-bit unsigned immediate,
        // optionally shifted left by 12 (so 0..4095 unshifted + 0..0xFFF000 in
        // 4096-steps shifted). frame_size is round16; split it into a low
        // unshifted part (<= 0xFFF) + a high shifted-by-12 part (multiples of
        // 4096) and emit two SP-aware immediate subs. This covers frame sizes
        // up to ~16.7MB (0xFFF + 0xFFF<<12) — far beyond any realistic
        // function (the largest self-hosted fn is ~6KB). For a pathological
        // larger frame, fall back to a per-4K-chunk loop (also immediate-form,
        // SP-aware) so SP is always decremented correctly.
        //
        // STACK PROBING: a frame that spans a guard page must touch every page
        // on the way down, or a deep call chain can step SP straight over the
        // guard (one sub of up to the 32 KB frame budget plus temps) and the
        // frame's stores land in whatever mapping lies below the stack. Small
        // frames (< kProbeFrameMin) need no probe: the callee's own `stp
        // x29,x30,[sp,#-16]!` touches within 4 KB of our frame top. Larger
        // frames are allocated in 4 KB steps (`sub sp,sp,#1,lsl #12`) with
        // `str xzr,[sp]` after each step (touching AT the new SP, never below
        // it, so a signal cannot observe an unallocated write), then the
        // sub-page remainder, then a final touch at the frame bottom. 4 KB is
        // the smallest page/guard granule on any AArch64 host (macOS uses
        // 16 KB). SP stays 16-aligned at every touch (4096 and the round16
        // remainder are multiples of 16). x9 is the only scratch: x0-x8 /
        // v0-v7 still hold the incoming arguments.
        const int32_t fs = frame_total;
        if (fs < 0 || (fs & 15) != 0)
            throw std::runtime_error("emit_arm64: internal: frame size not 16-byte aligned");
        constexpr int32_t kProbeFrameMin = 4096 - 64;
        if (fs < kProbeFrameMin) {
            if (fs > 0) e.sub_reg_imm(XReg::sp, XReg::sp, uint32_t(fs));
        } else {
            uint32_t pages = uint32_t(fs) >> 12;          // full 4 KB steps
            uint32_t rem = uint32_t(fs) & 0xFFFu;         // < 4096, multiple of 16
            if (pages <= 4) {
                for (uint32_t i = 0; i < pages; ++i) {
                    e.sub_reg_imm(XReg::sp, XReg::sp, 1, /*sh12=*/true);
                    e.str64(XReg::xzr, XReg::sp, 0);       // str xzr, [sp]
                }
            } else {
                e.mov_reg_imm64(XReg::x9, int64_t(pages));
                Label probe = e.alloc_label();
                e.bind(probe);
                e.sub_reg_imm(XReg::sp, XReg::sp, 1, /*sh12=*/true);
                e.str64(XReg::xzr, XReg::sp, 0);           // str xzr, [sp]
                e.sub_reg_imm(XReg::x9, XReg::x9, 1);
                e.cbnz64(XReg::x9, probe);
            }
            if (rem != 0) {
                e.sub_reg_imm(XReg::sp, XReg::sp, rem);
                e.str64(XReg::xzr, XReg::sp, 0);           // touch the frame bottom
            }
        }
        // stur x20, [x29, rbx_save_offset]  (plan_frame sized frame_total to
        // cover this slot; re-checked here as defence in depth.)
        int32_t rso = thf.frame.rbx_save_offset;
        check_frame_span(rso, 8, "x20 save");
        if (rso >= -256 && rso <= 255) {
            e.stur64(XReg::x20, XReg::x29, rso);
        } else {
            materialize_frame_addr(XReg::x10, rso);
            e.str64(XReg::x20, XReg::x10, 0);
        }
        // Stage 3: save additional callee-saved registers used by ARM64 regalloc.
        // x20 is already saved above; skip it.
        if (ra && ra->enabled) {
            for (size_t i = 0; i < ra->used_reg_ids.size(); ++i) {
                XReg r = XReg(ra->used_reg_ids[i]);
                if (r == XReg::x20) continue;
                int32_t off = ra->save_offsets[i];
                check_frame_span(off, 8, "regalloc save");
                if (off >= -256 && off <= 255) {
                    e.stur64(r, XReg::x29, off);
                } else {
                    materialize_frame_addr(XReg::x10, off);
                    e.str64(r, XReg::x10, 0);
                }
            }
        }
        // Precise GC: link this frame's record onto the shadow stack. x9 is
        // volatile + free here (no value live yet).
        emit_gc_frame_record_prologue();
    }
    void emit_epilogue() {
        // Precise GC: unlink this frame's record BEFORE tearing down the frame
        // (the record lives in this frame). Uses x10 (NOT x0, which holds the
        // i64 return value at every exit).
        emit_gc_frame_record_epilogue();
        // Stage 3: restore callee-saved registers used by ARM64 regalloc (x20 below).
        if (ra && ra->enabled) {
            for (size_t i = 0; i < ra->used_reg_ids.size(); ++i) {
                XReg r = XReg(ra->used_reg_ids[i]);
                if (r == XReg::x20) continue;
                int32_t off = ra->save_offsets[i];
                check_frame_span(off, 8, "regalloc restore");
                if (off >= -256 && off <= 255) {
                    e.ldur64(r, XReg::x29, off);
                } else {
                    materialize_frame_addr(XReg::x10, off);
                    e.ldr64(r, XReg::x10, 0);
                }
            }
        }
        // ldur x20, [x29, rbx_save_offset]
        int32_t rso = thf.frame.rbx_save_offset;
        check_frame_span(rso, 8, "x20 restore");
        if (rso >= -256 && rso <= 255) {
            e.ldur64(XReg::x20, XReg::x29, rso);
        } else {
            materialize_frame_addr(XReg::x10, rso);
            e.ldr64(XReg::x20, XReg::x10, 0);
        }
        // mov sp, x29  — ADD-based (mov_reg/ORR cannot write SP).
        e.add_reg_imm(XReg::sp, XReg::x29, 0);
        // ldp x29, x30, [sp], 16  — post-index load pair.
        // LDP post-index 64-bit: 0xA8C00000 | (imm7<<15) | (Rt2<<10) | (Rn<<5) | Rt
        //   imm7 = 16/8 = 2; Rt2=x30, Rn=sp, Rt=x29
        e.insn(0xA8C00000u | (uint32_t(2 & 0x7F) << 15)
               | (uint8_t(XReg::x30) << 10) | (uint8_t(XReg::sp) << 5)
               | uint8_t(XReg::x29));
        // ret
        e.ret();
    }

    // ─── frame plan (runs before the prologue) ───
    static bool is_call_op(ThinOp op) {
        return op == ThinOp::CallNative || op == ThinOp::CallScript ||
               op == ThinOp::CallIndirect || op == ThinOp::CallCrossModule;
    }
    static bool is_two_word(const Type* t) { return t && (t->is_slice || t->is_lambda); }
    // Does this instruction define a {ptr,len} (slice/lambda) result that the
    // emitter pins through pin_slice_dst?
    bool defines_slice_result(const ThinInstr& in) const {
        if (in.dst == 0) return false;
        if (in.op == ThinOp::MakeSlice) return true;
        if (is_call_op(in.op)) {
            if (is_registered_struct(in.ret_type, structs()) ||
                (in.ret_type && in.ret_type->array_len > 0)) return false;
            return is_two_word(in.ret_type);
        }
        switch (in.op) {
        case ThinOp::Move:
            // a Move's type may come from its source at emit time; an untyped,
            // unhomed Move gets a (possibly unused) 16-byte home.
            return is_two_word(in.meta.type) || (!in.meta.type && in.meta.frame_off == 0);
        case ThinOp::LoadFrame: case ThinOp::LoadGlobal:
        case ThinOp::ConstStringRef: case ThinOp::StringDecrypt:
            return is_two_word(in.meta.type);
        default:
            return false;
        }
    }
    // Frame byte ranges [lo, hi) an instruction WRITES directly (x29-relative;
    // pointer-based stores are not modelled). Used to find values whose home
    // slot is overwritten while they are still live.
    struct FrameRange { int64_t lo, hi; VReg by = 0; };  // by: the VReg whose home-pin this is
    bool pins_to_meta_slot(const ThinInstr& in) const {
        switch (in.op) {
        case ThinOp::MakeSlice: case ThinOp::IndexAddr: case ThinOp::CopyBytes:
        case ThinOp::StoreFrame: case ThinOp::StoreAddr: case ThinOp::StoreGlobal:
        case ThinOp::StructLitInit: case ThinOp::ArrayLitInit:
        case ThinOp::CatchEntry: case ThinOp::StringDecrypt:
            return false;
        case ThinOp::LoadFrame:
            return in.src1 != 0;          // ordinary loads READ meta.frame_off
        default:
            if (is_call_op(in.op))
                return !(is_registered_struct(in.ret_type, structs()) ||
                         (in.ret_type && in.ret_type->array_len > 0));
            return in.dst != 0;
        }
    }
    void frame_writes(const ThinInstr& in, std::vector<FrameRange>& out) const {
        auto add = [&](int64_t lo, int64_t len) { if (lo != 0 && len > 0) out.push_back({lo, lo + len}); };
        const Type* t = in.meta.type;
        switch (in.op) {
        case ThinOp::StoreFrame:
            if (in.src2 != 0) return;     // through a computed address
            add(in.meta.frame_off, is_two_word(t) ? 16
                : (in.meta.field_off != 0 ? std::max<int32_t>(in.meta.width, 1) : 8));
            return;
        case ThinOp::StructLitInit: case ThinOp::ArrayLitInit:
            add(int64_t(in.meta.frame_off) + in.meta.field_off,
                is_two_word(t) ? 16 : std::max<int32_t>(value_bytes(t, structs()), 1));
            return;
        case ThinOp::CopyBytes: {
            const bool global = in.meta.base_kind == AbsFixup::GlobalsBase;
            if (in.dst == 0 && !(global && in.src1 != 0)) add(in.meta.frame_off, in.meta.len);
            return;
        }
        case ThinOp::CatchEntry:
            add(in.meta.frame_off, 8);
            if (in.meta.field_off != 0) add(in.meta.field_off, 8);
            if (in.meta.data_temp_off != 0)
                add(in.meta.data_temp_off, 8 + context_t::MAX_THROWN_PAYLOAD_BYTES);
            return;
        case ThinOp::StringDecrypt:
            add(in.meta.data_temp_off != 0 ? in.meta.data_temp_off : in.meta.frame_off, in.meta.len);
            add(in.meta.frame_off, 16);
            return;
        default: break;
        }
        if (is_call_op(in.op) && !pins_to_meta_slot(in)) {
            // struct-by-ptr return into a frame slot: the callee writes it
            int32_t afo0 = in.arg_frame_offs.empty() ? -1 : in.arg_frame_offs[0];
            VReg a0 = in.args.empty() ? 0 : in.args[0];
            if (a0 == 0 && afo0 != -1) add(afo0, std::max<int32_t>(value_bytes(in.ret_type, structs()), 8));
            return;
        }
        if (in.dst != 0 && pins_to_meta_slot(in) && !ra_in_reg(in.dst)) {
            add(in.meta.frame_off, defines_slice_result(in) ? 16 : 8);
            if (!out.empty()) out.back().by = in.dst;
        }
    }
    // Collect the defined-VReg set and allocate homes below the lowering's
    // frame (frame_total = round16(frame_size) + extension):
    //  * a 16-byte home for every slice result the lowering left unhomed
    //    (MakeSlice always: its meta.frame_off is the BACKING array base);
    //  * a PRIVATE home for a value whose natural home is a slot that is
    //    written again while the value is still live (F121). An ordinary
    //    LoadFrame homes its dst AT the variable's (mutable) slot, and a
    //    forwarded `Move` from the forward pass keeps the variable's slot as
    //    its frame_off; `x + (x = 5)`, or a load whose live range a pass
    //    extended past a later store to the same local, then read the NEW
    //    value. Such a value is also stored to its private slot at its def.
    void plan_frame() {
        int64_t base = int64_t(thf.frame.frame_size);
        if (base < 0) throw std::runtime_error("emit_arm64: negative frame_size");
        base = (base + 15) & ~int64_t(15);
        // The prologue's x20 save slot [x29 + rbx_save_offset, +8) must lie
        // inside the allocated frame (R2-1 / RC51). The .em validator only
        // bounds it by frame_size when frame_size > 0, so a loaded leaf with
        // frame_size 0 and rbx_save_offset -1 MiB was accepted and the
        // prologue wrote x20 1 MiB below SP (outside every frame / guard).
        // A slot reaching [x29+0] (saved x29/x30) fails the compile; a slot
        // below the lowered frame grows the frame to cover it, so the
        // THIN_MAX_FRAME_BYTES cap below then bounds it too.
        {
            const int64_t rso = int64_t(thf.frame.rbx_save_offset);
            if (rso >= 0 || rso + 8 > 0)
                throw std::runtime_error(
                    "emit_arm64: x20 save slot (rbx_save_offset " + std::to_string(rso) +
                    ") overlaps the saved x29/x30 pair or the caller's frame");
            base = std::max(base, (-rso + 15) & ~int64_t(15));
        }
        if (ra && ra->enabled) {
            if (ra->used_reg_ids.size() != ra->save_offsets.size())
                throw std::runtime_error(
                    "emit_arm64: regalloc used_reg_ids/save_offsets size mismatch");
            for (size_t i = 0; i < ra->used_reg_ids.size(); ++i) {
                if (!is_arm64_pool_reg(ra->used_reg_ids[i]))
                    throw std::runtime_error(
                        "emit_arm64: regalloc assigned non-pool register id " +
                        std::to_string(ra->used_reg_ids[i]));
                const int64_t so = int64_t(ra->save_offsets[i]);
                if (so >= 0 || so + 8 > 0)
                    throw std::runtime_error(
                        "emit_arm64: regalloc save slot (offset " + std::to_string(so) +
                        ") overlaps the saved x29/x30 pair or the caller's frame");
                base = std::max(base, (-so + 15) & ~int64_t(15));
            }
            for (const auto& [v, a] : ra->map) {
                (void)v;
                if (a.in_reg && !is_arm64_pool_reg(a.reg_id))
                    throw std::runtime_error(
                        "emit_arm64: regalloc map assigned non-pool register id " +
                        std::to_string(a.reg_id));
            }
            for (const auto& [off, rid] : ra->frame_reg_map) {
                (void)off;
                if (!is_arm64_pool_reg(rid))
                    throw std::runtime_error(
                        "emit_arm64: regalloc frame_reg_map assigned non-pool register id " +
                        std::to_string(rid));
            }
        }
        int64_t next = base;
        // THIN_MAX_FRAME_BYTES bounds the FINAL frame (lowered frame + the
        // x20 save slot + every emitter home; the only bytes above
        // frame_total are the 16-byte x29/x30 pair). Script-thread /
        // coroutine depth budgets are sized from it, so a larger frame
        // (e.g. many F121 private homes on top of a just-under-limit lowered
        // frame) overran a worker stack before the StackOverflow depth trap
        // fired (SIGBUS, RC51/RC23).
        auto alloc = [&](int64_t bytes) -> int32_t {
            next += bytes;
            if (next > THIN_MAX_FRAME_BYTES)
                throw std::runtime_error(
                    "emit_arm64: stack frame exceeds the " + std::to_string(THIN_MAX_FRAME_BYTES) +
                    "-byte limit for one function (locals + compiler temporaries + value homes); "
                    "split the function");
            return -int32_t(next);
        };
        if (base > THIN_MAX_FRAME_BYTES) (void)alloc(0);   // throws
        LtMark lt;
        struct Pos { uint32_t b, i; };
        struct Def { VReg v; Pos at; int64_t lo, hi; bool two; };
        // Precise GC roots are only the lowering's gc_ptr_frame_offs: a GC word
        // copied into an emitter slot would be UNROOTED, so under gc_env a def
        // whose natural home overlaps a GC root slot, and any lambda value,
        // never gets a private home (same rule as x64). The lowering snapshots
        // operands a later operand reassigns into rooted temps instead.
        auto result_is_lambda = [&](const ThinInstr& in) {
            const Type* t = is_call_op(in.op) ? in.ret_type : in.meta.type;
            return t && t->is_lambda;
        };
        std::vector<std::pair<int64_t, int64_t>> gc_roots;
        if (gc_active())
            for (int32_t o : thf.frame.gc_ptr_frame_offs) gc_roots.push_back({o, int64_t(o) + 8});
        auto overlaps_gc_root = [&](int64_t lo, int64_t hi) {
            for (const auto& r : gc_roots) if (lo < r.second && r.first < hi) return true;
            return false;
        };
        auto result_is_float = [&](const ThinInstr& in) {
            const Type* t = is_call_op(in.op) ? in.ret_type : in.meta.type;
            return in.op != ThinOp::IndexAddr && t && t->is_float();
        };
        struct RegOnly { VReg v; Pos at; bool fp; };
        std::vector<RegOnly> reg_only;   // scalar defs with no natural home
        std::vector<Def> defs;                                  // home-slot defs
        // the reads of every VReg: a list per VReg (head by number, nodes in one array). Only "is there a read, is every read here, where is the
        // last one" is asked of it, so the order of a list does not matter.
        struct UNode { Pos p; uint32_t next; };
        VTab<uint32_t, kVtFrameUse> use_head(dense_n_);
        std::vector<UNode> unodes;
        unodes.reserve(64);
        unodes.push_back({{0, 0}, 0});   // node 0 ends a list
        struct WEnt { uint32_t b, i; FrameRange r; };
        std::vector<WEnt> writes;   // in program order
        std::vector<FrameRange> wtmp;
        std::vector<int64_t> taken;
        for (const auto& bk : thf.blocks)
            for (const auto& in : bk.instrs)
                if (in.op == ThinOp::FieldAddr && in.src1 == 0 && in.meta.frame_off + in.meta.field_off < 0)
                    taken.push_back(int64_t(in.meta.frame_off) + in.meta.field_off);
        std::sort(taken.begin(), taken.end()); taken.erase(std::unique(taken.begin(), taken.end()), taken.end());
        auto use = [&](VReg v, Pos p, bool two) {
            if (v == 0) return;
            unodes.push_back({p, use_head[v]});
            use_head[v] = uint32_t(unodes.size() - 1);
            if (two) {
                unodes.push_back({p, use_head[v + 1]});
                use_head[v + 1] = uint32_t(unodes.size() - 1);
            }
        };
        for (uint32_t b = 0; b < thf.blocks.size(); ++b) {
            const ThinBlock& blk = thf.blocks[b];
            for (uint32_t i = 0; i < blk.instrs.size(); ++i) {
                const ThinInstr& in = blk.instrs[i];
                const Pos p{b, i};
                const bool two_meta = is_two_word(in.meta.type);
                // ── uses ──
                if (in.op == ThinOp::CopyBytes) {
                    use(in.dst, p, false);          // CopyBytes' dst is the dest PTR
                } else {
                    use(in.src1, p, two_meta || in.op == ThinOp::IndexAddr);
                    use(in.src2, p, false);
                }
                for (size_t a = 0; a < in.args.size(); ++a) {
                    const Type* at = a < in.arg_types.size() ? in.arg_types[a] : nullptr;
                    use(in.args[a], p, is_two_word(at));
                }
                // ── direct frame writes ──
                wtmp.clear();
                frame_writes(in, wtmp);
                if (is_call_op(in.op)) for (int64_t t : taken) wtmp.push_back({t, t + 8});
                for (const FrameRange& r : wtmp) writes.push_back({b, i, r});
                // ── defs ──
                if (in.dst == 0 || in.op == ThinOp::CopyBytes) continue;
                const bool two = defines_slice_result(in);
                if (two && !ext_slice_home.count(in.dst) &&
                    (in.op == ThinOp::MakeSlice || in.meta.frame_off == 0))
                    ext_slice_home[in.dst] = alloc(16);
                // a scalar result with no frame home lives only in x9 / v0
                // (skip values assigned a callee-saved register by regalloc).
                if (!two && !ra_in_reg(in.dst) &&
                    (in.op == ThinOp::IndexAddr ||
                     (pins_to_meta_slot(in) && in.meta.frame_off == 0)))
                    reg_only.push_back({in.dst, p, result_is_float(in)});
                const bool ordinary_load = in.op == ThinOp::LoadFrame && in.src1 == 0;
                if (!ra_in_reg(in.dst) && in.meta.frame_off != 0 &&
                    (ordinary_load || pins_to_meta_slot(in)) &&
                    !(gc_active() && result_is_lambda(in)) &&
                    !overlaps_gc_root(in.meta.frame_off, int64_t(in.meta.frame_off) + (two ? 16 : 8)))
                    defs.push_back({in.dst, p, in.meta.frame_off,
                                    int64_t(in.meta.frame_off) + (two ? 16 : 8), two});
            }
            const Pos tp{b, uint32_t(blk.instrs.size())};
            use(blk.term.cond, tp, false);
            use(blk.term.ret, tp, is_two_word(thf.ret_type));
        }
        // Write index (bounded cost on untrusted, arbitrarily long functions):
        //  * narrow writes (<= kWideGranules 8-byte granules) are listed per
        //    granule in program order (block, index), so a query walks only
        //    the writes to the 1-2 granules of the value's slot;
        //  * wide writes (big aggregate copies) are kept per block in program
        //    order plus as a sorted union of ranges for whole-function queries.
        lt.to(LtPhase::PfScan);
        constexpr int64_t kWideGranules = 8;
        struct WRef { uint32_t b, i; VReg by; int64_t lo, hi; };
        auto gran = [](int64_t off) { return off >= 0 ? off / 8 : -((-off + 7) / 8); };
        // narrow writes by granule: (granule, index into narrow) sorted by granule, each granule's writes still in program order
        std::vector<WRef> narrow;
        struct GEnt { int64_t g; uint32_t k; };
        std::vector<GEnt> by_gran;
        std::vector<WRef> wide;   // program order (blocks ascend)
        std::vector<std::pair<int64_t, int64_t>> wide_union;
        for (const WEnt& w : writes) {
            const FrameRange& r = w.r;
            WRef ref{w.b, w.i, r.by, r.lo, r.hi};
            int64_t g0 = gran(r.lo), g1 = gran(r.hi - 1);
            if (g1 - g0 >= kWideGranules) {
                wide.push_back(ref);
                wide_union.push_back({r.lo, r.hi});
            } else {
                narrow.push_back(ref);
                for (int64_t g = g0; g <= g1; ++g) by_gran.push_back({g, uint32_t(narrow.size() - 1)});
            }
        }
        std::stable_sort(by_gran.begin(), by_gran.end(), [](const GEnt& a, const GEnt& b) { return a.g < b.g; });
        std::sort(wide_union.begin(), wide_union.end());
        {   // merge into disjoint sorted ranges
            std::vector<std::pair<int64_t, int64_t>> m;
            for (const auto& r : wide_union) {
                if (!m.empty() && r.first <= m.back().second) m.back().second = std::max(m.back().second, r.second);
                else m.push_back(r);
            }
            wide_union.swap(m);
        }
        auto gran_range = [&](int64_t g) {
            return std::equal_range(by_gran.begin(), by_gran.end(), GEnt{g, 0}, [](const GEnt& a, const GEnt& b) { return a.g < b.g; });
        };
        lt.to(LtPhase::PfIndex);
        auto ov = [](const WRef& w, int64_t lo, int64_t hi) { return w.lo < hi && lo < w.hi; };
        // Does a write (not a pin of `self`) overlapping [lo,hi) occur in
        // block b at an index strictly inside (after, before)?
        auto overlap_in = [&](VReg self, uint32_t b, uint32_t after, uint32_t before, int64_t lo, int64_t hi) {
            for (int64_t g = gran(lo); g <= gran(hi - 1); ++g) {
                const auto rg = gran_range(g);
                if (rg.first == rg.second) continue;
                // this granule's writes in program order: the first one after (b, after)
                auto first = std::lower_bound(rg.first, rg.second, std::make_pair(b, after + 1),
                    [&](const GEnt& e, const std::pair<uint32_t, uint32_t>& k) {
                        const WRef& w = narrow[e.k];
                        return w.b < k.first || (w.b == k.first && w.i < k.second); });
                for (auto p = first; p != rg.second; ++p) {
                    const WRef& w = narrow[p->k];
                    if (w.b != b || w.i >= before) break;
                    if (w.by != self && ov(w, lo, hi)) return true;
                }
            }
            auto first = std::lower_bound(wide.begin(), wide.end(), std::make_pair(b, after + 1),
                [](const WRef& w, const std::pair<uint32_t, uint32_t>& k) {
                    return w.b < k.first || (w.b == k.first && w.i < k.second); });
            for (auto p = first; p != wide.end() && p->b == b && p->i < before; ++p)
                if (ov(*p, lo, hi)) return true;
            return false;
        };
        // ... anywhere in the function (a value live across blocks)?
        auto overlap_anywhere = [&](VReg self, int64_t lo, int64_t hi) {
            for (int64_t g = gran(lo); g <= gran(hi - 1); ++g) {
                const auto rg = gran_range(g);
                for (auto p = rg.first; p != rg.second; ++p) {
                    const WRef& w = narrow[p->k];
                    if (w.by != self && ov(w, lo, hi)) return true;
                }
            }
            auto p = std::upper_bound(wide_union.begin(), wide_union.end(),
                                      std::make_pair(hi, std::numeric_limits<int64_t>::min()));
            if (p != wide_union.begin() && std::prev(p)->second > lo) return true;
            return false;
        };
        for (const Def& d : defs) {
            if (private_home.count(d.v)) continue;
            bool cross_block = false; uint32_t last = 0; bool any = false;
            for (int pass = 0; pass < (d.two ? 2 : 1) && !cross_block; ++pass) {
                const auto* hd = use_head.find(d.v + uint32_t(pass));
                for (uint32_t n = hd ? hd->second : 0; n != 0; n = unodes[n].next) {
                    const Pos& u = unodes[n].p;
                    if (u.b != d.at.b || u.i <= d.at.i) { cross_block = true; break; }
                    last = std::max(last, u.i); any = true;
                }
            }
            bool conflict = cross_block ? overlap_anywhere(d.v, d.lo, d.hi)
                                        : (any && overlap_in(d.v, d.at.b, d.at.i, last, d.lo, d.hi));
            if (conflict) private_home[d.v] = alloc(d.two ? 16 : 8);
        }
        lt.to(LtPhase::PfDefs);
        // Register-only scalars stay in x9 / v0 only when their sole consumer
        // is the very next instruction and that instruction reads them FIRST
        // (before anything else is loaded into x9 / v0). Anything else — a
        // second use, a use in another block, a call argument, a later
        // operand slot — gets an emitter home: optimisation passes (cse, gvn,
        // forward, licm) extend live ranges of addresses / temporaries the
        // lowering left unspilled, and the old emitter then read whatever x9
        // held ("trust x9"). With a home, load_int_vreg never has to guess.
        auto safe_next_use = [&](const RegOnly& r) -> bool {
            const auto* uh = use_head.find(r.v);
            if (!uh) return true;                               // unused
            const ThinBlock& blk = thf.blocks[r.at.b];
            for (uint32_t n = uh->second; n != 0; n = unodes[n].next)
                if (unodes[n].p.b != r.at.b || unodes[n].p.i != r.at.i + 1) return false;
            const VReg v = r.v;
            if (r.at.i + 1 == blk.instrs.size())                // the terminator
                return (blk.term.kind == TermKind::Branch && !r.fp && blk.term.cond == v) ||
                       (blk.term.kind == TermKind::Return && blk.term.ret == v);
            const ThinInstr& nx = blk.instrs[r.at.i + 1];
            for (VReg a : nx.args) if (a == v) return false;
            if (r.fp) {
                switch (nx.op) {
                case ThinOp::FAdd: case ThinOp::FSub: case ThinOp::FMul:
                case ThinOp::FDiv: case ThinOp::FMod: case ThinOp::Cmp:
                    return nx.src1 == v || nx.src2 == v;   // rhs->v1 first, lhs->v0 after
                case ThinOp::StoreFrame: case ThinOp::StoreAddr:
                    return nx.src1 == v && nx.src2 != v;
                case ThinOp::Move: case ThinOp::Cast: case ThinOp::StructLitInit:
                case ThinOp::ArrayLitInit: case ThinOp::StoreGlobal:
                    return nx.src1 == v;
                default: return false;
                }
            }
            switch (nx.op) {
            case ThinOp::LoadFrame:   return nx.src1 == v;
            case ThinOp::StoreFrame:  return nx.src2 != 0 ? (nx.src2 == v && nx.src1 != v) : nx.src1 == v;
            case ThinOp::StoreAddr:
            case ThinOp::IndexAddr:   return nx.src2 == v && nx.src1 != v;
            case ThinOp::BoundsCheck: return nx.src1 == v && nx.src2 != v;
            case ThinOp::CopyBytes:   return nx.dst == v;
            case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul: case ThinOp::And:
            case ThinOp::Or: case ThinOp::Xor: case ThinOp::Shl: case ThinOp::Shr:
            case ThinOp::Div: case ThinOp::Mod: case ThinOp::Cmp:
            case ThinOp::LAnd: case ThinOp::LOr:
                return nx.src1 == v;                            // src1 is loaded first
            case ThinOp::Move: case ThinOp::Cast: case ThinOp::Neg: case ThinOp::Not:
            case ThinOp::BitNot: case ThinOp::StructLitInit: case ThinOp::ArrayLitInit:
            case ThinOp::StoreGlobal: case ThinOp::GcDerefCheck:
                return nx.src1 == v;
            case ThinOp::Throw:
                return nx.src2 == 0 ? nx.src1 == v : (nx.src2 == v && nx.src1 != v);
            default: return false;
            }
        };
        for (const RegOnly& r : reg_only)
            if (!ext_slice_home.count(r.v) && !safe_next_use(r))
                ext_slice_home[r.v] = alloc(8);
        lt.to(LtPhase::PfRegOnly);
        // SP must stay 16-byte aligned (AAPCS64 faults on a misaligned SP
        // access): the 8-byte private homes can leave `next` at 8 mod 16.
        next = (next + 15) & ~int64_t(15);
        // GA-PLAT-01: the outgoing call-argument area lives at the bottom of the
        // frame, [sp, sp + out_area_bytes): the max over every call of its
        // stacked arguments (+ the native >16B aggregate copies). Reserving it
        // here keeps SP fixed for the whole body (16-byte aligned at every
        // call), puts it under the prologue's page probing, and counts it in
        // THIN_MAX_FRAME_BYTES and the script-stack sizing.
        {
            VTab<const Type*, kVtStTypes> st_types(dense_n_);   // same rule as the pre-seed in emit()
            for (const auto& blk : thf.blocks)
                for (const auto& in : blk.instrs) {
                    if (in.dst == 0 || in.op == ThinOp::CopyBytes) continue;
                    const bool call = in.op == ThinOp::CallNative || in.op == ThinOp::CallScript ||
                                      in.op == ThinOp::CallIndirect || in.op == ThinOp::CallCrossModule;
                    const Type* ty = call ? in.ret_type : in.meta.type;
                    auto& slot = st_types[in.dst];
                    if (!slot && ty) slot = ty;
                }
            int64_t out_area = 0;
            for (const auto& blk : thf.blocks)
                for (const auto& in : blk.instrs) {
                    if (in.op != ThinOp::CallNative && in.op != ThinOp::CallScript &&
                        in.op != ThinOp::CallIndirect && in.op != ThinOp::CallCrossModule) continue;
                    const bool ret_struct = is_registered_struct(in.ret_type, structs()) ||
                                            (in.ret_type && in.ret_type->array_len > 0);
                    const size_t arg_start = ret_struct ? 1 : 0;
                    const bool logical = (in.op == ThinOp::CallNative && !ret_struct &&
                                          in.arg_types.size() != in.args.size());
                    CallPlan cp = plan_call(in, arg_start, logical, [&](VReg v) -> const Type* {
                        auto it = st_types.find(v);
                        return it != st_types.end() ? it->second : nullptr;
                    });
                    out_area = std::max<int64_t>(out_area, cp.area_bytes);
                }
            out_area_bytes = int32_t(out_area);
            next += out_area;
        }
        if (next > THIN_MAX_FRAME_BYTES) (void)alloc(0);   // throws
        frame_total = int32_t(next);
        lt.to(LtPhase::PfOut);
    }

    // ─── audio.regs: values that live in a spare register ───
    // A number defined by one instruction, read only later in the same block, with no call between, and whose home slot nothing else
    // in the function names, stays in a register: its home is neither written nor read. The registers are ones this emitter never
    // writes by itself outside a call: x4-x7 (argument registers, written only when a call's arguments are marshalled), x16, x17 (no
    // use at all), and d17-d31 (v16 is the scratch of stacked float arguments). A trap path ends in a stub that never returns, so what it
    // clobbers does not matter. A window with a call inside takes none (a call clobbers x4-x7, x16, x17 and d17-d31); a value whose last
    // read IS a call (its argument) may sit in x16, x17 or d17-d31, which marshalling reads but never writes.
    VTab<int8_t, kVtTempReg> temp_reg_;
    // audio.consts: a constant read in its own block is made where it is used (a mov of the number into the register that wants it) and
    // never stored: no slot write, no slot read, and the value in x9 / v0 before the constant stays where it is.
    struct KonstInfo { bool fp = false, f32 = false; int64_t i = 0; double f = 0; };
    VTab<KonstInfo, kVtKonst> konst_;
    bool no_clobber_this_instr = false;
    void make_konst_int(XReg d, VReg v, const KonstInfo& k) {
        e.mov_reg_imm64(d, k.i);
        const Type* t = vreg_type(v);
        if (!(k.i >= 0 && k.i <= 127) && !normalize_is_noop(t)) normalize_reg(d, t);
    }
    static bool regs_op_ok(ThinOp op) {
        switch (op) {
        case ThinOp::ConstInt: case ThinOp::ConstBool: case ThinOp::ConstFloat: case ThinOp::Move: case ThinOp::LoadFrame:
        case ThinOp::StoreFrame: case ThinOp::StoreAddr: case ThinOp::LoadGlobal: case ThinOp::StoreGlobal:
        case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul: case ThinOp::And: case ThinOp::Or: case ThinOp::Xor:
        case ThinOp::Shl: case ThinOp::Shr: case ThinOp::Div: case ThinOp::Mod: case ThinOp::Neg: case ThinOp::Not:
        case ThinOp::BitNot: case ThinOp::FAdd: case ThinOp::FSub: case ThinOp::FMul: case ThinOp::FDiv: case ThinOp::Cmp:
        case ThinOp::LAnd: case ThinOp::LOr: case ThinOp::Cast: case ThinOp::FieldAddr: case ThinOp::IndexAddr:
        case ThinOp::BoundsCheck: case ThinOp::DivOverflowCheck: case ThinOp::IntOverflowCheck: case ThinOp::DepthCheck:
        case ThinOp::BudgetCheck:
            return true;
        default:
            return false;
        }
    }
    // The register class of a definition that goes through pin_int_dst / pin_float_dst with the value in x9 / v0: 1 whole number or bool,
    // 2 float, 0 none. Decided by the operation (a float compare has the operand type in meta.type, its result is a bool).
    int regs_def_class(const ThinInstr& in) const {
        const Type* ty = in.meta.type;
        auto plain = [&](const Type* t) { return t && !t->is_slice && !t->is_lambda && t->array_len == 0 && t->struct_name.empty() && !t->is_fn_handle; };
        switch (in.op) {
        case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul: case ThinOp::And: case ThinOp::Or: case ThinOp::Xor:
        case ThinOp::Shl: case ThinOp::Shr: case ThinOp::Div: case ThinOp::Mod: case ThinOp::Neg: case ThinOp::BitNot:
            return plain(ty) && ty->is_int() ? 1 : 0;
        case ThinOp::Not: case ThinOp::Cmp: case ThinOp::LAnd: case ThinOp::LOr:
            return 1;
        case ThinOp::FAdd: case ThinOp::FSub: case ThinOp::FMul: case ThinOp::FDiv:
            return plain(ty) && ty->is_float() ? 2 : 0;
        case ThinOp::Cast: case ThinOp::Move: case ThinOp::LoadGlobal:
            if (!plain(ty)) return 0;
            if (ty->is_float()) return 2;
            return (ty->is_int() || ty->prim == Prim::Bool) ? 1 : 0;
        default:
            return 0;
        }
    }
    void plan_temp_regs() {
        if ((!ctx.audio.regs && !ctx.audio.consts) || gc_active() || thf.blocks.empty()) return;
        // (the reads of every VReg, the definitions and the places a frame offset is named were counted by analyze())
        auto slot_ref_count = [&](int64_t off) { const auto* r = slot_refs_.find(slot_key(off)); return r ? r->second : 0; };
        struct Cand { VReg v; uint32_t def, last; bool fp, last_is_call; };
        std::vector<Cand> cands;
        for (uint32_t b = 0; b < thf.blocks.size(); ++b) {
            const ThinBlock& blk = thf.blocks[b];
            const uint32_t n = uint32_t(blk.instrs.size());
            cands.clear();
            for (uint32_t i = 0; i < n; ++i) {
                const ThinInstr& in = blk.instrs[i];
                const bool is_const = in.op == ThinOp::ConstInt || in.op == ThinOp::ConstBool || in.op == ThinOp::ConstFloat;
                int cls = 0;
                if (is_const) {
                    const Type* ct = in.meta.type;
                    const bool plain = ct && !ct->is_slice && !ct->is_lambda && ct->array_len == 0 && ct->struct_name.empty() && !ct->is_fn_handle;
                    if (ctx.audio.consts && plain) cls = in.op == ThinOp::ConstFloat ? (ct->is_float() ? 3 : 0) : ((ct->is_int() || ct->prim == Prim::Bool) ? 4 : 0);
                } else if (ctx.audio.regs) cls = regs_def_class(in);
                if (in.dst == 0 || cls == 0 || in.meta.frame_off == 0) continue;
                const VReg v = in.dst;
                if (def_n(v) != 1 || slot_ref_count(in.meta.frame_off) != 1) continue;
                if (private_home.count(v) || ext_slice_home.count(v) || ra_get(v) || ra_frame_off(v) != 0) continue;
                if (ra && ra->enabled && ra->frame_reg_map.count(in.meta.frame_off)) continue;
                const bool fp = cls == 2 || cls == 3;
                const auto* rd = rd_.find(v);
                if (!rd || rd->second.first <= i) continue;   // unread, or read before its definition (another block's loop)
                // every read must be in this block (a read elsewhere makes `multi` or another block)
                if (rd->second.multi || rd->second.blk != b) continue;
                cands.push_back({v, i, rd->second.last, fp, false});
            }
            if (cands.empty()) continue;
            // a call (or anything outside the known list) inside the window
            auto window_ok = [&](const Cand& c, bool& call_at_last) {
                call_at_last = false;
                for (uint32_t i = c.def + 1; i <= c.last && i < n; ++i) {
                    const ThinInstr& in = blk.instrs[i];
                    if (is_call_op(in.op)) {
                        if (i != c.last) return false;
                        call_at_last = true;
                        continue;
                    }
                    if (!regs_op_ok(in.op)) return false;
                }
                return true;
            };
            static const int8_t kIntPool[] = {16, 17, 4, 5, 6, 7};      // x16, x17 first: a call may read them
            static const int8_t kFpPool[] = {17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31};
            int64_t busy[136];   // register key (class * 100 + number) -> last read index of its current value, -1: none
            for (int64_t& x : busy) x = -1;
            for (const Cand& c0 : cands) {
                Cand c = c0;
                bool call_at_last = false;
                if (!window_ok(c, call_at_last)) continue;
                if (blk.instrs[c.def].op == ThinOp::ConstInt || blk.instrs[c.def].op == ThinOp::ConstBool || blk.instrs[c.def].op == ThinOp::ConstFloat) {
                    const ThinInstr& d = blk.instrs[c.def];
                    if (c.fp) {   // reads load it through x9: only a float operation of v0 / v1 may read it
                        bool ok = true;
                        for (uint32_t i = c.def + 1; i <= c.last && i < n; ++i) {
                            const ThinInstr& r = blk.instrs[i];
                            if (r.src1 != c.v && r.src2 != c.v) continue;
                            if (!(r.op == ThinOp::FAdd || r.op == ThinOp::FSub || r.op == ThinOp::FMul || r.op == ThinOp::FDiv)) ok = false;
                        }
                        if (!ok || c.last >= n) continue;
                    }
                    KonstInfo k; k.fp = c.fp; k.f32 = d.meta.is_f32 != 0; k.i = d.op == ThinOp::ConstBool ? (d.imm.i ? 1 : 0) : d.imm.i; k.f = d.imm.f;
                    konst_[c.v] = k;
                    continue;
                }
                if (!ctx.audio.regs) continue;
                // a read in a call's argument list for a register the marshalling writes (x4-x7) would be clobbered: only x16/x17 and d17+
                const int8_t* pool = c.fp ? kFpPool : kIntPool;
                const size_t pn = c.fp ? sizeof kFpPool : sizeof kIntPool;
                for (size_t k = 0; k < pn; ++k) {
                    const int8_t r = pool[k];
                    if (!c.fp && call_at_last && r < 16) continue;
                    const int key = (c.fp ? 100 : 0) + r;
                    if (busy[key] >= int64_t(c.def)) continue;
                    busy[key] = c.last;
                    temp_reg_[c.v] = int8_t(r + (c.fp ? 64 : 0));   // 64 and up: a float register
                    break;
                }
            }
        }
    }
    int32_t private_home_for(VReg v) const {
        auto it = private_home.find(v);
        return it != private_home.end() ? it->second : 0;
    }
    Label label_for(uint32_t block_id) const {
        if (block_id >= block_labels.size())
            throw std::runtime_error("emit_arm64: branch/label to an out-of-range block id");
        return block_labels[block_id];
    }

    // GA-PLAT-01: arguments that do not fit x0-x7 / v0-v7 travel on the stack
    // (AAPCS64 §6.4.2 stage C; see aapcs64_classify.hpp and
    // docs/spec/CODEGEN_SPEC_ARM64.md "Stack arguments"). The only remaining
    // refusal is the documented native-callee one the classifier throws (Apple:
    // a stacked argument to a native that is narrower than 8 bytes or not a
    // multiple of 8), reported with the function name. A slice at NGRN 7 is
    // split (pointer in x7, length in the first stack word).
    [[noreturn]] void fail_stack_args(const char* where, const std::string& what) const {
        throw std::runtime_error("emit_arm64: fn '" + thf.name + "': " + where + ": " + what);
    }
    // classify_aapcs64_arg (register-only), with the function named in its
    // diagnostic. Only used where the caller already knows the argument is
    // register-passed (the stack-state overload below decides that first).
    Aapcs64ArgClass classify_arg_or_fail(const Type* ty, int gp_idx, int fp_idx,
                                         const char* where) const {
        try {
            return classify_aapcs64_arg(ty, structs(), uint8_t(gp_idx), uint8_t(fp_idx));
        } catch (const std::runtime_error& ex) {
            throw std::runtime_error("emit_arm64: fn '" + thf.name + "': " + where +
                                     ": " + ex.what());
        }
    }
    // The stack-aware classification: advances the NGRN/NSRN/NSAA state.
    Aapcs64ArgClass classify_state_or_fail(const Type* ty, Aapcs64State& st, unsigned flags,
                                           const char* where) const {
        static const Type kI64 = [] { Type t; t.prim = Prim::I64; return t; }();
        try {
            return classify_aapcs64_arg(ty ? ty : &kI64, structs(), st, flags);
        } catch (const std::runtime_error& ex) {
            throw std::runtime_error("emit_arm64: fn '" + thf.name + "': " + where +
                                     ": " + ex.what());
        }
    }
    // The classifier flags for a call: Apple packing only matters to a C
    // native callee (ember callees use 8-byte slots on every OS).
    static unsigned call_flags(const ThinInstr& in) {
        unsigned f = 0;
        if (in.op == ThinOp::CallNative) {
            f |= kAapcs64Native;
#if defined(__APPLE__)
            f |= kAapcs64Apple;
#endif
        }
        return f;
    }

    // ─── param spills (AAPCS64, NOT Win64) ───
    // Recompute AAPCS64 placement from thf.frame.params TYPES (IGNORE the
    // Win64 word0/nwords fields). GP args -> x0-x7 (declaration order); FP args
    // -> v0-v7 (independent stream). Slice/lambda = 2 GP words (consecutive x
    // regs). Struct-by-value: classified via classify_aapcs64_arg (HFA ->
    // consecutive FP regs, <=16B composite -> GP words, >16B -> indirect ptr).
    //
    // STRUCT-BY-PTR RETURN (returns_struct_by_ptr): the hidden result-dest ptr
    // arrives in x8 (AAPCS64 indirect-result reg), NOT x0. The lowerer encodes
    // it as the FIRST param entry (p.ty == nullptr, the __struct_ret_ptr
    // sentinel). We spill x8 to struct_ret_ptr_offset and do NOT consume a GP
    // arg slot — the real params still start at x0. This mirrors emit_x64's
    // word-0 hidden-ptr spill but uses x8 (AAPCS64) instead of rcx (Win64).
    //
    // Parameters are NOT addressable as VRegs here: IR reads a parameter with
    // a LoadFrame of its slot (all the lowering ever emits). The legacy
    // "parameter words are VRegs 1..N" convention (still honoured by emit_x64
    // and thin_interp for hand-built IR) is not seeded: the lowering reuses
    // those numbers for its own temporaries, so any use of an undefined VReg
    // that collided with a parameter number — a pass/lowering bug — silently
    // read a script-chosen argument (a scalar used as an address, or a
    // {ptr, len} pair forged from two scalar parameters) instead of failing
    // closed (F21/F23/F26, R1). Such a use now reaches fail_unhomed.
    void emit_param_spills() {
        // If this function returns a struct by ptr, the hidden dest ptr
        // arrives in x8 (AAPCS64). Spill it to struct_ret_ptr_offset. The
        // lowerer's first param entry is the null sentinel for it; skip that
        // entry in the loop (p.ty == nullptr).
        if (thf.frame.returns_struct_by_ptr && thf.frame.struct_ret_ptr_offset != 0) {
            frame_store64(XReg::x8, thf.frame.struct_ret_ptr_offset);
        }

        // Incoming stack arguments (GA-PLAT-01): the prologue is
        // `stp x29,x30,[sp,#-16]!; mov x29,sp`, so the caller's SP at entry is
        // x29+16 and stacked argument byte k is at [x29 + 16 + k]. x13 = x29+16
        // is the base (x29-based accesses are frame-span checked, which only
        // admits the local frame, below x29). x13 is free here: the register
        // arguments live in x0-x8.
        Aapcs64State st;
        bool have_in_base = false;
        for (const auto& p : thf.frame.params) {
            const Type* pt = p.ty;
            if (pt == nullptr) continue;  // skip the __struct_ret_ptr sentinel
            const int gp_idx0 = st.gp, fp_idx0 = st.fp;   // registers before this param
            Aapcs64ArgClass sc = classify_state_or_fail(pt, st, 0u, "parameters");
            if (sc.on_stack) {
                if (!have_in_base) { e.add_reg_imm(XReg::x13, XReg::x29, 16); have_in_base = true; }
                spill_stack_param(pt, sc, p.off);
                continue;
            }
            int gp_idx = gp_idx0, fp_idx = fp_idx0;
            if (is_registered_struct(pt, structs()) || pt->array_len > 0) {
                // struct / fixed-array by value: classify via AAPCS64.
                spill_struct_param(pt, p.off, gp_idx, fp_idx);
                // structs/arrays are frame slots; the register streams were
                // advanced inside spill_struct_param.
                continue;
            }
            if (pt->is_slice || pt->is_lambda) {
                // slice: 2 consecutive GP words (ptr, len), both in x0-x7
                // (the classifier put a straddling slice on the stack).
                spill_gp_reg(kGpArgRegs[gp_idx], p.off);
                spill_gp_reg(kGpArgRegs[gp_idx + 1], p.off + 8);
            } else if (pt->is_float()) {
                // Spill the incoming FP arg reg (v0-v7, INDEPENDENT stream
                // from GP) to the param's frame slot. f64 -> stur_f64 (8 bytes);
                // f32 -> stur_f32 (4 bytes, upper 4 bytes of the slot are
                // garbage; the use-site load_float_vreg reads f32 width so the
                // garbage is ignored — mirrors emit_x64's movss spill).
                if (pt->prim == Prim::F32) spill_fp_reg_f32(kFpArgRegs[fp_idx], p.off);
                else                       spill_fp_reg_f64(kFpArgRegs[fp_idx], p.off);
            } else {
                // scalar int/bool: 1 GP word
                spill_gp_reg(kGpArgRegs[gp_idx], p.off);
            }
        }

        // Seed promoted frame-slot registers after ABI parameters have been
        // spilled (mirrors emit_x64). Local slots may still be uninitialized
        // here, but every well-formed source read is dominated by its local's
        // StoreFrame initialization, which overwrites the promoted register.
        if (ra && ra->enabled) {
            for (const auto& [off, reg_id] : ra->frame_reg_map) {
                frame_load64(XReg(reg_id), off);
            }
            x9_vreg = 0;
        }
    }
    // Copy a STACK-passed parameter (classified on_stack) from the caller's
    // outgoing area into its frame home `off`. x13 = x29+16 (the caller's SP at
    // entry). Scalars/floats/slices/<=16-byte composites/HFAs are copied as
    // their memory image (an f32 stays a 4-byte copy: its home may be 4 bytes);
    // a >16-byte aggregate arrives as a POINTER in the stack word, which is
    // dereferenced into the home like the register-passed indirect case.
    void spill_stack_param(const Type* pt, const Aapcs64ArgClass& c, int32_t off) {
        if (c.indirect) {
            load_elem_x9(XReg::x13, c.stack_off, 8, false);
            e.mov_reg(XReg::x14, XReg::x9);
            copy_bytes(XReg::x29, off, XReg::x14, 0, c.byte_size);
            return;
        }
        const bool scalar = !(is_registered_struct(pt, structs()) || pt->array_len > 0 ||
                              pt->is_slice || pt->is_lambda);
        if (scalar) {
            const int32_t w = (pt->prim == Prim::F32) ? 4 : 8;
            load_elem_x9(XReg::x13, c.stack_off, w, false);
            store_x9_elem(XReg::x29, off, w);
            return;
        }
        // composite (<=16 bytes): exact-size memory image copy, 8/4/2/1 chunks
        copy_bytes(XReg::x29, off, XReg::x13, c.stack_off, c.byte_size);
    }
    // Spill an incoming struct/fixed-array-by-value param to its frame slot
    // `off`, using the AAPCS64 classification. Advances gp_idx/fp_idx by the
    // registers this param consumed. HFA: each FP member is spilled to its
    // field offset within the struct frame slot (via the StructLayout).
    // <=16B composite: GP words spilled to consecutive 8-byte slots. >16B:
    // indirect — the incoming GP reg holds a POINTER to the caller's copy;
    // spill the ptr, then copy the struct bytes from [ptr] to the frame slot.
    void spill_struct_param(const Type* pt, int32_t off, int& gp_idx, int& fp_idx) {
        Aapcs64ArgClass c = classify_arg_or_fail(pt, gp_idx, fp_idx, "parameters");
        if (c.indirect) {
            // >16B composite: the param arrives as a POINTER in the next GP reg.
            // Spill the ptr to a temp (off is the struct frame slot; store the
            // ptr at off, then copy bytes [ptr] -> [off]). Actually the struct
            // occupies `byte_size` bytes starting at `off`; the ptr is a single
            // 8-byte value. Use a temp slot at off for the ptr, copy through.
            // Simpler: spill the ptr reg to x9-via-frame, then copy_bytes from
            // [ptr] to [x29+off] for byte_size bytes.
            if (gp_idx > 7) fail_stack_args("parameters", "a >16-byte struct parameter's pointer does not fit in x0-x7");
            XReg ptr_reg = kGpArgRegs[gp_idx];
            gp_idx += 1;
            // Copy struct bytes from [ptr_reg] to the frame slot [x29+off].
            // copy_bytes uses x9/x11 + may materialize x10 — ptr_reg (x0-x7)
            // is caller-saved and not x9/x10/x11, so it's safe as a base.
            copy_bytes(XReg::x29, off, ptr_reg, 0, c.byte_size);
            return;
        }
        if (c.hfa_count > 0) {
            // HFA: each FP member -> its field offset in the struct frame slot.
            // Walk the struct layout's fields in declaration order, spilling
            // each consecutive FP arg reg to [x29 + off + field_offset].
            std::vector<std::pair<int32_t,bool>> members; // (offset, is_f32)
            collect_float_members(pt, members);
            if (int(members.size()) != int(c.hfa_count)) {
                // defensive: layout mismatch; fall back to contiguous FP spill
                for (uint8_t i = 0; i < c.hfa_count; ++i) {
                    int32_t foff = off + int32_t(i) * (c.is_f32_hfa ? 4 : 8);
                    if (c.is_f32_hfa) frame_store_f32(kFpArgRegs[fp_idx + i], foff);
                    else               frame_store_f64(kFpArgRegs[fp_idx + i], foff);
                }
            } else {
                for (uint8_t i = 0; i < c.hfa_count; ++i) {
                    int32_t foff = off + members[i].first;
                    if (members[i].second) frame_store_f32(kFpArgRegs[fp_idx + i], foff);
                    else                   frame_store_f64(kFpArgRegs[fp_idx + i], foff);
                }
            }
            fp_idx += int(c.hfa_count);
            return;
        }
        // <=16B non-HFA composite: GP words. The classifier gave ceil(size/8)
        // GP slots (max 2). Spill each GP word to consecutive 8-byte frame
        // offsets; the last word may be narrower (byte_size % 8).
        int32_t words = int(c.slots.size());
        int32_t byte_pos = 0;
        for (int i = 0; i < words; ++i) {
            int32_t wbytes = std::min<int32_t>(8, c.byte_size - byte_pos);
            if (wbytes >= 8) {
                spill_gp_reg(kGpArgRegs[gp_idx + i], off + byte_pos);
            } else if (wbytes > 0) {
                // partial last word (1..7 bytes): store exactly wbytes. A 3/5/
                // 6/7-byte tail used to store 1 byte, leaving the rest of the
                // field bytes as stale frame contents (K3-N1).
                e.mov_reg(XReg::x9, kGpArgRegs[gp_idx + i]);
                store_bytes_x9(XReg::x29, off + byte_pos, wbytes);
            }
            byte_pos += wbytes;
        }
        gp_idx += words;
    }
    // Collect a composite's float-leaf (offset, is_f32) pairs in declaration
    // order (recursing into nested structs / fixed arrays). Used to spill HFA
    // members to their field offsets.
    void collect_float_members(const Type* t, std::vector<std::pair<int32_t,bool>>& out) {
        if (!t) return;
        if (t->is_float()) { out.push_back({0, t->prim == Prim::F32}); return; }
        if (t->array_len > 0) {
            int32_t esz = value_bytes(t->elem.get(), structs());
            for (uint32_t i = 0; i < t->array_len; ++i) {
                std::vector<std::pair<int32_t,bool>> sub;
                collect_float_members(t->elem.get(), sub);
                for (auto& m : sub) out.push_back({int32_t(i)*esz + m.first, m.second});
            }
            return;
        }
        if (is_byvalue_struct_type(t) && structs()) {
            auto it = structs()->find(t->struct_name);
            if (it != structs()->end()) {
                for (const auto& fn : it->second.field_names) {
                    auto fit = it->second.fields.find(fn);
                    if (fit == it->second.fields.end()) continue;
                    std::vector<std::pair<int32_t,bool>> sub;
                    collect_float_members(fit->second.ty, sub);
                    for (auto& m : sub) out.push_back({fit->second.offset + m.first, m.second});
                }
            }
        }
    }
    // Spill a GP arg reg to a frame slot (8-byte store). Narrow int params keep
    // the full 8-byte reg (upper bits may be garbage); the use-site normalize
    // fixes them (mirrors emit_x64's spill_word + normalize_rax).
    void spill_gp_reg(XReg src, int32_t off) {
        frame_store64(src, off);
    }
    // Spill an FP arg reg to a frame slot. f64 -> 8-byte store; f32 -> 4-byte
    // store (upper slot bytes untouched — the use-site load_float_vreg reads
    // f32 width). Uses the FP frame store helpers (ldur-range dispatch).
    void spill_fp_reg_f32(ArmVReg src, int32_t off) { frame_store_f32(src, off); }
    void spill_fp_reg_f64(ArmVReg src, int32_t off) { frame_store_f64(src, off); }

    // ─── call arg marshaling (AAPCS64) ───
    // Marshal a call's args from their frame slots into x0-x7 (GP) and v0-v7
    // (FP) and, past those, into the outgoing stack area at [sp + off].
    // AAPCS64: GP and FP are INDEPENDENT streams — a float arg does NOT
    // consume a GP slot. The area is reserved in the frame by plan_frame, so
    // sp stays fixed and 16-aligned.
    //
    // Arg kinds:
    //  • scalar int/bool -> 1 GP reg
    //  • scalar float    -> 1 FP reg
    //  • slice/lambda    -> 2 consecutive GP regs (ptr, len) [the slice ABI;
    //    the len VReg is the NEXT args[] entry, consumed here]
    //  • struct/fixed-array by value -> classify_aapcs64_arg:
    //      - HFA  -> consecutive FP regs (each float member from its field offset)
    //      - <=16B composite -> GP words (ceil(size/8), each from its frame slot)
    //      - >16B indirect   -> the CALLER allocates a temp frame slot, copies the
    //        struct bytes there, and passes the temp's ADDRESS as the next GP arg
    //  • struct-by-ptr RETURN call (ret_type is registered struct): args[0] is
    //    the hidden dest encoding (vreg holding the dest ptr, or a sentinel
    //    vreg=0 + arg_frame_offs[0] = the dest frame slot). The dest ptr goes in
    //    x8 (AAPCS64 indirect-result reg), NOT a GP arg slot; the real args
    //    still start at x0.
    //
    // One argument of a call, placed by the AAPCS64 state machine.
    struct ArgPlan {
        size_t i = 0;                 // args[] index of the (first) word
        const Type* ty = nullptr;
        int32_t afo = -1;             // struct frame offset (is_struct)
        bool is_struct = false;       // v==0 sentinel + frame offset
        bool is_pair = false;         // slice/lambda
        bool is_float = false;
        int gp = 0, fp = 0;           // registers before this argument
        Aapcs64ArgClass c;
        int32_t native_copy = -1;     // [sp + native_copy]: caller-owned copy of a >16B aggregate
    };
    struct CallPlan {
        std::vector<ArgPlan> args;
        Aapcs64State st;              // final NGRN/NSRN/NSAA
        int32_t area_bytes = 0;       // outgoing area: round16(NSAA) + round16(native copies)
    };
    // Place every argument of call `in` (args[arg_start..]). Used by plan_frame
    // (to reserve the outgoing area in the frame) and by marshal_call_args, so
    // both see identical placements. `vtype` resolves a VReg's type when the
    // call carries no arg_types.
    template <class F>
    CallPlan plan_call(const ThinInstr& in, size_t arg_start, bool logical_types, F vtype) const {
        CallPlan cp;
        const unsigned flags = call_flags(in);
        size_t ti = 0;
        for (size_t i = arg_start; i < in.args.size(); ++i) {
            VReg v = in.args[i];
            const Type* ty = logical_types
                ? (ti < in.arg_types.size() ? in.arg_types[ti] : vtype(v))
                : (i < in.arg_types.size() ? in.arg_types[i] : vtype(v));
            ++ti;
            ArgPlan ap;
            ap.i = i; ap.ty = ty;
            ap.afo = i < in.arg_frame_offs.size() ? in.arg_frame_offs[i] : -1;
            ap.gp = cp.st.gp; ap.fp = cp.st.fp;
            if (v == 0 && ap.afo != -1) {
                ap.is_struct = true;
            } else if (ty && (ty->is_slice || ty->is_lambda)) {
                ap.is_pair = true;
            } else if (ty && ty->is_float()) {
                ap.is_float = true;
            }
            ap.c = classify_state_or_fail(ty, cp.st, flags, "call arguments");
            if (ap.is_pair) ++i;   // the len VReg is the NEXT args[] entry
            cp.args.push_back(std::move(ap));
        }
        const int32_t stack_bytes = (cp.st.stack + 15) & ~15;
        int32_t copy_cursor = 0;
        if (in.op == ThinOp::CallNative) {
            for (ArgPlan& ap : cp.args) {
                if (ap.is_struct && ap.c.indirect) {
                    ap.native_copy = stack_bytes + copy_cursor;
                    copy_cursor += (ap.c.byte_size + 7) & ~7;
                }
            }
        }
        cp.area_bytes = stack_bytes + ((copy_cursor + 15) & ~15);
        return cp;
    }
    // `ret_struct` is true when args[0] carries the return destination slot/vreg.
    // `pass_x8_hidden` is true when the callee expects that destination in x8
    // (always for script calls; only for >16B indirect returns on CallNative).
    // Sets `out_sp_bytes` to the 16-byte-aligned stack bytes allocated for
    // caller-owned >16B indirect struct copies (restored after the call).
    int marshal_call_args(const ThinInstr& in, bool ret_struct,
                          bool pass_x8_hidden, int32_t& out_sp_bytes) {
        int gp_idx = 0;
        int fp_idx = 0;   // INDEPENDENT FP stream (v0-v7)
        out_sp_bytes = 0;

        // Decode the hidden dest for a struct-by-ptr return call (args[0]).
        size_t arg_start = 0;
        if (ret_struct) {
            if (pass_x8_hidden) {
                VReg a0 = in.args.empty() ? 0 : in.args[0];
                int32_t afo0 = in.arg_frame_offs.empty() ? -1 : in.arg_frame_offs[0];
                if (a0 != 0 && afo0 == -1) {
                    load_int_vreg(a0);             // -> x9
                    e.mov_reg(XReg::x8, XReg::x9);  // x8 = dest ptr
                } else {
                    check_frame_span(afo0, std::max<int32_t>(value_bytes(in.ret_type, structs()), 8),
                                     "struct-return destination");
                    materialize_frame_addr(XReg::x8, afo0);
                }
            }
            arg_start = 1;  // skip the hidden dest in the real-arg loop
        }

        // Mirror thin_emit.cpp: non-struct-returning CallNative may carry
        // logical arg_types (one entry per slice) while args[] is flattened.
        const bool logical_types = (in.op == ThinOp::CallNative && !ret_struct &&
                                    in.arg_types.size() != in.args.size());

        // PASS 1 - placement (shared with plan_frame, which reserves the area).
        CallPlan cp = plan_call(in, arg_start, logical_types, [this](VReg v) { return vreg_type(v); });
        const std::vector<ArgPlan>& plan = cp.args;
        const Aapcs64State& st = cp.st;

        // The outgoing area [sp, sp + S + C) is part of the FRAME (plan_frame
        // reserved max over all calls at the bottom, so SP is already 16-byte
        // aligned and below it): S = NSAA rounded up to 16 holds the stacked
        // arguments, and above it, for a native call, the caller-owned copies of
        // >16B aggregates (AAPCS64 B.4: a C callee mutating its by-value
        // parameter must not corrupt the caller's local). Nothing moves SP.
        const int32_t total_bytes = cp.area_bytes;
        if (total_bytes > out_area_bytes)
            throw std::runtime_error("emit_arm64: internal: call to need " + std::to_string(total_bytes) +
                                     " outgoing bytes in fn '" + thf.name + "', frame reserved " +
                                     std::to_string(out_area_bytes));
        out_sp_bytes = 0;
        if (total_bytes > 0) {
            // x13 = sp: a plain (non-SP-aware) base for the stores below.
            e.add_reg_imm(XReg::x13, XReg::sp, 0);
        }

        // PASS 2a - stacked arguments first (they use x9/x10/x12 and v16 as
        // scratch; the register arguments are loaded after, so nothing of
        // theirs can be clobbered, and v0_vreg is still intact for floats).
        for (const ArgPlan& ap : plan) {
            if (!ap.c.on_stack && !ap.c.split_tail) continue;
            const Aapcs64ArgClass& c = ap.c;
            if (ap.is_struct) {
                if (c.indirect) {
                    // a pointer to the aggregate in an 8-byte stack slot
                    check_frame_span(ap.afo, c.byte_size, "indirect aggregate argument");
                    if (ap.native_copy >= 0) {
                        copy_bytes(XReg::x13, ap.native_copy, XReg::x29, ap.afo, c.byte_size);
                        materialize_off(XReg::x9, XReg::x13, ap.native_copy);
                    } else {
                        materialize_frame_addr(XReg::x9, ap.afo);
                    }
                    store_x9_elem(XReg::x13, c.stack_off, 8);
                } else {
                    // <=16B composite / HFA that does not fit the registers:
                    // its memory image, whole, at the NSAA (never split)
                    copy_bytes(XReg::x13, c.stack_off, XReg::x29, ap.afo, c.byte_size);
                }
            } else if (ap.is_pair) {
                const size_t i = ap.i;
                VReg v = in.args[i];
                VReg len_v = (i + 1 < in.args.size() && in.args[i + 1] != 0)
                                 ? in.args[i + 1] : VReg(v + 1);
                if (c.split_tail) {
                    // C native, slice at NGRN == 7: ptr goes in x7 (pass 2b),
                    // len is the first stacked word.
                    load_pair_word_into(XReg::x9, len_v, "pair second-word");
                    store_x9_elem(XReg::x13, c.stack_off, 8);
                } else {
                    load_pair_word_into(XReg::x9, v, "pair first-word");
                    store_x9_elem(XReg::x13, c.stack_off, 8);
                    load_pair_word_into(XReg::x9, len_v, "pair second-word");
                    store_x9_elem(XReg::x13, c.stack_off + 8, 8);
                }
            } else if (ap.is_float) {
                load_float_vreg_into(ArmVReg::v16, in.args[ap.i]);
                const bool f32 = ap.ty && ap.ty->prim == Prim::F32;
                const int32_t so = c.stack_off;
                if (so <= 255) {
                    if (f32) e.stur_f32(ArmVReg::v16, XReg::x13, so);
                    else     e.stur_f64(ArmVReg::v16, XReg::x13, so);
                } else {
                    materialize_off(XReg::x10, XReg::x13, so);
                    if (f32) e.str_f32(ArmVReg::v16, XReg::x10, 0);
                    else     e.str_f64(ArmVReg::v16, XReg::x10, 0);
                }
            } else {
                load_int_vreg(in.args[ap.i]);       // -> x9
                store_x9_elem(XReg::x13, c.stack_off, 8);
            }
        }

        // PASS 2b - register arguments.
        for (const ArgPlan& ap : plan) {
            if (ap.c.on_stack) continue;
            const size_t i = ap.i;
            VReg v = in.args[i];
            gp_idx = ap.gp; fp_idx = ap.fp;
            // struct-by-value arg: vreg sentinel (v==0) + arg_frame_offs[i] =
            // the struct's frame-slot offset.
            if (ap.is_struct) {
                int32_t nco = -1;
                if (ap.native_copy >= 0) nco = ap.native_copy;
                marshal_struct_arg(ap.ty, ap.afo, gp_idx, fp_idx, nco);
                continue;
            }
            if (ap.is_pair) {
                // slice: 2 consecutive GP regs (ptr, len). The len VReg is the
                // NEXT args[] entry.
                VReg len_v = (i + 1 < in.args.size() && in.args[i + 1] != 0)
                                 ? in.args[i + 1] : VReg(v + 1);
                load_pair_word_into(kGpArgRegs[gp_idx], v, "pair first-word");
                if (!ap.c.split_tail)
                    load_pair_word_into(kGpArgRegs[gp_idx + 1], len_v, "pair second-word");
                continue;
            }
            if (ap.is_float) {
                load_float_vreg_into(kFpArgRegs[fp_idx], v);
                continue;
            }
            // scalar int/bool arg
            if (ctx.audio.direct) { load_int_vreg_into(kGpArgRegs[gp_idx], v); continue; }   // straight into its register
            load_int_vreg(v);                // -> x9
            e.mov_reg(kGpArgRegs[gp_idx], XReg::x9);
        }
        return st.gp;
    }
    // Marshal a struct/fixed-array-by-value arg from its frame slot `off` into
    // the AAPCS64-classified registers. Advances gp_idx/fp_idx. For an indirect
    // (>16B) arg: the caller must allocate a temp frame slot, copy the struct
    // bytes there, and pass the temp's ADDRESS — but the lowerer passes the
    // ORIGINAL frame slot, so we copy it to a scratch frame area first. For
    // simplicity + correctness we materialize the original slot's address as
    // the GP arg (the callee reads through it; it does not need a separate
    // copy since the callee treats it as read-only for an arg). NOTE: this
    // matches emit_x64's struct-by-value arg path semantics (the callee copies
    // through the ptr for an arg; the caller does not need a writable copy).
    void marshal_struct_arg(const Type* ty, int32_t off, int& gp_idx, int& fp_idx,
                            int32_t native_sp_copy_off = -1) {
        Aapcs64ArgClass c = classify_arg_or_fail(ty, gp_idx, fp_idx, "call arguments");
        if (c.indirect) {
            // >16B: pass a pointer to the struct (caller-owned stack copy for
            // CallNative per AAPCS64 B.4; frame slot for script callees which
            // copy on entry).
            if (!PLACE_FAULT(12)) check_frame_span(off, c.byte_size, "indirect aggregate argument");
            if (native_sp_copy_off >= 0) {
                // x13 = sp (set once by marshal_call_args); native_sp_copy_off is
                // relative to sp, above the stacked-argument area.
                copy_bytes(XReg::x13, native_sp_copy_off, XReg::x29, off, c.byte_size);
                materialize_off(kGpArgRegs[gp_idx], XReg::x13, native_sp_copy_off);
            } else {
                materialize_frame_addr(kGpArgRegs[gp_idx], off);
            }
            gp_idx += 1;
            return;
        }
        if (c.hfa_count > 0) {
            // HFA: load each float member from its field offset into the next FP regs.
            std::vector<std::pair<int32_t,bool>> members;
            collect_float_members(ty, members);
            if (int(members.size()) != int(c.hfa_count)) {
                for (uint8_t i = 0; i < c.hfa_count; ++i) {
                    int32_t foff = off + int32_t(i) * (c.is_f32_hfa ? 4 : 8);
                    if (c.is_f32_hfa) frame_load_f32(kFpArgRegs[fp_idx + i], foff);
                    else               frame_load_f64(kFpArgRegs[fp_idx + i], foff);
                }
            } else {
                for (uint8_t i = 0; i < c.hfa_count; ++i) {
                    int32_t foff = off + members[i].first;
                    if (members[i].second) frame_load_f32(kFpArgRegs[fp_idx + i], foff);
                    else                   frame_load_f64(kFpArgRegs[fp_idx + i], foff);
                }
            }
            fp_idx += int(c.hfa_count);
            return;
        }
        // <=16B non-HFA composite: load GP words from the frame slot.
        int32_t words = int(c.slots.size());
        int32_t byte_pos = 0;
        for (int i = 0; i < words; ++i) {
            int32_t wbytes = std::min<int32_t>(8, c.byte_size - byte_pos);
            if (wbytes >= 8) {
                frame_load64(kGpArgRegs[gp_idx + i], off + byte_pos);
            } else {
                // partial last word (0..7 bytes): exact-width zero-extended
                // load (a 3/5/6/7-byte tail used to pass only its first byte).
                load_bytes_zext(kGpArgRegs[gp_idx + i], XReg::x29, off + byte_pos, wbytes);
            }
            byte_pos += wbytes;
        }
        gp_idx += words;
    }

    // ─── the main emit ───
    // The VReg-keyed tables become plain arrays sized to the largest number the function names (+1 for the second word of a pair, +1 for
    // `dst + 1`). A function whose numbers are far beyond its size keeps the hash tables.
    uint32_t dense_n_ = 0;
    void init_tables() {
        uint64_t mx = 0, n = 0;
        for (const auto& blk : thf.blocks) {
            n += blk.instrs.size();
            for (const auto& in : blk.instrs) {
                mx = std::max<uint64_t>(mx, std::max(in.dst, std::max(in.src1, in.src2)));
                for (VReg a : in.args) mx = std::max<uint64_t>(mx, a);
            }
            mx = std::max<uint64_t>(mx, std::max(blk.term.cond, blk.term.ret));
        }
        dense_n_ = mx + 2 <= 8 * n + 4096 ? uint32_t(mx + 2) : 0;
        vregs.init(dense_n_); ext_slice_home.init(dense_n_); private_home.init(dense_n_);
        temp_reg_.init(dense_n_); konst_.init(dense_n_); 
    }

    // One walk over the function for everything the options ask to know before emission: how often and where each VReg is read, how often
    // it is defined, and which frame offsets the IR names.
    void analyze() {
        const auto& a = ctx.audio;
        const bool want_reads = a.cmp_branch || a.index || a.intidx || a.boolbr || a.regs || a.consts;
        const bool want_defs = a.direct || a.regs || a.consts;
        const bool want_slots = (a.regs || a.consts) && !gc_active() && !thf.blocks.empty();
        if (!want_reads && !want_defs && !want_slots) return;
        if (want_reads) rd_.init(dense_n_);
        if (want_defs) def_count_.init(dense_n_);
        if (want_slots) {
            slot_refs_.init(uint32_t(std::clamp<int64_t>(int64_t(thf.frame.frame_size) + 256, 0, 1 << 20)));   // (a negative frame size is refused by plan_frame; it must not size a table first)
            auto ref = [&](int64_t off, int n) { if (off != 0 && off != -1) slot_refs_[slot_key(int32_t(off))] += n; };
            for (const auto& p : thf.frame.params) { ref(p.off, 1000); ref(int64_t(p.off) + 8, 1000); }
            ref(thf.frame.struct_ret_ptr_offset, 1000);
            ref(thf.frame.rbx_save_offset, 1000);
        }
        auto read = [&](VReg v, uint32_t b, uint32_t at) {
            if (v == 0) return;
            RInfo& r = rd_[v];
            if (r.count == 0) { r.blk = b; r.first = r.last = at; }
            else if (r.blk != b) r.multi = true;
            else r.last = at;
            ++r.count;
        };
        for (uint32_t b = 0; b < thf.blocks.size(); ++b) {
            const ThinBlock& blk = thf.blocks[b];
            const uint32_t n = uint32_t(blk.instrs.size());
            for (uint32_t i = 0; i < n; ++i) {
                const ThinInstr& in = blk.instrs[i];
                if (want_reads) {
                    read(in.src1, b, i); read(in.src2, b, i);
                    for (VReg v : in.args) read(v, b, i);
                    if (in.op == ThinOp::CopyBytes) read(in.dst, b, i);   // dst is an address operand there
                }
                if (want_defs && in.dst != 0 && in.op != ThinOp::CopyBytes) ++def_count_[in.dst];
                if (want_slots) {
                    auto ref = [&](int64_t off) { if (off != 0 && off != -1) ++slot_refs_[slot_key(int32_t(off))]; };
                    ref(in.meta.frame_off);
                    ref(in.meta.data_temp_off);
                    for (int32_t o : in.arg_frame_offs) ref(o);
                }
            }
            if (want_reads) { read(blk.term.cond, b, n); read(blk.term.ret, b, n); }
        }
    }

    CompiledFn emit() {
        if (thf.blocks.empty()) {
            // nothing to emit
            CompiledFn out; out.name = thf.name; return out;
        }
        LtMark lt;
        init_tables();
        analyze();
        // allocate block labels
        block_labels.resize(thf.blocks.size());
        size_t n_ins = 0;
        for (size_t i = 0; i < thf.blocks.size(); ++i) {
            block_labels[i] = e.alloc_label();
            n_ins += thf.blocks[i].instrs.size();
        }
        e.code.reserve(256 + n_ins * 16);   // about what the games need; it grows when that was too little
        lt.to(LtPhase::Counts);

        // Precise GC: build the GcFrameMap from the frame plan's GC-pointer
        // slot offsets BEFORE the prologue so its address can be baked into the
        // frame-record link. The map's `offs` are stable once emit completes.
        // Mirrors emit_x64 (thin_emit.cpp:1149-1159).
        if (gc_active() && thf.frame.gc_rec_off != 0) {
            gc_map = std::make_shared<gc::GcFrameMap>();
            if (!thf.frame.gc_ptr_frame_offs.empty())
                gc_map->offs = thf.frame.gc_ptr_frame_offs;
        }

        // frame plan: emitter-allocated slice / private homes (must run
        // before the prologue sizes the frame).
        plan_frame();
        lt.to(LtPhase::PlanFrame);
        plan_temp_regs();
        lt.to(LtPhase::PlanRegs);
        // prologue
        emit_prologue();
        // param spills (parameters are read back with LoadFrame)
        emit_param_spills();

        // Fail-safe coarse entry budget charge (unless block 0 has an explicit
        // BudgetCheck). Mirrors emit_x64.
        bool has_explicit_entry_budget = false;
        for (const ThinInstr& in : thf.blocks[0].instrs) {
            if (in.op == ThinOp::BudgetCheck) { has_explicit_entry_budget = true; break; }
        }
        if (ctx.emit_budget_checks && !has_explicit_entry_budget) {
            int64_t cost = 0;
            for (const auto& b : thf.blocks) cost += int64_t(b.instrs.size()) + 1;
            emit_budget_check(cost, "budget exceeded at function entry");
        }

        // Pre-seed vregs[] with every VReg's static home and type BEFORE the
        // block walk so a VReg used in a block that precedes its defining
        // block in layout order (e.g. a loop-header SSA phi VReg whose edge
        // copies are emitted in a later block or trampoline) resolves its
        // frame slot and type cleanly on the first pass.
        for (const auto& blk : thf.blocks) {
            for (const auto& in : blk.instrs) {
                if (in.dst == 0 || in.op == ThinOp::CopyBytes) continue;
                const bool call = in.op == ThinOp::CallNative || in.op == ThinOp::CallScript ||
                                  in.op == ThinOp::CallIndirect || in.op == ThinOp::CallCrossModule;
                const Type* ty = call ? in.ret_type : in.meta.type;
                auto& info = vregs[in.dst];
                if (!info.type && ty) info.type = ty;
                if (info.frame_off == 0) {
                    if (auto pit = private_home.find(in.dst); pit != private_home.end())
                        info.frame_off = pit->second;
                    else if (in.meta.frame_off != 0 &&
                             in.op != ThinOp::IndexAddr && in.op != ThinOp::MakeSlice &&
                             in.op != ThinOp::FieldAddr && !temp_reg_.count(in.dst))
                        info.frame_off = in.meta.frame_off;
                }
            }
        }

        lt.to(LtPhase::PreSeed);
        // walk blocks in order
        for (size_t bi = 0; bi < thf.blocks.size(); ++bi) {
            const ThinBlock& blk = thf.blocks[bi];
            e.bind(label_for(blk.id));
            // A block can be entered from any predecessor, so nothing is
            // known to be live in x9/v0 at its label (the linear-emission
            // claim would be wrong for every other incoming edge).
            x9_vreg = 0;
            v0_vreg = 0;
            const uint32_t next_id = bi + 1 < thf.blocks.size() ? thf.blocks[bi + 1].id : ~0u;
            const size_t n_ins = blk.instrs.size();
            bool term_done = false;
            for (size_t ii = 0; ii < n_ins; ++ii) {
                const ThinInstr& in = blk.instrs[ii];
                if (is_lazy_load(in)) { apply_lazy_load(in); continue; }
                if (in.loc.line != 0) {      // as FnDebugLocs::note: line 0 keeps the previous location
                    cur_line_ = in.loc.line; cur_col_ = in.loc.col;
                    if (first_line_ == 0) { first_line_ = cur_line_; first_col_ = cur_col_; }
                }
                if (dbg) dbg->note(uint32_t(e.code.size()), in.loc.line, in.loc.col);
                // audio.inline_samples: the DepthCheck of an inlined native has nothing to guard (no call is made)
                if (in.op == ThinOp::DepthCheck && ii + 1 < n_ins && inlines_native(blk.instrs[ii + 1])) {
                    x9_def_this_instr = v0_def_this_instr = false;
                    continue;
                }
                // audio.boolbr: a compare whose bool is only tested for false (or true) by the instruction that ends the block, or
                // directly by the branch, becomes cmp + conditional jump. Nothing between the two may make code (a constant made at its use).
                if (ctx.audio.boolbr && in.op == ThinOp::Cmp && blk.term.kind == TermKind::Branch && try_fuse_bool_branch(blk, ii, next_id)) {
                    term_done = true;
                    break;
                }
                // audio.cmp_branch: an integer compare that only feeds this block's branch
                if (ctx.audio.cmp_branch && ii + 1 == n_ins && blk.term.kind == TermKind::Branch &&
                    in.op == ThinOp::Cmp && in.dst != 0 && in.dst == blk.term.cond && use_count(in.dst) == 1 &&
                    !(in.meta.is_f32 != 0 || (in.meta.type && in.meta.type->is_float()))) {
                    x9_def_this_instr = v0_def_this_instr = false;
                    // the bool is not written, but its slot must still lie inside the frame (the store would have said so)
                    if (const int32_t off = in.meta.frame_off != 0 ? in.meta.frame_off : ext_home_for(in.dst); off != 0 && !PLACE_FAULT(7)) check_frame_span(off, 8, "store");
                    const ArmCond cc = emit_int_cmp_flags(in);
                    const ArmCond inv = ArmCond(uint8_t(cc) ^ 1);
                    if (ctx.audio.layout && blk.term.false_target == next_id) {
                        e.b_cond(cc, label_for(blk.term.target));
                    } else if (ctx.audio.layout && blk.term.target == next_id) {
                        e.b_cond(inv, label_for(blk.term.false_target));
                    } else {
                        e.b_cond(cc, label_for(blk.term.target));
                        e.b(label_for(blk.term.false_target));
                    }
                    x9_vreg = 0; v0_vreg = 0;
                    term_done = true;
                    break;
                }
                // audio.index: IndexAddr + the load/store through it
                if ((ctx.audio.index || ctx.audio.intidx) && ii + 1 < n_ins && in.op == ThinOp::IndexAddr) {
                    // loads that make no code (audio.direct) between the address and its use do not separate them
                    size_t j = ii + 1;
                    while (j < n_ins && is_lazy_load(blk.instrs[j])) { apply_lazy_load(blk.instrs[j]); ++j; }
                    if (j < n_ins && emit_fused_index_access(in, blk.instrs[j])) {
                        ii = j;
                        continue;
                    }
                }
                emit_instr(in);
            }
            if (!term_done) emit_term(blk.term, next_id);
        }

        lt.to(LtPhase::Body);
        // resolve label fixups + append literal pool + backpatch + veneers
        flush_cold();
        e.resolve_fixups();
        lt.to(LtPhase::Finish);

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

        // build native_fixups + fill JIT-time ptrs. Pair pending_natives
        // (emission order) with e.native_fixups() (populated in the same order
        // by resolve_fixups) to learn each binding's literal-pool cell offset.
        std::vector<CompiledNativeBinding> native_bindings;
        const auto& nf = e.native_fixups();
        for (size_t i = 0; i < pending_natives.size(); ++i) {
            PendingNative& pn = pending_natives[i];
            if (i < nf.size()) pn.binding.code_offset = nf[i].code_offset;
            native_bindings.push_back(pn.binding);
            if (pn.binding.code_offset + 8 > e.code.size()) continue;
            uint64_t v = reinterpret_cast<uintptr_t>(pn.target);
            for (int k = 0; k < 8; ++k)
                e.code[pn.binding.code_offset + k] = uint8_t(v >> (8 * k));
        }

        // assemble CompiledFn
        CompiledFn out;
        out.name = thf.name;
        out.abs_fixups = e.abs_fixups();
        out.native_fixups = std::move(native_bindings);
        out.page_start = e.needs_page_start();
        out.rodata = thf.rodata;
        if (non_serializable_reason.empty() && !thf.non_serializable_reason.empty())
            non_serializable_reason = thf.non_serializable_reason;
        out.non_serializable_reason = std::move(non_serializable_reason);
        out.gc_frame_map = std::move(gc_map);  // precise GC frame map (null when off)
        out.bytes = std::move(e.code);
        out.debug_locs = std::move(dbg);       // GA-DIAG-04 (null unless --debug)
        // CompiledFn::stack_bytes: SP is fixed after the prologue (the outgoing call area is inside
        // frame_total), so one call holds frame_total + the x29/x30 pair.
        out.stack_bytes = uint32_t(int64_t(frame_total) + 16);
        lt.to(LtPhase::Fixups);
        return out;
    }

    // audio.direct: an ordinary LoadFrame of a local number (an int, a bool or a float; not a slice or a lambda) whose value is
    // defined once and whose home is the variable's own slot makes no code. Every reader loads the home (as load_int_vreg and
    // load_float_vreg do for any VReg with a frame home), at the width and normalisation of the type. The check that the slot lies
    // inside the frame is made here, as the load would have made it: a function that names a stack place outside its frame is
    // refused all the same, whether or not the load makes code.
    VTab<int, kVtDefCount> def_count_;
    bool is_lazy_load(const ThinInstr& in) const {
        if (!ctx.audio.direct || in.op != ThinOp::LoadFrame || in.src1 != 0 || in.dst == 0 || in.meta.frame_off == 0) return false;
        if (ra && ra->enabled) return false;
        const Type* ty = in.meta.type;
        if (!ty || ty->is_slice || ty->is_lambda || ty->array_len != 0 || !ty->struct_name.empty() || ty->is_fn_handle) return false;
        if (!(ty->is_float() || ty->is_int() || ty->prim == Prim::Bool)) return false;
        if (private_home_for(in.dst) != 0) return false;
        auto it = def_count_.find(in.dst);
        return it != def_count_.end() && it->second == 1;
    }
    void apply_lazy_load(const ThinInstr& in) {
        const Type* ty = in.meta.type;
        if (PLACE_FAULT(1)) {}
        else if (ty->is_float()) check_frame_span(in.meta.frame_off, ty->prim == Prim::F32 ? 4 : 8, ty->prim == Prim::F32 ? "f32 load" : "f64 load");
        else check_frame_span(in.meta.frame_off, 8, "load");
        vregs[in.dst] = VRegInfo{in.meta.frame_off, ty};
    }

    // ─── audio.* helpers ───
    // How many times each VReg is read anywhere in the function (operands, call arguments, terminators). A VReg whose
    // only reader is the instruction right after its definition never needs its home written.
    struct RInfo { uint32_t blk = 0, first = 0, last = 0, count = 0; bool multi = false; };   // the reads of one VReg: the block of the first, its first and last position there, how many in all, whether another block reads it too
    VTab<RInfo, kVtUses> rd_;
    VTab<int, kVtSlotRefs> slot_refs_;   // frame offsets named by the IR (+1000 for ones the frame plan owns), keyed by magnitude
    static uint32_t slot_key(int64_t off) { return uint32_t(-off); }   // off < 0: the magnitude; anything else wraps far out (hash side)
    int def_n(VReg v) const { const auto* d = def_count_.find(v); return d ? d->second : 0; }
    int use_count(VReg v) const { const auto* r = rd_.find(v); return r ? int(r->second.count) : 0; }

    // true when `in` is a CallNative this compile replaces with inline code
    NativeIntrinsic intrinsic_of(const ThinInstr& in) const {
        if ((!ctx.audio.inline_samples && !ctx.audio.mathops) || in.op != ThinOp::CallNative || !ctx.natives || in.meta.native_name.empty())
            return NativeIntrinsic::None;
        auto it = ctx.natives->find(in.meta.native_name);
        if (it == ctx.natives->end()) return NativeIntrinsic::None;
        const NativeIntrinsic k = it->second.intrinsic;
        if (is_math_intrinsic(k)) return ctx.audio.mathops ? math_intrinsic_checked(in, k) : NativeIntrinsic::None;
        if (!ctx.audio.inline_samples) return NativeIntrinsic::None;
        const bool store = k == NativeIntrinsic::AudioStoreF32 || k == NativeIntrinsic::AudioStoreF64;
        const bool f32 = k == NativeIntrinsic::AudioLoadF32 || k == NativeIntrinsic::AudioStoreF32;
        if (k == NativeIntrinsic::None) return k;
        // the exact signature the native was registered with: (i64, i64, i64[, float]) -> float | void
        if (in.args.size() != (store ? 4u : 3u) || in.arg_types.size() != in.args.size()) return NativeIntrinsic::None;
        for (size_t i = 0; i < 3; ++i)
            if (!in.arg_types[i] || in.arg_types[i]->prim != Prim::I64 || !in.arg_types[i]->struct_name.empty()) return NativeIntrinsic::None;
        if (store) {
            const Type* vt = in.arg_types[3];
            if (!vt || vt->prim != (f32 ? Prim::F32 : Prim::F64)) return NativeIntrinsic::None;
        } else {
            if (!in.ret_type || in.ret_type->prim != (f32 ? Prim::F32 : Prim::F64)) return NativeIntrinsic::None;
        }
        return k;
    }
    // a math native keeps its DepthCheck (the call depth the native would have used is still counted); the sample accessors drop it
    bool inlines_native(const ThinInstr& in) const { const NativeIntrinsic k = intrinsic_of(in); return k != NativeIntrinsic::None && !is_math_intrinsic(k); }
    // the exact signature the native was registered with, else None (a script that binds another function to the name has a different NativeSig)
    NativeIntrinsic math_intrinsic_checked(const ThinInstr& in, NativeIntrinsic k) const {
        auto prim_is = [](const Type* t, Prim p) { return t && t->prim == p && t->struct_name.empty() && !t->is_slice && !t->is_lambda && t->array_len == 0; };
        auto sig = [&](Prim ret, Prim a0, Prim a1, bool two) {
            if (in.args.size() != (two ? 2u : 1u) || in.arg_types.size() != in.args.size() || !prim_is(in.ret_type, ret)) return false;
            return prim_is(in.arg_types[0], a0) && (!two || prim_is(in.arg_types[1], a1));
        };
        bool ok = false;
        switch (k) {
        case NativeIntrinsic::MathSqrtF32: case NativeIntrinsic::MathAbsF32: case NativeIntrinsic::MathFloorF32: ok = sig(Prim::F32, Prim::F32, Prim::F32, false); break;
        case NativeIntrinsic::MathSqrtF64: case NativeIntrinsic::MathAbsF64: case NativeIntrinsic::MathFloorF64: ok = sig(Prim::F64, Prim::F64, Prim::F64, false); break;
        case NativeIntrinsic::MathAbsI64: ok = sig(Prim::I64, Prim::I64, Prim::I64, false); break;
        case NativeIntrinsic::MathMinF32: case NativeIntrinsic::MathMaxF32: ok = sig(Prim::F32, Prim::F32, Prim::F32, true); break;
        case NativeIntrinsic::MathMinF64: case NativeIntrinsic::MathMaxF64: ok = sig(Prim::F64, Prim::F64, Prim::F64, true); break;
        case NativeIntrinsic::MathMinI64: case NativeIntrinsic::MathMaxI64: ok = sig(Prim::I64, Prim::I64, Prim::I64, true); break;
        default: break;
        }
        // A native call counts one level of call depth (DepthCheck before, a decrement after). Inline code makes no call, so it is only
        // equal to the native where the depth is not counted (nodepth, or a host without depth checks).
        if (ctx.emit_depth_checks) ok = false;
        return ok ? k : NativeIntrinsic::None;
    }
    // sqrt, abs, floor, min, max: the inline form of ext_math's function, same result for every input. min is `a < b ? a : b` and max
    // is `a > b ? a : b` (so a NaN operand or a pair of zeros gives the second operand, as the native does): compare, then select.
    void emit_inline_math(const ThinInstr& in, NativeIntrinsic k) {
        const bool is_int = k == NativeIntrinsic::MathAbsI64 || k == NativeIntrinsic::MathMinI64 || k == NativeIntrinsic::MathMaxI64;
        if (is_int) {
            const bool two = k != NativeIntrinsic::MathAbsI64;
            // x9 first, x10 last: a frame home out of ldur's reach is read through x10 (see frame_load64), and a load into x9 must not
            // overwrite a second operand that lives only in x9
            bool b_in_x9 = false;
            if (two && in.args[1] == x9_vreg) {
                auto bi = vregs.find(in.args[1]);
                b_in_x9 = temp_reg_of(in.args[1]) < 0 && !konst_.count(in.args[1]) && !ra_in_reg(in.args[1]) &&
                          (bi == vregs.end() || bi->second.frame_off == 0);
            }
            if (b_in_x9) e.mov_reg(XReg::x10, XReg::x9);
            load_int_vreg(in.args[0]);                                 // x9 = a
            if (two && !b_in_x9) load_int_vreg_into(XReg::x10, in.args[1]);
            if (!two) { e.cmp_reg_imm(XReg::x9, 0); e.insn(0xDA800400u | (uint32_t(XReg::x9) << 16) | (uint32_t(ArmCond::ge) << 12) | (uint32_t(XReg::x9) << 5) | uint32_t(XReg::x9)); }   // x9 = x9 < 0 ? -x9 : x9
            else {
                e.cmp_reg(XReg::x9, XReg::x10);
                e.csel(XReg::x9, XReg::x9, XReg::x10, k == NativeIntrinsic::MathMinI64 ? ArmCond::lt : ArmCond::gt);
            }
            x9_vreg = 0; v0_vreg = 0;
            if (in.dst != 0) { record_dst_x9(in.dst, in.ret_type); pin_int_dst(in.dst, in.meta, in.ret_type); }
            return;
        }
        const bool f32 = k == NativeIntrinsic::MathSqrtF32 || k == NativeIntrinsic::MathAbsF32 || k == NativeIntrinsic::MathFloorF32 ||
                         k == NativeIntrinsic::MathMinF32 || k == NativeIntrinsic::MathMaxF32;
        const bool two = k == NativeIntrinsic::MathMinF32 || k == NativeIntrinsic::MathMaxF32 || k == NativeIntrinsic::MathMinF64 || k == NativeIntrinsic::MathMaxF64;
        if (two) load_float_vreg_into(ArmVReg::v1, in.args[1]);
        load_float_vreg(in.args[0]);                                   // v0 = a
        const uint32_t ft = f32 ? 0u : 0x400000u;                      // the type field: s = 0, d = 1 (bit 22)
        switch (k) {
        case NativeIntrinsic::MathSqrtF32: case NativeIntrinsic::MathSqrtF64: e.insn(0x1E21C000u | ft); break;   // fsqrt v0, v0
        case NativeIntrinsic::MathAbsF32: case NativeIntrinsic::MathAbsF64:    e.insn(0x1E20C000u | ft); break;   // fabs v0, v0
        case NativeIntrinsic::MathFloorF32: case NativeIntrinsic::MathFloorF64: e.insn(0x1E254000u | ft); break;  // frintm v0, v0
        default: {
            if (f32) e.fcmp_f32(ArmVReg::v0, ArmVReg::v1); else e.fcmp_f64(ArmVReg::v0, ArmVReg::v1);
            const bool is_min = k == NativeIntrinsic::MathMinF32 || k == NativeIntrinsic::MathMinF64;
            const ArmCond cc = is_min ? ArmCond::mi : ArmCond::gt;     // mi: a < b (false when unordered); gt: a > b (false when unordered)
            e.insn(0x1E200C00u | ft | (1u << 16) | (uint32_t(cc) << 12) | (0u << 5) | 0u);   // fcsel v0, v0, v1, cc
            break;
        }
        }
        x9_vreg = 0; v0_vreg = 0;
        if (in.dst != 0) { record_dst_v0(in.dst, in.ret_type); pin_float_dst(in.dst, in.meta, in.ret_type); }
    }

    // audio_load_sample / audio_store_sample (+_f64) as inline code. Same guards as extensions/audio/ext_audio.cpp: a null
    // context, the wrong sample precision, a channel or index out of range, a missing buffer table or channel pointer
    // give 0 (load) or no store. Counts and the block size are never negative (the host fills them), so the unsigned
    // compare covers both ends of each range.
    void emit_inline_sample(const ThinInstr& in, NativeIntrinsic k) {
        const bool store = k == NativeIntrinsic::AudioStoreF32 || k == NativeIntrinsic::AudioStoreF64;
        const bool f32 = k == NativeIntrinsic::AudioLoadF32 || k == NativeIntrinsic::AudioStoreF32;
        // a frame home out of ldur's reach is read through x10 (see frame_load64), so x10 is loaded last
        if (store) load_float_vreg(in.args[3]);      // v0 = value (its own width)
        load_int_vreg(in.args[0]);                   // x9 = context pointer
        load_int_vreg_into(XReg::x11, in.args[2]);   // index
        load_int_vreg_into(XReg::x10, in.args[1]);   // channel
        Label skip = e.alloc_label(), done = e.alloc_label();
        e.cbz64(XReg::x9, skip);
        e.ldr64(XReg::x12, XReg::x9, uint32_t(audio_abi::kSamplePrecision / 8));
        e.cmp_reg_imm(XReg::x12, f32 ? 32 : 64);
        e.b_cond(ArmCond::ne, skip);
        e.ldr64(XReg::x12, XReg::x9, uint32_t((store ? audio_abi::kNumOutputChannels : audio_abi::kNumInputChannels) / 8));
        e.cmp_reg(XReg::x10, XReg::x12);
        e.b_cond(ArmCond::cs, skip);
        e.ldr64(XReg::x12, XReg::x9, uint32_t(audio_abi::kBlockSize / 8));
        e.cmp_reg(XReg::x11, XReg::x12);
        e.b_cond(ArmCond::cs, skip);
        e.ldr64(XReg::x12, XReg::x9, uint32_t((store ? audio_abi::kOutputBufferPtr : audio_abi::kInputBufferPtr) / 8));
        e.cbz64(XReg::x12, skip);
        e.ldr64_idx8(XReg::x12, XReg::x12, XReg::x10);   // x12 = channels[channel]
        e.cbz64(XReg::x12, skip);
        if (store) {
            if (f32) e.str_f32_idx4(ArmVReg::v0, XReg::x12, XReg::x11);
            else     e.str_f64_idx8(ArmVReg::v0, XReg::x12, XReg::x11);
            e.bind(skip);
        } else {
            if (f32) e.ldr_f32_idx4(ArmVReg::v0, XReg::x12, XReg::x11);
            else     e.ldr_f64_idx8(ArmVReg::v0, XReg::x12, XReg::x11);
            e.b(done);
            e.bind(skip);
            e.mov_reg_imm64(XReg::x9, 0);
            if (f32) e.fmov_int_to_fp_f32(ArmVReg::v0, XReg::x9);
            else     e.fmov_int_to_fp_f64(ArmVReg::v0, XReg::x9);
            e.bind(done);
        }
        x9_vreg = 0;
        v0_vreg = 0;
        if (!store && in.dst != 0) {
            record_dst_v0(in.dst, in.ret_type);
            pin_float_dst(in.dst, in.meta, in.ret_type);
        }
    }

    // audio.index: `IndexAddr` of a global fixed array followed by the one instruction that uses the address: an f64/f32 load
    // or store (ldr/str with a scaled register index). The address VReg has no other reader. Returns false (nothing
    // emitted) when the pair is not of that shape.
    // audio.intidx: the same fusion for the whole-number and bool elements of a global array, of a slice, or at a computed
    // address: [base, index, lsl #log2(width)] in one load or store. The bounds check is its own instruction before the
    // IndexAddr and stays. Only the access is fused; an array in the frame is left to the general path.
    static void indexed_access(Arm64Emitter& e, bool load, XReg t, XReg base, XReg idx, int width, bool sg) {
        const uint32_t sz = width == 1 ? 0u : width == 2 ? 1u : width == 4 ? 2u : 3u;
        const uint32_t opc = !load ? 0u : (sg && width < 8 ? 2u : 1u);
        e.insn((sz << 30) | 0x38206800u | (opc << 22) | (uint32_t(idx) << 16) | (width > 1 ? 0x1000u : 0u) | (uint32_t(base) << 5) | uint32_t(t));
    }
    // one access at [base + off], off a multiple of the width and in the scaled range; false when it does not fit
    static bool scaled_access(Arm64Emitter& e, bool load, XReg t, XReg base, int64_t off, int width, bool sg) {
        const uint32_t sz = width == 1 ? 0u : width == 2 ? 1u : width == 4 ? 2u : 3u;
        if (off < 0 || (off % width) != 0 || off / width > 0xFFF) return false;
        const uint32_t opc = !load ? 0u : (sg && width < 8 ? 2u : 1u);
        e.insn((sz << 30) | 0x39000000u | (opc << 22) | (uint32_t(off / width) << 10) | (uint32_t(base) << 5) | uint32_t(t));
        return true;
    }
    bool emit_fused_int_access(const ThinInstr& ia, const ThinInstr& use) {
        if (ia.dst == 0 || use_count(ia.dst) != 1 || private_home_for(ia.dst) != 0) return false;
        const bool is_load = use.op == ThinOp::LoadFrame && use.src1 == ia.dst && use.src2 != ia.dst && use.meta.field_off == 0;
        const bool is_store = use.op == ThinOp::StoreAddr && use.src2 == ia.dst && use.src1 != ia.dst && use.meta.frame_off == 0;
        if (!is_load && !is_store) return false;
        const Type* ty = use.meta.type ? use.meta.type : (is_store ? vreg_type(use.src1) : nullptr);
        if (!ty || ty->is_slice || ty->is_lambda || ty->array_len != 0 || !ty->struct_name.empty() || ty->is_fn_handle ||
            !(ty->is_int() || ty->prim == Prim::Bool)) return false;
        const int w = ia.meta.width;
        if ((w != 1 && w != 2 && w != 4 && w != 8) || use.meta.width != w) return false;
        const bool global = ia.src1 == 0 && ia.meta.base_kind == AbsFixup::GlobalsBase;
        const bool slice = ia.src1 != 0 && vreg_is_slice(ia.src1);
        if (!global && ia.src1 == 0) return false;               // an array in the frame: the general path
        if (ra && ra->enabled) return false;
        const bool sg = ty->is_int() && !ty->is_uint();
        x9_def_this_instr = false;
        v0_def_this_instr = false;
        // index into x12 (the first thing read, as in the general path)
        if (ia.src2 != 0) {
            if (ctx.audio.forward && ia.src2 == x9_vreg) {
                normalize_x9(vreg_type(ia.src2));
                e.mov_reg(XReg::x12, XReg::x9);
            } else {
                load_int_vreg_into(XReg::x12, ia.src2);
            }
        }
        if (is_store) { load_int_vreg(use.src1); normalize_x9(ty); }       // x9 = value
        // base into x11, and a constant index folded into the displacement
        XReg b = XReg::x11;
        int64_t off = 0;
        if (global) {
            e.ldr_literal_ptr(XReg::x11, AbsFixup::GlobalsBase);
            off = int64_t(int32_t(ia.meta.addend));
        } else if (slice) {
            load_pair_word_into(XReg::x11, ia.src1, "slice base");
        } else {
            load_int_vreg_into(XReg::x11, ia.src1);
        }
        if (ia.src2 == 0) off += ia.imm.i * w;
        else if (off != 0) {                                    // a variable index and an addend: fold the addend into the base
            if (off > 0 && off <= 0xFFF) e.add_reg_imm(XReg::x11, XReg::x11, uint32_t(off));
            else { e.mov_reg_imm64(XReg::x10, off); e.add_reg(XReg::x11, XReg::x11, XReg::x10); }
            off = 0;
        }
        x9_vreg = 0; v0_vreg = 0;
        if (ia.src2 != 0) {
            indexed_access(e, is_load, XReg::x9, b, XReg::x12, w, sg);
        } else if (!scaled_access(e, is_load, XReg::x9, b, off, w, sg)) {
            e.mov_reg_imm64(XReg::x12, off);
            e.add_reg(XReg::x12, b, XReg::x12);
            scaled_access(e, is_load, XReg::x9, XReg::x12, 0, w, sg);
        }
        if (is_load) {
            if (ctx.audio.norm) if (const uint32_t k = norm_key(ty)) if (int((k & 255u) / 8) == w && ((k & 256u) != 0) == sg) x9_is_normal(k);
            normalize_x9(ty);
            record_dst_x9(use.dst, ty);
            pin_int_dst(use.dst, use.meta, ty);
        }
        if (!x9_def_this_instr) x9_vreg = 0;
        return true;
    }
    bool emit_fused_index_access(const ThinInstr& ia, const ThinInstr& use) {
        if (ctx.audio.intidx && emit_fused_int_access(ia, use)) return true;
        if (!ctx.audio.index) return false;
        if (ia.src1 != 0 || ia.src2 == 0 || ia.meta.base_kind != AbsFixup::GlobalsBase || ia.dst == 0) return false;
        if (use_count(ia.dst) != 1) return false;
        const bool is_load = use.op == ThinOp::LoadFrame && use.src1 == ia.dst && use.src2 != ia.dst &&
                             use.meta.field_off == 0;
        const bool is_store = use.op == ThinOp::StoreAddr && use.src2 == ia.dst && use.src1 != ia.dst &&
                              use.meta.frame_off == 0;
        if (!is_load && !is_store) return false;
        const Type* ty = use.meta.type ? use.meta.type : (is_store ? vreg_type(use.src1) : nullptr);
        if (!ty || !ty->is_float() || ty->is_slice || ty->is_lambda || ty->array_len != 0 || !ty->struct_name.empty()) return false;
        const bool f32 = ty->prim == Prim::F32;
        if (ia.meta.width != (f32 ? 4 : 8)) return false;
        x9_def_this_instr = false;
        v0_def_this_instr = false;
        // a frame home out of ldur's reach is read through x10 (see frame_load64): the value, then the index, then the base
        if (is_store) load_float_vreg(use.src1);       // v0 = value
        if (ctx.audio.forward && ia.src2 == x9_vreg) {
            normalize_x9(vreg_type(ia.src2));   // x9 still holds the index (the value load above does not touch it)
            e.mov_reg(XReg::x12, XReg::x9);
        } else {
            load_int_vreg_into(XReg::x12, ia.src2);
        }
        e.ldr_literal_ptr(XReg::x10, AbsFixup::GlobalsBase);
        if (ia.meta.addend != 0) {
            e.mov_reg_imm64(XReg::x11, int64_t(int32_t(ia.meta.addend)));
            e.add_reg(XReg::x10, XReg::x10, XReg::x11);
        }
        x9_vreg = 0; v0_vreg = 0;
        if (is_load) {
            if (f32) e.ldr_f32_idx4(ArmVReg::v0, XReg::x10, XReg::x12);
            else     e.ldr_f64_idx8(ArmVReg::v0, XReg::x10, XReg::x12);
            record_dst_v0(use.dst, ty);
            pin_float_dst(use.dst, use.meta, ty);
        } else {
            if (f32) e.str_f32_idx4(ArmVReg::v0, XReg::x10, XReg::x12);
            else     e.str_f64_idx8(ArmVReg::v0, XReg::x10, XReg::x12);
        }
        if (!x9_def_this_instr) x9_vreg = 0;
        if (!v0_def_this_instr) v0_vreg = 0;
        return true;
    }

    // ─── term emission ───
    // `next_id`: the id of the block emitted right after this one (audio.layout: no jump to it), or ~0u.
    void emit_term(const ThinTerm& term, uint32_t next_id = ~0u) {
        const bool layout = ctx.audio.layout;
        switch (term.kind) {
        case TermKind::Jmp:
            if (layout && term.target == next_id) break;
            e.b(label_for(term.target));
            break;
        case TermKind::Branch: {
            // cond is a bool: nonzero = true. cbnz x9, true_target; b false_target.
            load_int_vreg_first(term.cond, /*first=*/true);
            if (layout && term.false_target == next_id) {
                e.cbnz64(XReg::x9, label_for(term.target));
            } else if (layout && term.target == next_id) {
                e.cbz64(XReg::x9, label_for(term.false_target));
            } else {
                e.cbnz64(XReg::x9, label_for(term.target));
                e.b(label_for(term.false_target));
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
            break;
        }
    }

    void emit_return(const ThinTerm& term) {
        // struct-by-ptr return: load the hidden dest ptr (spilled to
        // struct_ret_ptr_offset in the prologue) into x0, epilogue. The struct
        // bytes were already copied through that ptr by earlier instrs. Mirrors
        // emit_x64's returns_struct_by_ptr path but x8 (spilled) -> x0.
        if (thf.frame.returns_struct_by_ptr) {
            if (thf.frame.struct_ret_ptr_offset != 0) {
                frame_load64(XReg::x0, thf.frame.struct_ret_ptr_offset);
            } else {
                e.mov_reg(XReg::x0, XReg::x8);
            }
            emit_epilogue();
            return;
        }
        const Type* rt = thf.ret_type;
        if (term.ret == 0 || rt == nullptr || rt->is_void()) {
            emit_epilogue();
            return;
        }
        if (rt->is_float()) {
            // float return: materialize into v0 (AAPCS64 FP return reg), epilogue
            load_float_vreg(term.ret);   // -> v0
            emit_epilogue();
            return;
        }
        if (rt->is_slice || rt->is_lambda) {
            // slice return: {x0=ptr, x1=len} (AAPCS64 two-word return).
            load_slice_vreg(term.ret);   // -> x0=ptr, x1=len
            emit_epilogue();
            return;
        }
        // int/bool return: materialize into x0, normalize, epilogue
        load_int_vreg(term.ret);   // -> x9
        normalize_x9(rt);
        e.mov_reg(XReg::x0, XReg::x9);
        emit_epilogue();
    }

    // ─── instruction emission (the big switch) ───
    // Wrapper: a register-residency claim (x9_vreg / v0_vreg) survives an
    // instruction only if that instruction defined its dst there. Everything
    // else (scratch use of x9/v0 by guards, float immediates, libc helpers,
    // stores, ...) drops the claim, so load_*_vreg can never "find" a value in
    // a register that was clobbered in between.
    // A constant made where it is used: no code here. Its slot must still be a place inside the frame (the same refusal as a store).
    bool konst_def(const ThinInstr& in) {
        auto kk = konst_.find(in.dst);
        if (kk == konst_.end()) return false;
        const int32_t off = in.meta.frame_off != 0 ? in.meta.frame_off : ext_home_for(in.dst);
        if (!PLACE_FAULT(2)) check_frame_span(off, kk->second.fp && kk->second.f32 ? 4 : 8, "store");
        vregs[in.dst] = VRegInfo{0, in.meta.type};
        no_clobber_this_instr = true;
        return true;
    }
    void emit_instr(const ThinInstr& in) {
        no_clobber_this_instr = false;
        x9_def_this_instr = false;
        v0_def_this_instr = false;
        emit_instr_body(in);
        if (in.dst != 0 && !temp_reg_.empty() && temp_reg_.count(in.dst)) {
            auto vi = vregs.find(in.dst);
            if (vi == vregs.end() || vi->second.reg != temp_reg_[in.dst])
                throw std::runtime_error("emit_arm64: internal: a register-kept value was not defined through its register (fn '" + thf.name + "')");
        }
        if (!x9_def_this_instr && !no_clobber_this_instr) x9_vreg = 0;
        if (!v0_def_this_instr && !no_clobber_this_instr) v0_vreg = 0;
    }
    void emit_instr_body(const ThinInstr& in) {
        switch (in.op) {
        // ── constants ──
        case ThinOp::ConstInt:
            if (konst_def(in)) break;
            e.mov_reg_imm64(XReg::x9, in.imm.i);
            record_dst_x9(in.dst, in.meta.type);
            pin_int_dst(in.dst, in.meta, in.meta.type);
            break;
        case ThinOp::ConstBool:
            if (konst_def(in)) break;
            e.mov_reg_imm64(XReg::x9, in.imm.i ? 1 : 0);
            record_dst_x9(in.dst, in.meta.type);
            pin_int_dst(in.dst, in.meta, in.meta.type);
            break;
        case ThinOp::ConstFloat: {
            // Materialize the double constant into v0 via a GP-reg bit-cast
            // (mov_reg_imm64 of the reinterpreted bits) then fmov_int_to_fp.
            // Value-equivalent to emit_x64's movq/movd-from-rax rodata path.
            bool is_f32 = (in.meta.is_f32 != 0);
            if (konst_def(in)) break;
            load_float_imm_into(ArmVReg::v0, in.imm.f, is_f32);
            record_dst_v0(in.dst, in.meta.type);
            pin_float_dst(in.dst, in.meta, in.meta.type);
            break;
        }
        case ThinOp::ConstStringRef: {
            // slice {ptr=rodata_addr, len}. ptr = ldr_literal_ptr(x0,
            // FunctionRodataBase, addend) (the rodata base reloc + addend = the
            // string's offset; the literal-pool cell resolves to the rodata
            // address at JIT time — already absolute, do NOT absolute-ize).
            // len = mov_reg_imm64(x1, meta.len). pin_slice_dst.
            e.ldr_literal_ptr(XReg::x0, AbsFixup::FunctionRodataBase, in.meta.addend);
            e.mov_reg_imm64(XReg::x1, int64_t(in.meta.len));
            // (no record_dst_x9: the slice is in x0/x1, NOT x9 — claiming x9 would
            //  let a later int read of this VReg use whatever x9 holds)
            pin_slice_dst(in.dst, in.meta, in.meta.type, XReg::x0, XReg::x1);
            break;
        }
        case ThinOp::StringDecrypt: {
            // inline XOR decrypt of rodata bytes into a temp frame buffer,
            // then yield slice {ptr=&temp, len}. Mirrors emit_x64 StringDecrypt.
            // data_temp_off = decrypted-data buffer; frame_off = slice result
            // slot {ptr,len}. imm.i = XOR key. meta.addend = rodata offset.
            // meta.len = byte length.
            const int32_t data_off = in.meta.data_temp_off != 0
                ? in.meta.data_temp_off : in.meta.frame_off;
            const int32_t slice_off = in.meta.frame_off;
            const int64_t len = in.meta.len;
            const uint8_t key = uint8_t(in.imm.i);
            // The XOR loop below writes through x10 (sturb/strb), not the
            // checked frame helpers: bound the buffer here (RC-16, round 3b).
            // A legacy form with frame_off == data_temp_off == 0 made x10 =
            // x29 and decrypted module-chosen bytes over the saved x29/x30
            // pair. Mirrors emit_x64's `data_off >= 0` throw (len 0 too).
            check_frame_span(data_off, len < 0 ? 0 : len, "string decrypt buffer");
            // x11 = enc source = rodata base + addend (the literal-pool cell;
            // already absolute after JIT patching — do NOT re-absolute-ize).
            e.ldr_literal_ptr(XReg::x11, AbsFixup::FunctionRodataBase, in.meta.addend);
            // x10 = x29 + data_off (the temp buffer address; data_off negative)
            materialize_frame_addr(XReg::x10, data_off);
            // inline copy/XOR (8 bytes at a time, unrolled for len <= 256, counted loop for longer).
            // ldur/stur support unaligned Normal-memory accesses and signed imm9 offsets [-256, 255].
            const uint64_t key64 = uint64_t(key) * 0x0101010101010101ULL;
            auto emit_chunk = [&](int32_t io, int width) {
                if (width == 8)      e.ldur64(XReg::x9, XReg::x11, io);
                else if (width == 4) e.ldur32(XReg::x9, XReg::x11, io);
                else if (width == 2) e.ldurh(XReg::x9, XReg::x11, io);
                else                 e.ldurb(XReg::x9, XReg::x11, io);
                if (key != 0) e.eor_reg(XReg::x9, XReg::x9, XReg::x12);
                if (width == 8)      e.stur64(XReg::x9, XReg::x10, io);
                else if (width == 4) e.stur32(XReg::x9, XReg::x10, io);
                else if (width == 2) e.sturh(XReg::x9, XReg::x10, io);
                else                 e.sturb(XReg::x9, XReg::x10, io);
            };
            if (key != 0 && len > 0) e.mov_reg_imm64(XReg::x12, int64_t(key64));
            if (len <= 256) {
                int32_t i = 0;
                for (; i + 8 <= len; i += 8) emit_chunk(i, 8);
                if (i + 4 <= len) { emit_chunk(i, 4); i += 4; }
                if (i + 2 <= len) { emit_chunk(i, 2); i += 2; }
                if (i < len) emit_chunk(i, 1);
            } else {
                const int64_t qwords = len / 8;
                const int64_t tail = len & 7;
                e.mov_reg_imm64(XReg::x13, qwords);
                Label loop = e.alloc_label(), done = e.alloc_label();
                e.bind(loop);
                e.cbz64(XReg::x13, done);
                emit_chunk(0, 8);
                e.add_reg_imm(XReg::x11, XReg::x11, 8);
                e.add_reg_imm(XReg::x10, XReg::x10, 8);
                e.sub_reg_imm(XReg::x13, XReg::x13, 1);
                e.b(loop);
                e.bind(done);
                int32_t ti = 0;
                if (tail >= 4) { emit_chunk(ti, 4); ti += 4; }
                if (tail - ti >= 2) { emit_chunk(ti, 2); ti += 2; }
                if (ti < tail) emit_chunk(ti, 1);
                // re-derive the temp base (x10 was advanced): x10 = x29 + data_off
                materialize_frame_addr(XReg::x10, data_off);
            }
            // slice result: ptr = x10 (the temp buffer), len = x1
            e.mov_reg(XReg::x0, XReg::x10);
            e.mov_reg_imm64(XReg::x1, len);
            // record the slice dst + store {ptr,len} to slice_off if frame-backed
            if (in.dst != 0) vregs[in.dst].type = in.meta.type;
            pin_slice_dst(in.dst, in.meta, in.meta.type, XReg::x0, XReg::x1);
            (void)slice_off;
            break;
        }

        // ── moves / memory ──
        case ThinOp::Move: {
            const Type* ty = in.meta.type ? in.meta.type : vreg_type(in.src1);
            if (ty && ty->is_float()) {
                // float Move: load src1 -> v0, pin dst. (record + pin store v0.)
                load_float_vreg(in.src1);
                record_dst_v0(in.dst, ty);
                pin_float_dst(in.dst, in.meta, ty);
                break;
            }
            if (ty && (ty->is_slice || ty->is_lambda)) {
                // slice Move: load src1 slice {x0,x1}, pin dst.
                load_slice_vreg(in.src1);
                pin_slice_dst(in.dst, in.meta, ty);
                break;
            }
            load_int_vreg(in.src1);
            normalize_x9(ty);
            record_dst_x9(in.dst, ty);
            pin_int_dst(in.dst, in.meta, ty);
            break;
        }
        case ThinOp::LoadFrame: {
            // dst = [base + displacement]. base = x29 for an ordinary frame
            // load; src1 != 0 -> a computed IndexAddr/FieldAddr VReg (the base
            // ptr), with field_off the within-base displacement + frame_off a
            // separate spill slot for the result. Computed loads need
            // slice/struct support (Phase 6); throw for src1 != 0 this phase.
            const Type* ty = in.meta.type;
            if (in.src1 != 0) {
                // computed address load: base ptr in src1 (a FieldAddr/IndexAddr
                // result, frame-backed or in x9). displacement = meta.field_off.
                check_place_access(in.src1, in.meta.field_off, access_bytes(ty, in.meta.width), "load through an address");
                load_int_vreg(in.src1);             // x9 = base ptr
                // move base to x11 (a scratch) so loading the element can use x9
                e.mov_reg(XReg::x11, XReg::x9);
                if (ty && ty->is_float()) {
                    bool is_f32 = ty->prim == Prim::F32;
                    if (is_f32) {
                        if (in.meta.field_off >= -256 && in.meta.field_off <= 255)
                            e.ldur_f32(ArmVReg::v0, XReg::x11, in.meta.field_off);
                        else { materialize_off(XReg::x10, XReg::x11, in.meta.field_off);
                               e.ldr_f32(ArmVReg::v0, XReg::x10, 0); }
                    } else {
                        if (in.meta.field_off >= -256 && in.meta.field_off <= 255)
                            e.ldur_f64(ArmVReg::v0, XReg::x11, in.meta.field_off);
                        else { materialize_off(XReg::x10, XReg::x11, in.meta.field_off);
                               e.ldr_f64(ArmVReg::v0, XReg::x10, 0); }
                    }
                    record_dst_v0(in.dst, ty);
                    pin_float_dst(in.dst, in.meta, ty);   // spill slot (+ private home)
                } else if (ty && (ty->is_slice || ty->is_lambda)) {
                    // load a 16-byte slice from [base + field_off]: ptr+len
                    pair_at(/*load=*/true, XReg::x11, in.meta.field_off);
                    pin_slice_dst(in.dst, in.meta, ty, XReg::x0, XReg::x1);
                } else {
                    // narrow int element load from [base + field_off], width = meta.width
                    bool signed_ = ty && ty->is_int() && !ty->is_uint() && !ty->is_fn_handle;
                    load_elem_x9(XReg::x11, in.meta.field_off, in.meta.width, signed_);
                    // the load extends at the element's own width: when that is the type's width, x9 is already normal
                    if (ctx.audio.norm) if (const uint32_t k = norm_key(ty)) if (int((k & 255u) / 8) == in.meta.width && ((k & 256u) != 0) == signed_) x9_is_normal(k);
                    if (ty) normalize_x9(ty);
                    record_dst_x9(in.dst, ty);
                    pin_int_dst(in.dst, in.meta, ty);
                }
                break;
            }
            if (ty && ty->is_float()) {
                // ordinary float frame load: v0 = [x29 + meta.frame_off]
                bool is_f32 = ty->prim == Prim::F32;
                if (is_f32) frame_load_f32(ArmVReg::v0, in.meta.frame_off);
                else        frame_load_f64(ArmVReg::v0, in.meta.frame_off);
                record_dst_v0(in.dst, ty);
                if (in.dst != 0) {
                    // homed AT the variable slot, unless that slot is rewritten
                    // while this value is live (F121): then a private copy.
                    int32_t home = in.meta.frame_off;
                    if (int32_t ph = private_home_for(in.dst)) {
                        if (is_f32) frame_store_f32(ArmVReg::v0, ph);
                        else        frame_store_f64(ArmVReg::v0, ph);
                        home = ph;
                    }
                    vregs[in.dst] = VRegInfo{home, ty};
                }
                break;
            }
            if (ty && (ty->is_slice || ty->is_lambda)) {
                // ordinary slice frame load: {x0,x1} = [x29 + off]
                frame_load64(XReg::x0, in.meta.frame_off);
                frame_load64(XReg::x1, in.meta.frame_off + 8);
                pin_slice_dst(in.dst, in.meta, ty, XReg::x0, XReg::x1);
                break;
            }
            // ordinary frame load: x9 = promoted reg OR [x29 + meta.frame_off]
            if (ra_promoted_frame(in.meta.frame_off)) {
                e.mov_reg(XReg::x9, ra_frame_reg(in.meta.frame_off));
            } else {
                frame_load64(XReg::x9, in.meta.frame_off);
            }
            normalize_x9(ty);
            record_dst_x9(in.dst, ty);
            if (in.dst != 0) {
                int32_t home = in.meta.frame_off;   // see the float path (F121)
                if (int32_t ph = private_home_for(in.dst)) {
                    frame_store64(XReg::x9, ph);
                    home = ph;
                }
                vregs[in.dst] = VRegInfo{home, ty};
            }
            break;
        }
        case ThinOp::StoreFrame: {
            // Store to [x29 + meta.frame_off] = src1 (ordinary), or to a
            // computed address in src2 (aggregate element). src2 != 0 needs
            // slice/struct support (Phase 6); throw.
            const Type* ty = in.meta.type ? in.meta.type : vreg_type(in.src1);
            if (in.src2 != 0) {
                // computed-address store: [src2-ptr + meta.frame_off] = src1.
                check_place_access(in.src2, in.meta.frame_off, access_bytes(ty, in.meta.width), "store through an address");
                load_int_vreg(in.src2);             // x9 = base ptr
                e.mov_reg(XReg::x11, XReg::x9);     // x11 = base ptr
                if (ty && ty->is_float()) {
                    load_float_vreg(in.src1);       // v0 = value
                    bool is_f32 = ty->prim == Prim::F32;
                    if (in.meta.frame_off >= -256 && in.meta.frame_off <= 255) {
                        if (is_f32) e.stur_f32(ArmVReg::v0, XReg::x11, in.meta.frame_off);
                        else        e.stur_f64(ArmVReg::v0, XReg::x11, in.meta.frame_off);
                    } else {
                        materialize_off(XReg::x10, XReg::x11, in.meta.frame_off);
                        if (is_f32) e.str_f32(ArmVReg::v0, XReg::x10, 0);
                        else        e.str_f64(ArmVReg::v0, XReg::x10, 0);
                    }
                } else if (ty && (ty->is_slice || ty->is_lambda)) {
                    load_slice_vreg(in.src1);       // x0=ptr, x1=len
                    pair_at(/*load=*/false, XReg::x11, in.meta.frame_off);
                } else {
                    load_int_vreg(in.src1);         // x9 = value
                    normalize_x9(ty);
                    store_x9_elem(XReg::x11, in.meta.frame_off, in.meta.width);
                }
                break;
            }
            if (ty && ty->is_float()) {
                // float frame store: v0 = src1; stur_f32/f64 to [x29 + off]
                load_float_vreg_first(in.src1, true);   // -> v0
                bool is_f32 = ty->prim == Prim::F32;
                if (is_f32) frame_store_f32(ArmVReg::v0, in.meta.frame_off);
                else        frame_store_f64(ArmVReg::v0, in.meta.frame_off);
                adopt_home_if_unhomed(in.src1, in.meta.frame_off, ty, false);
                break;
            }
            if (ty && (ty->is_slice || ty->is_lambda)) {
                // slice frame store: {x0,x1} = src1; store ptr+len to [x29+off]
                load_slice_vreg(in.src1);
                frame_store64(XReg::x0, in.meta.frame_off);
                frame_store64(XReg::x1, in.meta.frame_off + 8);
                adopt_home_if_unhomed(in.src1, in.meta.frame_off, ty, true);
                break;
            }
            load_int_vreg_first(in.src1, true);
            normalize_x9(ty);
            // Aggregate fields (field_off != 0) are packed — honor exact width.
            // For StoreFrame, field_off is a FLAG (==1) meaning "exact width";
            // the address is frame_off itself (NOT frame_off + field_off). This
            // mirrors emit_x64's StoreFrame (store_rax_elem at frame_off, width).
            // Ordinary scalar locals: 8-byte store (the established slot width).
            if (in.meta.field_off != 0) {
                store_x9_elem(XReg::x29, in.meta.frame_off, in.meta.width);
            } else if (ra_promoted_frame(in.meta.frame_off)) {
                e.mov_reg(ra_frame_reg(in.meta.frame_off), XReg::x9);
            } else {
                frame_store64(XReg::x9, in.meta.frame_off);
                // (an exact-width field store never becomes a home: an 8-byte
                //  reload of a 1/2/4-byte field would read its neighbours)
                adopt_home_if_unhomed(in.src1, in.meta.frame_off, ty, false);
            }
            break;
        }
        case ThinOp::StoreAddr: {
            // [src2 + meta.frame_off] = src1 (indirect store through a
            // computed address). src2 holds an address from FieldAddr/IndexAddr.
            const Type* ty = in.meta.type ? in.meta.type : vreg_type(in.src1);
            check_place_access(in.src2, in.meta.frame_off, access_bytes(ty, in.meta.width), "store through an address");
            load_int_vreg_first(in.src2, true); // x9 = base ptr (the address)
            e.mov_reg(XReg::x11, XReg::x9);     // x11 = base ptr
            if (ty && ty->is_float()) {
                load_float_vreg_first(in.src1, true);   // v0 = value
                bool is_f32 = ty->prim == Prim::F32;
                if (in.meta.frame_off >= -256 && in.meta.frame_off <= 255) {
                    if (is_f32) e.stur_f32(ArmVReg::v0, XReg::x11, in.meta.frame_off);
                    else        e.stur_f64(ArmVReg::v0, XReg::x11, in.meta.frame_off);
                } else {
                    materialize_off(XReg::x10, XReg::x11, in.meta.frame_off);
                    if (is_f32) e.str_f32(ArmVReg::v0, XReg::x10, 0);
                    else        e.str_f64(ArmVReg::v0, XReg::x10, 0);
                }
            } else if (ty && (ty->is_slice || ty->is_lambda)) {
                load_slice_vreg(in.src1);       // x0=ptr, x1=len
                pair_at(/*load=*/false, XReg::x11, in.meta.frame_off);
            } else {
                load_int_vreg(in.src1);         // x9 = value
                normalize_x9(ty);
                store_x9_elem(XReg::x11, in.meta.frame_off, in.meta.width);
            }
            break;
        }
        case ThinOp::LoadGlobal: {
            const Type* ty = in.meta.type;
            if (ty && (ty->is_slice || ty->is_lambda)) {
                // slice/lambda global load: {ptr,len} = [globals_base + addend].
                // A slice global's ptr is stored as a RELATIVE offset within the
                // block (baked at load so the bytes round-trip through .em
                // without loader fixup); turn it into an ABSOLUTE address by
                // adding globals_base (mirrors emit_x64's LoadGlobal slice path
                // + CG::eval's global-slice Ident case). A lambda global's
                // env_ptr (word1) is an ABSOLUTE GC heap pointer, NOT a relative
                // block offset, so it is loaded verbatim — NO globals_base add.
                e.ldr_literal_ptr(XReg::x9, AbsFixup::GlobalsBase);
                int32_t add = int32_t(in.meta.addend);
                load_global_slot(XReg::x0, XReg::x9, add);       // x0 = ptr (relative for slice)
                load_global_slot(XReg::x1, XReg::x9, add + 8);   // x1 = len / env_ptr
                if (ty->is_slice) {
                    // x0 = absolute ptr = relative ptr + globals_base
                    e.add_reg(XReg::x0, XReg::x0, XReg::x9);
                }
                pin_slice_dst(in.dst, in.meta, ty, XReg::x0, XReg::x1);
                break;
            }
            if (ty && ty->is_float()) {
                // float global load: x9 = globals_base; v0 = [x9 + addend]
                e.ldr_literal_ptr(XReg::x9, AbsFixup::GlobalsBase);
                int32_t add = int32_t(in.meta.addend);
                bool is_f32 = ty->prim == Prim::F32;
                if (is_f32) load_global_slot_f32(ArmVReg::v0, XReg::x9, add);
                else        load_global_slot_f64(ArmVReg::v0, XReg::x9, add);
                record_dst_v0(in.dst, ty);
                pin_float_dst(in.dst, in.meta, ty);   // spill slot (+ private home)
                break;
            }
            // x11 = globals_base (relocatable); x9 = [x11 + addend] at the
            // value's exact width (a packed narrow field may be the last bytes
            // of the globals block, so an 8-byte load could read past it).
            e.ldr_literal_ptr(XReg::x11, AbsFixup::GlobalsBase);
            int32_t add = int32_t(in.meta.addend);
            load_elem_x9(XReg::x11, add, global_int_width(in.meta.width),
                         /*signed_=*/ty && ty->is_int() && !ty->is_uint());
            if (ctx.audio.norm) if (const uint32_t k = norm_key(ty))
                if (int((k & 255u) / 8) == global_int_width(in.meta.width) && ((k & 256u) != 0) == (ty->is_int() && !ty->is_uint())) x9_is_normal(k);
            normalize_x9(ty);
            record_dst_x9(in.dst, ty);
            // globals result is not frame-backed by default; if meta.frame_off,
            // store it (the dst's spill slot; + private home, see plan_frame).
            pin_int_dst(in.dst, in.meta, ty);
            break;
        }
        case ThinOp::StoreGlobal: {
            const Type* ty = in.meta.type ? in.meta.type : vreg_type(in.src1);
            // K2: whether word0 is rebased (top-level slice global) is a
            // property of the STORE's own type. An untyped StoreGlobal of a
            // pair-typed source is ambiguous (thin_interp stores it absolute,
            // a typed LoadGlobal adds globals_base back) — lowering always
            // sets meta.type, so refuse it rather than guess (K2-STOREGLOBAL-
            // NULLTYPE).
            if (!in.meta.type && ty && (ty->is_slice || ty->is_lambda))
                throw std::runtime_error(
                    "emit_arm64: StoreGlobal of a slice/lambda value with no meta.type in fn '" +
                    thf.name + "' (ambiguous globals_base rebase)");
            if (ty && ty->is_float()) {
                // float global store: v0 = src1; x11 = globals_base;
                // str_f32/f64 v0, [x11 + addend]. v0 survives the GP base load.
                load_float_vreg(in.src1);   // -> v0
                e.ldr_literal_ptr(XReg::x11, AbsFixup::GlobalsBase);
                bool is_f32 = ty->prim == Prim::F32;
                if (is_f32) store_global_slot_f32(ArmVReg::v0, XReg::x11, int32_t(in.meta.addend));
                else        store_global_slot_f64(ArmVReg::v0, XReg::x11, int32_t(in.meta.addend));
                break;
            }
            if (ty && (ty->is_slice || ty->is_lambda)) {
                // slice global store: {ptr,len} -> [globals_base + addend]
                load_slice_vreg(in.src1);   // x0=ptr, x1=len
                e.ldr_literal_ptr(XReg::x11, AbsFixup::GlobalsBase);
                if (ty->is_slice) {
                    // K2: a top-level slice global stores word0 RELATIVE to
                    // globals_base (LoadGlobal adds the base back). Storing the
                    // absolute pointer made the next load return ptr + base —
                    // a wild pointer with a valid length (`s = t; s[1]`).
                    // A lambda global's env word is an absolute GC pointer and
                    // its slot word is not an address: never rebased.
                    e.sub_reg(XReg::x12, XReg::x0, XReg::x11);
                    store_global_slot(XReg::x12, XReg::x11, int32_t(in.meta.addend));
                } else {
                    store_global_slot(XReg::x0, XReg::x11, int32_t(in.meta.addend));
                }
                store_global_slot(XReg::x1, XReg::x11, int32_t(in.meta.addend) + 8);
                break;
            }
            // Integer global store at the value's EXACT width (meta.width):
            // packed struct fields sit at 1/2/4-byte offsets, so a blanket
            // 8-byte store would clobber the neighbouring fields. x9 = value,
            // x11 = globals base; store_x9_elem materializes an out-of-range
            // address in x10 (never the value register).
            load_int_vreg(in.src1);
            normalize_x9(ty);
            e.ldr_literal_ptr(XReg::x11, AbsFixup::GlobalsBase);
            store_x9_elem(XReg::x11, int32_t(in.meta.addend), global_int_width(in.meta.width));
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
            //   otherwise both sides are x29-relative (copy_frame_frame /
            //   copy_frame_vptr).
            const int32_t len = in.meta.len;
            const bool dst_is_vreg  = (in.dst != 0);
            const bool global       = (in.meta.base_kind == AbsFixup::GlobalsBase);
            const bool src_is_global = global && (dst_is_vreg || in.src1 == 0);
            const bool dst_is_global = global && !dst_is_vreg && in.src1 != 0;

            XReg dst_base = XReg::x29; int32_t dst_off = in.meta.frame_off;
            XReg src_base = XReg::x29; int32_t src_off = in.meta.field_off;

            if (dst_is_vreg) {
                // dest ptr is in the dst vreg (a runtime ptr, e.g. the struct-
                // return hidden ptr). Load it into x13 — a scratch that
                // copy_bytes NEVER touches internally. copy_bytes uses x9
                // (temp), x11 (loop byte-counter for copies > 32 B), and
                // x10/x12 (out-of-range offset scratch). Loading the dest ptr
                // into x11 (as this formerly did) collides with the x11 loop
                // counter: for a struct > 32 B (e.g. the 48-B Token), copy_bytes
                // overwrites x11 with the byte count, so the first `stur x9,
                // [x11]` writes to address 0x30 (= 48 = the counter) -> SIGSEGV.
                // x13 avoids that collision in BOTH the loop and unrolled paths
                // (neither load_elem_x9 / store_x9_elem / materialize_off use
                // x13), so the dest ptr survives the whole copy.
                if (len > 0) check_place_access(in.dst, 0, len, "copy through an address");
                load_int_vreg(in.dst);             // x9 = dest ptr
                e.mov_reg(XReg::x13, XReg::x9);    // x13 = dest ptr
                dst_base = XReg::x13; dst_off = 0;
            } else if (dst_is_global) {
                // The globals base must live OUTSIDE copy_bytes's scratch set
                // (x9-x12): its out-of-range offset paths write x10/x12, which
                // previously clobbered a globals base held in x10 mid-copy and
                // redirected the copy to x29-relative stack memory.
                e.ldr_literal_ptr(XReg::x14, AbsFixup::GlobalsBase);
                dst_base = XReg::x14; dst_off = in.meta.frame_off;
            }
            if (src_is_global) {
                e.ldr_literal_ptr(XReg::x15, AbsFixup::GlobalsBase);
                src_base = XReg::x15; src_off = in.meta.field_off;
            }
            copy_bytes(dst_base, dst_off, src_base, src_off, len);
            // copy_bytes clobbers x9/x10/x11/x12; reset the register tracking.
            x9_vreg = 0;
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
            emit_int_divmod_instr(in, /*want_mod=*/false);
            break;
        case ThinOp::Mod:
            emit_int_divmod_instr(in, /*want_mod=*/true);
            break;
        case ThinOp::Neg: {
            load_int_vreg(in.src1);
            e.neg_reg(XReg::x9, XReg::x9);
            normalize_x9(in.meta.type);
            record_dst_x9(in.dst, in.meta.type);
            pin_int_dst(in.dst, in.meta, in.meta.type);
            break;
        }
        case ThinOp::Not: {
            // logical not: x9 = (x9 == 0) ? 1 : 0
            load_int_vreg(in.src1);
            e.cmp_reg_imm(XReg::x9, 0);
            e.cset(XReg::x9, ArmCond::eq);   // x9 = (x9 == 0) ? 1 : 0
            record_dst_x9(in.dst, in.meta.type ? in.meta.type : &type_bool());
            pin_int_dst(in.dst, in.meta, in.meta.type ? in.meta.type : &type_bool());
            break;
        }
        case ThinOp::BitNot: {
            load_int_vreg(in.src1);
            e.mvn_reg(XReg::x9, XReg::x9);
            normalize_x9(in.meta.type);
            record_dst_x9(in.dst, in.meta.type);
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
        case ThinOp::CallScript:
        case ThinOp::CallIndirect:
        case ThinOp::CallCrossModule:
            emit_call(in);
            break;

        // ── addresses / aggregates ──
        case ThinOp::FieldAddr: {
            // element address = x29 + (frame_off + field_off). Compute x9 = the
            // address; pin_int_dst (the address is an i64). Mirrors emit_x64
            // FieldAddr (lea rax, [rbp + frame_off + field_off]).
            const int32_t addr = field_place(in, "the address of a field");
            materialize_frame_addr(XReg::x9, addr);
            record_dst_x9(in.dst, in.meta.type ? in.meta.type : &type_i64());
            pin_int_dst(in.dst, in.meta, in.meta.type ? in.meta.type : &type_i64());
            if (in.dst != 0) vregs[in.dst].place = addr;
            break;
        }
        case ThinOp::IndexAddr: {
            // addr = base + index*width  (emit convention: src1=base, src2=index)
            // Result addr in x9; pin_int_dst (the address is an i64).
            // Materialize index into x12, scale by width (lsl_imm for pow2 widths,
            // else mul_reg), then add the base (slice ptr / frame array base /
            // global array base / vreg-held address).
            int32_t width = in.meta.width;
            // materialize index into x12
            if (in.src2 == 0) {
                e.mov_reg_imm64(XReg::x12, in.imm.i);
            } else {
                load_int_vreg_first(in.src2, true);  // x9 = index
                e.mov_reg(XReg::x12, XReg::x9);
            }
            // scale by width
            if (width > 1) {
                // power-of-2 width? lsl_imm; else mul_reg by a materialized width.
                if ((width & (width - 1)) == 0) {
                    uint8_t sh = 0; int w = width; while (w > 1) { w >>= 1; ++sh; }
                    e.lsl_imm(XReg::x12, XReg::x12, sh);
                } else {
                    e.mov_reg_imm64(XReg::x9, int64_t(width));
                    e.mul_reg(XReg::x12, XReg::x12, XReg::x9);
                }
            }
            // add base -> x9 = base + index*width
            if (in.src1 != 0 && vreg_is_slice(in.src1)) {
                // slice base: ptr is the slice's first word (len word is unused here)
                load_pair_word_into(XReg::x9, in.src1, "slice base");
                e.add_reg(XReg::x9, XReg::x9, XReg::x12);
            } else if (in.src1 != 0) {
                // vreg-held base address
                load_int_vreg(in.src1);             // x9 = base
                e.add_reg(XReg::x9, XReg::x9, XReg::x12);
            } else if (in.meta.base_kind == AbsFixup::GlobalsBase) {
                // global fixed-array base: globals_base + addend
                e.ldr_literal_ptr(XReg::x9, AbsFixup::GlobalsBase);
                if (in.meta.addend != 0) {
                    e.mov_reg_imm64(XReg::x10, int64_t(int32_t(in.meta.addend)));
                    e.add_reg(XReg::x9, XReg::x9, XReg::x10);
                }
                e.add_reg(XReg::x9, XReg::x9, XReg::x12);
            } else {
                // local fixed-array base at meta.frame_off: x9 = x29 + frame_off. The base must be a place of the frame, and with a
                // constant index the element too (a variable index has its BoundsCheck).
                if (!PLACE_FAULT(5)) check_frame_span(in.meta.frame_off, 1, "the base of a local array");
                if (in.src2 == 0 && !PLACE_FAULT(5)) check_frame_span(element_place(in.meta.frame_off, in.imm.i, width), std::max<int32_t>(width, 1), "an element of a local array");
                materialize_frame_addr(XReg::x9, in.meta.frame_off);
                e.add_reg(XReg::x9, XReg::x9, XReg::x12);
            }
            // meta.frame_off identifies a local fixed-array BASE; it is NOT a
            // spill slot for the address result. Record as i64 + pin via a
            // temporary meta (frame_off=0) so the address is not stored to the
            // array base slot (mirrors emit_x64).
            record_dst_x9(in.dst, &type_i64());
            { ThinMeta home{}; home.type = &type_i64(); home.width = 8;
              pin_int_dst(in.dst, home, &type_i64()); }
            break;
        }
        case ThinOp::BoundsCheck: {
            // idx (src1) into x9, len (src2 vreg or imm) into x10.
            emit_bounds_check_instr(in);
            x9_vreg = 0;
            if (ctx.audio.forward && in.src1 != 0) {
                // on the path that continues, x9 holds the index again (emit_bounds_check_instr restores it)
                x9_vreg = in.src1;
                x9_def_this_instr = true;
            }
            break;
        }
        case ThinOp::DivOverflowCheck: {
            // Standalone div-overflow guard. This phase's div/mod emit their
            // OWN inline div-by-zero + signed-overflow guards, so a standalone
            // DivOverflowCheck is a no-op (the paired Div/Mod re-checks). Phase
            // 6 may wire a standalone guard for the separated lowerer form.
            break;
        }
        case ThinOp::IntOverflowCheck: {
            emit_int_overflow_check(in);
            x9_vreg = 0;
            break;
        }
        case ThinOp::MakeSlice: {
            // materialize slice {ptr,len} from a backing array.
            //   LOCAL fixed array: ptr = x29 + frame_off (frame_off is the
            //     BACKING ARRAY base, NOT the slice's own slot — the lowerer
            //     emits a separate StoreFrame to store the slice to its slot)
            //   GLOBAL fixed array (base_kind==GlobalsBase): ptr = globals_base + addend
            // len = meta.len. Result {x0=ptr, x1=len} is NOT pinned to
            // meta.frame_off (that is the backing array — storing there would
            // overwrite it); it is pinned to the emitter-allocated 16-byte home
            // plan_frame() reserved for this dst. Leaving it only in {x0,x1}
            // (as before) let a slice ARGUMENT be marshalled from whatever the
            // other arguments had left in those registers (F22 / K4).
            if (in.meta.base_kind == AbsFixup::GlobalsBase) {
                e.ldr_literal_ptr(XReg::x0, AbsFixup::GlobalsBase);
                if (in.meta.addend != 0) {
                    e.mov_reg_imm64(XReg::x10, int64_t(int32_t(in.meta.addend)));
                    e.add_reg(XReg::x0, XReg::x0, XReg::x10);
                }
            } else {
                // local fixed array: ptr = x29 + frame_off (the backing base). All of it must lie in the frame: every later access
                // through the slice is checked against this length only.
                if (!PLACE_FAULT(6)) check_backing_array(in);
                materialize_frame_addr(XReg::x0, in.meta.frame_off);
            }
            e.mov_reg_imm64(XReg::x1, int64_t(in.meta.len));
            if (in.dst != 0)
                pin_slice_home(in.dst, ext_home_for(in.dst), in.meta.type, XReg::x0, XReg::x1);
            break;
        }
        case ThinOp::StructLitInit: {
            // store src1 (field value) at [x29 + frame_off + field_off]
            const int32_t addr = field_place(in, "a field of a struct literal");
            const Type* ft = in.meta.type;
            if (ft && ft->is_float()) {
                load_float_vreg(in.src1);   // v0 = value
                bool is_f32 = ft->prim == Prim::F32;
                if (is_f32) frame_store_f32(ArmVReg::v0, addr);
                else        frame_store_f64(ArmVReg::v0, addr);
            } else if (ft && (ft->is_slice || ft->is_lambda)) {
                load_slice_vreg(in.src1);   // x0=ptr, x1=len
                frame_store64(XReg::x0, addr);
                frame_store64(XReg::x1, addr + 8);
            } else {
                load_int_vreg(in.src1);     // x9 = value
                normalize_x9(ft);
                int32_t w = value_bytes(ft, structs());
                store_x9_elem(XReg::x29, addr, w < 8 ? w : 8);
            }
            break;
        }
        case ThinOp::ArrayLitInit: {
            // store src1 (element value) at [x29 + frame_off + field_off]
            const int32_t addr = field_place(in, "an element of an array literal");
            const Type* et = in.meta.type;
            if (et && et->is_float()) {
                load_float_vreg(in.src1);   // v0 = value
                bool is_f32 = et->prim == Prim::F32;
                if (is_f32) frame_store_f32(ArmVReg::v0, addr);
                else        frame_store_f64(ArmVReg::v0, addr);
            } else if (et && (et->is_slice || et->is_lambda)) {
                load_slice_vreg(in.src1);   // x0=ptr, x1=len
                frame_store64(XReg::x0, addr);
                frame_store64(XReg::x1, addr + 8);
            } else {
                load_int_vreg(in.src1);     // x9 = value
                normalize_x9(et);
                int32_t w = value_bytes(et, structs());
                store_x9_elem(XReg::x29, addr, w < 8 ? w : 8);
            }
            break;
        }

        // ── guards (safety) ──
        case ThinOp::DepthCheck:
            emit_depth_check();
            x9_vreg = 0;
            break;
        case ThinOp::BudgetCheck:
            emit_budget_check(int64_t(in.imm.i), "budget exceeded");
            break;
        case ThinOp::CallTargetGuard:
            // The guard validates the handle it CARRIES (src1, set by the
            // lowering). It used to validate whatever x9 held, which is only
            // the handle when the handle's reload sits right before the
            // guard; after cse/gvn reuse an earlier load of the handle, x9
            // holds an unrelated value and a VALID call trapped
            // BadCallTarget (RC49/RC23). The legacy operand-less form is a
            // no-op: emit_indirect_call re-guards the real CallIndirect src1
            // at the dispatch site anyway (mirrors emit_x64).
            if (in.src1 != 0) {
                load_int_vreg(in.src1);   // x9 = handle (fails closed if unhomed)
                emit_call_target_guard(in.call_allowlist_base);
            }
            break;

        // ── try/catch/throw (Phase 5) ──
        // The save area is context_t::catch_bufs[catch_depth] (80-byte stride,
        // 10 * int64_t, opaque -- we control both save+restore, no libc
        // jmp_buf). ARM64 layout (80 bytes):
        //   [0]=x19(ctx) [8]=x20(rbx-role) [16]=x29(FP) [24]=x30(LR)
        //   [32]=SP [40]=catch-entry PC [48]=x21 [56]=x22 [64]=x23 [72]=x24
        // plan_MACOS_ARM64.md Phase 5 (advisor-guided). Self-contained register
        // save/restore — no host setjmp checkpoint needed for in-JIT catch.
        case ThinOp::TryCatch: {
            if (!ctx.use_context_reg) {
                emit_trap(int(TrapReason::IllegalInstruction),
                          "try/catch requires a context register (use_context_reg)");
                break;
            }
            const int32_t cd_off  = context_offsets::catch_depth();
            const int32_t cb_off  = context_offsets::catch_bufs();
            const int32_t csd_off = context_offsets::catch_saved_depths();
            // x9 = catch_depth; reject a full/corrupted catch stack.
            ld_ctx32(XReg::x9, cd_off);
            e.cmp_reg_imm(XReg::x9, uint32_t(context_t::MAX_CATCH_DEPTH));
            Label cd_ok = e.alloc_label();
            e.b_cond(ArmCond::cc, cd_ok);  // unsigned < MAX -> ok (cc = carry clear = lo)
            emit_trap(int(TrapReason::StackOverflow),
                      "try/catch nesting exceeded MAX_CATCH_DEPTH");
            e.bind(cd_ok);
            // x10 = &catch_bufs[catch_depth] = (x19 + cb_off) + catch_depth*80
            static_assert(sizeof(context_t::catch_bufs[0]) == 80,
                          "ARM64 TryCatch stride shift-add expects 80-byte catch_bufs");
            materialize_ctx_addr(XReg::x10, cb_off);   // x10 = x19 + cb_off
            e.lsl_imm(XReg::x11, XReg::x9, 4);         // x11 = catch_depth * 16
            e.lsl_imm(XReg::x9, XReg::x9, 6);          // x9  = catch_depth * 64
            e.add_reg(XReg::x9, XReg::x9, XReg::x11);  // x9  = catch_depth * 80
            e.add_reg(XReg::x10, XReg::x10, XReg::x9); // x10 = &catch_bufs[cd]
            // save callee-saved regs the JIT uses: [0]=x19 [8]=x20 [16]=x29 [24]=x30
            // and catch-safe regalloc regs: [48]=x21 [56]=x22 [64]=x23 [72]=x24
            e.stur64(XReg::x19, XReg::x10, 0);
            e.stur64(XReg::x20, XReg::x10, 8);
            e.stur64(XReg::x29, XReg::x10, 16);
            e.stur64(XReg::x30, XReg::x10, 24);
            e.stur64(XReg::x21, XReg::x10, 48);
            e.stur64(XReg::x22, XReg::x10, 56);
            e.stur64(XReg::x23, XReg::x10, 64);
            e.stur64(XReg::x24, XReg::x10, 72);
            // save SP: [32]. add x9, sp, #0 reads SP (reg 31 = SP in ADD).
            e.add_reg_imm(XReg::x9, XReg::sp, 0);
            e.stur64(XReg::x9, XReg::x10, 32);
            // save catch-entry PC: [40]. adrp+add :lo12: (robust for any distance).
            e.adrp_add_label(XReg::x9, label_for(uint32_t(in.meta.slot)));
            e.stur64(XReg::x9, XReg::x10, 40);
            // save call_depth into catch_saved_call_depths[catch_depth].
            // x11 = &catch_saved_call_depths[catch_depth] = (x19 + csd_off) + cd*4
            ld_ctx32(XReg::x9, cd_off);                 // x9 = catch_depth (reload)
            materialize_ctx_addr(XReg::x11, csd_off);   // x11 = x19 + csd_off
            e.lsl_imm(XReg::x9, XReg::x9, 2);           // x9 = cd * 4
            e.add_reg(XReg::x11, XReg::x11, XReg::x9);  // x11 = &csd[cd]
            ld_ctx32(XReg::x9, context_offsets::depth());
            e.stur32(XReg::x9, XReg::x11, 0);
            // catch_depth++
            ld_ctx32(XReg::x9, cd_off);
            e.add_reg_imm(XReg::x9, XReg::x9, 1);
            st_ctx32(XReg::x9, cd_off);
            // The in-x9 model is unsound across the try body (calls/traps may
            // clobber x9); the lowerer frame-backs every live value before the
            // TryCatch, so no tracking to clear here (emit_arm64 is frame-only).
            break;
        }
        case ThinOp::CatchCleanup: {
            if (!ctx.use_context_reg) break;
            const int64_t pops = in.imm.i > 0 ? in.imm.i : 1;
            // A pop count beyond the catch stack is malformed IR (and the
            // former uint32_t(pops) truncation / sub imm12 could not encode
            // it anyway). Mirrors emit_x64 (RC65/TC20).
            if (pops > context_t::MAX_CATCH_DEPTH)
                throw std::runtime_error("emit_arm64: CatchCleanup pop count exceeds MAX_CATCH_DEPTH");
            const int32_t cd_off = context_offsets::catch_depth();
            // Never pop below zero: an over-pop (a lowering/pass imbalance)
            // used to leave catch_depth = -1, and the next Throw indexed
            // catch_bufs[0xFFFFFFFE] and restored x29/x30/SP/PC from there.
            // ld_ctx32 zero-extends, so the compare is unsigned: a corrupt
            // negative depth is huge and passes here, and Throw's upper bound
            // catches it.
            ld_ctx32(XReg::x9, cd_off);
            e.cmp_reg_imm(XReg::x9, uint32_t(pops));
            Label pop_ok = e.alloc_label();
            e.b_cond(ArmCond::cs, pop_ok);   // unsigned depth >= pops -> ok
            emit_trap(int(TrapReason::IllegalInstruction),
                      "corrupt catch stack: try/catch pop below depth 0");
            e.bind(pop_ok);                  // (the trap never falls through: x9 intact)
            e.sub_reg_imm(XReg::x9, XReg::x9, uint32_t(pops));
            st_ctx32(XReg::x9, cd_off);
            break;
        }
        case ThinOp::CatchEntry: {
            // catch-block prologue: load context_t::thrown_value into the
            // catch_name i64 slot (meta.frame_off). The throw's restore already
            // landed us at this block's label with regs/SP/PC restored.
            if (!ctx.use_context_reg) break;
            // Precise GC: a cross-frame throw longjmp'd past abandoned inner
            // frames (no epilogues ran), so their records are still linked on
            // gc_frame_head. Restore head to THIS catching frame's record
            // (x29 + gc_rec_off), unlinking the stale records. No-op when off.
            // Uses x10 (NOT x9, which holds thrown_value below). Mirrors
            // emit_x64's CatchEntry (thin_emit.cpp:1690-1697).
            if (gc_active() && thf.frame.gc_rec_off != 0 && gc_map) {
                materialize_frame_addr(XReg::x10, thf.frame.gc_rec_off);
                emit_store_gc_head(XReg::x10);
            }
            ld_ctx64(XReg::x9, context_offsets::thrown_value());
            if (in.meta.frame_off != 0) {
                // store x9 to [x29 + frame_off] (the catch_name slot);
                // frame_store64 range-checks the slot and uses x10 only.
                frame_store64(XReg::x9, in.meta.frame_off);
            }
            if (in.meta.field_off != 0) {
                ld_ctx64(XReg::x9, context_offsets::thrown_type_id());
                frame_store64(XReg::x9, in.meta.field_off);
            }
            if (in.meta.data_temp_off != 0) {
                if (!PLACE_FAULT(11)) check_frame_span(in.meta.data_temp_off, 8 + context_t::MAX_THROWN_PAYLOAD_BYTES,
                                 "catch payload save slot");
                ld_ctx32(XReg::x11, context_offsets::thrown_payload_len());
                e.cmp_reg_imm(XReg::x11, uint32_t(context_t::MAX_THROWN_PAYLOAD_BYTES));
                Label pl_ok = e.alloc_label();
                e.b_cond(ArmCond::ls, pl_ok);
                emit_trap(int(TrapReason::IllegalInstruction),
                          "corrupt thrown payload length at catch entry");
                e.bind(pl_ok);
                frame_store64(XReg::x11, in.meta.data_temp_off);
                materialize_frame_addr(XReg::x10, in.meta.data_temp_off + 8);
                materialize_ctx_addr(XReg::x12, context_offsets::thrown_payload());
                emit_copy_dyn_bytes();
            }
            break;
        }
        case ThinOp::GcDerefCheck: {
            // Tier 3 GC heap deref check: trap NullDeref if ptr == 0 or
            // *(uint32_t*)(ptr - 8) != 0 (explicitly deleted object).
            load_int_vreg(in.src1);  // x9 = ptr
            Label non_null = e.alloc_label();
            Label live_ok = e.alloc_label();
            e.cbnz64(XReg::x9, non_null);
            emit_trap(int(TrapReason::NullDeref), "null pointer dereference");
            e.bind(non_null);
            e.ldur32(XReg::x10, XReg::x9, -8);
            e.cbz32(XReg::x10, live_ok);
            emit_trap(int(TrapReason::NullDeref), "use-after-free: access to deleted heap object");
            e.bind(live_ok);
            break;
        }
        case ThinOp::Throw: {
            if (!ctx.use_context_reg) {
                emit_trap(int(TrapReason::IllegalInstruction),
                          "throw requires a context register (use_context_reg)");
                break;
            }
            // eval optional tag (src2) -> x9, store into thrown_type_id; then
            // eval thrown i64 (src1) -> x9, store into context_t::thrown_value.
            if (in.src2 != 0) load_int_vreg(in.src2);
            else e.mov_reg_imm64(XReg::x9, 0);
            st_ctx64(XReg::x9, context_offsets::thrown_type_id());
            load_int_vreg(in.src1);  // -> x9
            st_ctx64(XReg::x9, context_offsets::thrown_value());
            if (in.meta.frame_off != 0 && in.meta.len > 0) {
                if (in.meta.len > context_t::MAX_THROWN_PAYLOAD_BYTES)
                    throw std::runtime_error("emit_arm64: throw payload exceeds MAX_THROWN_PAYLOAD_BYTES");
                check_frame_span(in.meta.frame_off, in.meta.len, "throw payload");
                e.mov_reg_imm64(XReg::x9, in.meta.len);
                st_ctx32(XReg::x9, context_offsets::thrown_payload_len());
                e.mov_reg_imm64(XReg::x11, in.meta.len);
                materialize_ctx_addr(XReg::x10, context_offsets::thrown_payload());
                materialize_frame_addr(XReg::x12, in.meta.frame_off);
                emit_copy_dyn_bytes();
            } else if (in.meta.frame_off != 0 && in.meta.len == 0) {
                check_frame_span(in.meta.frame_off, 8 + context_t::MAX_THROWN_PAYLOAD_BYTES,
                                 "saved throw payload");
                frame_load64(XReg::x11, in.meta.frame_off);
                e.cmp_reg_imm(XReg::x11, uint32_t(context_t::MAX_THROWN_PAYLOAD_BYTES));
                Label pl_ok = e.alloc_label();
                e.b_cond(ArmCond::ls, pl_ok);
                emit_trap(int(TrapReason::IllegalInstruction),
                          "corrupt saved thrown payload length at rethrow");
                e.bind(pl_ok);
                st_ctx32(XReg::x11, context_offsets::thrown_payload_len());
                materialize_ctx_addr(XReg::x10, context_offsets::thrown_payload());
                materialize_frame_addr(XReg::x12, in.meta.frame_off + 8);
                emit_copy_dyn_bytes();
            } else {
                e.mov_reg_imm64(XReg::x9, 0);
                st_ctx32(XReg::x9, context_offsets::thrown_payload_len());
            }
            // if catch_depth == 0 -> no handler: trap UnhandledThrow.
            ld_ctx32(XReg::x9, context_offsets::catch_depth());
            e.cmp_reg_imm(XReg::x9, 0);
            Label no_handler = e.alloc_label();
            e.b_cond(ArmCond::eq, no_handler);
            // Range-check the (zero-extended, so unsigned) depth before ANY
            // catch_bufs / catch_saved_call_depths access: a corrupted depth
            // (e.g. -1 after an over-pop, or > MAX) would otherwise restore
            // x19/x20/x29/x30/SP and the PC from far outside context_t and
            // jump there. 1 <= depth <= MAX_CATCH_DEPTH (RC65/TC20/TC65;
            // mirrors emit_x64).
            {
                e.cmp_reg_imm(XReg::x9, uint32_t(context_t::MAX_CATCH_DEPTH));
                Label depth_ok = e.alloc_label();
                e.b_cond(ArmCond::ls, depth_ok);   // unsigned depth <= MAX -> ok
                emit_trap(int(TrapReason::IllegalInstruction),
                          "corrupt catch stack: catch depth out of range at throw");
                e.bind(depth_ok);
            }
            // has a handler: catch_depth-- ; restore call_depth from csd[cd-1].
            e.sub_reg_imm(XReg::x9, XReg::x9, 1);
            st_ctx32(XReg::x9, context_offsets::catch_depth());
            // x10 = &catch_bufs[catch_depth-1] = (x19 + cb_off) + x9*80
            static_assert(sizeof(context_t::catch_bufs[0]) == 80,
                          "ARM64 Throw stride shift-add expects 80-byte catch_bufs");
            materialize_ctx_addr(XReg::x10, context_offsets::catch_bufs());
            e.lsl_imm(XReg::x11, XReg::x9, 4);
            e.lsl_imm(XReg::x9, XReg::x9, 6);
            e.add_reg(XReg::x9, XReg::x9, XReg::x11);
            e.add_reg(XReg::x10, XReg::x10, XReg::x9);  // x10 = &buf
            // restore call_depth from catch_saved_call_depths[cd-1]:
            //   x11 = (x19 + csd_off) + (cd-1)*4 ; load 32 -> x9 ; st_ctx32 depth.
            ld_ctx32(XReg::x9, context_offsets::catch_depth());  // x9 = cd-1
            materialize_ctx_addr(XReg::x11, context_offsets::catch_saved_depths());
            e.lsl_imm(XReg::x9, XReg::x9, 2);
            e.add_reg(XReg::x11, XReg::x11, XReg::x9);
            e.ldur32(XReg::x9, XReg::x11, 0);
            st_ctx32(XReg::x9, context_offsets::depth());
            // load catch-entry PC into x9 BEFORE restoring regs/SP (buf addr in x10).
            e.ldur64(XReg::x9, XReg::x10, 40);  // x9 = catch PC
            // restore callee-saved regs (including catch-safe regalloc x21..x24).
            e.ldur64(XReg::x19, XReg::x10, 0);
            e.ldur64(XReg::x20, XReg::x10, 8);
            e.ldur64(XReg::x29, XReg::x10, 16);
            e.ldur64(XReg::x30, XReg::x10, 24);
            e.ldur64(XReg::x21, XReg::x10, 48);
            e.ldur64(XReg::x22, XReg::x10, 56);
            e.ldur64(XReg::x23, XReg::x10, 64);
            e.ldur64(XReg::x24, XReg::x10, 72);
            // restore SP LAST (switches to the catching frame's stack).
            // add sp, x11, #0 needs x11 = saved SP; load it from [buf+32] into x11.
            e.ldur64(XReg::x11, XReg::x10, 32);
            e.add_reg_imm(XReg::sp, XReg::x11, 0);  // sp = saved SP (reg 31 = SP)
            e.br(XReg::x9);  // jump to the catch-entry PC
            // no handler: trap (unhandled throw -> host checkpoint).
            e.bind(no_handler);
            emit_trap(int(TrapReason::UnhandledThrow),
                      "unhandled throw (no enclosing try/catch)");
            break;
        }
        }
    }

    // BoundsCheck: idx (src1) into x9, len (src2 vreg or imm) into x10.
    void emit_bounds_check_instr(const ThinInstr& in) {
        if (in.src1 != 0) load_int_vreg_first(in.src1, true);   // x9 = idx
        const bool has_range_ops = dbg && in.args.size() == 3 && in.args[0] && in.args[1] && in.args[2];
        auto emit_range_trap = [&]() {
            load_int_vreg_into(XReg::x12, in.args[0]);
            load_int_vreg_into(XReg::x13, in.args[1]);
            load_int_vreg_into(XReg::x14, in.args[2]);
            const TrapOpsA64 rops{XReg::x12, false, XReg::x13, 0, TrapOpMode::Triple, XReg::x14};
            emit_trap(int(TrapReason::BoundsCheck), "bounds check: index out of range", &rops);
        };
        if (in.src2 != 0) {
            // load len into x10 (without disturbing x9). load_int_vreg writes
            // x9, so save idx to x11 first.
            e.mov_reg(XReg::x11, XReg::x9);          // x11 = idx
            load_int_vreg(in.src2);                   // x9 = len
            e.mov_reg(XReg::x10, XReg::x9);           // x10 = len
            e.mov_reg(XReg::x9, XReg::x11);           // x9 = idx
            if (has_range_ops) {
                Label ok = e.alloc_label();
                e.cmp_reg(XReg::x9, XReg::x10);
                e.b_cond(ArmCond::cc, ok);
                emit_range_trap();
                e.bind(ok);
            } else {
                emit_bounds_check_reg(XReg::x9, XReg::x10, !in.meta.range_check);
            }
        } else {
            if (has_range_ops) {
                Label ok = e.alloc_label();
                if (in.imm.i >= 0 && in.imm.i <= 4095) {
                    e.cmp_reg_imm(XReg::x9, uint32_t(in.imm.i));
                } else {
                    e.mov_reg_imm64(XReg::x10, in.imm.i);
                    e.cmp_reg(XReg::x9, XReg::x10);
                }
                e.b_cond(ArmCond::cc, ok);
                emit_range_trap();
                e.bind(ok);
            } else {
                emit_bounds_check_imm(XReg::x9, in.imm.i, !in.meta.range_check);
            }
        }
    }

    // D2 (--debug): signed overflow guard (see the x64 IntOverflowCheck case).
    // x9 = lhs, x10 = rhs, both sign-extended at meta.width; x11/x12 scratch.
    void emit_int_overflow_check(const ThinInstr& in) {
        int bits = (in.meta.width > 0 && in.meta.width <= 8) ? in.meta.width * 8 : 64;
        const checked::Op op = checked::Op(in.meta.cmp);
        auto sext = [&](XReg d, XReg s) {
            if (bits == 8) e.sxtb(d, s); else if (bits == 16) e.sxth(d, s);
            else if (bits == 32) e.sxtw(d, s); else if (d != s) e.mov_reg(d, s);
        };
        Label ok = e.alloc_label();
        if (in.src1 != 0) load_int_vreg(in.src1);   // x9 = lhs
        sext(XReg::x9, XReg::x9);
        if (op == checked::Op::Neg) {
            e.mov_reg_imm64(XReg::x11, bits >= 64 ? INT64_MIN : -(int64_t(1) << (bits - 1)));
            e.cmp_reg(XReg::x9, XReg::x11);
            e.b_cond(ArmCond::ne, ok);
        } else {
            if (in.src2 == 0) {
                e.mov_reg_imm64(XReg::x10, in.imm.i);
            } else {
                e.mov_reg(XReg::x11, XReg::x9);
                load_int_vreg(in.src2);
                e.mov_reg(XReg::x10, XReg::x9);
                e.mov_reg(XReg::x9, XReg::x11);
            }
            sext(XReg::x10, XReg::x10);
            if (bits == 64) {
                if (op == checked::Op::Add) {
                    e.adds_reg(XReg::x11, XReg::x9, XReg::x10); e.b_cond(ArmCond::vc, ok);
                } else if (op == checked::Op::Sub) {
                    e.subs_reg(XReg::x11, XReg::x9, XReg::x10); e.b_cond(ArmCond::vc, ok);
                } else {
                    e.mul_reg(XReg::x11, XReg::x9, XReg::x10);
                    e.smulh_reg(XReg::x12, XReg::x9, XReg::x10);
                    e.cmp_reg_asr(XReg::x12, XReg::x11, 63);   // hi == lo >> 63 (arith)
                    e.b_cond(ArmCond::eq, ok);
                }
            } else {
                if (op == checked::Op::Add)      e.add_reg(XReg::x11, XReg::x9, XReg::x10);
                else if (op == checked::Op::Sub) e.sub_reg(XReg::x11, XReg::x9, XReg::x10);
                else                             e.mul_reg(XReg::x11, XReg::x9, XReg::x10);
                sext(XReg::x12, XReg::x11);
                e.cmp_reg(XReg::x11, XReg::x12);
                e.b_cond(ArmCond::eq, ok);
            }
        }
        if (op == checked::Op::Neg) {
            const TrapOpsA64 nops{XReg::x9, true, XReg::x9, 0, TrapOpMode::Single};
            emit_trap(int(TrapReason::IntegerOverflow), "signed integer overflow", &nops);
        } else {
            const TrapOpsA64 oops{XReg::x9, false, XReg::x10, 0, TrapOpMode::Pair};
            emit_trap(int(TrapReason::IntegerOverflow), "signed integer overflow", &oops);
        }
        e.bind(ok);
    }

    // ─── integer binary op ───
    // audio.operands: the operation reads its operands where they are (a register-allocated value, or x10 loaded straight
    // from its home) and writes x9, with an immediate folded into the instruction where the encoding has room. Same result,
    // fewer instructions than the generic path below.
    bool emit_int_binop_fast(const ThinInstr& in) {
        const Type* ty = in.meta.type;
        const bool is_unsigned = in.meta.is_unsigned != 0;
        const ThinOp op = in.op;
        if (op != ThinOp::Add && op != ThinOp::Sub && op != ThinOp::Mul && op != ThinOp::And && op != ThinOp::Or &&
            op != ThinOp::Xor && op != ThinOp::Shl && op != ThinOp::Shr) return false;
        const XReg a = int_operand(in.src1, XReg::x9, /*first=*/true);
        if (in.src2 == 0) {
            const int64_t k = in.imm.i;
            if ((op == ThinOp::Add || op == ThinOp::Sub) && k >= 0 && k <= 0xFFF) {
                if (op == ThinOp::Add) e.add_reg_imm(XReg::x9, a, uint32_t(k));
                else                   e.sub_reg_imm(XReg::x9, a, uint32_t(k));
                goto done;
            }
            if ((op == ThinOp::Shl || op == ThinOp::Shr) && k >= 0 && k <= 63) {
                // the register forms take the count modulo 64; for 0..63 the immediate forms are identical
                if (op == ThinOp::Shl)  e.lsl_imm(XReg::x9, a, uint8_t(k));
                else if (is_unsigned)   e.lsr_imm(XReg::x9, a, uint8_t(k));
                else                    e.asr_imm(XReg::x9, a, uint8_t(k));
                goto done;
            }
            e.mov_reg_imm64(XReg::x10, k);
            goto reg_form_x10;
        }
        {
            const XReg b = int_operand(in.src2, XReg::x10, false);
            switch (op) {
            case ThinOp::Add: e.add_reg(XReg::x9, a, b); break;
            case ThinOp::Sub: e.sub_reg(XReg::x9, a, b); break;
            case ThinOp::Mul: e.mul_reg(XReg::x9, a, b); break;
            case ThinOp::And: e.and_reg(XReg::x9, a, b); break;
            case ThinOp::Or:  e.orr_reg(XReg::x9, a, b); break;
            case ThinOp::Xor: e.eor_reg(XReg::x9, a, b); break;
            case ThinOp::Shl: e.lsl_reg(XReg::x9, a, b); break;
            case ThinOp::Shr:
                if (is_unsigned) e.lsr_reg(XReg::x9, a, b);
                else             e.asr_reg(XReg::x9, a, b);
                break;
            default: break;
            }
            goto done;
        }
    reg_form_x10:
        switch (op) {
        case ThinOp::Add: e.add_reg(XReg::x9, a, XReg::x10); break;
        case ThinOp::Sub: e.sub_reg(XReg::x9, a, XReg::x10); break;
        case ThinOp::Mul: e.mul_reg(XReg::x9, a, XReg::x10); break;
        case ThinOp::And: e.and_reg(XReg::x9, a, XReg::x10); break;
        case ThinOp::Or:  e.orr_reg(XReg::x9, a, XReg::x10); break;
        case ThinOp::Xor: e.eor_reg(XReg::x9, a, XReg::x10); break;
        case ThinOp::Shl: e.lsl_reg(XReg::x9, a, XReg::x10); break;
        case ThinOp::Shr:
            if (is_unsigned) e.lsr_reg(XReg::x9, a, XReg::x10);
            else             e.asr_reg(XReg::x9, a, XReg::x10);
            break;
        default: break;
        }
    done:
        normalize_x9(ty);
        record_dst_x9(in.dst, ty);
        pin_int_dst(in.dst, in.meta, ty);
        return true;
    }

    void emit_int_binop(const ThinInstr& in) {
        if (ctx.audio.operands && emit_int_binop_fast(in)) return;
        const Type* ty = in.meta.type;
        bool is_unsigned = in.meta.is_unsigned != 0;
        load_int_vreg(in.src1);                 // x9 = lhs
        if (in.src2 == 0) {
            // immediate form: x10 = imm.i
            e.mov_reg_imm64(XReg::x10, in.imm.i);
        } else {
            // VReg form: save lhs (x9) in x11, load rhs into x9, move to x10,
            // restore lhs into x9.
            e.mov_reg(XReg::x11, XReg::x9);      // x11 = lhs
            load_int_vreg(in.src2);               // x9 = rhs
            e.mov_reg(XReg::x10, XReg::x9);       // x10 = rhs
            e.mov_reg(XReg::x9, XReg::x11);       // x9 = lhs
        }
        switch (in.op) {
        case ThinOp::Add: e.add_reg(XReg::x9, XReg::x9, XReg::x10); break;
        case ThinOp::Sub: e.sub_reg(XReg::x9, XReg::x9, XReg::x10); break;
        case ThinOp::Mul: e.mul_reg(XReg::x9, XReg::x9, XReg::x10); break;
        case ThinOp::And: e.and_reg(XReg::x9, XReg::x9, XReg::x10); break;
        case ThinOp::Or:  e.orr_reg(XReg::x9, XReg::x9, XReg::x10); break;
        case ThinOp::Xor: e.eor_reg(XReg::x9, XReg::x9, XReg::x10); break;
        case ThinOp::Shl: e.lsl_reg(XReg::x9, XReg::x9, XReg::x10); break;
        case ThinOp::Shr:
            if (is_unsigned) e.lsr_reg(XReg::x9, XReg::x9, XReg::x10);
            else             e.asr_reg(XReg::x9, XReg::x9, XReg::x10);
            break;
        default: break;
        }
        normalize_x9(ty);
        record_dst_x9(in.dst, ty);
        pin_int_dst(in.dst, in.meta, ty);
    }

    // ─── integer div/mod (with guards) ───
    // x9 = dividend (src1), x10 = divisor (src2 or imm). Preserve dividend
    // across the divide for Mod (msub needs it).
    // audio.divc: x9 = dividend (already loaded and normalised for the type). The divisor is the constant in.imm.i > 0, which
    // fits the type's positive range. Powers of two by a shift or a mask; other values for a signed type by the multiply of
    // Hacker's Delight 10-1 (64 bit). An unsigned divisor that is not a power of two is left to the general path (false,
    // nothing emitted). The result is the one sdiv/udiv and msub give; a constant above 0 cannot divide by zero, and -1 is not it.
    bool emit_divmod_const(const ThinInstr& in, bool want_mod, bool is_unsigned) {
        const int64_t d = in.imm.i;
        const int cb = (in.meta.type && in.meta.type->is_int()) ? int_bits(in.meta.type) : 64;
        if (!(d > 0) || (cb < 64 && d >= (int64_t(1) << (cb - 1)))) return false;
        const bool p2 = (d & (d - 1)) == 0;
        if (is_unsigned && !p2) return false;
        // D3: a signed value is taken at the operand width, as the general path does
        if (!is_unsigned && cb < 64) e.insn(0x93400000u | (uint32_t(cb - 1) << 10) | (9u << 5) | 9u);       // sxtb / sxth / sxtw x9
        const uint32_t k = uint32_t(__builtin_ctzll(uint64_t(d)));
        if (p2 && k == 0) {
            if (want_mod) e.mov_reg_imm64(XReg::x9, 0);
        } else if (p2 && is_unsigned) {
            if (!want_mod) e.lsr_imm(XReg::x9, XReg::x9, uint8_t(k));
            else e.insn(0x92400000u | ((k - 1) << 10) | (9u << 5) | 9u);                                  // and x9, x9, #(d - 1)
        } else if (p2) {
            // round toward zero: add (d - 1) to a negative dividend before the shift
            e.asr_imm(XReg::x12, XReg::x9, 63);
            e.insn(0x8B400000u | (12u << 16) | ((64u - k) << 10) | (9u << 5) | 12u);                      // add x12, x9, x12, lsr #(64 - k)
            if (!want_mod) e.asr_imm(XReg::x9, XReg::x12, uint8_t(k));
            else {
                e.insn(0x92400000u | ((64u - k) << 16) | ((63u - k) << 10) | (12u << 5) | 12u);          // and x12, x12, #~(d - 1)
                e.sub_reg(XReg::x9, XReg::x9, XReg::x12);
            }
        } else {
            const uint64_t two63 = uint64_t(1) << 63, ad = uint64_t(d), anc = two63 - 1 - two63 % ad;
            int pp = 63;
            uint64_t q1 = two63 / anc, r1 = two63 - q1 * anc, q2 = two63 / ad, r2 = two63 - q2 * ad, delta;
            do {
                ++pp; q1 *= 2; r1 *= 2; if (r1 >= anc) { ++q1; r1 -= anc; }
                q2 *= 2; r2 *= 2; if (r2 >= ad) { ++q2; r2 -= ad; }
                delta = ad - r2;
            } while (q1 < delta || (q1 == delta && r1 == 0));
            const int64_t M = int64_t(q2 + 1);
            const int sft = pp - 64;
            e.mov_reg_imm64(XReg::x10, M);
            e.smulh_reg(XReg::x12, XReg::x9, XReg::x10);
            if (M < 0) e.add_reg(XReg::x12, XReg::x12, XReg::x9);
            if (sft > 0) e.asr_imm(XReg::x12, XReg::x12, uint8_t(sft));
            e.insn(0x8B400000u | (12u << 16) | (63u << 10) | (12u << 5) | 12u);                            // add x12, x12, x12, lsr #63
            if (!want_mod) e.mov_reg(XReg::x9, XReg::x12);
            else { e.mov_reg_imm64(XReg::x10, d); e.msub_reg(XReg::x9, XReg::x10, XReg::x12, XReg::x9); }
        }
        normalize_x9(in.meta.type);
        record_dst_x9(in.dst, in.meta.type);
        pin_int_dst(in.dst, in.meta, in.meta.type);
        return true;
    }
    void emit_int_divmod_instr(const ThinInstr& in, bool want_mod) {
        bool is_unsigned = in.meta.is_unsigned != 0;
        if (ctx.audio.divc && in.src2 == 0 && in.imm.i > 0) load_int_vreg_first(in.src1, true);
        else load_int_vreg(in.src1);            // x9 = dividend
        if (ctx.audio.divc && in.src2 == 0 && in.imm.i > 0 && emit_divmod_const(in, want_mod, is_unsigned)) return;
        if (in.src2 == 0) {
            e.mov_reg_imm64(XReg::x10, in.imm.i);
        } else {
            e.mov_reg(XReg::x11, XReg::x9);      // x11 = dividend (saved)
            load_int_vreg(in.src2);               // x9 = divisor
            e.mov_reg(XReg::x10, XReg::x9);       // x10 = divisor
            e.mov_reg(XReg::x9, XReg::x11);       // x9 = dividend
        }
        // D3: signed division is checked at the operand width. Sign-extend both
        // operands from `dbits` first (the IR may carry a non-canonical narrow
        // value), so the 64-bit sdiv and the MIN_w compare below are exact.
        const int dbits = (in.meta.type && in.meta.type->is_int()) ? int_bits(in.meta.type) : 64;
        if (!is_unsigned && dbits < 64) {
            const uint8_t sh = uint8_t(64 - dbits);
            e.lsl_imm(XReg::x9, XReg::x9, sh);  e.asr_imm(XReg::x9, XReg::x9, sh);
            e.lsl_imm(XReg::x10, XReg::x10, sh); e.asr_imm(XReg::x10, XReg::x10, sh);
        }
        // For Mod, we need the dividend AFTER the divide; save it in x11.
        e.mov_reg(XReg::x11, XReg::x9);          // x11 = dividend (preserved)
        // div-by-zero guard
        const TrapOpsA64 zops{XReg::x9, true, XReg::x10, 0, is_unsigned ? TrapOpMode::PairUnsigned : TrapOpMode::Pair};
        const TrapOpsA64 oops{XReg::x9, true, XReg::x10, -1};
        Label nonzero = e.alloc_label();
        if (ctx.audio.cold) e.cbz64(XReg::x10, cold_trap(int(TrapReason::DivByZero), "integer division by zero", &zops));
        else {
        e.cmp_reg_imm(XReg::x10, 0);
        e.b_cond(ArmCond::ne, nonzero);
        emit_trap(int(TrapReason::DivByZero), "integer division by zero", &zops);
        }
        e.bind(nonzero);
        if (!is_unsigned && ctx.audio.cold) {
            // divisor == -1 is rare; only the smallest dividend traps (out of line)
            e.insn(0xB100041Fu | (10u << 5));                                                  // cmn x10, #1
            Label safe = e.alloc_label();
            e.b_cond(ArmCond::ne, safe);
            e.mov_reg_imm64(XReg::x12, dbits >= 64 ? int64_t(INT64_MIN) : -(int64_t(1) << (dbits - 1)));
            e.cmp_reg(XReg::x9, XReg::x12);
            e.b_cond(ArmCond::eq, cold_trap(int(TrapReason::DivOverflow), "signed division overflow", &oops));
            e.bind(safe);
            e.sdiv_reg(XReg::x12, XReg::x9, XReg::x10);
        } else if (!is_unsigned) {
            // signed overflow: dividend == MIN_w && divisor == -1 (D3: DivOverflow)
            e.mov_reg_imm64(XReg::x12, -1);
            Label not_minus1 = e.alloc_label(), safe = e.alloc_label();
            e.cmp_reg(XReg::x10, XReg::x12);
            e.b_cond(ArmCond::ne, not_minus1);
            // divisor == -1: check dividend == MIN_w
            e.mov_reg_imm64(XReg::x12, dbits >= 64 ? int64_t(INT64_MIN)
                                                   : -(int64_t(1) << (dbits - 1)));
            Label overflow = e.alloc_label();
            e.cmp_reg(XReg::x9, XReg::x12);
            e.b_cond(ArmCond::eq, overflow);
            e.b(safe);
            e.bind(overflow);
            emit_trap(int(TrapReason::DivOverflow), "signed division overflow", &oops);
            e.bind(not_minus1);
            e.bind(safe);
            // quotient = sdiv x12, x9, x10
            e.sdiv_reg(XReg::x12, XReg::x9, XReg::x10);
        } else {
            // quotient = udiv x12, x9, x10
            e.udiv_reg(XReg::x12, XReg::x9, XReg::x10);
        }
        if (want_mod) {
            // remainder = dividend - (divisor * quotient)
            // msub Xd, Xn, Xm, Xa: Xd = Xa - Xn*Xm
            // Xd=x9, Xn=x10(divisor), Xm=x12(quotient), Xa=x11(dividend)
            e.msub_reg(XReg::x9, XReg::x10, XReg::x12, XReg::x11);
        } else {
            e.mov_reg(XReg::x9, XReg::x12);
        }
        normalize_x9(in.meta.type);
        record_dst_x9(in.dst, in.meta.type);
        pin_int_dst(in.dst, in.meta, in.meta.type);
    }

    // ─── float binary op (fadd/fsub/fmul/fdiv; FMod calls host fmod/fmodf) ───
    // ARM64 has native fadd/fsub/fmul/fdiv (f32 + f64); there is NO fmod
    // instruction, so FMod marshals the operands into v0/v1 (AAPCS64 FP args)
    // and calls the host fmod (f64) / fmodf (f32) native via blr. The dividend
    // is src1, the divisor is src2 — matching emit_x64's FMod (which also
    // expects the lowering to use CallNative for %, but when FMod reaches emit
    // the semantics are dividend % divisor).
    void emit_float_binop(const ThinInstr& in) {
        bool is_f32 = (in.meta.is_f32 != 0);
        if (in.op == ThinOp::FMod) {
            emit_fmod(in, is_f32);
            return;
        }
        // eval src2 -> v1 FIRST, then src1 -> v0 (each into its OWN FP reg):
        // a v0-resident rhs is copied to v1 before v0 is reloaded.
        if (in.src2 == 0) {
            load_float_imm_into(ArmVReg::v1, in.imm.f, is_f32);  // v1 = imm rhs
        } else {
            load_float_vreg_into(ArmVReg::v1, in.src2);          // v1 = rhs
        }
        load_float_vreg_first(in.src1, true);           // v0 = lhs (audio.forward: already there)
        switch (in.op) {
        case ThinOp::FAdd:
            if (is_f32) e.fadd_f32(ArmVReg::v0, ArmVReg::v0, ArmVReg::v1);
            else        e.fadd_f64(ArmVReg::v0, ArmVReg::v0, ArmVReg::v1);
            break;
        case ThinOp::FMul:
            if (is_f32) e.fmul_f32(ArmVReg::v0, ArmVReg::v0, ArmVReg::v1);
            else        e.fmul_f64(ArmVReg::v0, ArmVReg::v0, ArmVReg::v1);
            break;
        case ThinOp::FSub:
            // v0 = v0 - v1 (ARM fsub is Vd = Vn - Vm, so Vd=v0, Vn=v0, Vm=v1)
            if (is_f32) e.fsub_f32(ArmVReg::v0, ArmVReg::v0, ArmVReg::v1);
            else        e.fsub_f64(ArmVReg::v0, ArmVReg::v0, ArmVReg::v1);
            break;
        case ThinOp::FDiv:
            // v0 = v0 / v1 (ARM fdiv is Vd = Vn / Vm, so Vd=v0, Vn=v0, Vm=v1)
            if (is_f32) e.fdiv_f32(ArmVReg::v0, ArmVReg::v0, ArmVReg::v1);
            else        e.fdiv_f64(ArmVReg::v0, ArmVReg::v0, ArmVReg::v1);
            break;
        default: break;
        }
        record_dst_v0(in.dst, in.meta.type);
        pin_float_dst(in.dst, in.meta, in.meta.type);
    }

    // FMod: call host fmod (f64) / fmodf (f32). AAPCS64 passes FP args in
    // v0/v1 and returns the FP result in v0. The host fmod/fmodf is a standard
    // C library function (callee-preserved per AAPCS64); we load its address
    // into x9 (a caller-saved scratch — safe to clobber across the call) and
    // blr. SP stays 16-byte aligned (no outgoing stack args). The result is in
    // v0 -> pin_float_dst.
    void emit_fmod(const ThinInstr& in, bool is_f32) {
        // Marshal args: divisor (src2) -> v1 first, then dividend (src1) -> v0.
        if (in.src2 == 0) {
            load_float_imm_into(ArmVReg::v1, in.imm.f, is_f32);  // v1 = imm divisor
        } else {
            load_float_vreg_into(ArmVReg::v1, in.src2);          // v1 = divisor
        }
        load_float_vreg(in.src1);                       // v0 = dividend
        // x9 = &fmod (f64) or the float overload (f32). Bake the host fn ptr
        // directly — fmod is a libc symbol, always present on the host. (The
        // mov_reg_imm64 bakes a JIT-time ptr; non-serializable but the whole
        // JIT is process-local.) std::fmod is overloaded (float/double/long
        // double), so take the address via a typed function-pointer variable
        // to disambiguate the overload. NOTE: use std::fmod (overloaded) for
        // BOTH widths — std::fmodf is not guaranteed by <cmath> on all libstdc++
        // (g++ strict rejects it); std::fmod(float,float) is the portable float form.
        if (non_serializable_reason.empty())
            non_serializable_reason = "float % calls a process-local fmod helper";
        if (is_f32) {
            float (*fp)(float, float) = static_cast<float(*)(float, float)>(&std::fmod);
            e.mov_reg_imm64(XReg::x9, host_address(ctx, reinterpret_cast<const void*>(fp), "fmodf"));
        } else {
            double (*fp)(double, double) = &std::fmod;
            e.mov_reg_imm64(XReg::x9, host_address(ctx, reinterpret_cast<const void*>(fp), "fmod"));
        }
        e.blr(XReg::x9);
        // result in v0 -> pin_float_dst. (No depth-leave: FMod is not a
        // script/native call in the ThinIR sense — it's a host-libc helper.)
        record_dst_v0(in.dst, in.meta.type);
        pin_float_dst(in.dst, in.meta, in.meta.type);
    }

    // ─── compare (cmp + cset) ───
    // Float compare: the fcmp, and the condition that is true when the predicate holds.
    ArmCond emit_float_cmp_flags(const ThinInstr& in) {
        const Type* ty = in.meta.type;
        const uint8_t cmp_pred = in.meta.cmp;  // 0=Eq,1=Neq,2=Lt,3=Le,4=Gt,5=Ge
            // ARM fcmp sets NZCV with V=1 for unordered (NaN) operands. The
            // advisor-confirmed condition mapping (lt/le treat unordered as
            // true, which is WRONG for ember's float < / <= — they must be
            // false on NaN): == -> eq, != -> ne, < -> mi, <= -> ls, > -> gt,
            // >= -> ge. The Cmp result is an int bool (0/1), NOT a float.
            //
            // F177: compare in f64 after widening each operand from the width
            // it was LOADED at (its VReg type). The old code took the compare
            // width from meta.is_f32 alone, but struct-pattern Cmp sets only
            // meta.type = f32: the f32 operands were then compared with a
            // double fcmp on raw zero-extended bit patterns (-0.0 != 0.0,
            // NaN == NaN). f32 -> f64 widening is exact, so comparing widened
            // values is identical to an f32 compare (and matches thin_interp).
            const bool is_f32 = (in.meta.is_f32 != 0) || (ty && ty->prim == Prim::F32);
            auto widen_if_f32 = [&](ArmVReg r, VReg v) {
                const Type* vt = vreg_type(v);
                if (vt && vt->prim == Prim::F32) e.fcvt_d32(r, r);   // s -> d (exact)
            };
            // rhs first (into v1; a v0-resident rhs is copied out before v0
            // is reloaded with the lhs), then lhs into v0.
            if (in.src2 == 0) {
                // the immediate is rounded to the compare width first
                const double imm = is_f32 ? double(float(in.imm.f)) : in.imm.f;
                load_float_imm_into(ArmVReg::v1, imm, /*is_f32=*/false);
            } else {
                load_float_vreg_into(ArmVReg::v1, in.src2);          // v1 = rhs
                widen_if_f32(ArmVReg::v1, in.src2);
            }
            load_float_vreg(in.src1);                       // v0 = lhs (its own width)
            widen_if_f32(ArmVReg::v0, in.src1);
            v0_vreg = 0;   // v0 was widened in place: no longer src1's value
            e.fcmp_f64(ArmVReg::v0, ArmVReg::v1);
        switch (cmp_pred) {
        case 0: return ArmCond::eq;   // Eq
        case 1: return ArmCond::ne;   // Neq
        case 2: return ArmCond::mi;   // Lt  (NOT lt: mi is false on unordered)
        case 3: return ArmCond::ls;   // Le  (NOT le: ls is false on unordered)
        case 4: return ArmCond::gt;   // Gt
        case 5: return ArmCond::ge;   // Ge
        default: return ArmCond::eq;
        }
    }
    // audio.boolbr (see the walk): `blk.instrs[ii]` is a Cmp. True when it was emitted together with the branch that ends the block.
    bool try_fuse_bool_branch(const ThinBlock& blk, size_t ii, uint32_t next_id) {
        const ThinInstr& p = blk.instrs[ii];
        const size_t n = blk.instrs.size();
        if (p.dst == 0 || use_count(p.dst) != 1) return false;
        const bool pf = (p.meta.is_f32 != 0) || (p.meta.type && p.meta.type->is_float());
        // 1. the compare is the last instruction: the branch tests its bool directly
        bool invert = false;
        size_t last = ii;
        if (ii + 1 == n) {
            if (p.dst != blk.term.cond) return false;
        } else {
            // 2. a test of the bool for false: `Cmp(eq|ne, p, zero)` or `Not p`, the last instruction, nothing that makes code between
            const ThinInstr& f = blk.instrs[n - 1];
            if (f.dst == 0 || f.dst != blk.term.cond || use_count(f.dst) != 1 || f.src1 != p.dst) return false;
            for (size_t k = ii + 1; k + 1 < n; ++k) {
                const ThinInstr& m = blk.instrs[k];
                const bool k_konst = (m.op == ThinOp::ConstInt || m.op == ThinOp::ConstBool) && konst_.count(m.dst) && !konst_[m.dst].fp;
                if (!k_konst) return false;
            }
            if (f.op == ThinOp::Not) invert = true;
            else if (f.op == ThinOp::Cmp && (f.meta.cmp == 0 || f.meta.cmp == 1)) {
                const bool ff = (f.meta.is_f32 != 0) || (f.meta.type && f.meta.type->is_float());
                if (ff) return false;
                if (f.src2 == 0) { if (f.imm.i != 0) return false; }
                else {
                    auto kk = konst_.find(f.src2);
                    if (kk == konst_.end() || kk->second.fp || kk->second.i != 0) return false;
                    if (f.src2 == p.dst) return false;
                }
                invert = f.meta.cmp == 0;     // (p == 0): true when p is false
            } else return false;
            last = n - 1;
        }
        for (size_t k = ii + 1; k < last; ++k) emit_instr(blk.instrs[k]);   // constants made at their use: no code (bookkeeping only)
        x9_def_this_instr = v0_def_this_instr = false;
        const ArmCond cc = pf ? emit_float_cmp_flags(p) : emit_int_cmp_flags(p);
        // neither bool is written, but their slots must still lie inside the frame
        for (VReg d : {p.dst, last == ii ? VReg(0) : blk.instrs[last].dst}) {
            if (d == 0) continue;
            const ThinInstr& di = (d == p.dst) ? p : blk.instrs[last];
            const int32_t off = di.meta.frame_off != 0 ? di.meta.frame_off : ext_home_for(d);
            if (!PLACE_FAULT(8)) check_frame_span(off, 8, "store");
        }
        const ArmCond tcc = invert ? ArmCond(uint8_t(cc) ^ 1) : cc;   // the condition under which the branch is taken
        const ArmCond inv = ArmCond(uint8_t(tcc) ^ 1);
        if (ctx.audio.layout && blk.term.false_target == next_id) {
            e.b_cond(tcc, label_for(blk.term.target));
        } else if (ctx.audio.layout && blk.term.target == next_id) {
            e.b_cond(inv, label_for(blk.term.false_target));
        } else {
            e.b_cond(tcc, label_for(blk.term.target));
            e.b(label_for(blk.term.false_target));
        }
        x9_vreg = 0; v0_vreg = 0;
        return true;
    }
    void emit_cmp(const ThinInstr& in) {
        const Type* ty = in.meta.type;
        bool is_float = (in.meta.is_f32 != 0) || (ty && ty->is_float());
        uint8_t cmp_pred = in.meta.cmp;  // 0=Eq,1=Neq,2=Lt,3=Le,4=Gt,5=Ge
        if (is_float) {
            // the compare and its condition: see emit_float_cmp_flags
            const ArmCond cc = emit_float_cmp_flags(in);
            e.cset(XReg::x9, cc);   // x9 = (cond) ? 1 : 0
            const Type* resty = in.meta.type ? in.meta.type : &type_bool();
            record_dst_x9(in.dst, resty);
            pin_int_dst(in.dst, in.meta, resty);
            return;
        }
        const ArmCond cc = emit_int_cmp_flags(in);
        e.cset(XReg::x9, cc);   // x9 = (cond) ? 1 : 0
        const Type* resty = in.meta.type ? in.meta.type : &type_bool();
        record_dst_x9(in.dst, resty);
        pin_int_dst(in.dst, in.meta, resty);
    }
    // Integer compare: loads the operands, emits the cmp, returns the condition that is true when the predicate holds.
    ArmCond emit_int_cmp_flags(const ThinInstr& in) {
        const uint8_t cmp_pred = in.meta.cmp;
        const bool is_unsigned = in.meta.is_unsigned != 0;
        if (ctx.audio.operands) {
            const XReg a = int_operand(in.src1, XReg::x9, /*first=*/true);
            if (in.src2 == 0 && in.imm.i >= 0 && in.imm.i <= 0xFFF) {
                e.cmp_reg_imm(a, uint32_t(in.imm.i));
            } else if (in.src2 == 0) {
                e.mov_reg_imm64(XReg::x10, in.imm.i);
                e.cmp_reg(a, XReg::x10);
            } else {
                const XReg b = int_operand(in.src2, XReg::x10, false);
                e.cmp_reg(a, b);
            }
        } else {
            load_int_vreg(in.src1);                 // x9 = lhs
            if (in.src2 == 0) {
                e.mov_reg_imm64(XReg::x10, in.imm.i);
            } else {
                e.mov_reg(XReg::x11, XReg::x9);      // x11 = lhs
                load_int_vreg(in.src2);               // x9 = rhs
                e.mov_reg(XReg::x10, XReg::x9);       // x10 = rhs
                e.mov_reg(XReg::x9, XReg::x11);       // x9 = lhs
            }
            e.cmp_reg(XReg::x9, XReg::x10);
        }
        ArmCond cc;
        switch (cmp_pred) {
        case 0: cc = ArmCond::eq; break;                       // Eq
        case 1: cc = ArmCond::ne; break;                       // Neq
        case 2: cc = is_unsigned ? ArmCond::cc : ArmCond::lt; break;  // Lt
        case 3: cc = is_unsigned ? ArmCond::ls : ArmCond::le; break;  // Le
        case 4: cc = is_unsigned ? ArmCond::hi : ArmCond::gt; break;  // Gt
        case 5: cc = is_unsigned ? ArmCond::cs : ArmCond::ge; break;  // Ge
        default: cc = ArmCond::eq; break;
        }
        return cc;
    }

    // ─── short-circuit logical (LAnd / LOr) ───
    void emit_logical(const ThinInstr& in) {
        bool is_and = (in.op == ThinOp::LAnd);
        Label false_l = e.alloc_label(), end_l = e.alloc_label();
        load_int_vreg(in.src1);
        e.cmp_reg_imm(XReg::x9, 0);
        if (is_and) e.b_cond(ArmCond::eq, false_l);   // LAnd: lhs false -> result false
        else        e.b_cond(ArmCond::ne, end_l);     // LOr: lhs true -> result true
        load_int_vreg(in.src2);
        e.cmp_reg_imm(XReg::x9, 0);
        e.b_cond(ArmCond::ne, end_l);  // rhs true -> 1
        e.bind(false_l);
        e.mov_reg_imm64(XReg::x9, 0);
        e.bind(end_l);
        // normalize: x9 = (x9 != 0) ? 1 : 0
        e.cmp_reg_imm(XReg::x9, 0);
        Label done = e.alloc_label();
        e.mov_reg_imm64(XReg::x9, 0);
        e.b_cond(ArmCond::eq, done);
        e.mov_reg_imm64(XReg::x9, 1);
        e.bind(done);
        const Type* resty = in.meta.type ? in.meta.type : &type_bool();
        record_dst_x9(in.dst, resty);
        pin_int_dst(in.dst, in.meta, resty);
    }

    // ─── cast (int<->int width; int<->float + f32<->f64 throw) ───
    void emit_cast(const ThinInstr& in) {
        const Type* from = vreg_type(in.src1);
        const Type* to = in.meta.type;
        if (!from) from = in.meta.type;
        const bool plain_from_int = from && from->is_int() && !from->is_fn_handle && from->struct_name.empty();
        const bool plain_to_int = to && to->is_int() && !to->is_fn_handle && to->struct_name.empty();
        if (from && to && from->same(*to)) {
            load_int_vreg(in.src1);
            record_dst_x9(in.dst, to);
            pin_int_dst(in.dst, in.meta, to);
            return;
        }
        if (plain_from_int && plain_to_int) {
            load_int_vreg(in.src1);
            normalize_x9(to);   // sign/zero-extend to the target width
            record_dst_x9(in.dst, to);
            pin_int_dst(in.dst, in.meta, to);
            return;
        }
        if (from && to && from->is_float() && to->is_float()) {
            // f32<->f64: fcvt_s32d (d->s) / fcvt_d32 (s->d). Result in v0.
            load_float_vreg(in.src1);   // v0 = src (in its width)
            if (from->prim == Prim::F32 && to->prim == Prim::F64)
                e.fcvt_d32(ArmVReg::v0, ArmVReg::v0);   // s -> d
            else if (from->prim == Prim::F64 && to->prim == Prim::F32)
                e.fcvt_s32d(ArmVReg::v0, ArmVReg::v0);  // d -> s
            // same-width float cast is a no-op (the lowering rejects it, but
            // be safe).
            record_dst_v0(in.dst, to);
            pin_float_dst(in.dst, in.meta, to);
            return;
        }
        if (plain_from_int && to && to->is_float()) {
            // int->float, signed and unsigned (D4b): normalize the int to its
            // width (u8..u32 zero-extended, i8..i32 sign-extended), then a
            // 64-bit-source convert: ucvtf for an unsigned source (every
            // unsigned width is zero-extended, so it is exact for u8..u32 and
            // right for u64's top bit), scvtf otherwise. One rounding, like
            // emit_x64's cvtsi2sd/ss (with its u64 fix-up).
            load_int_vreg(in.src1);    // x9 = src (normalized)
            normalize_x9(from);
            bool to_f32 = to->prim == Prim::F32;
            if (from->is_uint()) {
                if (to_f32) e.ucvtf_f32_x(ArmVReg::v0, XReg::x9);
                else        e.ucvtf_f64_x(ArmVReg::v0, XReg::x9);
            } else {
                if (to_f32) e.scvtf_f32_x(ArmVReg::v0, XReg::x9);
                else        e.scvtf_f64_x(ArmVReg::v0, XReg::x9);
            }
            record_dst_v0(in.dst, to);
            pin_float_dst(in.dst, in.meta, to);
            return;
        }
        if (from && from->is_float() && plain_to_int) {
            // D4: saturating at the TARGET width, signed and unsigned.
            // fcvtzs / fcvtzu x9 already saturate at 64 bits and map NaN to 0
            // (fcvtzu also maps negatives to 0), so only the narrow targets
            // need a clamp: i8..i32 to [MIN, MAX], u8..u32 to MAX. The result
            // is then already in canonical (sign / zero extended) form.
            load_float_vreg(in.src1);   // v0 = src
            const bool from_f32 = from->prim == Prim::F32;
            const int tb = int_bits(to);
            const bool uns = to->is_uint();
            if (uns) {
                if (from_f32) e.fcvtzu_x_f32(XReg::x9, ArmVReg::v0);
                else          e.fcvtzu_x_f64(XReg::x9, ArmVReg::v0);
                if (tb < 64) {
                    e.mov_reg_imm64(XReg::x10, int64_t((uint64_t(1) << tb) - 1));
                    e.cmp_reg(XReg::x9, XReg::x10);
                    e.csel(XReg::x9, XReg::x9, XReg::x10, ArmCond::cc);   // unsigned lower: keep x9
                }
            } else {
                if (from_f32) e.fcvtzs_x_f32(XReg::x9, ArmVReg::v0);
                else          e.fcvtzs_x_f64(XReg::x9, ArmVReg::v0);
                if (tb < 64) {
                    const int64_t hi = (int64_t(1) << (tb - 1)) - 1;
                    e.mov_reg_imm64(XReg::x10, hi);
                    e.cmp_reg(XReg::x9, XReg::x10);
                    e.csel(XReg::x9, XReg::x9, XReg::x10, ArmCond::lt);   // x9 < MAX: keep
                    e.mov_reg_imm64(XReg::x10, -hi - 1);
                    e.cmp_reg(XReg::x9, XReg::x10);
                    e.csel(XReg::x9, XReg::x9, XReg::x10, ArmCond::gt);   // x9 > MIN: keep
                }
            }
            record_dst_x9(in.dst, to);
            pin_int_dst(in.dst, in.meta, to);
            return;
        }
        // unknown cast
        emit_trap(int(TrapReason::IllegalInstruction), "internal: invalid cast reached emit");
    }

    // ─── call emission ───
    // A by-value struct type (prim Void + struct name; enums use enum_name,
    // host handles such as `string` are Prim::I64) — possibly as a fixed-array
    // element — whose name the calling module has no layout for.
    bool foreign_aggregate(const Type* t) const {
        for (int depth = 0; t && depth < 64; ++depth) {
            if (t->array_len > 0) { t = t->elem.get(); continue; }
            return t->prim == Prim::Void && !t->struct_name.empty() &&
                   !t->is_slice && !t->is_lambda && !is_registered_struct(t, structs());
        }
        return false;
    }
    void emit_call(const ThinInstr& in) {
        // Does this call return a struct by ptr (hidden dest in x8)? On ARM64
        // ember uses the Win64-style hidden-ptr convention for struct/fixed-array
        // returns (the lowerer sets returns_struct_by_ptr + a __struct_ret_ptr
        // param). A `string` is an opaque i64 HANDLE (Prim::I64 +
        // struct_name="string"), NOT a struct — it returns in x0 like an i64.
        // So ret_struct is true ONLY for a registered struct or a fixed-array
        // return (composite value types), not for string/fn-handle scalars.
        bool ret_struct = is_registered_struct(in.ret_type, structs()) ||
                          (in.ret_type && in.ret_type->array_len > 0);
        // F52 (defence in depth; sema must reject it first): a by-value
        // aggregate the CALLER has no layout for (a cross-module export typed
        // with the target's struct name) would be called with no hidden
        // result pointer while the callee writes the whole struct through
        // x8 — a stale pointer into this frame — i.e. a script-steered stack
        // overwrite up to the saved x29/x30. Refuse to emit such a call, and
        // the same for an argument of such a type (its word layout is the
        // caller's guess). Both the return and every parameter are checked.
        if (foreign_aggregate(in.ret_type))
            throw std::runtime_error(
                "emit_arm64: call to a function returning by-value aggregate '" +
                in.ret_type->struct_name + "' that has no layout in the calling module");
        for (const Type* at : in.arg_types)
            if (foreign_aggregate(at))
                throw std::runtime_error(
                    "emit_arm64: call passes by-value aggregate '" + at->struct_name +
                    "' that has no layout in the calling module");
        // Determine whether x8 carries the hidden return pointer:
        //   - Script calls: always when ret_struct (Ember script ABI).
        //   - CallNative: only when AAPCS64 classifies the return as indirect
        //     (>16B non-HFA). <=16B non-HFA returns in x0/x1; HFA in v0..v3.
        Aapcs64ArgClass native_ret_cls;
        bool pass_x8_hidden = ret_struct;
        if (ret_struct && in.op == ThinOp::CallNative) {
            native_ret_cls = classify_aapcs64_return(in.ret_type, structs());
            pass_x8_hidden = native_ret_cls.indirect;
        }
        if (const NativeIntrinsic k = intrinsic_of(in); k != NativeIntrinsic::None) {
            if (is_math_intrinsic(k)) emit_inline_math(in, k);
            else emit_inline_sample(in, k);
            return;
        }
        // Marshal args into x0-x7 (GP) + v0-v7 (FP) + x8 (hidden dest if pass_x8_hidden).
        int32_t sp_copy_bytes = 0;   // 
        marshal_call_args(in, ret_struct, pass_x8_hidden, sp_copy_bytes);
        // A callee the caller cannot see (indirect / cross-module) that
        // nevertheless returns a struct by pointer must not inherit a stale x8
        // (from an earlier struct-returning call) as its destination: zero it
        // so a signature mismatch faults at address 0 instead of writing
        // into a live frame.
        if (!pass_x8_hidden && (in.op == ThinOp::CallIndirect || in.op == ThinOp::CallCrossModule))
            e.mov_reg_imm64(XReg::x8, 0);

        if (in.op == ThinOp::CallNative) {
            emit_native_call(in);
            // SP is fixed after the prologue (the outgoing area is inside the frame), so no adjust_sp_up
            // is pending here. x0, x1, x8 and v0-v3 survive the check.
            emit_native_budget_recheck(in);
        } else if (in.op == ThinOp::CallIndirect) {
            emit_indirect_call(in);
        } else if (in.op == ThinOp::CallCrossModule) {
            emit_cross_module_call(in);
        } else {  // CallScript
            emit_script_call(in);
        }

        // Any call clobbers x0-x18 (caller-saved) + v0-v7; reset tracking.
        x9_vreg = 0;
        v0_vreg = 0;

        if (ret_struct) {
            int32_t afo0 = in.arg_frame_offs.empty() ? -1 : in.arg_frame_offs[0];
            VReg a0 = in.args.empty() ? 0 : in.args[0];
            if (in.op == ThinOp::CallNative && !pass_x8_hidden && native_ret_cls.byte_size > 0) {
                // AAPCS64 register-returned struct from C native: store x0/x1
                // or v0..v3 into the caller's destination slot/pointer.
                // Save x0/x1 in x13/x14 before load_int_vreg / store_bytes_x9
                // (which use x9/x10/x12).
                if (native_ret_cls.hfa_count == 0) {
                    e.mov_reg(XReg::x13, XReg::x0);
                    if (native_ret_cls.byte_size > 8) e.mov_reg(XReg::x14, XReg::x1);
                }
                if (a0 != 0 && afo0 == -1) {
                    load_int_vreg(a0);
                    e.mov_reg(XReg::x11, XReg::x9);
                } else {
                    check_frame_span(afo0, std::max<int32_t>(native_ret_cls.byte_size, 8),
                                     "struct-return destination");
                    materialize_frame_addr(XReg::x11, afo0);
                }
                if (native_ret_cls.hfa_count > 0) {
                    std::vector<std::pair<int32_t, bool>> members;
                    collect_float_members(in.ret_type, members);
                    if (int(members.size()) != int(native_ret_cls.hfa_count)) {
                        for (uint8_t i = 0; i < native_ret_cls.hfa_count; ++i) {
                            int32_t foff = int32_t(i) * (native_ret_cls.is_f32_hfa ? 4 : 8);
                            if (native_ret_cls.is_f32_hfa) store_global_slot_f32(kFpArgRegs[i], XReg::x11, foff);
                            else                           store_global_slot_f64(kFpArgRegs[i], XReg::x11, foff);
                        }
                    } else {
                        for (uint8_t i = 0; i < native_ret_cls.hfa_count; ++i) {
                            if (members[i].second) store_global_slot_f32(kFpArgRegs[i], XReg::x11, members[i].first);
                            else                   store_global_slot_f64(kFpArgRegs[i], XReg::x11, members[i].first);
                        }
                    }
                } else {
                    int32_t w0 = std::min<int32_t>(8, native_ret_cls.byte_size);
                    e.mov_reg(XReg::x9, XReg::x13);
                    store_bytes_x9(XReg::x11, 0, w0);
                    if (native_ret_cls.byte_size > 8) {
                        int32_t w1 = std::min<int32_t>(8, native_ret_cls.byte_size - 8);
                        e.mov_reg(XReg::x9, XReg::x14);
                        store_bytes_x9(XReg::x11, 8, w1);
                    }
                }
                x9_vreg = 0;
                v0_vreg = 0;
            }
            if (in.dst != 0) {
                if (a0 == 0 && afo0 != -1) {
                    vregs[in.dst] = VRegInfo{afo0, in.ret_type};
                } else {
                    vregs[in.dst] = VRegInfo{0, in.ret_type};
                }
            }
            return;
        }
        // Record the result (scalar int / float / slice).
        if (in.dst != 0) {
            if (in.ret_type && in.ret_type->is_float()) {
                // float result: AAPCS64 returns it in v0 -> pin_float_dst.
                record_dst_v0(in.dst, in.ret_type);
                pin_float_dst(in.dst, in.meta, in.ret_type);
                return;
            }
            if (in.ret_type && (in.ret_type->is_slice || in.ret_type->is_lambda)) {
                // slice result: AAPCS64 returns {ptr=x0, len=x1}. pin_slice_dst.
                pin_slice_dst(in.dst, in.meta, in.ret_type, XReg::x0, XReg::x1);
                return;
            }
            // int/bool result in x0 -> x9 -> frame slot
            e.mov_reg(XReg::x9, XReg::x0);
            if (in.ret_type && (in.ret_type->is_int() || is_plain_bool(in.ret_type))) normalize_x9(in.ret_type);
            record_dst_x9(in.dst, in.ret_type);
            pin_int_dst(in.dst, in.meta, in.ret_type);
        }
    }

    // Emit a native call: load the fn ptr (relocatable-by-name) into x11, blr.
    // Depth leave balances the DepthCheck that precedes the call.
    void emit_native_call(const ThinInstr& in) {
        const std::string& name = in.meta.native_name;
        void* target = in.native_fn;
        if (!target && !name.empty()) target = resolve_native_ptr(name);
        bool missing_arg_types = !in.args.empty() && in.arg_types.empty();
        for (const Type* t : in.arg_types) if (!t) { missing_arg_types = true; break; }
        if (name.empty() || !in.ret_type || missing_arg_types) {
            if (non_serializable_reason.empty())
                non_serializable_reason = "native call has no complete symbolic NativeSig binding";
            e.mov_reg_imm64(XReg::x11, int64_t(target));
        } else {
            // relocatable-by-name load: a literal-pool cell recorded as a
            // NativeFixup. The cell is filled with `target` at finalize. The
            // Arm64Emitter defers native_fixups_ population to resolve_fixups
            // (the cell offset is not known until the literal pool is laid out),
            // so we record the binding now and pair it with its cell offset
            // AFTER resolve_fixups (same emission order).
            e.mov_reg_native(XReg::x11, name);
            PendingNative pn;
            pn.binding.code_offset = 0;  // patched after resolve_fixups
            pn.binding.name = name;
            pn.binding.ret = *in.ret_type;
            for (const Type* t : in.arg_types) pn.binding.params.push_back(*t);
            pn.target = target;
            pending_natives.push_back(std::move(pn));
        }
        e.blr(XReg::x11);
        emit_depth_leave();
    }

    // Emit a script call: resolve the dispatch slot to the entry ptr, blr.
    // ldr_literal_ptr x11, DispatchTableBase ; ldr64 x11, [x11, slot*8] ; blr x11.
    void emit_script_call(const ThinInstr& in) {
        e.ldr_literal_ptr(XReg::x11, AbsFixup::DispatchTableBase);
        // load the slot's entry ptr. slot*8 must fit ldr64's scaled imm12
        // (offset/8 <= 4095 -> slot <= 4095). For larger slot counts,
        // materialize the offset.
        uint32_t slot = uint32_t(in.meta.slot);
        if (slot <= 0xFFF) {
            e.ldr64(XReg::x11, XReg::x11, slot);   // imm12 = (slot*8)/8 = slot
        } else {
            e.mov_reg_imm64(XReg::x10, int64_t(slot) * 8);
            e.add_reg(XReg::x11, XReg::x11, XReg::x10);
            e.ldr64(XReg::x11, XReg::x11, 0);
        }
        e.blr(XReg::x11);
        emit_depth_leave();
    }
    // CallIndirect: the call target is a RUNTIME fn handle (in.src1 = a vreg
    // holding a dispatch-slot index, validated by the preceding CallTargetGuard).
    // Dispatch via DispatchTableBase + handle*8 -> entry ptr -> blr. The handle
    // is loaded AFTER arg marshaling (args are already in x0-x7; the handle is a
    // separate vreg into x10). plan_MACOS_ARM64.md Phase 8.
    //
    // v1.0 Tier 2 cross-module handles (plan_MACOS_ARM64.md Phase 8): if the
    // per-module records table is configured, test bit 63 of the handle. A
    // cross-module handle (bit 63 set) dispatches via the handle-records table,
    // mirroring the tree-walker's emit_cross_module_indirect_dispatch:
    //   handle = (1<<63) | (module_id << 32) | slot
    //   x9  = slot = handle & 0xFFFFFFFF
    //   x12 = mod_id = (handle >> 32) & 0x7FFFFFFF
    //   range-check mod_id < records_count  -> trap
    //   x11 = handle_records_base + mod_id*24  (record_ptr)
    //   range-check slot < [x11+16] (slot_count)  -> trap
    //   bt [x11+8] (allowlist_base), slot  -> trap if bit clear
    //   x11 = [x11+0] (dispatch_base) ; x11 = [x11 + slot*8] (callee entry) ; blr
    // The records/allowlist bases are process-local (raw imm64, NOT relocs) so
    // this is non-serializable to .em (same constraint as the intra allowlist).
    // When the records table is NOT configured, only the intra path is emitted
    // (byte-identical to the pre-cross-module code).
    void emit_indirect_call(const ThinInstr& in) {
        // load the handle (src1) into x10. load_int_vreg writes x9; move to x10
        // so the dispatch math doesn't collide with a future x9 use.
        load_int_vreg(in.src1);          // x9 = handle (slot index)
        // Validate the handle AT the dispatch site (mirrors emit_x64's
        // CallIndirect: load_int_vreg + emit_call_target_guard). A standalone
        // CallTargetGuard op is only lowered for some indirect calls (e.g. not
        // lambda calls), and it validates whatever happens to be in x9 at that
        // point; guarding here covers every CallIndirect. The guard preserves
        // x9 and x0-x8 (marshaled args) and only clobbers x10-x12. A
        // cross-module handle (bit 63) skips the intra checks and is validated
        // by the cross path below; with no records table it fails the range
        // check and traps.
        emit_call_target_guard(in.call_allowlist_base);
        e.mov_reg(XReg::x10, XReg::x9);
        const bool cross_aware = (ctx.module_handle_records_base != 0);
        // The cross-module path below resolves the target without the layout table (K1): a host that asked for the check does not get it silently skipped.
        if (cross_aware && ctx.fn_layouts && ctx.fn_layout_base != 0 && ctx.fn_slot_count > 0 &&
            (in.call_allowlist_base != 0 || ctx.fn_allowlist_base != 0))
            throw std::runtime_error("emit_arm64: the call-target layout check (fn_layouts) is not available with cross-module handle dispatch");
        Label cross, after, xtrap;
        if (cross_aware) {
            cross = e.alloc_label();
            after = e.alloc_label();
            xtrap = e.alloc_label();
            // test bit 63: lsr x9, x10, 63 ; cbnz x9, cross
            e.lsr_imm(XReg::x9, XReg::x10, 63);
            e.cbnz64(XReg::x9, cross);
        }
        // Layout check (K1, as the interpreter does): the slot's layout number
        // must equal the one this call site was compiled for. x10 = handle,
        // already range-checked by the guard above (a slot count and an
        // allowlist are required for the check to be emitted at all).
        if (ctx.fn_layouts && ctx.fn_layout_base != 0 && ctx.fn_slot_count > 0 &&
            (in.call_allowlist_base != 0 || ctx.fn_allowlist_base != 0)) {
            auto vit = vregs.find(in.src1);
            const bool caller_lambda = vit != vregs.end() && vit->second.type && vit->second.type->is_lambda;
            const uint32_t want = ctx.fn_layouts->intern(
                FnLayoutTable::call_layout_key(in, caller_lambda, structs()));
            if (non_serializable_reason.empty())
                non_serializable_reason = "function-layout table storage is process-local";
            Label layout_ok = e.alloc_label();
            e.mov_reg_imm64(XReg::x11, ctx.fn_layout_base);
            e.lsl_imm(XReg::x12, XReg::x10, 2);          // x12 = handle * 4
            e.add_reg(XReg::x11, XReg::x11, XReg::x12);
            e.ldr32(XReg::x12, XReg::x11, 0);            // x12 = slot's layout number (zero-extended)
            e.mov_reg_imm64(XReg::x13, int64_t(want));
            e.cmp_reg(XReg::x12, XReg::x13);
            e.b_cond(ArmCond::eq, layout_ok);
            emit_trap(int(TrapReason::BadCallTarget),
                      "call-target signature mismatch: the callee's parameter/return layout does not match the call site");
            e.bind(layout_ok);
        }
        // intra: x11 = [dispatch_base + handle*8]
        e.ldr_literal_ptr(XReg::x11, AbsFixup::DispatchTableBase);
        e.lsl_imm(XReg::x10, XReg::x10, 3);     // x10 = handle * 8
        e.add_reg(XReg::x11, XReg::x11, XReg::x10); // x11 = &dispatch_table[handle]
        e.ldr64(XReg::x11, XReg::x11, 0);       // x11 = entry ptr
        if (cross_aware) {
            e.b(after);
            // ---- cross: extract mod_id + slot, validate via records table ----
            // x10 = handle. Register allocation (mirrors the tree-walker):
            //   x9  = slot (kept for the final lea+load)
            //   x11 = record_ptr (kept for field loads)
            //   x12 = scratch (mod_id -> slot_count -> allowlist_base -> dispatch_base)
            //   x13 = scratch (allowlist byte / bit index)
            e.bind(cross);
            // x9 = slot = handle & 0xFFFFFFFF (zero-extend low 32). lsl 32 then
            // lsr 32 clears bits 32-63 (the flag + mod_id).
            e.mov_reg(XReg::x9, XReg::x10);
            e.lsl_imm(XReg::x9, XReg::x9, 32);
            e.lsr_imm(XReg::x9, XReg::x9, 32);   // x9 = slot (low 32)
            // x12 = mod_id = (handle >> 32) & 0x7FFFFFFF. shr 32 brings bit 63
            // (the cross-module flag) into bit 31; lsl 33 then lsr 33 clears it.
            e.lsr_imm(XReg::x12, XReg::x10, 32); // x12 = handle >> 32 (bit 31 = flag)
            e.lsl_imm(XReg::x12, XReg::x12, 33);
            e.lsr_imm(XReg::x12, XReg::x12, 33); // x12 = mod_id (low 31)
            // Range-check mod_id < records_count (unsigned). Materialize the
            // count (process-local imm64) + cmp + b.hs trap.
            e.mov_reg_imm64(XReg::x13, int64_t(ctx.module_handle_records_count));
            e.cmp_reg(XReg::x12, XReg::x13);
            e.b_cond(ArmCond::cs, xtrap);        // mod_id >= count -> out of range
            // x11 = handle_records_base + mod_id*24 (record_ptr). mod_id*24 via
            // mul (mod_id * 24); add to the records base.
            if (non_serializable_reason.empty())
                non_serializable_reason = "cross-module handle records table storage is process-local";
            e.mov_reg_imm64(XReg::x11, ctx.module_handle_records_base);
            e.mov_reg_imm64(XReg::x13, 24);
            e.mul_reg(XReg::x13, XReg::x12, XReg::x13);  // x13 = mod_id * 24
            e.add_reg(XReg::x11, XReg::x11, XReg::x13);  // x11 = record_ptr
            // Range-check slot < slot_count = [record_ptr + 16].
            e.ldur64(XReg::x12, XReg::x11, 16);   // x12 = slot_count
            e.cmp_reg(XReg::x9, XReg::x12);
            e.b_cond(ArmCond::cs, xtrap);         // slot >= slot_count -> trap
            // Allowlist bit test: byte = [allowlist_base + (slot >> 3)];
            // bit = slot & 7; (byte >> bit) & 1 -> 0 means not registered -> trap.
            e.ldur64(XReg::x12, XReg::x11, 8);    // x12 = allowlist_base
            e.mov_reg(XReg::x13, XReg::x9);
            e.lsr_imm(XReg::x13, XReg::x13, 3);   // x13 = slot >> 3 (byte offset)
            e.add_reg(XReg::x12, XReg::x12, XReg::x13);
            e.ldurb(XReg::x12, XReg::x12, 0);     // x12 = allowlist byte
            // bit index = slot & 7 (lsl 61 then lsr 61 zero-extends low 3).
            e.mov_reg(XReg::x13, XReg::x9);
            e.lsl_imm(XReg::x13, XReg::x13, 61);
            e.lsr_imm(XReg::x13, XReg::x13, 61);  // x13 = slot & 7
            e.lsr_reg(XReg::x12, XReg::x12, XReg::x13);  // x12 = byte >> bit
            // isolate bit 0: (byte >> bit) & 1. Without this mask a set HIGHER
            // bit in the same byte would make cbz skip the trap + authorize a
            // cross-module slot whose own bit is clear (provenance bypass).
            e.lsl_imm(XReg::x12, XReg::x12, 63);
            e.lsr_imm(XReg::x12, XReg::x12, 63);
            e.cbz64(XReg::x12, xtrap);           // bit clear -> not registered
            // Dispatch: dispatch_base = [record_ptr + 0]; x11 = [dispatch_base + slot*8].
            e.ldur64(XReg::x11, XReg::x11, 0);    // x11 = dispatch_base
            e.lsl_imm(XReg::x9, XReg::x9, 3);     // x9 = slot * 8
            e.add_reg(XReg::x11, XReg::x11, XReg::x9);
            e.ldr64(XReg::x11, XReg::x11, 0);     // x11 = callee entry
            e.b(after);                           // valid cross path -> join blr
            // cross-module trap block (only reached via the b_cond / cbz branches
            // above; the valid intra + cross paths jump to `after` past it).
            e.bind(xtrap);
            emit_trap(int(TrapReason::BadCallTarget),
                      "cross-module call-target provenance: handle is not a registered function in the target module");
            e.bind(after);                        // valid paths land here
            e.blr(XReg::x11);
            emit_depth_leave();
            return;  // emit_trap longjmps (never returns); keep the shape clean
        }
        e.blr(XReg::x11);
        emit_depth_leave();
    }
    // Whether the caller is keyed (has a keyed_dispatch descriptor). Mirrors
    // emit_x64's keyed_caller(). plan_MACOS_ARM64.md Phase 8.
    bool keyed_caller() const { return ctx.keyed_dispatch != nullptr; }
    // CallCrossModule: cross-module call via the module registry. Legacy/identity
    // mode = registry hop: ModuleRegistryBase -> [mod_id*8] = the target module's
    // dispatch table -> [slot*8] = the entry ptr -> blr. The keyed paths (keyed
    // caller -> keyed target via ember_resolve_keyed_dispatch) need the Darwin
    // ARM64 keyed thunks (Phase 8 tail) + are rejected here with a clear message.
    void emit_cross_module_call(const ThinInstr& in) {
        // Red 7: reject legacy caller -> keyed target (no runtime-key contract).
        if (!keyed_caller() && in.meta.cross_module_target_mode == 1) {
            emit_trap(int(TrapReason::BadCallTarget),
                      "cross-module call rejected: legacy caller cannot call keyed target");
            emit_depth_leave();
            if (non_serializable_reason.empty())
                non_serializable_reason = "legacy-to-keyed cross-module call rejected at codegen";
            return;
        }
        // Keyed caller -> keyed target: needs the keyed resolver (Darwin ARM64
        // keyed thunks — Phase 8 tail). Not yet supported on arm64.
        if (keyed_caller() && in.meta.cross_module_target_mode == 1) {
            emit_trap(int(TrapReason::BadCallTarget),
                      "emit_arm64: keyed cross-module call not yet supported (Phase 8 keyed thunks)");
            emit_depth_leave();
            return;
        }
        // Legacy / keyed->identity: registry hop.
        e.ldr_literal_ptr(XReg::x11, AbsFixup::ModuleRegistryBase);
        uint32_t mod_id = uint32_t(in.meta.mod_id);
        if (mod_id <= 0xFFF) {
            e.ldr64(XReg::x11, XReg::x11, mod_id);   // [registry + mod_id*8] = target dispatch table
        } else {
            e.mov_reg_imm64(XReg::x10, int64_t(mod_id) * 8);
            e.add_reg(XReg::x11, XReg::x11, XReg::x10);
            e.ldr64(XReg::x11, XReg::x11, 0);
        }
        uint32_t slot = uint32_t(in.meta.slot);
        if (slot <= 0xFFF) {
            e.ldr64(XReg::x11, XReg::x11, slot);     // [table + slot*8] = entry ptr
        } else {
            e.mov_reg_imm64(XReg::x10, int64_t(slot) * 8);
            e.add_reg(XReg::x11, XReg::x11, XReg::x10);
            e.ldr64(XReg::x11, XReg::x11, 0);
        }
        e.blr(XReg::x11);
        emit_depth_leave();
    }

    // ─── global slot load/store (base in a reg, byte offset add) ───
    // AAPCS64 globals are addressed [base + offset]. offset may be > 255; use
    // scaled ldr64/str64 when offset/8 fits imm12, else materialize.
    void load_global_slot(XReg dst, XReg base, int32_t off) {
        if (off >= 0 && (off % 8 == 0) && uint32_t(off) / 8 <= 0xFFF) {
            e.ldr64(dst, base, uint32_t(off) / 8);
        } else if (off >= 0 && off <= 0xFFF) {
            // try 32-bit scaled etc.; for 8-byte globals use materialize
            e.mov_reg_imm64(XReg::x10, int64_t(off));
            e.add_reg(XReg::x10, base, XReg::x10);
            e.ldr64(dst, XReg::x10, 0);
        } else {
            e.mov_reg_imm64(XReg::x10, int64_t(off));
            e.add_reg(XReg::x10, base, XReg::x10);
            e.ldr64(dst, XReg::x10, 0);
        }
    }
    void store_global_slot(XReg src, XReg base, int32_t off) {
        if (off >= 0 && (off % 8 == 0) && uint32_t(off) / 8 <= 0xFFF) {
            e.str64(src, base, uint32_t(off) / 8);
        } else {
            // Address scratch must never alias the value or the base: with
            // src == x10 the old code stored the ADDRESS instead of the value.
            XReg a = (src != XReg::x10 && base != XReg::x10) ? XReg::x10
                   : (src != XReg::x12 && base != XReg::x12) ? XReg::x12 : XReg::x13;
            e.mov_reg_imm64(a, int64_t(off));
            e.add_reg(a, base, a);
            e.str64(src, a, 0);
        }
    }
    // Byte width for an integer global access: meta.width when it is a legal
    // scalar width, else 8 (scalar globals occupy 8-byte slots).
    static int32_t global_int_width(int32_t w) {
        return (w == 1 || w == 2 || w == 4 || w == 8) ? w : 8;
    }
    // FP global load/store — mirrors load_global_slot/store_global_slot but
    // uses ldr_f32/f64 / str_f32/f64 (scaled: imm12 = off/4 for f32, /8 for
    // f64). The FP value stays in the ArmVReg; x10 materializes the address.
    void load_global_slot_f32(ArmVReg dst, XReg base, int32_t off) {
        if (off >= 0 && (off % 4 == 0) && uint32_t(off) / 4 <= 0xFFF) {
            e.ldr_f32(dst, base, uint32_t(off) / 4);
        } else {
            e.mov_reg_imm64(XReg::x10, int64_t(off));
            e.add_reg(XReg::x10, base, XReg::x10);
            e.ldr_f32(dst, XReg::x10, 0);
        }
    }
    void load_global_slot_f64(ArmVReg dst, XReg base, int32_t off) {
        if (off >= 0 && (off % 8 == 0) && uint32_t(off) / 8 <= 0xFFF) {
            e.ldr_f64(dst, base, uint32_t(off) / 8);
        } else {
            e.mov_reg_imm64(XReg::x10, int64_t(off));
            e.add_reg(XReg::x10, base, XReg::x10);
            e.ldr_f64(dst, XReg::x10, 0);
        }
    }
    void store_global_slot_f32(ArmVReg src, XReg base, int32_t off) {
        if (off >= 0 && (off % 4 == 0) && uint32_t(off) / 4 <= 0xFFF) {
            e.str_f32(src, base, uint32_t(off) / 4);
        } else {
            e.mov_reg_imm64(XReg::x10, int64_t(off));
            e.add_reg(XReg::x10, base, XReg::x10);
            e.str_f32(src, XReg::x10, 0);
        }
    }
    void store_global_slot_f64(ArmVReg src, XReg base, int32_t off) {
        if (off >= 0 && (off % 8 == 0) && uint32_t(off) / 8 <= 0xFFF) {
            e.str_f64(src, base, uint32_t(off) / 8);
        } else {
            e.mov_reg_imm64(XReg::x10, int64_t(off));
            e.add_reg(XReg::x10, base, XReg::x10);
            e.str_f64(src, XReg::x10, 0);
        }
    }
};

} // anon namespace

CompiledFn emit_arm64(const ThinFunction& thf, const CodeGenCtx& ctx) {
    if (ctx.audio.num) { CompiledFn num; if (emit_arm64_num(thf, ctx, num)) return num; }   // a function of numbers (ember_aot): see thin_emit_arm64_num.cpp
    LtMark lt;
    EmitCtx ec(thf, ctx);
    lt.to(LtPhase::Other);
    CompiledFn out = ec.emit();
    lt.to(LtPhase::EmitRun);   // (the time since the previous mark: the whole of `ec.emit()`; the destructor below is not timed, leaving it out saves nothing measurable)
#ifndef NDEBUG
    // Debug-only dump: EMBER_DUMP_ARM64=<dir> writes <dir>/ember_arm64_<fn>.
    // {ir,bin} for every function. Never compiled into release builds, and
    // never writes to a fixed shared path (the old /tmp/ember_arm64_<fn>
    // target was a predictable-name symlink/clobber hazard). O_EXCL-style
    // "x" mode refuses to follow/overwrite an existing file.
    if (const char* dv = std::getenv("EMBER_DUMP_ARM64")) {
        std::string dir = dv;
        bool safe_name = !thf.name.empty() &&
            thf.name.find('/') == std::string::npos && thf.name.find("..") == std::string::npos;
        if (!dir.empty() && safe_name) {
            std::string stem = dir + "/ember_arm64_" + thf.name;
            std::FILE* f = std::fopen((stem + ".ir").c_str(), "wx");
            if (f) { std::fprintf(f, "%s", dump(thf).c_str()); std::fclose(f); }
            f = std::fopen((stem + ".bin").c_str(), "wbx");
            if (f) { std::fwrite(out.bytes.data(), 1, out.bytes.size(), f); std::fclose(f); }
            std::fprintf(stderr, "[EMBER_DUMP_ARM64] %s: %zu bytes, frame_size=%d\n",
                         thf.name.c_str(), out.bytes.size(), thf.frame.frame_size);
        }
    }
#endif
    return out;
}

} // namespace ember
