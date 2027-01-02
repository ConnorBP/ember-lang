// num_convert.hpp - the one definition of float <-> integer conversion
// semantics (D4, identical in debug and release, on every backend), and of the
// bits by which a program may know a float (every NaN has the same ones).
//
// Header-only, no dependencies, no undefined casts (an out-of-range
// float->integer static_cast is UB in C++), no __int128 (MSVC and the WASM
// build compile the interpreter). Used by the ThinIR interpreter and every
// compile-time folder; the x64 / ARM64 emitters generate the equivalent
// machine code and are checked against this table by the math matrix.
//
// float -> int `as` (Rust semantics, at the TARGET width):
//   truncate toward zero; NaN -> 0; too large or +Inf -> target MAX;
//   too small or -Inf -> target MIN (0 for unsigned; -0.5 and -0.999 -> 0).
#pragma once
#include <cstdint>
#include <cstring>

namespace ember { namespace numconv {

// The bits of a float as a program may see them or find them in memory: every
// NaN is the same one. x86-64 makes its NaN with the sign set, AArch64 without
// it, WebAssembly leaves it open, and a payload depends on the order of the
// operands; so the bits of a NaN are never passed on as they are (f64_bits and
// f32_bits of ext_math, where a global starts, a constant in compiled code).
inline uint64_t f64_bits(double v) {
    if (v != v) return 0x7ff8000000000000ull;
    uint64_t b; std::memcpy(&b, &v, 8); return b;
}
inline uint32_t f32_bits(float v) {
    if (v != v) return 0x7fc00000u;
    uint32_t b; std::memcpy(&b, &v, 4); return b;
}
// v itself, or the one NaN
inline double one_nan(double v) { const uint64_t b = f64_bits(v); std::memcpy(&v, &b, 8); return v; }

// v converted to a `bits`-wide (8/16/32/64) signed or unsigned integer,
// returned as the canonical register image: signed values sign-extended to 64
// bits, u8..u32 zero-extended, u64 as its 64-bit pattern.
inline int64_t f64_to_int_sat(double v, int bits, bool is_unsigned) {
    if (!(v == v)) return 0;                         // NaN
    if (bits < 8 || bits > 64) bits = 64;
    if (is_unsigned) {
        if (v < 1.0) return 0;                       // negatives, -0.999, -Inf
        if (bits == 64) {
            if (v >= 18446744073709551616.0) return int64_t(UINT64_MAX);
            return int64_t(uint64_t(v));             // v in [1, 2^64): defined
        }
        const double lim = double(uint64_t(1) << bits);   // exact power of two
        if (v >= lim) return int64_t((uint64_t(1) << bits) - 1);
        return int64_t(uint64_t(v));
    }
    if (bits == 64) {
        if (v >= 9223372036854775808.0) return INT64_MAX;
        if (v <= -9223372036854775808.0) return INT64_MIN;
        return int64_t(v);                           // v in (-2^63, 2^63): defined
    }
    const int64_t hi = (int64_t(1) << (bits - 1)) - 1;
    const int64_t lo = -hi - 1;
    const double dhi = double(hi) + 1.0;             // 2^(bits-1), exact
    if (v >= dhi) return hi;
    if (v <= -dhi) return lo;
    return int64_t(v);
}

// f32 sources widen to double exactly, so one table serves both.
inline int64_t f32_to_int_sat(float v, int bits, bool is_unsigned) {
    return f64_to_int_sat(double(v), bits, is_unsigned);
}

// int -> float: one round-to-nearest-even each (the C++ conversions are
// correctly rounded; spelled out so every folder uses the same functions).
inline double u64_to_f64(uint64_t v) { return double(v); }
inline double i64_to_f64(int64_t v)  { return double(v); }
inline float  u64_to_f32(uint64_t v) { return float(v); }
inline float  i64_to_f32(int64_t v)  { return float(v); }

}}  // namespace ember::numconv
