// Unit tests for the shared numeric semantics helpers (D2 / D4).
// A3: ember::checked::signed_overflows (src/checked_arith.hpp).
// A4 extends this file with the float->int conversion helper.
#include "../src/checked_arith.hpp"
#include <cstdint>
#include <cstdio>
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
    if (g_fail) { std::printf("num_convert: %d failure(s)\n", g_fail); return 1; }
    std::printf("num_convert: PASS\n");
    return 0;
}
