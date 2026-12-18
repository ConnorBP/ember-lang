// checked_arith.hpp - the one definition of "does this signed operation
// overflow its declared width" (D2, --debug / checked_arith).
//
// Header-only, no dependencies, no __int128 (MSVC and the WASM build compile
// the interpreter). Used by the ThinIR interpreter, every compile-time folder
// (sema, constexpr, ConstFolder, globals) and the unit test; the emitters
// generate the equivalent machine code (jo / sign-extend-and-compare).
#pragma once
#include <cstdint>

namespace ember { namespace checked {

enum class Op : uint8_t { Add = 0, Sub = 1, Mul = 2, Neg = 3 };

// Sign-extend the low `bits` (8/16/32/64) of v.
inline int64_t sext(int64_t v, int bits) {
    if (bits >= 64 || bits <= 0) return v;
    const uint64_t m = (uint64_t(1) << bits) - 1;
    uint64_t u = uint64_t(v) & m;
    const uint64_t sign = uint64_t(1) << (bits - 1);
    if (u & sign) u |= ~m;
    return int64_t(u);
}

inline bool fits(int64_t v, int bits) {
    if (bits >= 64) return true;
    const int64_t hi = (int64_t(1) << (bits - 1)) - 1;
    return v >= -hi - 1 && v <= hi;
}

// True when `a op b` (Neg: `-a`, b ignored) does not fit a signed `bits`-wide
// integer. Both operands are sign-extended from `bits` first, so a
// non-canonical narrow value (high garbage bits) is judged by its low bits.
inline bool signed_overflows(Op op, int64_t a, int64_t b, int bits) {
    if (bits <= 0 || bits > 64) bits = 64;
    a = sext(a, bits);
    b = sext(b, bits);
    if (bits < 64) {
        // |a|,|b| < 2^31 so + - fit int64; for * use the 32-bit worst case
        // 2^31 * 2^31 = 2^62, still inside int64.
        int64_t r = 0;
        switch (op) {
            case Op::Add: r = a + b; break;
            case Op::Sub: r = a - b; break;
            case Op::Mul: r = a * b; break;
            case Op::Neg: r = -a;    break;
        }
        return !fits(r, bits);
    }
    const int64_t MIN = INT64_MIN;
    switch (op) {
        case Op::Neg: return a == MIN;
#if defined(__GNUC__) || defined(__clang__)
        case Op::Add: { int64_t r; return __builtin_add_overflow(a, b, &r); }
        case Op::Sub: { int64_t r; return __builtin_sub_overflow(a, b, &r); }
        case Op::Mul: { int64_t r; return __builtin_mul_overflow(a, b, &r); }
#else
        case Op::Add:
            return (b > 0 && a > INT64_MAX - b) || (b < 0 && a < MIN - b);
        case Op::Sub:
            return (b < 0 && a > INT64_MAX + b) || (b > 0 && a < MIN + b);
        case Op::Mul:
            if (a == 0 || b == 0) return false;
            if ((a == -1 && b == MIN) || (b == -1 && a == MIN)) return true;
            if (a > 0) return b > 0 ? a > INT64_MAX / b : b < MIN / a;
            return b > 0 ? a < MIN / b : a != 0 && b < INT64_MAX / a;
#endif
    }
    return false;
}

// Wrapped (two's complement) result of the same operation at `bits`, for
// tests and folders that need the release value.
inline int64_t wrap_result(Op op, int64_t a, int64_t b, int bits) {
    uint64_t ua = uint64_t(a), ub = uint64_t(b), r = 0;
    switch (op) {
        case Op::Add: r = ua + ub; break;
        case Op::Sub: r = ua - ub; break;
        case Op::Mul: r = ua * ub; break;
        case Op::Neg: r = uint64_t(0) - ua; break;
    }
    return sext(int64_t(r), bits);
}

}} // namespace ember::checked
