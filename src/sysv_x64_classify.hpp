// src/sysv_x64_classify.hpp — SysV AMD64 psABI (§3.2.3) argument and return
// classification for the Linux x86-64 ThinIR backend (emit_x64 in SysV mode).
//
// Shared, standalone classifier independent of emit_x64, modeled on
// src/aapcs64_classify.hpp. Implements the SysV AMD64 rules verified against
// Linux GCC/Clang:
//   - Independent register streams: 6 GP args (rdi, rsi, rdx, rcx, r8, r9)
//     and 8 FP args (xmm0..xmm7); stack overflow args at [rsp + 0..].
//   - Slices {ptr, len} and lambdas {fn, env}: 2 independent GP words (matches
//     C++ native `(T* ptr, int64_t len)` even when gp_used == 5: ptr in r9,
//     len on stack at [rsp+0]).
//   - By-value structs / fixed arrays:
//       * size == 0: ZeroSize (consumes 0 GP, 0 FP, 0 stack bytes).
//       * size > 16: MEMORY (arg copied to stack; native return IndirectRdi).
//       * 1..16 bytes: split into 1 or 2 eightbytes. Any leaf field whose
//         offset is not a multiple of its scalar width (packed unaligned
//         field) forces the ENTIRE aggregate to MEMORY. Otherwise merge per
//         eightbyte (Integer + Sse -> Integer; Sse + Sse -> Sse).
//       * All-or-nothing rollback: if gp_used + need_gp > 6 OR
//         fp_used + need_fp > 8, roll the ENTIRE aggregate to MEMORY without
//         consuming any GP or FP registers.
//   - Native returns:
//       * 0B struct -> ZeroSize; >16B or MEMORY -> IndirectRdi (hidden ptr in
//         %rdi consuming GP0, callee returns ptr in %rax).
//       * 1..16B register return -> up to 2 eightbytes in {rax, rdx} (GP) and
//         {xmm0, xmm1} (FP), with exact byte_width on the final eightbyte.
#pragma once

#include "ast.hpp"   // Type, Prim
#include "sema.hpp"  // StructLayoutTable, StructLayout
#include <cstdint>
#include <vector>

namespace ember {

// Running SysV register + outgoing stack allocation state across a call's
// parameter list.
struct SysVRegState {
    uint8_t gp_used = 0;       // 0..6 (rdi, rsi, rdx, rcx, r8, r9)
    uint8_t fp_used = 0;       // 0..8 (xmm0..xmm7)
    int32_t stack_bytes = 0;   // bytes allocated in outgoing stack area [rsp + 0..]
};

// One classified eightbyte (or scalar) register slot.
struct SysVSlot {
    enum class Kind : uint8_t {
        GpReg = 0,  // arg: rdi/rsi/rdx/rcx/r8/r9 (0..5); ret: rax/rdx (0..1)
        FpReg = 1,  // arg: xmm0..xmm7 (0..7); ret: xmm0..xmm1 (0..1)
    };
    Kind kind = Kind::GpReg;
    uint8_t reg_index = 0;     // index within GP or FP register bank
    int32_t byte_offset = 0;   // offset within the aggregate (0 or 8)
    uint8_t byte_width = 8;    // exact live bytes in this eightbyte (1..8)
};

// Placement of one word of a 2-word Ember pair (slice / lambda).
struct SysVPairWord {
    bool in_reg = false;
    uint8_t reg_index = 0;     // valid when in_reg == true (0..5 -> rdi..r9)
    int32_t stack_offset = 0;  // valid when in_reg == false ([rsp + stack_offset])
};

// Classification of one argument.
struct SysVArgClass {
    enum class Kind : uint8_t {
        ZeroSize   = 0,  // void or empty struct (0 bytes, 0 regs, 0 stack)
        DirectRegs = 1,  // 1 or 2 eightbytes in GP/FP regs (`slots`)
        PairWords  = 2,  // 2-word slice/lambda (`pair[0]`, `pair[1]`)
        Memory     = 3,  // passed on outgoing stack at `[rsp + stack_offset]`
    };
    Kind kind = Kind::ZeroSize;
    std::vector<SysVSlot> slots;   // used when kind == DirectRegs (1 or 2 entries)
    SysVPairWord pair[2];          // used when kind == PairWords
    int32_t stack_offset = 0;      // used when kind == Memory
    int32_t stack_size = 0;        // rounded to multiple of 8 (when kind == Memory)
    int32_t byte_size = 0;         // true byte size of the value
};

// Classification of a native C++ return type.
struct SysVRetClass {
    enum class Kind : uint8_t {
        ZeroSize    = 0,  // void or empty struct
        DirectRegs  = 1,  // 1 or 2 eightbytes in {rax, rdx} / {xmm0, xmm1}
        IndirectRdi = 2,  // hidden dest ptr passed in %rdi (consumes GP0)
    };
    Kind kind = Kind::ZeroSize;
    std::vector<SysVSlot> slots;   // used when kind == DirectRegs
    int32_t byte_size = 0;
};

// Classify a single argument and advance `state`.
// Note: `ty == nullptr` is treated as an untyped 8-byte GP scalar (`i64`),
// matching ThinIR's convention for untyped operands.
SysVArgClass classify_sysv_arg(const Type* ty, const StructLayoutTable* structs,
                               SysVRegState& state);

// Classify a C++ native return type (SysV AMD64 psABI §3.2.3).
SysVRetClass classify_sysv_return(const Type* ty, const StructLayoutTable* structs);

} // namespace ember
