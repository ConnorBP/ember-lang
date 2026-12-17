// Unit tests for the shared numeric semantics helpers (D2 / D4).
// A3: ember::checked::signed_overflows (src/checked_arith.hpp).
// A4: ember::numconv::f64_to_int_sat / f32_to_int_sat (src/num_convert.hpp).
#include "../src/checked_arith.hpp"
#include "../src/num_convert.hpp"
#include <cmath>
#include <limits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

using namespace ember;

static int g_fail = 0;
#define CHECK(c, ...) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static const char* opname(checked::Op o) {
    switch (o) { case checked::Op::Add: return "add"; case checked::Op::Sub: return "sub";
                 case checked::Op::Mul: return "mul"; default: return "neg"; }
}

#ifdef __SIZEOF_INT128__
// Wider reference, used by the test only (the product code never uses __int128).
static bool ref_overflows(checked::Op op, int64_t a, int64_t b, int bits) {
    a = checked::sext(a, bits); b = checked::sext(b, bits);
    __int128 r = 0;
    switch (op) {
        case checked::Op::Add: r = (__int128)a + b; break;
        case checked::Op::Sub: r = (__int128)a - b; break;
        case checked::Op::Mul: r = (__int128)a * b; break;
        case checked::Op::Neg: r = -(__int128)a; break;
    }
    const __int128 hi = ((__int128)1 << (bits - 1)) - 1;
    return r > hi || r < -hi - 1;
}
#endif

static void check_one(checked::Op op, int64_t a, int64_t b, int bits) {
    bool got = checked::signed_overflows(op, a, b, bits);
#ifdef __SIZEOF_INT128__
    bool want = ref_overflows(op, a, b, bits);
    CHECK(got == want, "%s bits=%d a=%lld b=%lld got=%d want=%d", opname(op), bits,
          (long long)a, (long long)b, got, want);
#else
    (void)got;
#endif
}


// ---- D4: float -> int saturation (src/num_convert.hpp) ----
// Independent reference: exact integer arithmetic from frexp, no float->int cast.
static int64_t ref_sat(double v, int bits, bool uns) {
    if (v != v) return 0;
    const bool neg = std::signbit(v);
    const double a = std::fabs(v);
    uint64_t mag;
    bool over = false;
    if (a < 1.0) mag = 0;
    else if (std::isinf(a) || a >= 18446744073709551616.0) { mag = 0; over = true; }
    else {
        int e = 0;
        const double m = std::frexp(a, &e);                 // a = m * 2^e, m in [0.5, 1)
        const uint64_t mi = uint64_t(std::ldexp(m, 53));    // exact, < 2^53
        const int shift = e - 53;
        mag = shift >= 0 ? (mi << shift) : (mi >> (-shift));
    }
    if (uns) {
        if (neg) return 0;
        const uint64_t mx = bits == 64 ? UINT64_MAX : ((uint64_t(1) << bits) - 1);
        if (over || mag > mx) return int64_t(mx);
        return int64_t(mag);
    }
    const uint64_t lim = uint64_t(1) << (bits - 1);          // |MIN|
    if (neg) {
        if (over || mag >= lim) return bits == 64 ? INT64_MIN : -int64_t(lim);
        return -int64_t(mag);
    }
    if (over || mag >= lim) return int64_t(lim - 1);
    return int64_t(mag);
}

static void check_conv(double v, bool as_f32) {
    const int widths[] = { 8, 16, 32, 64 };
    for (int bits : widths) for (int u = 0; u < 2; ++u) {
        const double src = as_f32 ? double(float(v)) : v;
        const int64_t want = ref_sat(src, bits, u != 0);
        const int64_t got = as_f32 ? numconv::f32_to_int_sat(float(v), bits, u != 0)
                                   : numconv::f64_to_int_sat(v, bits, u != 0);
        CHECK(got == want, "%s %.17g -> %c%d got=%lld want=%lld", as_f32 ? "f32" : "f64", src,
              u ? 'u' : 'i', bits, (long long)got, (long long)want);
    }
}

static void test_conversions() {
    const double inf = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    // Spot checks with literally written expectations.
    CHECK(numconv::f64_to_int_sat(nan, 32, false) == 0, "nan i32");
    CHECK(numconv::f64_to_int_sat(nan, 64, true) == 0, "nan u64");
    CHECK(numconv::f64_to_int_sat(inf, 8, false) == 127, "+inf i8");
    CHECK(numconv::f64_to_int_sat(-inf, 8, false) == -128, "-inf i8");
    CHECK(numconv::f64_to_int_sat(inf, 64, false) == INT64_MAX, "+inf i64");
    CHECK(numconv::f64_to_int_sat(-inf, 64, false) == INT64_MIN, "-inf i64");
    CHECK(numconv::f64_to_int_sat(inf, 32, true) == 4294967295LL, "+inf u32");
    CHECK(uint64_t(numconv::f64_to_int_sat(inf, 64, true)) == UINT64_MAX, "+inf u64");
    CHECK(numconv::f64_to_int_sat(-0.5, 8, true) == 0, "-0.5 u8");
    CHECK(numconv::f64_to_int_sat(-0.999, 64, true) == 0, "-0.999 u64");
    CHECK(numconv::f64_to_int_sat(-0.999, 32, false) == 0, "-0.999 i32");
    CHECK(numconv::f64_to_int_sat(-1.0, 16, true) == 0, "-1.0 u16");
    CHECK(numconv::f64_to_int_sat(1e30, 32, false) == INT32_MAX, "1e30 i32");
    CHECK(numconv::f64_to_int_sat(-1e30, 8, false) == -128, "-1e30 i8");
    CHECK(numconv::f64_to_int_sat(9223372036854775808.0, 64, false) == INT64_MAX, "2^63 i64");
    CHECK(numconv::f64_to_int_sat(-9223372036854775808.0, 64, false) == INT64_MIN, "-2^63 i64");
    CHECK(uint64_t(numconv::f64_to_int_sat(9223372036854775808.0, 64, true)) == (uint64_t(1) << 63), "2^63 u64");
    CHECK(uint64_t(numconv::f64_to_int_sat(18446744073709551616.0, 64, true)) == UINT64_MAX, "2^64 u64");
    CHECK(uint64_t(numconv::f64_to_int_sat(18446744073709549568.0, 64, true)) == 18446744073709549568ULL, "2^64-2048 u64");
    CHECK(numconv::f64_to_int_sat(300.7, 8, true) == 255, "300.7 u8");
    CHECK(numconv::f64_to_int_sat(-300.7, 16, false) == -300, "-300.7 i16");
    CHECK(numconv::f32_to_int_sat(16777216.0f, 32, false) == 16777216, "f32 2^24 i32");
    CHECK(numconv::f32_to_int_sat(9223372036854775808.0f, 64, false) == INT64_MAX, "f32 2^63 i64");
    CHECK(uint64_t(numconv::f32_to_int_sat(18446744073709551616.0f, 64, true)) == UINT64_MAX, "f32 2^64 u64");

    // Edge table: every (source, width, signedness).
    std::vector<double> edges = { nan, inf, -inf, 0.0, -0.0, 0.5, -0.5, 0.999, -0.999, 1.0, -1.0, 1.5, -1.5,
        1e30, -1e30, 9223372036854775808.0, -9223372036854775808.0, 18446744073709551616.0,
        std::nextafter(9223372036854775808.0, 0.0), std::nextafter(18446744073709551616.0, 0.0),
        std::nextafter(-9223372036854775808.0, 0.0), std::nextafter(-9223372036854775808.0, -inf),
        std::nextafter(9223372036854775808.0, inf), std::nextafter(18446744073709551616.0, inf),
        300.7, -300.7, 70000.5, -70000.5, 1e10 };
    for (int bits : { 8, 16, 32, 64 }) {
        const double smx = bits == 64 ? 9223372036854775807.0 : double((int64_t(1) << (bits - 1)) - 1);
        const double smn = bits == 64 ? -9223372036854775808.0 : -double(int64_t(1) << (bits - 1));
        const double umx = bits == 64 ? 18446744073709551615.0 : double((int64_t(1) << bits) - 1);
        for (double b : { smx, smn, umx }) {
            for (double d : { 0.0, 0.5, -0.5, 1.0, -1.0 }) {
                edges.push_back(b + d);
                edges.push_back(std::nextafter(b, inf));
                edges.push_back(std::nextafter(b, -inf));
            }
        }
    }
    for (double v : edges) { check_conv(v, false); check_conv(v, true); }

    // 1e6 seeded random doubles: random bit patterns plus magnitude-biased values.
    std::mt19937_64 rng(0xD4F2Du);
    for (int i = 0; i < 1000000; ++i) {
        double v;
        if (i & 1) {
            uint64_t bits = rng();
            std::memcpy(&v, &bits, 8);
        } else {
            const int e = int(rng() % 140) - 20;              // 2^-20 .. 2^119
            v = std::ldexp(double(rng() >> 11) / 9007199254740992.0 + 0.5, e);
            if (rng() & 1) v = -v;
        }
        check_conv(v, false);
        if ((i & 3) == 0) check_conv(v, true);
    }

    // int -> float: the single-rounding helpers agree with the exact halfway cases.
    CHECK(numconv::u64_to_f64(UINT64_MAX) == 18446744073709551616.0, "u64 max -> f64");
    CHECK(numconv::u64_to_f64(uint64_t(1) << 63) == 9223372036854775808.0, "2^63 -> f64");
    CHECK(numconv::u64_to_f32(UINT64_MAX) == 18446744073709551616.0f, "u64 max -> f32");
    CHECK(numconv::i64_to_f32(INT64_MIN) == -9223372036854775808.0f, "i64 min -> f32");
    // 2^24 + 1 is a tie between 2^24 and 2^24 + 2: round to even gives 2^24.
    CHECK(numconv::i64_to_f32((int64_t(1) << 24) + 1) == 16777216.0f, "tie to even (down)");
    CHECK(numconv::i64_to_f32((int64_t(1) << 24) + 3) == 16777220.0f, "tie to even (up)");
    // a value that double rounding would get wrong (sticky bit below the f64 mantissa).
    CHECK(numconv::u64_to_f32((uint64_t(1) << 63) + (uint64_t(1) << 39) + 1) == 9223373136366403584.0f, "single rounding u64->f32");
}

int main() {
    const checked::Op ops[] = { checked::Op::Add, checked::Op::Sub, checked::Op::Mul, checked::Op::Neg };
    const int widths[] = { 8, 16, 32, 64 };

    // Boundary table: every width x {MIN, MIN+1, -2, -1, 0, 1, 2, MAX-1, MAX}.
    for (int bits : widths) {
        const int64_t mx = bits == 64 ? INT64_MAX : (int64_t(1) << (bits - 1)) - 1;
        const int64_t mn = bits == 64 ? INT64_MIN : -(int64_t(1) << (bits - 1));
        std::vector<int64_t> vals = { mn, mn + 1, -2, -1, 0, 1, 2, mx - 1, mx };
        for (int64_t a : vals) for (int64_t b : vals) for (auto op : ops) check_one(op, a, b, bits);
        // Documented exact cases.
        CHECK(checked::signed_overflows(checked::Op::Add, mx, 1, bits), "add MAX+1 w%d", bits);
        CHECK(!checked::signed_overflows(checked::Op::Add, mx, 0, bits), "add MAX+0 w%d", bits);
        CHECK(checked::signed_overflows(checked::Op::Add, mn, -1, bits), "add MIN+-1 w%d", bits);
        CHECK(checked::signed_overflows(checked::Op::Sub, mn, 1, bits), "sub MIN-1 w%d", bits);
        CHECK(checked::signed_overflows(checked::Op::Sub, mx, -1, bits), "sub MAX--1 w%d", bits);
        CHECK(!checked::signed_overflows(checked::Op::Sub, mx, mx, bits), "sub MAX-MAX w%d", bits);
        CHECK(checked::signed_overflows(checked::Op::Mul, mx, 2, bits), "mul MAX*2 w%d", bits);
        CHECK(checked::signed_overflows(checked::Op::Mul, mn, -1, bits), "mul MIN*-1 w%d", bits);
        CHECK(!checked::signed_overflows(checked::Op::Mul, mn, 1, bits), "mul MIN*1 w%d", bits);
        CHECK(checked::signed_overflows(checked::Op::Neg, mn, 0, bits), "neg MIN w%d", bits);
        CHECK(!checked::signed_overflows(checked::Op::Neg, mx, 0, bits), "neg MAX w%d", bits);
        CHECK(!checked::signed_overflows(checked::Op::Neg, 0, 0, bits), "neg 0 w%d", bits);
    }

    // Non-canonical narrow operands are judged by their low bits: 0x1_0000_007F
    // is i8 127 once sign-extended from 8 bits.
    CHECK(checked::signed_overflows(checked::Op::Add, 0x10000007FLL, 1, 8), "noncanonical i8 add");
    CHECK(!checked::signed_overflows(checked::Op::Add, 0x100000080LL, 1, 8), "noncanonical i8 -128+1");
    CHECK(checked::sext(0xFF, 8) == -1 && checked::sext(0x7F, 8) == 127, "sext8");
    CHECK(checked::sext(0x8000, 16) == -32768, "sext16");
    CHECK(checked::sext(0xFFFFFFFFLL, 32) == -1, "sext32");

    // wrap_result agrees with the two's-complement result.
    CHECK(checked::wrap_result(checked::Op::Add, 127, 1, 8) == -128, "wrap i8");
    CHECK(checked::wrap_result(checked::Op::Mul, INT32_MAX, 2, 32) == -2, "wrap i32 mul");
    CHECK(checked::wrap_result(checked::Op::Neg, INT64_MIN, 0, 64) == INT64_MIN, "wrap i64 neg");

#ifdef __SIZEOF_INT128__
    // Seeded random pairs, biased toward the boundaries.
    std::mt19937_64 rng(0xE3B3A5u);
    for (int bits : widths) {
        const int64_t mx = bits == 64 ? INT64_MAX : (int64_t(1) << (bits - 1)) - 1;
        const int64_t mn = bits == 64 ? INT64_MIN : -(int64_t(1) << (bits - 1));
        for (int i = 0; i < 20000; ++i) {
            auto pick = [&]() -> int64_t {
                switch (rng() % 4) {
                    case 0: return int64_t(rng());
                    case 1: return mx - int64_t(rng() % 5);
                    case 2: return mn + int64_t(rng() % 5);
                    default: return int64_t(rng() % 2001) - 1000;
                }
            };
            int64_t a = pick(), b = pick();
            for (auto op : ops) check_one(op, a, b, bits);
        }
    }
#endif
    test_conversions();
    if (g_fail) { std::printf("num_convert: %d failure(s)\n", g_fail); return 1; }
    std::printf("num_convert: PASS\n");
    return 0;
}
