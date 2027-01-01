// thin_interp_bc.hpp — pre-decoded compact bytecode representation for thin_interp.
//
// Each ThinFunction is decoded once (cached in ThinFunction::InterpSide) into a
// flat vector of 16-byte BcInstr records with dense VReg indices, inline
// int32 immediates, a constant pool for 64-bit ints / doubles / Type*,
// pre-validated frame offsets, pre-resolved jump PCs, and a cold parallel
// source map for exact trap location attribution.
//
// Rare, complex, or malformed ops emit BcOp::Fallback{block, instr} (or
// BcOp::TermFallback{block}) which delegates directly to the canonical ThinInstr
// handler so semantics stay 100% identical with zero risk of divergence.
#pragma once

#include "thin_ir.hpp"
#include "ast.hpp"

#include <cstdint>
#include <cstring>
#include <vector>

namespace ember {
namespace interp_bc {

// Compact VReg storage tag (1 byte per VReg; paired with uint64_t vraw[]).
//   VT_NONE  = 0: undefined (v == 0 reads as 0; anything else traps)
//   VT_INT   = 1: unhomed int/bool, ALREADY normalized in vraw[v]
//   VT_FLT   = 2: unhomed float (f32 already rounded), double bits in vraw[v]
//   VT_HOMED = 3: lives in frame slot vinfo[v].frame_off (or slice/lambda)
enum VTag : uint8_t {
    VT_NONE  = 0,
    VT_INT   = 1,
    VT_FLT   = 2,
    VT_HOMED = 3,
};

// Pre-classified integer normalization (avoids chasing const Type* on hot ops).
enum NormKind : uint8_t {
    NORM_NONE = 0, // i64, u64, ptr, fn_handle, void, null
    NORM_I8   = 1,
    NORM_U8   = 2,
    NORM_I16  = 3,
    NORM_U16  = 4,
    NORM_I32  = 5,
    NORM_U32  = 6,
    NORM_BOOL = 7, // plain bool: mask 0xFF
};

inline bool is_plain_bool_bc(const Type* t) {
    return t && t->prim == Prim::Bool && !t->is_slice && !t->is_lambda &&
           t->array_len == 0 && t->struct_name.empty() && !t->is_fn_handle;
}

inline NormKind classify_norm(const Type* t) {
    if (!t) return NORM_NONE;
    if (t->is_fn_handle || t->is_slice || t->is_lambda ||
        t->array_len != 0 || !t->struct_name.empty())
        return NORM_NONE;
    switch (t->prim) {
    case Prim::I8:   return NORM_I8;
    case Prim::U8:   return NORM_U8;
    case Prim::I16:  return NORM_I16;
    case Prim::U16:  return NORM_U16;
    case Prim::I32:  return NORM_I32;
    case Prim::U32:  return NORM_U32;
    case Prim::Bool: return is_plain_bool_bc(t) ? NORM_BOOL : NORM_NONE;
    default:         return NORM_NONE;
    }
}

inline int64_t apply_norm(int64_t v, uint8_t nk) {
    switch (nk) {
    case NORM_NONE: return v;
    case NORM_I8:   return int64_t(int8_t(uint8_t(v)));
    case NORM_U8:
    case NORM_BOOL: return int64_t(uint64_t(v) & 0xFFu);
    case NORM_I16:  return int64_t(int16_t(uint16_t(v)));
    case NORM_U16:  return int64_t(uint64_t(v) & 0xFFFFu);
    case NORM_I32:  return int64_t(int32_t(uint32_t(v)));
    case NORM_U32:  return int64_t(uint64_t(v) & 0xFFFFFFFFu);
    default:        return v;
    }
}

// Every opcode once: the enum, the computed-goto table in thin_interp.cpp and the names of the counting build (EMBER_INTERP_STATS) are all
// made from this list, so they cannot run out of step.
#define EMBER_BC_OPS(X) \
    X(FALLBACK)                             /* dst=orig_block, src1=orig_instr */ \
    X(TERM_FALLBACK)                        /* dst=orig_block */ \
    X(SET_TYPE)                             /* dst=vreg, src1=type_pool_idx (rare: only when a VReg's Type* is queried) */ \
    /* constants (all unhomed, dst != 0) */ \
    X(CONST_INT_IMM32)                      /* dst=vreg, src1=int32 imm, flags=norm_kind */ \
    X(CONST_INT_POOL)                       /* dst=vreg, src1=const_i64_idx, flags=norm_kind */ \
    X(CONST_BOOL)                           /* dst=vreg, src1=0|1 */ \
    X(CONST_FLOAT)                          /* dst=vreg, src1=const_f64_idx */ \
    /* moves & frame loads/stores (unrooted, pre-validated frame_off) */ \
    X(MOVE_INT)                             /* dst=vreg, src1=src_vreg, flags=norm_kind */ \
    X(MOVE_FLT)                             /* dst=vreg, src1=src_vreg, flags=is_f32 */ \
    X(LOAD_FRAME_INT)                       /* dst=vreg, src2=int32 frame_off, flags=norm_kind */ \
    X(LOAD_FRAME_FLT)                       /* dst=vreg, src2=int32 frame_off, flags=is_f32 */ \
    X(STORE_FRAME_INT)                      /* src1=val_vreg, src2=int32 frame_off, flags=norm_kind, aux=exact_width(0=store64) */ \
    X(STORE_FRAME_FLT)                      /* src1=val_vreg, src2=int32 frame_off, flags=is_f32 */ \
    /* globals (pre-validated scalar width; gbase read dynamically from ctx) */ \
    X(LOAD_GLOBAL_INT)                      /* dst=vreg, src2=addend, flags=norm_kind, aux=width */ \
    X(LOAD_GLOBAL_FLT)                      /* dst=vreg, src2=addend, flags=is_f32 */ \
    X(STORE_GLOBAL_INT)                     /* src1=val_vreg, src2=addend, flags=norm_kind, aux=width */ \
    X(STORE_GLOBAL_FLT)                     /* src1=val_vreg, src2=addend, flags=is_f32 */ \
    /* integer ALU: reg-reg (dst, src1, src2=vreg, flags=norm_kind) */ \
    X(ADD_RR) X(SUB_RR) X(MUL_RR) \
    X(AND_RR) X(OR_RR) X(XOR_RR) \
    X(SHL_RR) X(SHR_RR)                     /* flags bit 7 = is_unsigned */ \
    /* integer ALU: reg-imm32 (dst, src1, src2=int32 imm, flags=norm_kind) */ \
    X(ADD_RI) X(SUB_RI) X(MUL_RI) \
    X(AND_RI) X(OR_RI) X(XOR_RI) \
    X(SHL_RI) X(SHR_RI)                     /* flags bit 7 = is_unsigned */ \
    /* integer div/mod (exact div-by-zero & MIN_w/-1 checks; aux=bits) */ \
    X(DIV_RR) X(MOD_RR) \
    X(DIV_RI) X(MOD_RI) \
    /* unary integer */ \
    X(NEG_I)                                /* dst, src1, flags=norm_kind */ \
    X(NOT_B)                                /* dst, src1, flags=norm_kind */ \
    X(BITNOT_I)                             /* dst, src1, flags=norm_kind */ \
    /* float ALU (flags bit 0 = is_f32) */ \
    X(FADD_RR) X(FSUB_RR) X(FMUL_RR) X(FDIV_RR) X(FMOD_RR) \
    X(FADD_RI) X(FSUB_RI) X(FMUL_RI) X(FDIV_RI) X(FMOD_RI)/* src2=const_f64_idx */ \
    /* compare -> bool (flags = cmp(0..5) | (is_unsigned<<3)) */ \
    X(CMP_RR)                               /* dst, src1, src2=vreg */ \
    X(CMP_RI)                               /* dst, src1, src2=int32 imm */ \
    X(FCMP_RR)                              /* dst, src1, src2=vreg */ \
    X(FCMP_RI)                              /* dst, src1, src2=const_f64_idx */ \
    /* logical (eager ThinIR ops) */ \
    X(LAND) X(LOR)                          /* dst, src1, src2, flags=norm_kind */ \
    /* guards */ \
    X(BUDGET_CHECK)                         /* src1=cost (>0, <= INT32_MAX) */ \
    X(BUDGET_JMP)                           /* src1=cost (>0, <= INT32_MAX), dst=target_pc */ \
    X(BOUNDS_CHECK_RR)                      /* src1=idx_vreg, src2=len_vreg, flags=range_check */ \
    X(BOUNDS_CHECK_RI)                      /* src1=idx_vreg, src2=int32 len, flags=range_check */ \
    /* superinstructions (100% semantically identical; only fused when temp VRegs are dead & single-use) */ \
    X(INC_FRAME_I64)                        /* *(i64*)(fb + int32(src1)) = *(i64*)(fb + int32(dst)) + int32(src2) */ \
    X(ADD_FF_I64)                           /* *(i64*)(fb + int32(dst))  = *(i64*)(fb + int32(src1)) + *(i64*)(fb + int32(src2)) */ \
    X(SUB_FF_I64)                           /* *(i64*)(fb + int32(dst))  = *(i64*)(fb + int32(src1)) - *(i64*)(fb + int32(src2)) */ \
    X(MUL_FF_I64)                           /* *(i64*)(fb + int32(dst))  = *(i64*)(fb + int32(src1)) * *(i64*)(fb + int32(src2)) */ \
    X(CMP_BR_RR)                            /* if (cmp(reg[src1], reg[src2])) goto dst; else goto pc+1 (flags = cmp | unsigned<<3) */ \
    X(CMP_BR_RI)                            /* if (cmp(reg[src1], int32(src2))) goto dst; else goto pc+1 */ \
    X(CMP_FF_BR)                            /* if (cmp(*(i64*)(fb+int32(src1)), *(i64*)(fb+int32(src2)))) goto dst; else goto pc+1 */ \
    X(CMP_FI_BR)                            /* if (cmp(*(i64*)(fb+int32(src1)), int32(src2))) goto dst; else goto pc+1 */ \
    /* terminators */ \
    X(JMP)                                  /* dst=target_pc */ \
    X(BR)                                   /* src1=cond_vreg, dst=true_pc, src2=false_pc */ \
    X(RET_VOID) \
    X(RET_INT)                              /* src1=ret_vreg, flags=norm_kind */ \
    X(RET_FLT)                              /* src1=ret_vreg */ \
    X(TERM_TRAP)                            /* dst=orig_block */

enum BcOp : uint8_t {
#define EMBER_BC_ENUM(n) OP_##n,
    EMBER_BC_OPS(EMBER_BC_ENUM)
#undef EMBER_BC_ENUM
    OP_COUNT
};

struct BcInstr {
    uint8_t op = OP_FALLBACK;
    uint8_t flags = 0;
    uint16_t aux = 0;
    uint32_t dst = 0;
    uint32_t src1 = 0;
    uint32_t src2 = 0;
};
static_assert(sizeof(BcInstr) == 16, "BcInstr must be 16 bytes");

// Cold parallel source mapping for exact trap location & caller attribution.
constexpr uint32_t kSrcTerm = 0xFFFFFFFFu;
struct BcSrc {
    uint32_t block = 0;
    uint32_t instr = 0; // kSrcTerm for block terminators
};

struct BcFunction {
    std::vector<BcInstr> code;
    std::vector<BcSrc> src_map;
    std::vector<uint32_t> block_pc;
    std::vector<int64_t> const_i64;
    std::vector<double> const_f64;
    std::vector<const Type*> type_pool;
};

// ─── pre-decoder helpers ───

inline bool fits_i32(int64_t v) {
    return v >= INT32_MIN && v <= INT32_MAX;
}

inline bool frame_slot_ok(int32_t frame_size, int32_t off, int64_t len) {
    return len >= 0 && int64_t(off) >= -int64_t(frame_size) &&
           int64_t(off) + len <= 0;
}

inline bool is_gc_root_in_fn(const ThinFunction& thf, int32_t off) {
    for (int32_t o : thf.frame.gc_ptr_frame_offs)
        if (o == off) return true;
    return false;
}

inline bool is_i64_unnorm(const Type* t) {
    return classify_norm(t) == NORM_NONE &&
           (!t || (!t->is_float() && !t->is_slice && !t->is_lambda));
}

inline int int_bits_bc(const Type* t) {
    if (!t) return 64;
    switch (t->prim) {
    case Prim::Bool: case Prim::I8: case Prim::U8: return 8;
    case Prim::I16: case Prim::U16: return 16;
    case Prim::I32: case Prim::U32: return 32;
    default: return 64;
    }
}

// Invert integer comparison predicate (exact for all integers; never used for float!).
// 0=Eq, 1=Neq, 2=Lt, 3=Le, 4=Gt, 5=Ge
inline uint8_t invert_int_cmp(uint8_t pred) {
    switch (pred) {
    case 0: return 1; // Eq  -> Neq
    case 1: return 0; // Neq -> Eq
    case 2: return 5; // Lt  -> Ge
    case 3: return 4; // Le  -> Gt
    case 4: return 3; // Gt  -> Le
    case 5: return 2; // Ge  -> Lt
    default: return pred;
    }
}

// Does the instruction use a place of the frame below `limit` (see "Homes" in predecode_function)? For an operation that only makes a value,
// meta.frame_off is the home of its own result and no place; that is also so for a load THROUGH an address (LoadFrame with src1), and in a store
// through an address it is a distance from that address. Every operation that is not named here counts with all its offsets.
inline bool addresses_below(const ThinInstr& in, int32_t limit) {
    for (int32_t ao : in.arg_frame_offs)
        if (ao < limit) return true;
    const ThinMeta& m = in.meta;
    switch (in.op) {
    case ThinOp::ConstInt: case ThinOp::ConstFloat: case ThinOp::ConstBool: case ThinOp::Move: case ThinOp::LoadGlobal: case ThinOp::StoreGlobal:
    case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul: case ThinOp::Div: case ThinOp::Mod:
    case ThinOp::And: case ThinOp::Or: case ThinOp::Xor: case ThinOp::Shl: case ThinOp::Shr:
    case ThinOp::Neg: case ThinOp::Not: case ThinOp::BitNot:
    case ThinOp::FAdd: case ThinOp::FSub: case ThinOp::FMul: case ThinOp::FDiv: case ThinOp::FMod:
    case ThinOp::Cmp: case ThinOp::LAnd: case ThinOp::LOr: case ThinOp::Cast:
    case ThinOp::CallNative: case ThinOp::CallScript: case ThinOp::CallIndirect: case ThinOp::CallCrossModule:
    case ThinOp::StoreAddr:
        return false;
    case ThinOp::LoadFrame:
        return in.src1 == 0 && m.frame_off < limit;
    case ThinOp::StoreFrame:
        return in.src2 == 0 && m.frame_off < limit;
    case ThinOp::IndexAddr:
        return in.src1 == 0 && m.base_kind != AbsFixup::GlobalsBase && m.frame_off < limit;
    default:
        return m.frame_off < limit || m.field_off < limit || m.data_temp_off < limit || int64_t(m.frame_off) + m.field_off < limit;
    }
}

inline BcFunction predecode_function(const ThinFunction& thf, uint32_t nv, bool use_gc_env) {
    BcFunction bc;
    const size_t n_blocks = thf.blocks.size();
    bc.block_pc.assign(n_blocks, 0);
    if (n_blocks == 0) {
        bc.code.push_back(BcInstr{OP_RET_VOID, 0, 0, 0, 0, 0});
        bc.src_map.push_back(BcSrc{0, kSrcTerm});
        // Fuse OP_BUDGET_CHECK + OP_JMP -> OP_BUDGET_JMP (keeps exact BudgetCheck src_map).
    for (size_t i = 0; i + 1 < bc.code.size(); ++i) {
        if (bc.code[i].op == OP_BUDGET_CHECK && bc.code[i + 1].op == OP_JMP) {
            bc.code[i].op = OP_BUDGET_JMP;
            bc.code[i].dst = bc.code[i + 1].dst;
        }
    }
    // Fold OP_JMP targeting OP_BUDGET_JMP directly into OP_BUDGET_JMP (saves 1 dispatch per loop back-edge).
    for (size_t i = 0; i < bc.code.size(); ++i) {
        if (bc.code[i].op == OP_JMP) {
            const uint32_t tgt = bc.code[i].dst;
            if (tgt < bc.code.size() && bc.code[tgt].op == OP_BUDGET_JMP) {
                bc.code[i] = bc.code[tgt];
                bc.src_map[i] = bc.src_map[tgt];
            }
        }
    }

    return bc;
    }

    const int32_t fs = thf.frame.frame_size;

    // Pass 1: compute VReg use counts and identify VRegs whose Type* pointer is queried.
    std::vector<uint32_t> use_count(nv, 0);
    std::vector<uint8_t> needs_type(nv, 0);
    auto bump_use = [&](VReg v) { if (v != 0 && v < nv) ++use_count[v]; };
    auto mark_type = [&](VReg v) { if (v != 0 && v < nv) needs_type[v] = 1; };

    for (const ThinBlock& blk : thf.blocks) {
        for (const ThinInstr& in : blk.instrs) {
            bump_use(in.src1);
            bump_use(in.src2);
            for (size_t ai = 0; ai < in.args.size(); ++ai) {
                VReg a = in.args[ai];
                bump_use(a);
                const Type* aty = (ai < in.arg_types.size()) ? in.arg_types[ai] : nullptr;
                if (!aty || aty->is_slice || aty->is_lambda) bump_use(a + 1);
            }
            switch (in.op) {
            case ThinOp::Cast:
            case ThinOp::CallIndirect:
            case ThinOp::IndexAddr:
                mark_type(in.src1);
                break;
            case ThinOp::Move:
            case ThinOp::StoreFrame:
            case ThinOp::StoreAddr:
            case ThinOp::StoreGlobal:
                if (!in.meta.type) mark_type(in.src1);
                break;
            default:
                break;
            }
            // Conservatively account for slice pair reads on v+1 only when the op
            // can actually treat src1 as a slice/lambda pair.
            const Type* ty = in.meta.type;
            if ((!ty || ty->is_slice || ty->is_lambda) &&
                in.src1 != 0 &&
                (in.op == ThinOp::StoreFrame || in.op == ThinOp::StoreAddr ||
                 in.op == ThinOp::StoreGlobal || in.op == ThinOp::Move ||
                 in.op == ThinOp::StructLitInit || in.op == ThinOp::ArrayLitInit ||
                 in.op == ThinOp::IndexAddr)) {
                bump_use(in.src1 + 1);
            }
        }
        bump_use(blk.term.cond);
        bump_use(blk.term.ret);
        if (blk.term.ret != 0 && thf.ret_type &&
            (thf.ret_type->is_slice || thf.ret_type->is_lambda)) {
            bump_use(blk.term.ret + 1);
        }
    }

    // Reserve roughly 1 BcInstr per ThinInstr + 1 per block.
    size_t est = n_blocks;
    for (const ThinBlock& b : thf.blocks) est += b.instrs.size();
    bc.code.reserve(est);
    bc.src_map.reserve(est);

    auto add_i64 = [&](int64_t v) -> uint32_t {
        uint32_t idx = uint32_t(bc.const_i64.size());
        bc.const_i64.push_back(v);
        return idx;
    };
    auto add_f64 = [&](double v) -> uint32_t {
        uint32_t idx = uint32_t(bc.const_f64.size());
        bc.const_f64.push_back(v);
        return idx;
    };
    auto add_type = [&](const Type* t) -> uint32_t {
        uint32_t idx = uint32_t(bc.type_pool.size());
        bc.type_pool.push_back(t);
        return idx;
    };

    auto emit = [&](BcInstr ins, uint32_t bi, uint32_t ii) -> uint32_t {
        uint32_t pc = uint32_t(bc.code.size());
        bc.code.push_back(ins);
        bc.src_map.push_back(BcSrc{bi, ii});
        return pc;
    };
    auto emit_type_sync = [&](VReg dst, const Type* ty, uint32_t bi, uint32_t ii) {
        if (dst != 0 && dst < nv && needs_type[dst]) {
            emit(BcInstr{OP_SET_TYPE, 0, 0, dst, add_type(ty), 0}, bi, ii);
        }
    };
    auto emit_fallback = [&](uint32_t bi, uint32_t ii) {
        emit(BcInstr{OP_FALLBACK, 0, 0, bi, ii, 0}, bi, ii);
    };

    // Homes: when thin_lower records frame.spill_base > 0, every offset strictly below -spill_base is the home of one register (where the
    // machine code keeps it) and no place a local, parameter, aggregate or argument uses, so a value need not be written there: it stays in
    // the register table. Hand-made IR (tests/backend_conf/synthetic/home_alias) can address a home as a place all the same: one such access
    // anywhere in the function and every register of it keeps its home.
    const int32_t spill_base = thf.frame.spill_base;
    bool any_explicit_spill_ref = false;
    if (spill_base > 0) {
        for (const auto& p : thf.frame.params) any_explicit_spill_ref |= p.off < -spill_base;
        any_explicit_spill_ref |= thf.frame.struct_ret_ptr_offset < -spill_base;
        for (const auto& blk : thf.blocks) {
            if (any_explicit_spill_ref) break;
            for (const auto& in : blk.instrs)
                if (addresses_below(in, -spill_base)) { any_explicit_spill_ref = true; break; }
        }
    }
    auto can_unhome_dst = [&](const ThinInstr& in) -> bool {
        if (in.dst == 0) return false;
        const int32_t off = in.meta.frame_off;
        if (off == 0) return true;
        if (spill_base <= 0 || any_explicit_spill_ref) return false;
        if (off >= -spill_base) return false;
        if (!frame_slot_ok(fs, off, 8)) return false;
        if (use_gc_env && is_gc_root_in_fn(thf, off)) return false;
        return true;
    };

    // Pending block-index fixups for jump/branch targets.
    struct Fixup { uint32_t pc; uint32_t target_blk; bool in_src2; };
    std::vector<Fixup> fixups;
    fixups.reserve(n_blocks * 2);

    // Helper predicates for superinstruction fusion.
    auto is_plain_ld_i64 = [&](const ThinInstr& in) -> bool {
        return in.op == ThinOp::LoadFrame && in.src1 == 0 && in.dst != 0 &&
               is_i64_unnorm(in.meta.type) &&
               !(use_gc_env && in.meta.frame_off != 0 && is_gc_root_in_fn(thf, in.meta.frame_off)) &&
               frame_slot_ok(fs, in.meta.frame_off, 8) &&
               !needs_type[in.dst];
    };
    auto is_plain_st_i64 = [&](const ThinInstr& in) -> bool {
        return in.op == ThinOp::StoreFrame && in.src2 == 0 && in.src1 != 0 &&
               in.meta.field_off == 0 && in.meta.type &&
               is_i64_unnorm(in.meta.type) &&
               frame_slot_ok(fs, in.meta.frame_off, 8);
    };
    auto is_const_i32_unnorm = [&](const ThinInstr& in) -> bool {
        return in.op == ThinOp::ConstInt && in.dst != 0 && can_unhome_dst(in) &&
               is_i64_unnorm(in.meta.type) && fits_i32(in.imm.i) && !needs_type[in.dst];
    };

    for (uint32_t bi = 0; bi < n_blocks; ++bi) {
        const ThinBlock& blk = thf.blocks[bi];
        bc.block_pc[bi] = uint32_t(bc.code.size());
        const size_t n_in = blk.instrs.size();
        bool term_emitted = false;

        for (size_t ii = 0; ii < n_in; ++ii) {
            const ThinInstr& in = blk.instrs[ii];

            // ── Superinstruction: LoadFrame(a) + ConstInt(imm32) + Add/Sub(a, c) + StoreFrame(dst) ──
            if (ii + 3 < n_in && is_plain_ld_i64(in)) {
                const ThinInstr& i1 = blk.instrs[ii + 1];
                const ThinInstr& i2 = blk.instrs[ii + 2];
                const ThinInstr& i3 = blk.instrs[ii + 3];
                if (is_const_i32_unnorm(i1) && i1.dst != in.dst &&
                    (i2.op == ThinOp::Add || i2.op == ThinOp::Sub) &&
                    i2.src1 == in.dst && i2.src2 == i1.dst && i2.dst != 0 &&
                    can_unhome_dst(i2) && is_i64_unnorm(i2.meta.type) && !needs_type[i2.dst] &&
                    use_count[in.dst] == 1 && use_count[i1.dst] == 1 && use_count[i2.dst] == 1 &&
                    is_plain_st_i64(i3) && i3.src1 == i2.dst) {
                    const int64_t delta = (i2.op == ThinOp::Add) ? i1.imm.i : -i1.imm.i;
                    if (fits_i32(delta)) {
                        emit(BcInstr{OP_INC_FRAME_I64, 0, 0,
                                     uint32_t(in.meta.frame_off),
                                     uint32_t(i3.meta.frame_off),
                                     uint32_t(int32_t(delta))},
                             bi, uint32_t(ii));
                        ii += 3;
                        continue;
                    }
                }
            }

            // ── Superinstruction: LoadFrame(a) + AddImm(a, imm32) + StoreFrame(dst) ──
            if (ii + 2 < n_in && is_plain_ld_i64(in)) {
                const ThinInstr& i1 = blk.instrs[ii + 1];
                const ThinInstr& i2 = blk.instrs[ii + 2];
                if ((i1.op == ThinOp::Add || i1.op == ThinOp::Sub) &&
                    i1.src2 == 0 && i1.src1 == in.dst && i1.dst != 0 &&
                    can_unhome_dst(i1) &&
                    is_i64_unnorm(i1.meta.type) && !needs_type[i1.dst] &&
                    use_count[in.dst] == 1 && use_count[i1.dst] == 1 &&
                    is_plain_st_i64(i2) && i2.src1 == i1.dst) {
                    const int64_t delta = (i1.op == ThinOp::Add) ? i1.imm.i : -i1.imm.i;
                    if ((i1.op == ThinOp::Add || i1.imm.i != INT64_MIN) && fits_i32(delta)) {
                        emit(BcInstr{OP_INC_FRAME_I64, 0, 0,
                                     uint32_t(in.meta.frame_off),
                                     uint32_t(i2.meta.frame_off),
                                     uint32_t(int32_t(delta))},
                             bi, uint32_t(ii));
                        ii += 2;
                        continue;
                    }
                }
            }

            // ── Superinstruction: LoadFrame(a) + LoadFrame(b) + Add/Sub/Mul + StoreFrame(dst) ──
            if (ii + 3 < n_in && is_plain_ld_i64(in)) {
                const ThinInstr& i1 = blk.instrs[ii + 1];
                const ThinInstr& i2 = blk.instrs[ii + 2];
                const ThinInstr& i3 = blk.instrs[ii + 3];
                if (is_plain_ld_i64(i1) && i1.dst != in.dst &&
                    (i2.op == ThinOp::Add || i2.op == ThinOp::Sub || i2.op == ThinOp::Mul) &&
                    i2.dst != 0 && can_unhome_dst(i2) &&
                    i2.src1 == in.dst && i2.src2 == i1.dst &&
                    is_i64_unnorm(i2.meta.type) && !needs_type[i2.dst] &&
                    use_count[in.dst] == 1 && use_count[i1.dst] == 1 && use_count[i2.dst] == 1 &&
                    is_plain_st_i64(i3) && i3.src1 == i2.dst) {
                    uint8_t fop = (i2.op == ThinOp::Add) ? OP_ADD_FF_I64
                                : (i2.op == ThinOp::Sub) ? OP_SUB_FF_I64
                                                         : OP_MUL_FF_I64;
                    emit(BcInstr{fop, 0, 0,
                                 uint32_t(i3.meta.frame_off),
                                 uint32_t(in.meta.frame_off),
                                 uint32_t(i1.meta.frame_off)},
                         bi, uint32_t(ii));
                    ii += 3;
                    continue;
                }
            }

            // ── Superinstruction (while-header lowered shape):
            //    LoadFrame(a) + ConstInt(imm32) + Cmp(a, c, pred) + ConstInt(0) + Cmp(t, z, Eq) + Branch ──
            if (ii + 5 == n_in && blk.term.kind == TermKind::Branch && is_plain_ld_i64(in)) {
                const ThinInstr& i1 = blk.instrs[ii + 1];
                const ThinInstr& i2 = blk.instrs[ii + 2];
                const ThinInstr& i3 = blk.instrs[ii + 3];
                const ThinInstr& i4 = blk.instrs[ii + 4];
                const ThinTerm& tm = blk.term;
                const bool flt2 = (i2.meta.is_f32 != 0) || (i2.meta.type && i2.meta.type->is_float());
                const bool flt4 = (i4.meta.is_f32 != 0) || (i4.meta.type && i4.meta.type->is_float());
                if (is_const_i32_unnorm(i1) && i1.dst != in.dst &&
                    i2.op == ThinOp::Cmp && !flt2 && i2.meta.cmp <= 5 &&
                    i2.dst != 0 && can_unhome_dst(i2) &&
                    i2.src1 == in.dst && i2.src2 == i1.dst &&
                    i3.op == ThinOp::ConstInt && i3.imm.i == 0 && i3.dst != 0 &&
                    can_unhome_dst(i3) && i3.dst != i2.dst &&
                    i4.op == ThinOp::Cmp && !flt4 && i4.meta.cmp == 0 &&
                    i4.dst != 0 && can_unhome_dst(i4) &&
                    i4.src1 == i2.dst && i4.src2 == i3.dst &&
                    use_count[in.dst] == 1 && use_count[i1.dst] == 1 &&
                    use_count[i2.dst] == 1 && use_count[i3.dst] == 1 &&
                    tm.cond == i4.dst && use_count[i4.dst] == 1 &&
                    tm.target < n_blocks && tm.false_target < n_blocks &&
                    (tm.target == bi + 1 || tm.false_target == bi + 1)) {
                    // i4 is (i2 == 0), so tm.target is taken when !i2, tm.false_target when i2.
                    const uint32_t true_blk = tm.false_target;
                    const uint32_t false_blk = tm.target;
                    const uint8_t pred = (false_blk == bi + 1) ? i2.meta.cmp : invert_int_cmp(i2.meta.cmp);
                    const uint32_t jump_blk = (false_blk == bi + 1) ? true_blk : false_blk;
                    const uint8_t fl = uint8_t(pred | ((i2.meta.is_unsigned ? 1 : 0) << 3));
                    uint32_t pc = emit(BcInstr{OP_CMP_FI_BR, fl, 0,
                                               0,
                                               uint32_t(in.meta.frame_off),
                                               uint32_t(int32_t(i1.imm.i))},
                                       bi, uint32_t(ii + 2));
                    fixups.push_back(Fixup{pc, jump_blk, false});
                    term_emitted = true;
                    break;
                }
            }

            // ── Superinstruction (while-header lowered shape, two locals):
            //    LoadFrame(a) + LoadFrame(b) + Cmp(a, b, pred) + ConstInt(0) + Cmp(t, z, Eq) + Branch ──
            if (ii + 5 == n_in && blk.term.kind == TermKind::Branch && is_plain_ld_i64(in)) {
                const ThinInstr& i1 = blk.instrs[ii + 1];
                const ThinInstr& i2 = blk.instrs[ii + 2];
                const ThinInstr& i3 = blk.instrs[ii + 3];
                const ThinInstr& i4 = blk.instrs[ii + 4];
                const ThinTerm& tm = blk.term;
                const bool flt2 = (i2.meta.is_f32 != 0) || (i2.meta.type && i2.meta.type->is_float());
                const bool flt4 = (i4.meta.is_f32 != 0) || (i4.meta.type && i4.meta.type->is_float());
                if (is_plain_ld_i64(i1) && i1.dst != in.dst &&
                    i2.op == ThinOp::Cmp && !flt2 && i2.meta.cmp <= 5 &&
                    i2.dst != 0 && can_unhome_dst(i2) &&
                    i2.src1 == in.dst && i2.src2 == i1.dst &&
                    i3.op == ThinOp::ConstInt && i3.imm.i == 0 && i3.dst != 0 &&
                    can_unhome_dst(i3) && i3.dst != i2.dst &&
                    i4.op == ThinOp::Cmp && !flt4 && i4.meta.cmp == 0 &&
                    i4.dst != 0 && can_unhome_dst(i4) &&
                    i4.src1 == i2.dst && i4.src2 == i3.dst &&
                    use_count[in.dst] == 1 && use_count[i1.dst] == 1 &&
                    use_count[i2.dst] == 1 && use_count[i3.dst] == 1 &&
                    tm.cond == i4.dst && use_count[i4.dst] == 1 &&
                    tm.target < n_blocks && tm.false_target < n_blocks &&
                    (tm.target == bi + 1 || tm.false_target == bi + 1)) {
                    const uint32_t true_blk = tm.false_target;
                    const uint32_t false_blk = tm.target;
                    const uint8_t pred = (false_blk == bi + 1) ? i2.meta.cmp : invert_int_cmp(i2.meta.cmp);
                    const uint32_t jump_blk = (false_blk == bi + 1) ? true_blk : false_blk;
                    const uint8_t fl = uint8_t(pred | ((i2.meta.is_unsigned ? 1 : 0) << 3));
                    uint32_t pc = emit(BcInstr{OP_CMP_FF_BR, fl, 0,
                                               0,
                                               uint32_t(in.meta.frame_off),
                                               uint32_t(i1.meta.frame_off)},
                                       bi, uint32_t(ii + 2));
                    fixups.push_back(Fixup{pc, jump_blk, false});
                    term_emitted = true;
                    break;
                }
            }

            // ── Superinstruction: LoadFrame(a) + LoadFrame(b) + Cmp(int) + Branch ──
            if (ii + 3 == n_in && blk.term.kind == TermKind::Branch &&
                is_plain_ld_i64(in)) {
                const ThinInstr& i1 = blk.instrs[ii + 1];
                const ThinInstr& i2 = blk.instrs[ii + 2];
                const ThinTerm& tm = blk.term;
                const bool is_flt = (i2.meta.is_f32 != 0) || (i2.meta.type && i2.meta.type->is_float());
                if (is_plain_ld_i64(i1) && i1.dst != in.dst &&
                    i2.op == ThinOp::Cmp && !is_flt && i2.meta.cmp <= 5 &&
                    i2.dst != 0 && can_unhome_dst(i2) && i2.src1 == in.dst && i2.src2 == i1.dst &&
                    use_count[in.dst] == 1 && use_count[i1.dst] == 1 &&
                    tm.cond == i2.dst && use_count[i2.dst] == 1 &&
                    tm.target < n_blocks && tm.false_target < n_blocks &&
                    (tm.false_target == bi + 1 || tm.target == bi + 1)) {
                    const uint8_t pred = (tm.false_target == bi + 1) ? i2.meta.cmp : invert_int_cmp(i2.meta.cmp);
                    const uint32_t jump_blk = (tm.false_target == bi + 1) ? tm.target : tm.false_target;
                    const uint8_t fl = uint8_t(pred | ((i2.meta.is_unsigned ? 1 : 0) << 3));
                    uint32_t pc = emit(BcInstr{OP_CMP_FF_BR, fl, 0,
                                               0,
                                               uint32_t(in.meta.frame_off),
                                               uint32_t(i1.meta.frame_off)},
                                       bi, uint32_t(ii + 2));
                    fixups.push_back(Fixup{pc, jump_blk, false});
                    ii = n_in; // consumed terminator too
                    term_emitted = true;
                    break;
                }
            }

            // ── Superinstruction: LoadFrame(a) + CmpImm(int) + Branch ──
            if (ii + 2 == n_in && blk.term.kind == TermKind::Branch &&
                is_plain_ld_i64(in)) {
                const ThinInstr& i1 = blk.instrs[ii + 1];
                const ThinTerm& tm = blk.term;
                const bool is_flt = (i1.meta.is_f32 != 0) || (i1.meta.type && i1.meta.type->is_float());
                if (i1.op == ThinOp::Cmp && !is_flt && i1.meta.cmp <= 5 &&
                    i1.dst != 0 && can_unhome_dst(i1) && i1.src1 == in.dst && i1.src2 == 0 && fits_i32(i1.imm.i) &&
                    use_count[in.dst] == 1 &&
                    tm.cond == i1.dst && use_count[i1.dst] == 1 &&
                    tm.target < n_blocks && tm.false_target < n_blocks &&
                    (tm.false_target == bi + 1 || tm.target == bi + 1)) {
                    const uint8_t pred = (tm.false_target == bi + 1) ? i1.meta.cmp : invert_int_cmp(i1.meta.cmp);
                    const uint32_t jump_blk = (tm.false_target == bi + 1) ? tm.target : tm.false_target;
                    const uint8_t fl = uint8_t(pred | ((i1.meta.is_unsigned ? 1 : 0) << 3));
                    uint32_t pc = emit(BcInstr{OP_CMP_FI_BR, fl, 0,
                                               0,
                                               uint32_t(in.meta.frame_off),
                                               uint32_t(int32_t(i1.imm.i))},
                                       bi, uint32_t(ii + 1));
                    fixups.push_back(Fixup{pc, jump_blk, false});
                    ii = n_in;
                    term_emitted = true;
                    break;
                }
            }

            // ── Superinstruction: ConstInt(imm32) + int ALU(a, c) -> OP_*_RI ──
            if (ii + 1 < n_in && is_const_i32_unnorm(in) && use_count[in.dst] == 1) {
                const ThinInstr& i1 = blk.instrs[ii + 1];
                if (i1.src2 == in.dst && i1.src1 != in.dst && i1.dst != 0 && can_unhome_dst(i1)) {
                    uint8_t ri = 0;
                    switch (i1.op) {
                    case ThinOp::Add: ri = OP_ADD_RI; break;
                    case ThinOp::Sub: ri = OP_SUB_RI; break;
                    case ThinOp::Mul: ri = OP_MUL_RI; break;
                    case ThinOp::And: ri = OP_AND_RI; break;
                    case ThinOp::Or:  ri = OP_OR_RI;  break;
                    case ThinOp::Xor: ri = OP_XOR_RI; break;
                    case ThinOp::Shl: ri = OP_SHL_RI; break;
                    case ThinOp::Shr: ri = OP_SHR_RI; break;
                    default: break;
                    }
                    if (ri != 0) {
                        const uint8_t nk = classify_norm(i1.meta.type);
                        const uint8_t uflag = (i1.op == ThinOp::Shr && i1.meta.is_unsigned) ? 0x80u : 0u;
                        emit(BcInstr{ri, uint8_t(nk | uflag), 0, i1.dst, i1.src1, uint32_t(int32_t(in.imm.i))},
                             bi, uint32_t(ii + 1));
                        emit_type_sync(i1.dst, i1.meta.type, bi, uint32_t(ii + 1));
                        ++ii;
                        continue;
                    }
                    const bool flt1 = (i1.meta.is_f32 != 0) || (i1.meta.type && i1.meta.type->is_float());
                    if (i1.op == ThinOp::Cmp && !flt1 && i1.meta.cmp <= 5) {
                        const Type* resty = i1.meta.type ? i1.meta.type : &type_bool();
                        const uint8_t nk = classify_norm(resty);
                        const uint8_t fl = uint8_t(i1.meta.cmp | ((i1.meta.is_unsigned ? 1 : 0) << 3) | (nk << 4));
                        emit(BcInstr{OP_CMP_RI, fl, 0, i1.dst, i1.src1, uint32_t(int32_t(in.imm.i))},
                             bi, uint32_t(ii + 1));
                        emit_type_sync(i1.dst, resty, bi, uint32_t(ii + 1));
                        ++ii;
                        continue;
                    }
                }
            }

            // ── Superinstruction: Cmp(int) + Branch ──
            if (ii + 1 == n_in && blk.term.kind == TermKind::Branch &&
                in.op == ThinOp::Cmp && in.dst != 0 && can_unhome_dst(in) && in.meta.cmp <= 5) {
                const bool is_flt = (in.meta.is_f32 != 0) || (in.meta.type && in.meta.type->is_float());
                const ThinTerm& tm = blk.term;
                if (!is_flt && tm.cond == in.dst && use_count[in.dst] == 1 &&
                    tm.target < n_blocks && tm.false_target < n_blocks &&
                    (tm.false_target == bi + 1 || tm.target == bi + 1)) {
                    const uint8_t pred = (tm.false_target == bi + 1) ? in.meta.cmp : invert_int_cmp(in.meta.cmp);
                    const uint32_t jump_blk = (tm.false_target == bi + 1) ? tm.target : tm.false_target;
                    const uint8_t fl = uint8_t(pred | ((in.meta.is_unsigned ? 1 : 0) << 3));
                    if (in.src2 != 0) {
                        uint32_t pc = emit(BcInstr{OP_CMP_BR_RR, fl, 0, 0, in.src1, in.src2},
                                           bi, uint32_t(ii));
                        fixups.push_back(Fixup{pc, jump_blk, false});
                        term_emitted = true;
                        break;
                    } else if (fits_i32(in.imm.i)) {
                        uint32_t pc = emit(BcInstr{OP_CMP_BR_RI, fl, 0, 0, in.src1, uint32_t(int32_t(in.imm.i))},
                                           bi, uint32_t(ii));
                        fixups.push_back(Fixup{pc, jump_blk, false});
                        term_emitted = true;
                        break;
                    }
                }
            }

            // ── Single-instruction decode ──
            const uint32_t uii = uint32_t(ii);
            switch (in.op) {
            case ThinOp::ConstInt:
                if (can_unhome_dst(in)) {
                    const uint8_t nk = classify_norm(in.meta.type);
                    const int64_t val = apply_norm(in.imm.i, nk);
                    if (fits_i32(val)) {
                        emit(BcInstr{OP_CONST_INT_IMM32, nk, 0, in.dst, uint32_t(int32_t(val)), 0}, bi, uii);
                    } else {
                        emit(BcInstr{OP_CONST_INT_POOL, nk, 0, in.dst, add_i64(val), 0}, bi, uii);
                    }
                    emit_type_sync(in.dst, in.meta.type, bi, uii);
                } else {
                    emit_fallback(bi, uii);
                }
                break;

            case ThinOp::ConstBool:
                if (can_unhome_dst(in)) {
                    const uint8_t nk = classify_norm(in.meta.type);
                    emit(BcInstr{OP_CONST_BOOL, nk, 0, in.dst, in.imm.i ? 1u : 0u, 0}, bi, uii);
                    emit_type_sync(in.dst, in.meta.type, bi, uii);
                } else {
                    emit_fallback(bi, uii);
                }
                break;

            case ThinOp::ConstFloat:
                if (can_unhome_dst(in)) {
                    const bool is_f32 = (in.meta.is_f32 != 0) || (in.meta.type && in.meta.type->prim == Prim::F32);
                    const double v = is_f32 ? double(float(in.imm.f)) : in.imm.f;
                    emit(BcInstr{OP_CONST_FLOAT, uint8_t(is_f32 ? 1 : 0), 0, in.dst, add_f64(v), 0}, bi, uii);
                    emit_type_sync(in.dst, in.meta.type, bi, uii);
                } else {
                    emit_fallback(bi, uii);
                }
                break;

            case ThinOp::Move:
                if (can_unhome_dst(in) && in.meta.type &&
                    !in.meta.type->is_slice && !in.meta.type->is_lambda) {
                    if (in.meta.type->is_float()) {
                        const uint8_t is_f32 = (in.meta.type->prim == Prim::F32) ? 1 : 0;
                        emit(BcInstr{OP_MOVE_FLT, is_f32, 0, in.dst, in.src1, 0}, bi, uii);
                    } else {
                        emit(BcInstr{OP_MOVE_INT, classify_norm(in.meta.type), 0, in.dst, in.src1, 0}, bi, uii);
                    }
                    emit_type_sync(in.dst, in.meta.type, bi, uii);
                } else {
                    emit_fallback(bi, uii);
                }
                break;

            case ThinOp::LoadFrame: {
                const Type* ty = in.meta.type;
                if (in.src1 == 0 && in.dst != 0 && !(ty && (ty->is_slice || ty->is_lambda))) {
                    if (ty && ty->is_float()) {
                        const bool is_f32 = (ty->prim == Prim::F32);
                        const int32_t w = is_f32 ? 4 : 8;
                        if (frame_slot_ok(fs, in.meta.frame_off, w)) {
                            emit(BcInstr{OP_LOAD_FRAME_FLT, uint8_t(is_f32 ? 1 : 0), 0,
                                         in.dst, 0, uint32_t(in.meta.frame_off)}, bi, uii);
                            emit_type_sync(in.dst, ty, bi, uii);
                            break;
                        }
                    } else {
                        const bool rooted = use_gc_env && in.meta.frame_off != 0 &&
                                            is_gc_root_in_fn(thf, in.meta.frame_off);
                        if (!rooted && frame_slot_ok(fs, in.meta.frame_off, 8)) {
                            emit(BcInstr{OP_LOAD_FRAME_INT, classify_norm(ty), 0,
                                         in.dst, 0, uint32_t(in.meta.frame_off)}, bi, uii);
                            emit_type_sync(in.dst, ty, bi, uii);
                            break;
                        }
                    }
                }
                emit_fallback(bi, uii);
                break;
            }

            case ThinOp::StoreFrame: {
                const Type* ty = in.meta.type;
                if (in.src2 == 0 && ty && !(ty->is_slice || ty->is_lambda)) {
                    if (ty->is_float()) {
                        const bool is_f32 = (ty->prim == Prim::F32);
                        const int32_t w = is_f32 ? 4 : 8;
                        if (frame_slot_ok(fs, in.meta.frame_off, w)) {
                            emit(BcInstr{OP_STORE_FRAME_FLT, uint8_t(is_f32 ? 1 : 0), 0,
                                         0, in.src1, uint32_t(in.meta.frame_off)}, bi, uii);
                            break;
                        }
                    } else if (in.meta.field_off == 0) {
                        if (frame_slot_ok(fs, in.meta.frame_off, 8)) {
                            emit(BcInstr{OP_STORE_FRAME_INT, classify_norm(ty), 0,
                                         0, in.src1, uint32_t(in.meta.frame_off)}, bi, uii);
                            break;
                        }
                    } else {
                        const int32_t w = in.meta.width;
                        if ((w == 1 || w == 2 || w == 4 || w == 8) &&
                            frame_slot_ok(fs, in.meta.frame_off, w)) {
                            emit(BcInstr{OP_STORE_FRAME_INT, classify_norm(ty), uint16_t(w),
                                         0, in.src1, uint32_t(in.meta.frame_off)}, bi, uii);
                            break;
                        }
                    }
                }
                emit_fallback(bi, uii);
                break;
            }

            case ThinOp::LoadGlobal: {
                const Type* ty = in.meta.type;
                if (can_unhome_dst(in) &&
                    !(ty && (ty->is_slice || ty->is_lambda))) {
                    if (ty && ty->is_float()) {
                        const uint8_t is_f32 = (ty->prim == Prim::F32) ? 1 : 0;
                        emit(BcInstr{OP_LOAD_GLOBAL_FLT, is_f32, 0, in.dst, 0, in.meta.addend}, bi, uii);
                        emit_type_sync(in.dst, ty, bi, uii);
                        break;
                    } else {
                        const uint16_t w = (in.meta.width > 0 && in.meta.width < 8)
                                               ? uint16_t(in.meta.width) : uint16_t(8);
                        emit(BcInstr{OP_LOAD_GLOBAL_INT, classify_norm(ty), w,
                                     in.dst, 0, in.meta.addend}, bi, uii);
                        emit_type_sync(in.dst, ty, bi, uii);
                        break;
                    }
                }
                emit_fallback(bi, uii);
                break;
            }

            case ThinOp::StoreGlobal: {
                const Type* ty = in.meta.type;
                if (ty && !(ty->is_slice || ty->is_lambda)) {
                    if (ty->is_float()) {
                        const uint8_t is_f32 = (ty->prim == Prim::F32) ? 1 : 0;
                        emit(BcInstr{OP_STORE_GLOBAL_FLT, is_f32, 0, 0, in.src1, in.meta.addend}, bi, uii);
                        break;
                    } else {
                        const uint16_t w = (in.meta.width > 0 && in.meta.width < 8)
                                               ? uint16_t(in.meta.width) : uint16_t(8);
                        emit(BcInstr{OP_STORE_GLOBAL_INT, classify_norm(ty), w,
                                     0, in.src1, in.meta.addend}, bi, uii);
                        break;
                    }
                }
                emit_fallback(bi, uii);
                break;
            }

            case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul:
            case ThinOp::And: case ThinOp::Or:  case ThinOp::Xor:
            case ThinOp::Shl: case ThinOp::Shr: {
                if (!can_unhome_dst(in)) { emit_fallback(bi, uii); break; }
                const uint8_t nk = classify_norm(in.meta.type);
                const uint8_t uflag = (in.op == ThinOp::Shr && in.meta.is_unsigned) ? 0x80u : 0u;
                const uint8_t fl = uint8_t(nk | uflag);
                uint8_t base_rr = OP_ADD_RR, base_ri = OP_ADD_RI;
                switch (in.op) {
                case ThinOp::Add: base_rr = OP_ADD_RR; base_ri = OP_ADD_RI; break;
                case ThinOp::Sub: base_rr = OP_SUB_RR; base_ri = OP_SUB_RI; break;
                case ThinOp::Mul: base_rr = OP_MUL_RR; base_ri = OP_MUL_RI; break;
                case ThinOp::And: base_rr = OP_AND_RR; base_ri = OP_AND_RI; break;
                case ThinOp::Or:  base_rr = OP_OR_RR;  base_ri = OP_OR_RI;  break;
                case ThinOp::Xor: base_rr = OP_XOR_RR; base_ri = OP_XOR_RI; break;
                case ThinOp::Shl: base_rr = OP_SHL_RR; base_ri = OP_SHL_RI; break;
                case ThinOp::Shr: base_rr = OP_SHR_RR; base_ri = OP_SHR_RI; break;
                default: break;
                }
                if (in.src2 != 0) {
                    emit(BcInstr{base_rr, fl, 0, in.dst, in.src1, in.src2}, bi, uii);
                    emit_type_sync(in.dst, in.meta.type, bi, uii);
                } else if (fits_i32(in.imm.i)) {
                    emit(BcInstr{base_ri, fl, 0, in.dst, in.src1, uint32_t(int32_t(in.imm.i))}, bi, uii);
                    emit_type_sync(in.dst, in.meta.type, bi, uii);
                } else {
                    emit_fallback(bi, uii);
                }
                break;
            }

            case ThinOp::Div: case ThinOp::Mod: {
                if (!can_unhome_dst(in)) { emit_fallback(bi, uii); break; }
                const uint8_t nk = classify_norm(in.meta.type);
                const uint8_t uflag = in.meta.is_unsigned ? 0x80u : 0u;
                const uint8_t fl = uint8_t(nk | uflag);
                const int bits = (in.meta.type && in.meta.type->is_int()) ? int_bits_bc(in.meta.type) : 64;
                if (in.src2 != 0) {
                    emit(BcInstr{uint8_t(in.op == ThinOp::Div ? OP_DIV_RR : OP_MOD_RR),
                                 fl, uint16_t(bits), in.dst, in.src1, in.src2}, bi, uii);
                    emit_type_sync(in.dst, in.meta.type, bi, uii);
                } else if (fits_i32(in.imm.i)) {
                    emit(BcInstr{uint8_t(in.op == ThinOp::Div ? OP_DIV_RI : OP_MOD_RI),
                                 fl, uint16_t(bits), in.dst, in.src1, uint32_t(int32_t(in.imm.i))}, bi, uii);
                    emit_type_sync(in.dst, in.meta.type, bi, uii);
                } else {
                    emit_fallback(bi, uii);
                }
                break;
            }

            case ThinOp::Neg:
                if (can_unhome_dst(in)) {
                    emit(BcInstr{OP_NEG_I, classify_norm(in.meta.type), 0, in.dst, in.src1, 0}, bi, uii);
                    emit_type_sync(in.dst, in.meta.type, bi, uii);
                } else emit_fallback(bi, uii);
                break;

            case ThinOp::Not:
                if (can_unhome_dst(in)) {
                    const Type* resty = in.meta.type ? in.meta.type : &type_bool();
                    emit(BcInstr{OP_NOT_B, classify_norm(resty), 0, in.dst, in.src1, 0}, bi, uii);
                    emit_type_sync(in.dst, resty, bi, uii);
                } else emit_fallback(bi, uii);
                break;

            case ThinOp::BitNot:
                if (can_unhome_dst(in)) {
                    emit(BcInstr{OP_BITNOT_I, classify_norm(in.meta.type), 0, in.dst, in.src1, 0}, bi, uii);
                    emit_type_sync(in.dst, in.meta.type, bi, uii);
                } else emit_fallback(bi, uii);
                break;

            case ThinOp::FAdd: case ThinOp::FSub: case ThinOp::FMul:
            case ThinOp::FDiv: case ThinOp::FMod: {
                if (!can_unhome_dst(in)) { emit_fallback(bi, uii); break; }
                const uint8_t is_f32 = (in.meta.is_f32 != 0) ? 1 : 0;
                uint8_t base_rr = OP_FADD_RR, base_ri = OP_FADD_RI;
                switch (in.op) {
                case ThinOp::FAdd: base_rr = OP_FADD_RR; base_ri = OP_FADD_RI; break;
                case ThinOp::FSub: base_rr = OP_FSUB_RR; base_ri = OP_FSUB_RI; break;
                case ThinOp::FMul: base_rr = OP_FMUL_RR; base_ri = OP_FMUL_RI; break;
                case ThinOp::FDiv: base_rr = OP_FDIV_RR; base_ri = OP_FDIV_RI; break;
                case ThinOp::FMod: base_rr = OP_FMOD_RR; base_ri = OP_FMOD_RI; break;
                default: break;
                }
                if (in.src2 != 0) {
                    emit(BcInstr{base_rr, is_f32, 0, in.dst, in.src1, in.src2}, bi, uii);
                } else {
                    emit(BcInstr{base_ri, is_f32, 0, in.dst, in.src1, add_f64(in.imm.f)}, bi, uii);
                }
                emit_type_sync(in.dst, in.meta.type, bi, uii);
                break;
            }

            case ThinOp::Cmp: {
                if (!can_unhome_dst(in) || in.meta.cmp > 5) {
                    emit_fallback(bi, uii);
                    break;
                }
                const Type* ty = in.meta.type;
                const bool is_flt = (in.meta.is_f32 != 0) || (ty && ty->is_float());
                const Type* resty = ty ? ty : &type_bool();
                const uint8_t nk = classify_norm(resty);
                if (is_flt) {
                    const uint8_t fl = in.meta.cmp;
                    if (in.src2 != 0) {
                        emit(BcInstr{OP_FCMP_RR, fl, 0, in.dst, in.src1, in.src2}, bi, uii);
                    } else {
                        emit(BcInstr{OP_FCMP_RI, fl, 0, in.dst, in.src1, add_f64(in.imm.f)}, bi, uii);
                    }
                    emit_type_sync(in.dst, resty, bi, uii);
                } else {
                    const uint8_t fl = uint8_t(in.meta.cmp | ((in.meta.is_unsigned ? 1 : 0) << 3) | (nk << 4));
                    if (in.src2 != 0) {
                        emit(BcInstr{OP_CMP_RR, fl, 0, in.dst, in.src1, in.src2}, bi, uii);
                        emit_type_sync(in.dst, resty, bi, uii);
                    } else if (fits_i32(in.imm.i)) {
                        emit(BcInstr{OP_CMP_RI, fl, 0, in.dst, in.src1, uint32_t(int32_t(in.imm.i))}, bi, uii);
                        emit_type_sync(in.dst, resty, bi, uii);
                    } else {
                        emit_fallback(bi, uii);
                    }
                }
                break;
            }

            case ThinOp::LAnd:
            case ThinOp::LOr:
                if (can_unhome_dst(in)) {
                    const Type* resty = in.meta.type ? in.meta.type : &type_bool();
                    emit(BcInstr{uint8_t(in.op == ThinOp::LAnd ? OP_LAND : OP_LOR),
                                 classify_norm(resty), 0, in.dst, in.src1, in.src2}, bi, uii);
                    emit_type_sync(in.dst, resty, bi, uii);
                } else emit_fallback(bi, uii);
                break;

            case ThinOp::BudgetCheck:
                if (in.imm.i > 0 && in.imm.i <= INT32_MAX) {
                    emit(BcInstr{OP_BUDGET_CHECK, 0, 0, 0, uint32_t(int32_t(in.imm.i)), 0}, bi, uii);
                } else if (in.imm.i > 0) {
                    emit_fallback(bi, uii);
                }
                // imm <= 0 is an exact no-op
                break;

            case ThinOp::DivOverflowCheck:
                // standalone no-op in interpreter (Div/Mod have inline guards)
                break;

            case ThinOp::BoundsCheck:
                if (in.args.size() == 3) {
                    emit_fallback(bi, uii);
                } else if (in.src2 != 0) {
                    emit(BcInstr{OP_BOUNDS_CHECK_RR, uint8_t(in.meta.range_check ? 1 : 0), 0,
                                 0, in.src1, in.src2}, bi, uii);
                } else if (fits_i32(in.imm.i)) {
                    emit(BcInstr{OP_BOUNDS_CHECK_RI, uint8_t(in.meta.range_check ? 1 : 0), 0,
                                 0, in.src1, uint32_t(int32_t(in.imm.i))}, bi, uii);
                } else {
                    emit_fallback(bi, uii);
                }
                break;

            default:
                emit_fallback(bi, uii);
                break;
            }
        }

        if (term_emitted) continue;

        // ── Terminator ──
        const ThinTerm& term = blk.term;
        switch (term.kind) {
        case TermKind::None:
            if (bi + 1 >= n_blocks) {
                emit(BcInstr{OP_RET_VOID, 0, 0, 0, 0, 0}, bi, kSrcTerm);
            }
            // else fall through directly to next block's bytecode
            break;
        case TermKind::Jmp:
            if (term.target < n_blocks) {
                uint32_t pc = emit(BcInstr{OP_JMP, 0, 0, 0, 0, 0}, bi, kSrcTerm);
                fixups.push_back(Fixup{pc, term.target, false});
            } else {
                emit(BcInstr{OP_TERM_FALLBACK, 0, 0, bi, 0, 0}, bi, kSrcTerm);
            }
            break;
        case TermKind::Branch:
            if (term.target < n_blocks && term.false_target < n_blocks) {
                uint32_t pc = emit(BcInstr{OP_BR, 0, 0, 0, term.cond, 0}, bi, kSrcTerm);
                fixups.push_back(Fixup{pc, term.target, false});
                fixups.push_back(Fixup{pc, term.false_target, true});
            } else {
                emit(BcInstr{OP_TERM_FALLBACK, 0, 0, bi, 0, 0}, bi, kSrcTerm);
            }
            break;
        case TermKind::Return:
            if (thf.frame.returns_struct_by_ptr) {
                emit(BcInstr{OP_TERM_FALLBACK, 0, 0, bi, 0, 0}, bi, kSrcTerm);
            } else if (term.ret == 0 || !thf.ret_type || thf.ret_type->is_void()) {
                emit(BcInstr{OP_RET_VOID, 0, 0, 0, 0, 0}, bi, kSrcTerm);
            } else if (thf.ret_type->is_float()) {
                emit(BcInstr{OP_RET_FLT, 0, 0, 0, term.ret, 0}, bi, kSrcTerm);
            } else if (thf.ret_type->is_slice || thf.ret_type->is_lambda) {
                emit(BcInstr{OP_TERM_FALLBACK, 0, 0, bi, 0, 0}, bi, kSrcTerm);
            } else {
                emit(BcInstr{OP_RET_INT, classify_norm(thf.ret_type), 0, 0, term.ret, 0}, bi, kSrcTerm);
            }
            break;
        case TermKind::Trap:
            emit(BcInstr{OP_TERM_TRAP, 0, 0, bi, 0, 0}, bi, kSrcTerm);
            break;
        }
    }

    // Patch all block-index targets to direct bytecode PCs first.
    for (const Fixup& fx : fixups) {
        const uint32_t tgt = bc.block_pc[fx.target_blk];
        if (fx.in_src2) bc.code[fx.pc].src2 = tgt;
        else            bc.code[fx.pc].dst  = tgt;
    }

    // Thread through pure single-instruction OP_JMP trampoline blocks.
    auto resolve_jmp_pc = [&](uint32_t target_pc) -> uint32_t {
        uint32_t cur = target_pc;
        for (int hops = 0; hops < 8 && cur < bc.code.size(); ++hops) {
            if (bc.code[cur].op == OP_JMP && bc.code[cur].dst != cur)
                cur = bc.code[cur].dst;
            else
                break;
        }
        return cur;
    };
    for (const Fixup& fx : fixups) {
        if (fx.in_src2) bc.code[fx.pc].src2 = resolve_jmp_pc(bc.code[fx.pc].src2);
        else            bc.code[fx.pc].dst  = resolve_jmp_pc(bc.code[fx.pc].dst);
    }

    // Fuse OP_BUDGET_CHECK + OP_JMP -> OP_BUDGET_JMP (keeps exact BudgetCheck src_map).
    for (size_t i = 0; i + 1 < bc.code.size(); ++i) {
        if (bc.code[i].op == OP_BUDGET_CHECK && bc.code[i + 1].op == OP_JMP) {
            bc.code[i].op = OP_BUDGET_JMP;
            bc.code[i].dst = bc.code[i + 1].dst;
        }
    }
    // Fold OP_JMP targeting OP_BUDGET_JMP directly into OP_BUDGET_JMP (saves 1 dispatch per loop back-edge).
    for (size_t i = 0; i < bc.code.size(); ++i) {
        if (bc.code[i].op == OP_JMP) {
            const uint32_t tgt = bc.code[i].dst;
            if (tgt < bc.code.size() && bc.code[tgt].op == OP_BUDGET_JMP) {
                bc.code[i] = bc.code[tgt];
                bc.src_map[i] = bc.src_map[tgt];
            }
        }
    }

    return bc;
}

} // namespace interp_bc
} // namespace ember
