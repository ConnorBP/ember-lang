// regalloc.cpp — Stage 3: SSA-lite linear-scan register allocation.
//
// See regalloc.hpp for the contract + design. This file implements:
//   1. Live-interval computation: flatten the blocks into a linear instruction
//      sequence; for each register-candidate VReg (scalar int/bool), compute
//      [first_def, last_use] as the live interval.
//   2. Linear-scan: sort intervals by start; walk them; assign a free pool
//      register; when all are in use, spill the farthest-reaching active
//      interval to its frame slot.
//   3. Frame extension: add 8-byte save slots for each used callee-saved
//      register (except rbx, already saved) and update frame_size / next_local_off.
//
// Value-preservation: the regalloc ONLY changes WHERE a VReg lives (register vs
// frame slot), not WHAT value it holds. The emit_x64 changes that consume this
// result are value-equivalent (mov reg, rax after def; mov rax, reg before use;
// the computed value is identical). The existing frame-slot path is the
// fallback for spilled VRegs and for non-candidate VRegs (float/slice/struct).

#include "regalloc.hpp"
#include "ast.hpp"           // Type, Prim (for is_int / is_float / is_slice)
#include "x64_emitter.hpp"   // Reg enum values
#include "arm64_emitter.hpp" // XReg enum values

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ember {

namespace {

// The register pool: Win64 callee-saved registers NOT used as scratch by
// emit_x64. rbx (3) is first — it is already saved by the standard prologue
// (rbx_save_offset = -8), so the regalloc does NOT add a save slot for it.
// r14 (14) is the context register — avoided. rbp (5) / rsp (4) are frame/stack.
// rsi (6) / rdi (7) are callee-saved in Win64 and NOT used as scratch by the emit.
// r12 (12) / r13 (13) / r15 (15) are callee-saved and NOT used as scratch.
//
// Order: rbx first (no extra save cost), then the rest. The order matters for
// which registers get used first (and thus which need save slots).
//
// Red 5 keyed mode (§6.4): r15 is reserved for the transient route word and
// removed from the pool (see KEYED_REG_POOL below).
constexpr Reg REG_POOL[] = {
    Reg::rbx,  // 3  — already saved (no extra save slot)
    Reg::r12,  // 12
    Reg::r13,  // 13
    Reg::r15,  // 15
    Reg::rsi,  // 6
    Reg::rdi,  // 7
};
constexpr int32_t POOL_SIZE = int32_t(sizeof(REG_POOL) / sizeof(REG_POOL[0]));

// The keyed pool: r15 removed (§6.4). 5 registers: rbx/r12/r13/rsi/rdi.
constexpr Reg KEYED_REG_POOL[] = {
    Reg::rbx,  // 3
    Reg::r12,  // 12
    Reg::r13,  // 13
    Reg::rsi,  // 6
    Reg::rdi,  // 7
};
constexpr int32_t KEYED_POOL_SIZE = int32_t(sizeof(KEYED_REG_POOL) / sizeof(KEYED_REG_POOL[0]));

// ARM64 AAPCS64 callee-saved pool (x19 is the context reg — avoided).
// x20 is at index 0: already saved by emit_arm64's standard prologue at
// thf.frame.rbx_save_offset, so regalloc adds no extra save slot for it.
// x21..x24 are saved/restored by emit_arm64's TryCatch/Throw catch_bufs[0]
// (offsets [48..79]), so x20..x24 are safe across calls and exceptions.
// x25..x28 are leaf-only callee-saved GPRs dropped whenever may_unwind is true.
constexpr XReg ARM64_REG_POOL[] = {
    XReg::x20,  // 20 — already saved at rbx_save_offset
    XReg::x21,  // 21 — catch-saved [48]
    XReg::x22,  // 22 — catch-saved [56]
    XReg::x23,  // 23 — catch-saved [64]
    XReg::x24,  // 24 — catch-saved [72]
    XReg::x25,  // 25 — leaf-only (!may_unwind)
    XReg::x26,  // 26 — leaf-only (!may_unwind)
    XReg::x27,  // 27 — leaf-only (!may_unwind)
    XReg::x28,  // 28 — leaf-only (!may_unwind)
};
constexpr int32_t ARM64_POOL_SIZE = int32_t(sizeof(ARM64_REG_POOL) / sizeof(ARM64_REG_POOL[0]));
constexpr int32_t ARM64_CATCH_SAFE_COUNT = 5;  // x20..x24

// Caller-saved X64 registers not used as general scratch by emit_x64 (GA-PERF-03).
// Only allocated to intervals that cross no call/throw/fmod (and r9 is excluded
// across BoundsCheck with src2 != 0, which stages length in r9). Never saved
// or restored in prologue/epilogue.
#if defined(__linux__) && defined(__x86_64__)
constexpr Reg X64_CALLER_POOL[] = { Reg::rsi, Reg::rdi, Reg::r8, Reg::r9 };
#else
constexpr Reg X64_CALLER_POOL[] = { Reg::r8, Reg::r9 };
#endif
constexpr int32_t X64_CALLER_POOL_SIZE = int32_t(sizeof(X64_CALLER_POOL) / sizeof(X64_CALLER_POOL[0]));
constexpr int32_t X64_MAX_POOL_SIZE = POOL_SIZE + 2;  // 4+4 (SysV) or 6+2 (Win64) = 8

constexpr int32_t MAX_POOL_SIZE = ARM64_POOL_SIZE > X64_MAX_POOL_SIZE ? ARM64_POOL_SIZE : X64_MAX_POOL_SIZE;

// Caller-saved XMM registers not used as scratch by emit_x64 (GA-PERF-04).
// xmm0, xmm1, xmm2 are emitter scratch (float binops, fmod, numconv).
// On SysV AMD64 all xmm0..xmm15 are caller-saved; on Win64 xmm0..xmm5 are
// caller-saved and xmm6..xmm15 are callee-saved (avoided here to skip 16-byte
// aligned prologue/catch-buffer saves).
#if defined(__linux__) && defined(__x86_64__)
constexpr Xmm X64_FP_CALLER_POOL[] = {
    Xmm::xmm3, Xmm::xmm4, Xmm::xmm5, Xmm::xmm6, Xmm::xmm7,
    Xmm::xmm8, Xmm::xmm9, Xmm::xmm10, Xmm::xmm11, Xmm::xmm12,
    Xmm::xmm13, Xmm::xmm14, Xmm::xmm15,
};
#else
constexpr Xmm X64_FP_CALLER_POOL[] = {
    Xmm::xmm3, Xmm::xmm4, Xmm::xmm5,
};
#endif
constexpr int32_t X64_FP_CALLER_POOL_SIZE = int32_t(sizeof(X64_FP_CALLER_POOL) / sizeof(X64_FP_CALLER_POOL[0]));

// Index 0 in every pool (rbx on X64, x20 on Arm64) is already saved by the
// standard prologue at thf.frame.rbx_save_offset.
constexpr int32_t RBX_POOL_IDX = 0;

inline int32_t round16(int32_t n) { return (n + 15) & ~15; }

// Is this VReg a register candidate? Only scalar int/bool VRegs (NOT float,
// NOT slice, NOT struct, NOT fn-handle). The VReg must also have a frame_off
// (from the lowering's spill-slot pass) so it can be spilled back to its
// existing slot when the allocator evicts it.
//
// We determine "scalar int/bool" from the producing instruction's meta.type.
// If the type is unknown (nullptr) we conservatively skip it (not a candidate).
bool is_reg_candidate(const ThinInstr& in) {
    if (in.dst == 0) return false;
    // Only these ops produce scalar int/bool results that the emit keeps in rax
    // (and would benefit from a register). Slice/struct/address producers are
    // excluded. Float producers are excluded for v1 (separate xmm reg file).
    switch (in.op) {
    case ThinOp::ConstInt: case ThinOp::ConstBool:
    case ThinOp::Move:
    case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul:
    case ThinOp::Div: case ThinOp::Mod:
    case ThinOp::And: case ThinOp::Or: case ThinOp::Xor:
    case ThinOp::Shl: case ThinOp::Shr:
    case ThinOp::Neg: case ThinOp::Not: case ThinOp::BitNot:
    case ThinOp::Cmp:
    case ThinOp::Cast:
        break;  // candidate if type is scalar int/bool
    case ThinOp::CallNative: case ThinOp::CallScript:
    case ThinOp::CallIndirect: case ThinOp::CallCrossModule:
        // scalar/float call returns — candidate only if int/bool return
        break;
    default:
        return false;  // LoadFrame/StoreFrame/addresses/aggregates/guards/etc.
    }
    const Type* ty = nullptr;
    if (in.op == ThinOp::CallNative || in.op == ThinOp::CallScript ||
        in.op == ThinOp::CallIndirect || in.op == ThinOp::CallCrossModule) {
        ty = in.ret_type;
    } else {
        ty = in.meta.type;
    }
    if (!ty) return false;
    if (ty->is_slice) return false;
    if (ty->is_float()) return false;
    if (!ty->struct_name.empty()) return false;
    if (ty->is_fn_handle) return false;
    if (ty->is_gc_ref) return false;
    // must be int/bool
    if (!ty->is_int() && ty->prim != Prim::Bool) return false;
    // must have a frame_off (spill slot) so we can evict it back to its slot.
    // The lowering's spill-slot pass assigns one to every plain scalar dst;
    // if it's missing, we conservatively skip (not a candidate).
    if (in.meta.frame_off == 0) return false;
    return true;
}

// Collect every VReg reference (def + uses) from an instruction.
// `def` = in.dst (the defined VReg). `uses` = src1, src2, args[], term cond/ret.
// We record the VReg + whether this position is a def or a use.
struct VRegRef { VReg vreg; bool is_def; };

void collect_refs(const ThinInstr& in, std::vector<VRegRef>& out) {
    auto is_pair = [](const Type* ty) { return ty && (ty->is_slice || ty->is_lambda); };
    if (in.op == ThinOp::CopyBytes) {
        // CopyBytes' dst is a USE (the destination pointer, when non-zero).
        // When base_kind != GlobalsBase, src1 != 0 is also a USE (the source
        // runtime pointer, e.g. dereferencing a `*Struct` GC heap ref).
        if (in.dst != 0) out.push_back({in.dst, false});
        if (in.meta.base_kind != AbsFixup::GlobalsBase && in.src1 != 0)
            out.push_back({in.src1, false});
        if (in.src2 != 0) out.push_back({in.src2, false});
        for (VReg a : in.args) if (a != 0) out.push_back({a, false});
        return;
    }
    const bool call_op = (in.op == ThinOp::CallNative || in.op == ThinOp::CallScript ||
                          in.op == ThinOp::CallIndirect || in.op == ThinOp::CallCrossModule);
    const bool dst_is_pair = in.dst != 0 && (
        in.op == ThinOp::MakeSlice ||
        (call_op ? is_pair(in.ret_type) : is_pair(in.meta.type)));
    if (in.dst != 0) {
        out.push_back({in.dst, true});
        if (dst_is_pair) out.push_back({VReg(in.dst + 1), true});
    }
    if (in.src1 != 0) {
        out.push_back({in.src1, false});
        if (!call_op && is_pair(in.meta.type) &&
            (in.op == ThinOp::Move || in.op == ThinOp::StoreFrame ||
             in.op == ThinOp::StoreGlobal || in.op == ThinOp::StoreAddr)) {
            out.push_back({VReg(in.src1 + 1), false});
        }
    }
    if (in.src2 != 0) out.push_back({in.src2, false});
    for (VReg a : in.args) if (a != 0) out.push_back({a, false});
}

// Ops after which control may leave this frame WITHOUT running its epilogue
// (a callee or this op throws and the setjmp-style catch longjmps past us), or
// which call host code. The inline catch buffer saves only rbx/rbp/r12-r15/
// rsp/rip, so a function that can be unwound through must never hold rsi/rdi
// (Win64 nonvolatile): its changes to them would leak to the catching frame's
// caller (another JIT frame or the host).
bool op_may_unwind_or_call(ThinOp op) {
    switch (op) {
    case ThinOp::CallNative: case ThinOp::CallScript:
    case ThinOp::CallIndirect: case ThinOp::CallCrossModule:
    case ThinOp::Throw:
    case ThinOp::FMod:  // emitted as a host fmod call
        return true;
    default:
        return false;
    }
}

// Exception-handler ops. Their inline setjmp/longjmp restores the callee-saved
// registers to their try-entry values when a throw lands, so any VReg or
// promoted local held in a pool register and changed inside the try body would
// be silently rolled back. Functions containing them are not allocated.
bool op_is_exception_handler(ThinOp op) {
    return op == ThinOp::TryCatch || op == ThinOp::CatchEntry || op == ThinOp::CatchCleanup;
}

bool is_plain_int_type(const Type* ty) {
    return ty && !ty->is_slice && !ty->is_lambda && !ty->is_gc_ref && !ty->is_float() &&
           ty->struct_name.empty() && !ty->is_fn_handle && ty->array_len == 0 &&
           (ty->is_int() || ty->prim == Prim::Bool);
}

bool is_plain_float_type(const Type* ty) {
    return ty && !ty->is_slice && !ty->is_lambda && !ty->is_gc_ref &&
           ty->struct_name.empty() && !ty->is_fn_handle && ty->array_len == 0 &&
           (ty->prim == Prim::F32 || ty->prim == Prim::F64);
}

bool is_fp_reg_candidate(const ThinInstr& in, bool* out_is_f64 = nullptr) {
    if (in.dst == 0) return false;
    const Type* ty = nullptr;
    bool use_meta_f32 = false;
    switch (in.op) {
    case ThinOp::ConstFloat:
    case ThinOp::FAdd: case ThinOp::FSub: case ThinOp::FMul:
    case ThinOp::FDiv: case ThinOp::FMod:
        ty = in.meta.type;
        use_meta_f32 = true;
        break;
    case ThinOp::Move:
    case ThinOp::Cast:
        ty = in.meta.type;
        break;
    case ThinOp::LoadFrame:
        // Only computed-address scalar loads (arr[i], s.field) produce a fresh
        // value; plain local loads (src1 == 0) are handled by fp_frame_reg_map.
        if (in.src1 == 0) return false;
        ty = in.meta.type;
        break;
    case ThinOp::CallNative: case ThinOp::CallScript:
    case ThinOp::CallIndirect: case ThinOp::CallCrossModule:
        ty = in.ret_type;
        break;
    default:
        return false;
    }
    if (!is_plain_float_type(ty)) return false;
    if (in.meta.frame_off == 0) return false;
    const bool is_f64 = use_meta_f32 ? !in.meta.is_f32 : (ty->prim == Prim::F64);
    if (out_is_f64) *out_is_f64 = is_f64;
    return true;
}

void collect_refs_term(const ThinTerm& term, const Type* ret_type,
                       std::vector<VRegRef>& out) {
    if (term.cond != 0) out.push_back({term.cond, false});
    if (term.ret != 0) {
        out.push_back({term.ret, false});
        if (ret_type && (ret_type->is_slice || ret_type->is_lambda))
            out.push_back({VReg(term.ret + 1), false});
    }
}

// A live interval for a VReg: [start, end] in the linear instruction sequence.
struct LiveInterval {
    VReg vreg;
    uint32_t start;  // first def position
    uint32_t end;    // last use position (inclusive)
    int32_t frame_off;  // the VReg's existing frame slot (for spill)
    uint64_t weight = 0;       // loop-depth-weighted ref count (GA-PERF-03)
    bool crosses_call = false; // crosses a call/throw/fmod
    bool crosses_r9 = false;   // crosses a dynamic BoundsCheck (src2 != 0)
};

} // namespace

void run_regalloc(ThinFunction& thf, int32_t num_regs, bool exclude_r15,
                  RegAllocTarget target, bool enable_caller_saved) {
    thf.ra.enabled = false;
    thf.ra.map.clear();
    thf.ra.frame_reg_map.clear();
    thf.ra.used_reg_ids.clear();
    thf.ra.save_offsets.clear();
    thf.ra.fp_enabled = false;
    thf.ra.fp_map.clear();
    thf.ra.fp_frame_reg_map.clear();
    thf.ra.fp_num_regs = 0;

    if (thf.blocks.empty()) return;

    const bool use_arm64 = (target == RegAllocTarget::Arm64) ||
                           (target == RegAllocTarget::Native &&
#if defined(__aarch64__) || defined(__arm64__) || defined(_M_ARM64)
                            true
#else
                            false
#endif
                           );

    // Exception handlers: skip allocation entirely (see op_is_exception_handler).
    // Functions that can be unwound through (calls / throw): drop non-catch-saved
    // pool registers (rsi/rdi on Win64 X64; x25..x28 on ARM64).
    [[maybe_unused]] bool may_unwind = false;
    for (const auto& blk : thf.blocks) {
        for (const auto& in : blk.instrs) {
            if (op_is_exception_handler(in.op)) return;  // ra.enabled stays false
            if (op_may_unwind_or_call(in.op)) may_unwind = true;
        }
    }

    // Select the active register pool (integer reg_ids matching Reg or XReg).
    // Index 0 (rbx on X64, x20 on ARM64) is always the prologue-saved register.
    int32_t active_pool[MAX_POOL_SIZE];
    bool is_caller_saved[MAX_POOL_SIZE] = {};
    int32_t active_pool_size = 0;
    const bool use_caller_saved = !use_arm64 && enable_caller_saved;
    if (use_arm64) {
        const int32_t limit = may_unwind ? ARM64_CATCH_SAFE_COUNT : ARM64_POOL_SIZE;
        for (int32_t i = 0; i < limit; ++i) {
            active_pool[active_pool_size++] = int32_t(ARM64_REG_POOL[i]);
        }
    } else {
        const Reg* base_pool = exclude_r15 ? KEYED_REG_POOL : REG_POOL;
        const int32_t base_size = exclude_r15 ? KEYED_POOL_SIZE : POOL_SIZE;
        for (int32_t i = 0; i < base_size; ++i) {
#if defined(__linux__) && defined(__x86_64__)
            // On SysV AMD64 (Linux), rsi and rdi are caller-saved argument
            // registers and must never be allocated across calls/traps.
            if (base_pool[i] == Reg::rsi || base_pool[i] == Reg::rdi) continue;
#else
            if (may_unwind && (base_pool[i] == Reg::rsi || base_pool[i] == Reg::rdi)) continue;
#endif
            active_pool[active_pool_size++] = int32_t(base_pool[i]);
        }
        if (use_caller_saved) {
            for (int32_t i = 0; i < X64_CALLER_POOL_SIZE; ++i) {
                is_caller_saved[active_pool_size] = true;
                active_pool[active_pool_size++] = int32_t(X64_CALLER_POOL[i]);
            }
        }
    }
    int32_t pool = (num_regs > 0 && num_regs <= active_pool_size) ? num_regs : active_pool_size;
    if (pool <= 0) return;
    thf.ra.num_regs = pool;

    // ─── 1. Flatten the blocks into a linear instruction sequence ───
    // Position = (block_index, instr_index) flattened to a single uint32_t.
    // We use a simple counter that increments per instruction across all blocks
    // in order. The terminator counts as one position too (it uses VRegs).
    struct Pos { uint32_t flat; uint32_t block; const ThinInstr* in; const ThinTerm* term; };
    std::vector<Pos> positions;
    positions.reserve(thf.blocks.size() * 8);
    uint32_t flat = 0;
    for (uint32_t bi = 0; bi < uint32_t(thf.blocks.size()); ++bi) {
        const auto& blk = thf.blocks[bi];
        for (const auto& in : blk.instrs) {
            positions.push_back({flat, bi, &in, nullptr});
            ++flat;
        }
        positions.push_back({flat, bi, nullptr, &blk.term});
        ++flat;
    }

    // ─── 1b. CFG-aware liveness & block-locality (SSA-lite live intervals) ───
    // Previously, linear-scan rejected EVERY multi-block VReg (e.g. SSA-promoted
    // diamond joins, loop-carried phi VRegs, and LICM/GVN hoisted constants)
    // because naive flat [first_def, last_use] ignores CFG back-edges.
    //
    // Now we compute exact backward CFG liveness (live_in[b], live_out[b]) over
    // the function's basic blocks and build conservative, CFG-sound linear live
    // intervals `[start, end]` covering EVERY block where a VReg is live!
    // Specifically:
    //   - Single-block VRegs (all defs & uses in one block, no upward-exposed
    //     use) get their exact tight intra-block `[first_def, last_use]` range
    //     (identical to before).
    //   - Cross-block SSA VRegs (defined in block(s) with no live-in at entry
    //     block 0) extend their interval to cover every block `b` where `v` is
    //     in `live_in[b]` (covers `[block_start[b], ...]` through last ref or
    //     `block_end[b]` if in `live_out[b]`), which automatically spans the
    //     entire body of any loop carrying `v` across its back-edge!
    //   - A multi-def VReg (such as a deconstructed SSA phi VReg whose edge
    //     copies write the same VReg in multiple predecessors) is also safe to
    //     hold in a callee-saved register as long as EVERY definition of `v` is
    //     a scalar reg-candidate instruction (so every def writes the assigned
    //     pool register via `pin_int_dst` / `mov R, rax`, never bypassing it!)
    //     and `v` is NOT live-in at function entry block 0.
    //   - Exception: any VReg defined by a non-candidate op anywhere in the
    //     function (e.g. a LoadFrame whose value is homed in a local slot) is
    //     disqualified so we never split a VReg across register and memory.
    const size_t num_blocks = thf.blocks.size();
    std::vector<uint32_t> blk_start(num_blocks, 0), blk_end(num_blocks, 0);
    std::unordered_map<uint32_t, uint32_t> id_to_bi;
    for (uint32_t bi = 0; bi < uint32_t(num_blocks); ++bi) id_to_bi[thf.blocks[bi].id] = bi;
    {
        uint32_t cur = 0;
        for (uint32_t bi = 0; bi < uint32_t(num_blocks); ++bi) {
            blk_start[bi] = cur;
            cur += uint32_t(thf.blocks[bi].instrs.size()) + 1;
            blk_end[bi] = cur - 1;
        }
    }

    // Build per-block use/def sets (upward-exposed uses before first def in
    // the block) and CFG successors.
    std::vector<std::unordered_set<VReg>> blk_use(num_blocks), blk_def(num_blocks);
    std::vector<std::vector<uint32_t>> succs(num_blocks);
    std::unordered_map<VReg, bool> all_defs_candidate;
    std::unordered_map<VReg, bool> has_any_def;
    std::unordered_map<VReg, int32_t> cand_frame_off;
    for (uint32_t bi = 0; bi < uint32_t(num_blocks); ++bi) {
        const auto& blk = thf.blocks[bi];
        for (const auto& in : blk.instrs) {
            std::vector<VRegRef> refs;
            collect_refs(in, refs);
            for (const auto& r : refs) {
                if (!r.is_def && !blk_def[bi].count(r.vreg)) blk_use[bi].insert(r.vreg);
            }
            for (const auto& r : refs) {
                if (r.is_def) {
                    blk_def[bi].insert(r.vreg);
                    has_any_def[r.vreg] = true;
                    const bool ok = is_reg_candidate(in);
                    if (all_defs_candidate.find(r.vreg) == all_defs_candidate.end()) {
                        all_defs_candidate[r.vreg] = ok;
                        if (ok) cand_frame_off[r.vreg] = in.meta.frame_off;
                    } else {
                        if (!ok) all_defs_candidate[r.vreg] = false;
                        // All defs of a register-candidate VReg must share a
                        // consistent spill slot if evicted.
                        else if (cand_frame_off[r.vreg] != in.meta.frame_off)
                            all_defs_candidate[r.vreg] = false;
                    }
                }
            }
        }
        {
            std::vector<VRegRef> refs;
            collect_refs_term(blk.term, thf.ret_type, refs);
            for (const auto& r : refs) {
                if (!r.is_def && !blk_def[bi].count(r.vreg)) blk_use[bi].insert(r.vreg);
            }
        }
        auto add_succ = [&](uint32_t tid) {
            auto it = id_to_bi.find(tid);
            if (it != id_to_bi.end()) succs[bi].push_back(it->second);
        };
        if (blk.term.kind == TermKind::Jmp) add_succ(blk.term.target);
        else if (blk.term.kind == TermKind::Branch) {
            add_succ(blk.term.target);
            if (blk.term.false_target != blk.term.target) add_succ(blk.term.false_target);
        }
    }

    // Backward iterative liveness dataflow:
    //   live_out[b] = union_{s in succs[b]} live_in[s]
    //   live_in[b]  = blk_use[b] union (live_out[b] \ blk_def[b])
    std::vector<std::unordered_set<VReg>> live_in(num_blocks), live_out(num_blocks);
    bool liveness_changed = true;
    while (liveness_changed) {
        liveness_changed = false;
        for (int bi = int(num_blocks) - 1; bi >= 0; --bi) {
            std::unordered_set<VReg> new_out;
            for (uint32_t s : succs[size_t(bi)]) {
                for (VReg v : live_in[s]) new_out.insert(v);
            }
            std::unordered_set<VReg> new_in = blk_use[size_t(bi)];
            for (VReg v : new_out) {
                if (!blk_def[size_t(bi)].count(v)) new_in.insert(v);
            }
            if (new_out.size() != live_out[size_t(bi)].size() ||
                new_in.size() != live_in[size_t(bi)].size()) {
                live_out[size_t(bi)] = std::move(new_out);
                live_in[size_t(bi)] = std::move(new_in);
                liveness_changed = true;
            }
        }
    }

    // ─── 1c. Loop depth & caller-saved clobber positions (GA-PERF-03) ───
    std::vector<uint32_t> blk_loop_depth(num_blocks, 0);
    auto depth_weight = [](uint32_t d) -> uint64_t {
        static constexpr uint64_t kPow10[5] = {1, 10, 100, 1000, 10000};
        return kPow10[d < 4 ? d : 4];
    };
    std::vector<uint32_t> clobber_all_pos;
    std::vector<uint32_t> clobber_r9_pos;
    if (use_caller_saved) {
        for (uint32_t bi = 0; bi < uint32_t(num_blocks); ++bi) {
            const auto& blk = thf.blocks[bi];
            uint32_t back_target = UINT32_MAX;
            if (blk.term.kind == TermKind::Jmp && blk.term.target <= blk.id)
                back_target = blk.term.target;
            else if (blk.term.kind == TermKind::Branch) {
                if (blk.term.target <= blk.id) back_target = std::min(back_target, blk.term.target);
                if (blk.term.false_target <= blk.id) back_target = std::min(back_target, blk.term.false_target);
            }
            if (back_target == UINT32_MAX) continue;
            for (uint32_t bj = 0; bj < uint32_t(num_blocks); ++bj) {
                if (thf.blocks[bj].id >= back_target && thf.blocks[bj].id <= blk.id)
                    ++blk_loop_depth[bj];
            }
        }
        for (const auto& pos : positions) {
            if (!pos.in) continue;
            if (op_may_unwind_or_call(pos.in->op)) clobber_all_pos.push_back(pos.flat);
            if (pos.in->op == ThinOp::BoundsCheck && pos.in->src2 != 0)
                clobber_r9_pos.push_back(pos.flat);
        }
    }
    // Does a clobber lie inside [lo, hi]? One at `hi` does not count: it reads
    // the value before it clobbers. One at `lo` counts only when the value is
    // already there (`live_at_lo`: the interval begins because the value is
    // live into a block that is laid out before its definition), not when the
    // instruction at `lo` makes the value.
    auto crosses_any = [](const std::vector<uint32_t>& pts, uint32_t lo, uint32_t hi, bool live_at_lo) {
        auto it = live_at_lo ? std::lower_bound(pts.begin(), pts.end(), lo)
                             : std::upper_bound(pts.begin(), pts.end(), lo);
        return it != pts.end() && *it < hi;
    };

    // ─── 2. Compute CFG-sound live intervals ───
    // Start with the direct def/use span, then expand every VReg across every
    // block where it is live-in or live-out (so loop back-edges and cross-block
    // phi edges are always covered without premature register reuse!).
    std::unordered_map<VReg, LiveInterval> intervals;
    auto extend_interval = [&](VReg v, uint32_t lo, uint32_t hi) {
        auto it = intervals.find(v);
        if (it == intervals.end()) {
            intervals[v] = LiveInterval{v, lo, hi, 0, 0, false, false};
        } else {
            if (lo < it->second.start) it->second.start = lo;
            if (hi > it->second.end) it->second.end = hi;
        }
    };
    for (const auto& pos : positions) {
        std::vector<VRegRef> refs;
        if (pos.in) collect_refs(*pos.in, refs);
        else if (pos.term) collect_refs_term(*pos.term, thf.ret_type, refs);
        const uint64_t w = use_caller_saved ? depth_weight(blk_loop_depth[pos.block]) : 1;
        for (const auto& r : refs) {
            extend_interval(r.vreg, pos.flat, pos.flat);
            intervals[r.vreg].weight += w;
        }
    }
    for (uint32_t bi = 0; bi < uint32_t(num_blocks); ++bi) {
        for (VReg v : live_in[bi]) {
            if (live_out[bi].count(v)) {
                extend_interval(v, blk_start[bi], blk_end[bi]);
            } else {
                extend_interval(v, blk_start[bi], blk_start[bi]);
            }
        }
        for (VReg v : live_out[bi]) {
            extend_interval(v, blk_end[bi], blk_end[bi]);
        }
    }

    // Reject any VReg that is referenced inside an unreachable block or whose
    // live_in[0] is set (undefined-at-entry). Also check whether any VReg is
    // live across a `Move`/`Add` inside a loop: our interval already spans
    // `[blk_start[bi], blk_end[bi]]` for every block where `v` is live_in and
    // live_out. What if `v` is defined in block `bi` (not live_in[bi]), used in
    // `bi`, AND ALSO in `live_out[bi]`? `live_out[bi]` extends to `blk_end[bi]`
    // and the def in `bi` sets `start <= def`, so `[def, blk_end[bi]]` is
    // covered! What if `v` is live_in[bi] and killed in `bi` by a later ref at
    // `p`? `live_in[bi]` sets `start <= blk_start[bi]` and the ref at `p` sets
    // `end >= p`, so `[blk_start[bi], p]` is covered! What if `v` is live_in[bi]
    // and NOT ref'd in `bi`, only live_out[bi]? Both `blk_start[bi]` and
    // `blk_end[bi]` are covered!
    // One subtle case: in `b = ...; a = b`, `end == next.start` — notice the
    // linear-scan expire check `(*it)->end < li.start` (strict `<`), so two
    // intervals touching at the same instruction NEVER share a register (safe
    // even for `dst = op src1 src2` where `src1` is read before `dst` is
    // written!).
    // Another subtle case: if a VReg `v` is defined ONLY in an unreachable
    // block, skip it cleanly.
    std::vector<uint8_t> blk_reachable(num_blocks, 0);
    {
        std::vector<uint32_t> wk{0};
        blk_reachable[0] = 1;
        while (!wk.empty()) {
            uint32_t b = wk.back();
            wk.pop_back();
            for (uint32_t s : succs[b]) {
                if (!blk_reachable[s]) {
                    blk_reachable[s] = 1;
                    wk.push_back(s);
                }
            }
        }
    }
    std::unordered_set<VReg> unreachable_vregs;
    for (uint32_t bi = 0; bi < uint32_t(num_blocks); ++bi) {
        if (blk_reachable[bi]) continue;
        for (const auto& in : thf.blocks[bi].instrs) {
            std::vector<VRegRef> refs;
            collect_refs(in, refs);
            for (const auto& r : refs) unreachable_vregs.insert(r.vreg);
        }
        std::vector<VRegRef> trefs;
        collect_refs_term(thf.blocks[bi].term, thf.ret_type, trefs);
        for (const auto& r : trefs) unreachable_vregs.insert(r.vreg);
    }

    // Only VRegs whose EVERY definition is a scalar register candidate with a
    // consistent spill slot (and NOT live-in at function entry block 0, and
    // not touching unreachable blocks) enter linear scan.
    // The VRegs whose interval begins at the head of a block they are live into.
    std::unordered_set<VReg> live_at_start;
    if (use_caller_saved)
        for (uint32_t bi = 0; bi < uint32_t(num_blocks); ++bi)
            for (VReg v : live_in[bi])
                if (auto it = intervals.find(v); it != intervals.end() && it->second.start == blk_start[bi])
                    live_at_start.insert(v);
    std::vector<LiveInterval> candidates;
    for (auto& [v, li] : intervals) {
        if (!has_any_def[v]) continue;
        if (!all_defs_candidate[v]) continue;
        if (live_in[0].count(v)) continue;  // never allocate an undefined-at-entry VReg
        if (unreachable_vregs.count(v)) continue;
        int32_t fo = cand_frame_off[v];
        if (fo == 0) continue;
        li.frame_off = fo;
        if (use_caller_saved) {
            const bool at_start = live_at_start.count(v) != 0;
            li.crosses_call = crosses_any(clobber_all_pos, li.start, li.end, at_start);
            li.crosses_r9 = crosses_any(clobber_r9_pos, li.start, li.end, at_start);
        }
        candidates.push_back(li);
    }

    if (candidates.empty() && !use_caller_saved) return;  // nothing to allocate

    // Run GP linear scan + promotion + save-slot allocation when GP candidates exist.
    if (!candidates.empty()) {

    // ─── 3. Sort by start position (linear-scan order) ───
    std::sort(candidates.begin(), candidates.end(),
              [](const LiveInterval& a, const LiveInterval& b) {
                  if (a.start != b.start) return a.start < b.start;
                  return a.end < b.end;  // tie-break: shorter interval first
              });

    // ─── 4. Linear-scan ───
    // active = list of intervals currently holding a register, sorted by end.
    // For each interval in order:
    //   - expire: remove from active all intervals with end < current.start
    //     (free their registers).
    //   - if a free compatible register exists, assign it (when
    //     enable_caller_saved is on, prefer caller-saved regs for non-crossing
    //     intervals so callee-saved regs stay free and prologues stay small);
    //     add to active.
    //   - else spill: pick the lowest-weight (or farthest-reaching when
    //     weights tie / legacy mode) active interval holding a compatible
    //     register.
    std::vector<LiveInterval*> active;  // pointers into candidates (sorted by end)
    std::vector<int32_t> free_regs;     // pool indices of free registers
    std::vector<bool> pool_free(pool, true);
    for (int32_t i = 0; i < pool; ++i) free_regs.push_back(i);

    auto reg_ok_for = [&](int32_t pi, const LiveInterval& li) -> bool {
        if (is_caller_saved[pi]) {
            if (li.crosses_call) return false;
            if (li.crosses_r9 && active_pool[pi] == int32_t(Reg::r9)) return false;
        }
        return true;
    };
    auto pool_idx_of = [&](int32_t rid) -> int32_t {
        for (int32_t pi = 0; pi < pool; ++pi)
            if (int32_t(active_pool[pi]) == rid) return pi;
        return -1;
    };

    // Assignment: vreg -> {in_reg, reg_id, frame_off}
    // Initialize all candidates as spilled (in_reg=false, frame_off=their slot).
    // Linear-scan will flip some to in_reg=true.
    for (auto& li : candidates) {
        thf.ra.map[li.vreg] = {false, -1, li.frame_off};
    }

    for (auto& li : candidates) {
        // expire: free registers from active intervals whose end < li.start
        for (auto it = active.begin(); it != active.end(); ) {
            if ((*it)->end < li.start) {
                int32_t pi = pool_idx_of(thf.ra.map[(*it)->vreg].reg_id);
                if (pi >= 0) { free_regs.push_back(pi); pool_free[pi] = true; }
                it = active.erase(it);
            } else {
                ++it;
            }
        }

        int32_t chosen_idx = -1;
        if (!use_caller_saved) {
            if (!free_regs.empty()) {
                chosen_idx = free_regs.back();
                free_regs.pop_back();
                pool_free[chosen_idx] = false;
            }
        } else {
            // Prefer caller-saved registers first (zero prologue save/restore cost),
            // picking non-r9 before r9 so r9 stays available for non-BoundsCheck values;
            // then fall back to callee-saved registers.
            int32_t caller_r9 = -1;
            int32_t callee_pick = -1;
            for (int32_t pi = 0; pi < pool; ++pi) {
                if (!pool_free[pi] || !reg_ok_for(pi, li)) continue;
                if (is_caller_saved[pi]) {
                    if (active_pool[pi] == int32_t(Reg::r9)) { caller_r9 = pi; }
                    else { chosen_idx = pi; break; }
                } else if (callee_pick < 0) {
                    callee_pick = pi;
                }
            }
            if (chosen_idx < 0) chosen_idx = (caller_r9 >= 0) ? caller_r9 : callee_pick;
            if (chosen_idx >= 0) {
                pool_free[chosen_idx] = false;
                auto fit = std::find(free_regs.begin(), free_regs.end(), chosen_idx);
                if (fit != free_regs.end()) free_regs.erase(fit);
            }
        }

        if (chosen_idx >= 0) {
            thf.ra.map[li.vreg].in_reg = true;
            thf.ra.map[li.vreg].reg_id = int32_t(active_pool[chosen_idx]);
            active.push_back(&li);
        } else if (!use_caller_saved) {
            // spill: find the farthest-reaching active interval
            auto farthest = std::max_element(active.begin(), active.end(),
                [](const LiveInterval* a, const LiveInterval* b) {
                    return a->end < b->end;
                });
            if (farthest != active.end() && (*farthest)->end > li.end) {
                // spill the farthest-reaching one; current takes its register
                int32_t reg_id = thf.ra.map[(*farthest)->vreg].reg_id;
                thf.ra.map[(*farthest)->vreg].in_reg = false;
                thf.ra.map[(*farthest)->vreg].reg_id = -1;
                thf.ra.map[li.vreg].in_reg = true;
                thf.ra.map[li.vreg].reg_id = reg_id;
                active.erase(farthest);
                active.push_back(&li);
            }
        } else {
            // spill (GA-PERF-03): pick lowest loop-depth weight among active
            // intervals holding a register compatible with `li`, breaking ties
            // by farthest-reaching end.
            auto victim = active.end();
            for (auto it = active.begin(); it != active.end(); ++it) {
                int32_t pi = pool_idx_of(thf.ra.map[(*it)->vreg].reg_id);
                if (pi < 0 || !reg_ok_for(pi, li)) continue;
                if (victim == active.end() ||
                    (*it)->weight < (*victim)->weight ||
                    ((*it)->weight == (*victim)->weight && (*it)->end > (*victim)->end)) {
                    victim = it;
                }
            }
            if (victim != active.end() &&
                ((*victim)->weight < li.weight ||
                 ((*victim)->weight == li.weight && (*victim)->end > li.end))) {
                int32_t reg_id = thf.ra.map[(*victim)->vreg].reg_id;
                thf.ra.map[(*victim)->vreg].in_reg = false;
                thf.ra.map[(*victim)->vreg].reg_id = -1;
                thf.ra.map[li.vreg].in_reg = true;
                thf.ra.map[li.vreg].reg_id = reg_id;
                active.erase(victim);
                active.push_back(&li);
            }
        }

        // keep active sorted by end (for the farthest-reaching search + expiry)
        std::sort(active.begin(), active.end(),
            [](const LiveInterval* a, const LiveInterval* b) {
                return a->end < b->end;
            });
    }

    // ─── 5. Promote hot scalar frame slots into any still-unused registers ───
    // The lowering represents mutable locals as LoadFrame/StoreFrame pairs. A
    // VReg-only allocator cannot remove those loop-carried memory operations:
    // every iteration creates fresh load/result VRegs and then writes the local
    // slot back. Promote the most frequently accessed plain scalar slots after
    // VReg allocation. Callee-saved homes make this valid across calls and CFG
    // edges; the prologue initializes parameter/local values in memory before
    // the first promoted LoadFrame lazily seeds the register.
    std::vector<bool> reg_used(pool, false);
    for (const auto& [v, a] : thf.ra.map) {
        if (a.in_reg && a.reg_id >= 0)
            for (int32_t i = 0; i < pool; ++i)
                if (int32_t(active_pool[i]) == a.reg_id) { reg_used[i] = true; break; }
    }

    // Reserve spill/save-slot space carefully for promoted frame slots:
    // Also check if any register-assigned VReg overlaps a promoted frame slot
    // via its spill home (it doesn't, since `in_reg` VRegs never touch memory,
    // and foreign excludes any producer meta.frame_off!). Note: `is_reg_candidate`
    // excludes `LoadFrame`, so `frame_reg_map` only promotes residual mutable
    // slots not already promoted by SSA.

    std::unordered_map<int32_t, uint64_t> frame_accesses;
    std::unordered_map<int32_t, int32_t> frame_loads;
    std::unordered_map<int32_t, int32_t> frame_stores;
    // Frame bytes touched by anything OTHER than a plain scalar LoadFrame/
    // StoreFrame: address-taking ops (a by-ref lambda capture's FieldAddr of the
    // local, array bases), producers that spill straight into the slot, narrow /
    // pair / float stores, aggregate copies, catch-variable stores. A promoted
    // slot is read and written ONLY through its register, so any such foreign
    // access would see (or write) the stale memory copy. Slots overlapping a
    // foreign range are never promoted. Ranges are [lo, hi) rbp-relative.
    std::vector<std::pair<int64_t, int64_t>> foreign;
    auto add_foreign = [&](int64_t lo, int64_t len) {
        if (len <= 0) len = 8;
        foreign.push_back({lo, lo + len});
    };
    auto pair_or_scalar_span = [](const Type* ty) -> int64_t {
        return (ty && (ty->is_slice || ty->is_lambda)) ? 16 : 8;
    };
    std::unordered_map<std::string, int32_t> struct_sizes;
    struct_sizes.reserve(thf.struct_layouts.size());
    for (const auto& sl : thf.struct_layouts) struct_sizes[sl.name] = sl.size;
    auto is_byval_struct = [](const Type* ty) -> bool {
        return ty && ty->prim == Prim::Void && !ty->struct_name.empty() &&
               !ty->is_slice && !ty->is_lambda && !ty->is_fn_handle && ty->array_len == 0;
    };
    auto agg_arg_span = [&](const Type* ty, int32_t afo) -> int64_t {
        if (!ty) return 8;
        if (is_byval_struct(ty)) {
            auto it = struct_sizes.find(ty->struct_name);
            if (it != struct_sizes.end()) return std::max<int64_t>(it->second, 8);
            // Unknown layout (e.g. hand-built IR): conservatively protect all
            // slots from afo up to rbp so no struct field can be promoted.
            return afo < 0 ? -int64_t(afo) : 8;
        }
        if (ty->array_len > 0) {
            return afo < 0 ? -int64_t(afo) : 8;
        }
        return pair_or_scalar_span(ty);
    };
    for (uint32_t bi = 0; bi < uint32_t(num_blocks); ++bi) {
        const auto& blk = thf.blocks[bi];
        const uint64_t bw = use_caller_saved ? depth_weight(blk_loop_depth[bi]) : 1;
        for (const auto& in : blk.instrs) {
            const bool plain_load = in.op == ThinOp::LoadFrame && in.src1 == 0 &&
                                    in.meta.field_off == 0 && is_plain_int_type(in.meta.type);
            const bool plain_store = in.op == ThinOp::StoreFrame && in.src2 == 0 && in.src1 != 0 &&
                                     in.meta.field_off == 0 && is_plain_int_type(in.meta.type);
            if (plain_load || plain_store) {
                if (in.meta.frame_off == 0) continue;
                frame_accesses[in.meta.frame_off] += bw;
                if (plain_load) ++frame_loads[in.meta.frame_off];
                else ++frame_stores[in.meta.frame_off];
                continue;
            }
            switch (in.op) {
            case ThinOp::CopyBytes:
                // dest frame range unless the dest is a vreg ptr / global;
                // source frame range unless the source is a global.
                {
                    const bool dst_is_vreg = in.dst != 0;
                    const bool global = in.meta.base_kind == AbsFixup::GlobalsBase;
                    const bool src_is_global = global && (dst_is_vreg || in.src1 == 0);
                    const bool dst_is_global = global && !dst_is_vreg && in.src1 != 0;
                    if (!dst_is_vreg && !dst_is_global) add_foreign(in.meta.frame_off, in.meta.len);
                    if (!src_is_global) add_foreign(in.meta.field_off, in.meta.len);
                }
                break;
            case ThinOp::FieldAddr:
                // Address-taking op: protect from base to rbp conservatively.
                if (in.meta.frame_off < 0) add_foreign(in.meta.frame_off, -int64_t(in.meta.frame_off));
                else add_foreign(in.meta.frame_off, 8);
                break;
            case ThinOp::StructLitInit:
            case ThinOp::ArrayLitInit:
                add_foreign(in.meta.frame_off, 8);
                add_foreign(int64_t(in.meta.frame_off) + in.meta.field_off,
                            pair_or_scalar_span(in.meta.type));
                break;
            case ThinOp::StringDecrypt:
                add_foreign(in.meta.data_temp_off, in.meta.len);
                add_foreign(in.meta.frame_off, 16);
                break;
            case ThinOp::CallNative: case ThinOp::CallScript:
            case ThinOp::CallIndirect: case ThinOp::CallCrossModule:
                for (size_t ai = 0; ai < in.arg_frame_offs.size(); ++ai) {
                    const int32_t afo = in.arg_frame_offs[ai];
                    if (afo == -1 || afo == 0) continue;
                    const bool is_sret = (ai == 0 && (in.args.empty() || in.args[0] == 0) &&
                                          (is_byval_struct(in.ret_type) ||
                                           (in.ret_type && in.ret_type->array_len > 0)));
                    const Type* aty = is_sret ? in.ret_type
                                              : (ai < in.arg_types.size() ? in.arg_types[ai] : nullptr);
                    add_foreign(afo, agg_arg_span(aty, afo));
                }
                if (in.meta.frame_off != 0) add_foreign(in.meta.frame_off, 16);
                break;
            default:
                if (in.meta.frame_off != 0)
                    add_foreign(in.meta.frame_off, pair_or_scalar_span(in.meta.type));
                break;
            }
        }
    }
    auto overlaps_foreign = [&](int32_t off) {
        const int64_t lo = off, hi = int64_t(off) + 8;
        for (const auto& [flo, fhi] : foreign)
            if (lo < fhi && flo < hi) return true;
        return false;
    };
    std::vector<std::pair<uint64_t, int32_t>> hot_slots; // {weighted access count, offset}
    hot_slots.reserve(frame_accesses.size());
    std::unordered_map<int32_t, bool> loop_carried_slots;
    for (const auto& blk : thf.blocks) {
        uint32_t back_target = UINT32_MAX;
        if (blk.term.kind == TermKind::Jmp && blk.term.target <= blk.id)
            back_target = blk.term.target;
        else if (blk.term.kind == TermKind::Branch) {
            if (blk.term.target <= blk.id) back_target = std::min(back_target, blk.term.target);
            if (blk.term.false_target <= blk.id) back_target = std::min(back_target, blk.term.false_target);
        }
        if (back_target == UINT32_MAX) continue;
        // Include every block in [back_target, blk.id] (e.g. while-loop body_bb
        // before the budget-check latch block that carries the backedge).
        for (const auto& b : thf.blocks) {
            if (b.id < back_target || b.id > blk.id) continue;
            for (const auto& in : b.instrs) {
                if (in.op == ThinOp::StoreFrame && in.src1 != 0 && in.src2 == 0 &&
                    in.meta.frame_off != 0 && in.meta.field_off == 0)
                    loop_carried_slots[in.meta.frame_off] = true;
            }
        }
    }
    for (const auto& [off, count] : frame_accesses) {
        // Only loop-carried mutable source slots are worthwhile and safe to
        // promote. Read-only locals often alias a producing VReg's spill slot;
        // promoting those would split the value between two register homes.
        if (frame_loads[off] != 0 && loop_carried_slots[off] && !overlaps_foreign(off))
            hot_slots.push_back({count, off});
    }
    std::sort(hot_slots.begin(), hot_slots.end(),
              [](const auto& a, const auto& b) {
                  if (a.first != b.first) return a.first > b.first;
                  return a.second > b.second;
              });
    for (const auto& [count, off] : hot_slots) {
        (void)count;
        int32_t free_idx = -1;
        // Promoted slots are live across the entire function, so caller-saved
        // regs are only eligible when the function has no calls/throws/fmod
        // (and r9 only when there is no dynamic BoundsCheck).
        const bool can_use_caller = use_caller_saved && clobber_all_pos.empty();
        if (can_use_caller) {
            for (int32_t i = 0; i < pool; ++i) {
                if (reg_used[i] || !is_caller_saved[i]) continue;
                if (active_pool[i] == int32_t(Reg::r9) && !clobber_r9_pos.empty()) continue;
                free_idx = i;
                break;
            }
        }
        if (free_idx < 0) {
            for (int32_t i = 0; i < pool; ++i) {
                if (reg_used[i] || is_caller_saved[i]) continue;
                free_idx = i;
                break;
            }
        }
        if (free_idx < 0) break;
        thf.ra.frame_reg_map[off] = int32_t(active_pool[free_idx]);
        reg_used[free_idx] = true;
    }

    // ─── 6. Record used pool registers + allocate save slots ───
    // A pool register is "used" by either a VReg interval or promoted slot.

    // Extend the frame to add save slots for used callee-saved registers.
    // rbx (pool idx 0) is already saved at rbx_save_offset — skip it.
    // Each save slot is 8 bytes at a new rbp-negative offset.
    //
    // Defence in depth (F88): start BELOW every rbp-relative slot the IR
    // actually references, not just below next_local_off. A pass (or a
    // deserialized function) whose next_local_off undercounts its slots would
    // otherwise place a save slot on top of a live local/temporary, and the
    // prologue's register save would overwrite it (or the local's stores
    // would corrupt the saved callee-saved register). Only NEGATIVE
    // (frame-local) offsets are counted; computed-address displacements
    // (StoreAddr, StoreFrame/LoadFrame through a pointer) and globals-block
    // offsets are not frame slots and are skipped.
    int64_t deepest = std::max<int64_t>(0, thf.frame.next_local_off);
    {
        auto note = [&](int64_t off) { if (off < 0 && -off > deepest) deepest = -off; };
        for (const auto& blk : thf.blocks) {
            for (const auto& in : blk.instrs) {
                const bool global = in.meta.base_kind == AbsFixup::GlobalsBase;
                switch (in.op) {
                case ThinOp::StoreAddr:
                    break;                                    // displacement only
                case ThinOp::StoreFrame:
                    if (in.src2 == 0) note(in.meta.frame_off);
                    break;
                case ThinOp::LoadFrame:
                    note(in.meta.frame_off);                  // slot, or the result spill
                    break;
                case ThinOp::CopyBytes: {
                    const bool dst_is_vreg = in.dst != 0;
                    const bool src_is_global = global && (dst_is_vreg || in.src1 == 0);
                    const bool dst_is_global = global && !dst_is_vreg && in.src1 != 0;
                    if (!dst_is_vreg && !dst_is_global) note(in.meta.frame_off);
                    if (!src_is_global) note(in.meta.field_off);
                    break;
                }
                case ThinOp::FieldAddr: case ThinOp::StructLitInit: case ThinOp::ArrayLitInit:
                    note(in.meta.frame_off);
                    note(int64_t(in.meta.frame_off) + in.meta.field_off);
                    break;
                case ThinOp::IndexAddr: case ThinOp::MakeSlice:
                    if (!global) note(in.meta.frame_off);
                    break;
                case ThinOp::StringDecrypt:
                    note(in.meta.data_temp_off);
                    note(in.meta.frame_off);
                    break;
                default:
                    note(in.meta.frame_off);
                    break;
                }
                for (int32_t afo : in.arg_frame_offs)
                    if (afo != -1) note(afo);
            }
        }
        for (const auto& p : thf.frame.params) note(p.off);
        note(thf.frame.rbx_save_offset);
        note(thf.frame.struct_ret_ptr_offset);
        note(thf.frame.gc_rec_off);
        note(thf.frame.arg_temps_base);
    }
    if (deepest > (int64_t(1) << 26)) {
        // Malformed frame: leave the function unallocated (ra.enabled stays
        // false, every VReg keeps its frame home).
        thf.ra.map.clear();
        thf.ra.frame_reg_map.clear();
        return;
    }
    int32_t save_top = int32_t(deepest);  // grows downward (negative)
    for (int32_t i = 0; i < pool; ++i) {
        if (!reg_used[i] || is_caller_saved[i]) continue;
        if (i == RBX_POOL_IDX) {
            // rbx is already saved; record the existing offset (no new slot)
            thf.ra.used_reg_ids.push_back(int32_t(active_pool[i]));
            thf.ra.save_offsets.push_back(thf.frame.rbx_save_offset);
            continue;
        }
        save_top += 8;
        int32_t off = -save_top;
        thf.ra.used_reg_ids.push_back(int32_t(active_pool[i]));
        thf.ra.save_offsets.push_back(off);
    }

    // Update the frame size to fit the new save slots. The new frame_size must
    // be at least save_top + 16 (matching the lowering's convention: the +16
    // covers the win64 call-frame alignment headroom + the struct-ret-ptr /
    // arg-temps area that may sit above the spill slots). We also preserve any
    // existing headroom (the lowering's frame_size already includes it).
    int32_t needed = save_top + 16;
    int32_t new_frame = std::max(int32_t(thf.frame.frame_size), needed);
    thf.frame.next_local_off = save_top;
    thf.frame.frame_size = round16(new_frame);

    thf.ra.enabled = true;
    } // if (!candidates.empty())

    // ─── 7. GA-PERF-04: x64 float register allocation (caller-saved XMM pool) ───
    // Strictly behind enable_caller_saved (audio.regs / L2). Uses only
    // caller-saved XMM registers (SysV: xmm3..xmm15; Win64: xmm3..xmm5), so
    // zero prologue/epilogue save slots are added and frame_size is unchanged.
    if (use_caller_saved) {
        const int32_t fp_pool = (num_regs > 0 && num_regs <= X64_FP_CALLER_POOL_SIZE)
                                    ? num_regs
                                    : X64_FP_CALLER_POOL_SIZE;
        thf.ra.fp_num_regs = fp_pool;

        // Gather FP candidate metadata (all defs of a VReg must be float
        // candidates with matching f32/f64 width and consistent spill slot).
        std::unordered_map<VReg, bool> fp_all_defs_cand;
        std::unordered_map<VReg, bool> fp_cand_is_f64;
        std::unordered_map<VReg, int32_t> fp_cand_frame_off;
        for (uint32_t bi = 0; bi < uint32_t(num_blocks); ++bi) {
            const auto& blk = thf.blocks[bi];
            for (const auto& in : blk.instrs) {
                std::vector<VRegRef> refs;
                collect_refs(in, refs);
                for (const auto& r : refs) {
                    if (!r.is_def) continue;
                    bool is_f64 = true;
                    const bool ok = is_fp_reg_candidate(in, &is_f64);
                    if (fp_all_defs_cand.find(r.vreg) == fp_all_defs_cand.end()) {
                        fp_all_defs_cand[r.vreg] = ok;
                        if (ok) {
                            fp_cand_is_f64[r.vreg] = is_f64;
                            fp_cand_frame_off[r.vreg] = in.meta.frame_off;
                        }
                    } else if (!ok || fp_cand_is_f64[r.vreg] != is_f64 ||
                               fp_cand_frame_off[r.vreg] != in.meta.frame_off) {
                        fp_all_defs_cand[r.vreg] = false;
                    }
                }
            }
        }

        struct FpLiveInterval {
            VReg vreg;
            uint32_t start;
            uint32_t end;
            int32_t frame_off;
            uint64_t weight;
            bool is_f64;
        };
        std::vector<FpLiveInterval> fp_cands;
        for (const auto& [v, li] : intervals) {
            if (!has_any_def[v]) continue;
            auto it = fp_all_defs_cand.find(v);
            if (it == fp_all_defs_cand.end() || !it->second) continue;
            if (live_in[0].count(v)) continue;
            if (unreachable_vregs.count(v)) continue;
            const int32_t fo = fp_cand_frame_off[v];
            if (fo == 0) continue;
            if (crosses_any(clobber_all_pos, li.start, li.end, live_at_start.count(v) != 0)) continue;
            fp_cands.push_back({v, li.start, li.end, fo, li.weight, fp_cand_is_f64[v]});
        }

        std::sort(fp_cands.begin(), fp_cands.end(),
                  [](const FpLiveInterval& a, const FpLiveInterval& b) {
                      if (a.start != b.start) return a.start < b.start;
                      return a.end < b.end;
                  });

        std::vector<FpLiveInterval*> fp_active;
        std::vector<bool> fp_pool_free(size_t(fp_pool), true);
        auto fp_pool_idx_of = [&](int32_t rid) -> int32_t {
            for (int32_t pi = 0; pi < fp_pool; ++pi)
                if (int32_t(X64_FP_CALLER_POOL[pi]) == rid) return pi;
            return -1;
        };
        for (const auto& li : fp_cands) {
            thf.ra.fp_map[li.vreg] = {false, -1, li.frame_off, li.is_f64};
        }
        for (auto& li : fp_cands) {
            for (auto it = fp_active.begin(); it != fp_active.end(); ) {
                if ((*it)->end < li.start) {
                    const int32_t pi = fp_pool_idx_of(thf.ra.fp_map[(*it)->vreg].reg_id);
                    if (pi >= 0) fp_pool_free[size_t(pi)] = true;
                    it = fp_active.erase(it);
                } else {
                    ++it;
                }
            }
            int32_t chosen_idx = -1;
            for (int32_t pi = 0; pi < fp_pool; ++pi) {
                if (fp_pool_free[size_t(pi)]) { chosen_idx = pi; break; }
            }
            if (chosen_idx >= 0) {
                fp_pool_free[size_t(chosen_idx)] = false;
                thf.ra.fp_map[li.vreg].in_reg = true;
                thf.ra.fp_map[li.vreg].reg_id = int32_t(X64_FP_CALLER_POOL[chosen_idx]);
                fp_active.push_back(&li);
            } else {
                auto victim = fp_active.end();
                for (auto it = fp_active.begin(); it != fp_active.end(); ++it) {
                    if (victim == fp_active.end() ||
                        (*it)->weight < (*victim)->weight ||
                        ((*it)->weight == (*victim)->weight && (*it)->end > (*victim)->end)) {
                        victim = it;
                    }
                }
                if (victim != fp_active.end() &&
                    ((*victim)->weight < li.weight ||
                     ((*victim)->weight == li.weight && (*victim)->end > li.end))) {
                    const int32_t rid = thf.ra.fp_map[(*victim)->vreg].reg_id;
                    thf.ra.fp_map[(*victim)->vreg].in_reg = false;
                    thf.ra.fp_map[(*victim)->vreg].reg_id = -1;
                    thf.ra.fp_map[li.vreg].in_reg = true;
                    thf.ra.fp_map[li.vreg].reg_id = rid;
                    fp_active.erase(victim);
                    fp_active.push_back(&li);
                }
            }
            std::sort(fp_active.begin(), fp_active.end(),
                      [](const FpLiveInterval* a, const FpLiveInterval* b) {
                          return a->end < b->end;
                      });
        }

        // Promote hot plain float frame slots into unused XMM registers in
        // pure leaf functions (no calls/throws/fmod anywhere in the function).
        std::vector<bool> fp_reg_used(size_t(fp_pool), false);
        for (const auto& [v, a] : thf.ra.fp_map) {
            if (a.in_reg) {
                const int32_t pi = fp_pool_idx_of(a.reg_id);
                if (pi >= 0) fp_reg_used[size_t(pi)] = true;
            }
        }
        if (clobber_all_pos.empty()) {
            std::unordered_map<int32_t, uint64_t> fp_accesses;
            std::unordered_map<int32_t, int32_t> fp_loads;
            std::unordered_map<int32_t, bool> fp_slot_is_f64;
            std::unordered_map<int32_t, bool> fp_slot_mixed;
            std::unordered_map<int32_t, bool> fp_slot_in_loop;
            std::unordered_map<int32_t, bool> fp_slot_loop_carried;
            std::vector<std::pair<int64_t, int64_t>> fp_foreign;
            auto add_fp_foreign = [&](int64_t lo, int64_t len) {
                if (len <= 0) len = 8;
                fp_foreign.push_back({lo, lo + len});
            };
            auto fp_pair_or_scalar_span = [](const Type* ty) -> int64_t {
                return (ty && (ty->is_slice || ty->is_lambda)) ? 16 : 8;
            };
            std::unordered_map<std::string, int32_t> fp_struct_sizes;
            fp_struct_sizes.reserve(thf.struct_layouts.size());
            for (const auto& sl : thf.struct_layouts) fp_struct_sizes[sl.name] = sl.size;
            auto fp_is_byval_struct = [](const Type* ty) -> bool {
                return ty && ty->prim == Prim::Void && !ty->struct_name.empty() &&
                       !ty->is_slice && !ty->is_lambda && !ty->is_fn_handle && ty->array_len == 0;
            };
            auto fp_agg_span = [&](const Type* ty, int32_t afo) -> int64_t {
                if (!ty) return 8;
                if (fp_is_byval_struct(ty)) {
                    auto it = fp_struct_sizes.find(ty->struct_name);
                    if (it != fp_struct_sizes.end()) return std::max<int64_t>(it->second, 8);
                    return afo < 0 ? -int64_t(afo) : 8;
                }
                if (ty->array_len > 0) return afo < 0 ? -int64_t(afo) : 8;
                return fp_pair_or_scalar_span(ty);
            };
            for (uint32_t bi = 0; bi < uint32_t(num_blocks); ++bi) {
                const auto& blk = thf.blocks[bi];
                const uint32_t d = blk_loop_depth[bi];
                const uint64_t bw = depth_weight(d);
                for (const auto& in : blk.instrs) {
                    const bool plain_fp_load = in.op == ThinOp::LoadFrame && in.src1 == 0 &&
                                               in.meta.field_off == 0 && is_plain_float_type(in.meta.type);
                    const bool plain_fp_store = in.op == ThinOp::StoreFrame && in.src2 == 0 && in.src1 != 0 &&
                                                in.meta.field_off == 0 && is_plain_float_type(in.meta.type);
                    if (plain_fp_load || plain_fp_store) {
                        const int32_t off = in.meta.frame_off;
                        if (off == 0) continue;
                        const bool f64 = in.meta.type->prim == Prim::F64;
                        if (fp_slot_is_f64.find(off) == fp_slot_is_f64.end()) fp_slot_is_f64[off] = f64;
                        else if (fp_slot_is_f64[off] != f64) fp_slot_mixed[off] = true;
                        fp_accesses[off] += bw;
                        if (plain_fp_load) ++fp_loads[off];
                        if (d > 0) {
                            fp_slot_in_loop[off] = true;
                            if (plain_fp_store) fp_slot_loop_carried[off] = true;
                        }
                        continue;
                    }
                    switch (in.op) {
                    case ThinOp::CopyBytes: {
                        const bool dst_is_vreg = in.dst != 0;
                        const bool global = in.meta.base_kind == AbsFixup::GlobalsBase;
                        const bool src_is_global = global && (dst_is_vreg || in.src1 == 0);
                        const bool dst_is_global = global && !dst_is_vreg && in.src1 != 0;
                        if (!dst_is_vreg && !dst_is_global) add_fp_foreign(in.meta.frame_off, in.meta.len);
                        if (!src_is_global) add_fp_foreign(in.meta.field_off, in.meta.len);
                        break;
                    }
                    case ThinOp::FieldAddr:
                        if (in.meta.frame_off < 0) add_fp_foreign(in.meta.frame_off, -int64_t(in.meta.frame_off));
                        else add_fp_foreign(in.meta.frame_off, 8);
                        break;
                    case ThinOp::StructLitInit:
                    case ThinOp::ArrayLitInit:
                        add_fp_foreign(in.meta.frame_off, 8);
                        add_fp_foreign(int64_t(in.meta.frame_off) + in.meta.field_off,
                                       fp_pair_or_scalar_span(in.meta.type));
                        break;
                    case ThinOp::StringDecrypt:
                        add_fp_foreign(in.meta.data_temp_off, in.meta.len);
                        add_fp_foreign(in.meta.frame_off, 16);
                        break;
                    case ThinOp::CallNative: case ThinOp::CallScript:
                    case ThinOp::CallIndirect: case ThinOp::CallCrossModule:
                        for (size_t ai = 0; ai < in.arg_frame_offs.size(); ++ai) {
                            const int32_t afo = in.arg_frame_offs[ai];
                            if (afo == -1 || afo == 0) continue;
                            const bool is_sret = (ai == 0 && (in.args.empty() || in.args[0] == 0) &&
                                                  (fp_is_byval_struct(in.ret_type) ||
                                                   (in.ret_type && in.ret_type->array_len > 0)));
                            const Type* aty = is_sret ? in.ret_type
                                                      : (ai < in.arg_types.size() ? in.arg_types[ai] : nullptr);
                            add_fp_foreign(afo, fp_agg_span(aty, afo));
                        }
                        if (in.meta.frame_off != 0) add_fp_foreign(in.meta.frame_off, 16);
                        break;
                    default:
                        if (in.meta.frame_off != 0)
                            add_fp_foreign(in.meta.frame_off, fp_pair_or_scalar_span(in.meta.type));
                        break;
                    }
                }
            }
            // Also protect any slot already claimed by GP frame_reg_map or rbx save slot.
            for (const auto& [off, rid] : thf.ra.frame_reg_map) add_fp_foreign(off, 8);
            add_fp_foreign(thf.frame.rbx_save_offset, 8);
            for (int32_t off : thf.ra.save_offsets) add_fp_foreign(off, 8);

            auto overlaps_fp_foreign = [&](int32_t off, bool is_f64) {
                const int64_t lo = off, hi = int64_t(off) + (is_f64 ? 8 : 4);
                for (const auto& [flo, fhi] : fp_foreign)
                    if (lo < fhi && flo < hi) return true;
                return false;
            };
            std::vector<std::pair<uint64_t, int32_t>> fp_hot_slots;
            for (const auto& [off, count] : fp_accesses) {
                if (off >= 0) continue;
                if (fp_slot_mixed[off]) continue;
                if (fp_loads[off] == 0) continue;
                if (!fp_slot_in_loop[off] && !fp_slot_loop_carried[off]) continue;
                const bool is_f64 = fp_slot_is_f64[off];
                if (off + (is_f64 ? 8 : 4) > 0) continue;
                if (overlaps_fp_foreign(off, is_f64)) continue;
                fp_hot_slots.push_back({count, off});
            }
            std::sort(fp_hot_slots.begin(), fp_hot_slots.end(),
                      [](const auto& a, const auto& b) {
                          if (a.first != b.first) return a.first > b.first;
                          return a.second > b.second;
                      });
            for (const auto& [count, off] : fp_hot_slots) {
                (void)count;
                int32_t free_idx = -1;
                for (int32_t pi = 0; pi < fp_pool; ++pi) {
                    if (!fp_reg_used[size_t(pi)]) { free_idx = pi; break; }
                }
                if (free_idx < 0) break;
                fp_reg_used[size_t(free_idx)] = true;
                thf.ra.fp_frame_reg_map[off] = {int32_t(X64_FP_CALLER_POOL[free_idx]), fp_slot_is_f64[off]};
            }
        }

        if (!thf.ra.fp_map.empty() || !thf.ra.fp_frame_reg_map.empty()) {
            thf.ra.fp_enabled = true;
        }
    }
}

} // namespace ember
