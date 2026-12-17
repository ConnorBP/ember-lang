// x64_numconv_emit.hpp - the one x86-64 sequence for float -> int `as` (D4).
//
// Shared by the ThinIR emitter (thin_emit.cpp emit_cast) and the legacy
// tree-walker (codegen.cpp CastExpr) so the two cannot drift. The semantics
// are src/num_convert.hpp's f64_to_int_sat: truncate toward zero, NaN -> 0,
// saturate at the TARGET width (signed or unsigned), identical in debug and
// release.
//
// In:  the float in xmm0 (f32 when !from_f64).
// Out: rax = the canonical register image of the integer (signed values
//      sign-extended, u8..u32 zero-extended, u64 the bit pattern); no further
//      normalization needed. Clobbers rax, rcx, xmm0 (u64 >= 2^63) and xmm1,
//      and the flags. Uses no other register and no stack.
#pragma once
#include "x64_emitter.hpp"
#include <cstdint>

namespace ember { namespace x64conv {

// cvttsd2si / cvttss2si rax, xmm0
inline void cvtt_rax(X64Emitter& e, bool f64) {
    e.byte(f64 ? 0xF2 : 0xF3); e.byte(0x48); e.byte(0x0F); e.byte(0x2C); e.byte(0xC0);
}
// movq xmm1, rax
inline void movq_xmm1_rax(X64Emitter& e) {
    e.byte(0x66); e.byte(0x48); e.byte(0x0F); e.byte(0x6E); e.byte(0xC8);
}
// ucomisd/ucomiss xmm0, xmm1 (flags as for an unsigned compare; unordered sets CF=ZF=PF=1)
inline void ucomi_xmm0_xmm1(X64Emitter& e, bool f64) {
    if (f64) e.ucomisd_xmm(Xmm::xmm0, Xmm::xmm1); else e.ucomiss_xmm(Xmm::xmm0, Xmm::xmm1);
}
// rax <- the bits of the exact power-of-two / 1.0 constant, then xmm1 <- rax
inline void load_xmm1_const(X64Emitter& e, bool f64, int64_t f64_bits, int64_t f32_bits) {
    e.mov_reg_imm64(Reg::rax, f64 ? f64_bits : f32_bits);
    movq_xmm1_rax(e);
}

inline void emit_f2i_sat(X64Emitter& e, bool from_f64, int bits, bool is_unsigned) {
    if (bits < 8 || bits > 64) bits = 64;
    if (is_unsigned && bits == 64) {
        Label zero = e.alloc_label(), maxl = e.alloc_label(), big = e.alloc_label(), done = e.alloc_label();
        // NaN or v < 1.0 -> 0 (the unordered compare sets CF, so `b` covers NaN)
        load_xmm1_const(e, from_f64, 0x3FF0000000000000LL, 0x3F800000LL);          // 1.0
        ucomi_xmm0_xmm1(e, from_f64);
        e.jcc(Cond::b, zero);
        load_xmm1_const(e, from_f64, 0x43F0000000000000LL, 0x5F800000LL);          // 2^64
        ucomi_xmm0_xmm1(e, from_f64);
        e.jcc(Cond::ae, maxl);                                                     // v >= 2^64 -> all ones
        load_xmm1_const(e, from_f64, 0x43E0000000000000LL, 0x5F000000LL);          // 2^63
        ucomi_xmm0_xmm1(e, from_f64);
        e.jcc(Cond::ae, big);
        cvtt_rax(e, from_f64);                                                     // v in [1, 2^63)
        e.jmp(done);
        e.bind(big);                                                               // v in [2^63, 2^64)
        if (from_f64) e.subsd_xmm(Xmm::xmm0, Xmm::xmm1); else e.subss_xmm(Xmm::xmm0, Xmm::xmm1);
        cvtt_rax(e, from_f64);                                                     // exact: v - 2^63 < 2^63
        e.mov_reg_imm64(Reg::rcx, INT64_MIN);
        e.byte(0x48); e.byte(0x31); e.byte(0xC8);                                  // xor rax, rcx
        e.jmp(done);
        e.bind(maxl);
        e.mov_reg_imm64(Reg::rax, -1);
        e.jmp(done);
        e.bind(zero);
        e.mov_reg_imm64(Reg::rax, 0);
        e.bind(done);
        return;
    }

    // Signed 64-bit core: cvtt yields 0x8000000000000000 ("integer indefinite")
    // for NaN and every out-of-range value; sort out which.
    Label core_done = e.alloc_label(), nanl = e.alloc_label();
    cvtt_rax(e, from_f64);
    e.mov_reg_imm64(Reg::rcx, INT64_MIN);
    e.cmp_reg_reg(Reg::rax, Reg::rcx);
    e.jcc(Cond::ne, core_done);
    if (from_f64) e.ucomisd_xmm(Xmm::xmm0, Xmm::xmm0); else e.ucomiss_xmm(Xmm::xmm0, Xmm::xmm0);
    e.jcc(Cond(0xA), nanl);                                                        // jp: NaN -> 0
    e.pxor_xmm(Xmm::xmm1, Xmm::xmm1);
    ucomi_xmm0_xmm1(e, from_f64);
    e.jcc(Cond::be, core_done);                                                    // v <= 0: really <= -2^63 -> MIN (kept)
    e.mov_reg_imm64(Reg::rax, INT64_MAX);                                          // v >= 2^63 or +Inf -> MAX
    e.jmp(core_done);
    e.bind(nanl);
    e.mov_reg_imm64(Reg::rax, 0);
    e.bind(core_done);
    if (bits == 64) return;

    if (is_unsigned) {                                                             // u8/u16/u32
        Label nonneg = e.alloc_label(), inrange = e.alloc_label();
        e.cmp_reg_imm32(Reg::rax, 0);
        e.jcc(Cond::ge, nonneg);
        e.mov_reg_imm64(Reg::rax, 0);
        e.bind(nonneg);
        e.mov_reg_imm64(Reg::rcx, (int64_t(1) << bits) - 1);
        e.cmp_reg_reg(Reg::rax, Reg::rcx);
        e.jcc(Cond::le, inrange);
        e.mov_reg_reg(Reg::rax, Reg::rcx);
        e.bind(inrange);
        return;
    }
    Label hi_ok = e.alloc_label(), lo_ok = e.alloc_label();                        // i8/i16/i32
    const int64_t hi = (int64_t(1) << (bits - 1)) - 1;
    e.mov_reg_imm64(Reg::rcx, hi);
    e.cmp_reg_reg(Reg::rax, Reg::rcx);
    e.jcc(Cond::le, hi_ok);
    e.mov_reg_reg(Reg::rax, Reg::rcx);
    e.bind(hi_ok);
    e.mov_reg_imm64(Reg::rcx, -hi - 1);
    e.cmp_reg_reg(Reg::rax, Reg::rcx);
    e.jcc(Cond::ge, lo_ok);
    e.mov_reg_reg(Reg::rax, Reg::rcx);
    e.bind(lo_ok);
}

// int -> float `as` (D4b), one rounding to nearest even.
// In:  rax = the source, already normalized to its width (u8..u32 are
//      zero-extended, i8..i32 sign-extended, 64-bit values as is).
// Out: xmm0 = the f64 (or f32 when !to_f64). Clobbers rax, rcx and the flags
//      (only the u64 path uses rcx). Everything except u64 is one 64-bit
//      cvtsi2sd/ss. u64 with the top bit set halves the value keeping the
//      sticky low bit ((x >> 1) | (x & 1)), converts, then doubles: the
//      halved value rounds exactly as the original would.
inline void emit_i2f(X64Emitter& e, bool from_u64, bool to_f64) {
    auto cvtsi = [&](uint8_t modrm) {
        e.byte(to_f64 ? 0xF2 : 0xF3); e.byte(0x48); e.byte(0x0F); e.byte(0x2A); e.byte(modrm);
    };
    if (!from_u64) { cvtsi(0xC0); return; }                 // cvtsi2sd/ss xmm0, rax
    Label big = e.alloc_label(), done = e.alloc_label();
    e.byte(0x48); e.byte(0x85); e.byte(0xC0);               // test rax, rax
    e.jcc(Cond(0x8), big);                                  // js: top bit set
    cvtsi(0xC0);
    e.jmp(done);
    e.bind(big);
    e.mov_reg_reg(Reg::rcx, Reg::rax);
    e.shr_reg_imm8(Reg::rcx, 1);                            // rcx = x >> 1
    e.byte(0x83); e.byte(0xE0); e.byte(0x01);               // and eax, 1
    e.byte(0x48); e.byte(0x09); e.byte(0xC1);               // or rcx, rax
    cvtsi(0xC1);                                            // cvtsi2sd/ss xmm0, rcx
    if (to_f64) e.addsd_xmm(Xmm::xmm0, Xmm::xmm0); else e.addss_xmm(Xmm::xmm0, Xmm::xmm0);
    e.bind(done);
}

}}  // namespace ember::x64conv
