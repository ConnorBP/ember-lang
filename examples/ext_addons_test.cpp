// ext_addons_test - Tier 0 standard-addons expansion: string manipulation /
// formatting natives and broader math natives. Calls the registered native
// fn_ptrs directly (ext_bounds_test shape).
#include "../src/sema.hpp"
#include "ext_math.hpp"
#include "ext_string.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <unordered_map>

static int g_fail = 0;
static void check(bool cond, const char* msg) {
    if (!cond) { std::printf("[FAIL] %s\n", msg); g_fail = 1; }
}

static std::unordered_map<std::string, ember::NativeSig> g_nat;
template <typename F> static F fn(const char* name) {
    auto it = g_nat.find(name);
    if (it == g_nat.end()) { std::printf("[FAIL] '%s' not registered\n", name); g_fail = 1; return nullptr; }
    return reinterpret_cast<F>(it->second.fn_ptr);
}

using H = int64_t;
static H mk(const std::string& s) { return ember::ext_string::alloc(s); }
static std::string val(H h) { auto* p = ember::ext_string::slot(h); return p ? *p : std::string("<invalid>"); }
static void eq(H h, const char* want, const char* msg) {
    std::string got = val(h);
    if (got != want) { std::printf("[FAIL] %s: got '%s' want '%s'\n", msg, got.c_str(), want); g_fail = 1; }
}
static bool near(double a, double b) { return std::fabs(a - b) < 1e-9; }

int main() {
    ember::ext_string::reset();
    ember::ext_math::register_natives(g_nat);
    ember::ext_string::register_natives(g_nat);

    auto replace = fn<H(*)(H,H,H)>("string_replace");
    auto trim = fn<H(*)(H)>("string_trim");
    auto sw = fn<int64_t(*)(H,H)>("string_starts_with");
    auto ew = fn<int64_t(*)(H,H)>("string_ends_with");
    auto up = fn<H(*)(H)>("string_to_upper");
    auto lo = fn<H(*)(H)>("string_to_lower");
    auto rep = fn<H(*)(H,int64_t)>("string_repeat");
    auto pl = fn<H(*)(H,int64_t,int64_t)>("string_pad_left");
    auto pr = fn<H(*)(H,int64_t,int64_t)>("string_pad_right");
    auto fi = fn<H(*)(int64_t,int64_t,int64_t,int64_t)>("string_format_i64");
    auto ff = fn<H(*)(double,int64_t)>("string_format_f64");
    if (g_fail) return 1;

    // replace
    eq(replace(mk("a-b-c"), mk("-"), mk("++")), "a++b++c", "replace all");
    eq(replace(mk("aaaa"), mk("aa"), mk("b")), "bb", "replace non-overlapping");
    eq(replace(mk("abc"), mk(""), mk("x")), "abc", "replace empty from");
    eq(replace(mk("abc"), mk("b"), mk("")), "ac", "replace delete");
    eq(replace(mk("abc"), mk("z"), mk("y")), "abc", "replace no match");
    eq(replace(mk(""), mk("z"), mk("y")), "", "replace empty src");
    eq(replace(mk("abc"), mk("abc"), mk("")), "", "replace whole");
    check(replace(0, mk("a"), mk("b")) == 0, "replace invalid handle");
    {   // output cap: 1 MiB of 'a', replace 'a' with 1 KiB-ish*1025 -> > 1 GiB
        H big = mk(std::string(size_t(1) << 20, 'a'));
        H wide = mk(std::string(1025, 'b'));
        check(replace(big, mk("a"), wide) == 0, "replace output cap");
    }
    // trim
    eq(trim(mk(" \t\n hi there \r\v\f")), "hi there", "trim");
    eq(trim(mk("   ")), "", "trim all ws");
    eq(trim(mk("")), "", "trim empty");
    eq(trim(mk("x")), "x", "trim none");
    // starts/ends
    check(sw(mk("hello"), mk("he")) == 1, "starts_with");
    check(sw(mk("hello"), mk("lo")) == 0, "starts_with no");
    check(sw(mk("hello"), mk("")) == 1, "starts_with empty");
    check(sw(mk("he"), mk("hello")) == 0, "starts_with longer");
    check(ew(mk("hello"), mk("lo")) == 1, "ends_with");
    check(ew(mk("hello"), mk("he")) == 0, "ends_with no");
    check(ew(mk("hello"), mk("")) == 1, "ends_with empty");
    check(ew(mk("lo"), mk("hello")) == 0, "ends_with longer");
    check(sw(0, mk("a")) == 0, "starts_with invalid");
    // case
    eq(up(mk("aBc-1z")), "ABC-1Z", "upper");
    eq(lo(mk("aBc-1Z")), "abc-1z", "lower");
    eq(up(mk("")), "", "upper empty");
    // repeat
    eq(rep(mk("ab"), 3), "ababab", "repeat");
    eq(rep(mk("ab"), 0), "", "repeat 0");
    eq(rep(mk("ab"), -5), "", "repeat negative");
    eq(rep(mk(""), 1000000), "", "repeat empty");
    check(rep(mk("ab"), int64_t(1) << 40) == 0, "repeat cap");
    check(rep(mk("ab"), INT64_MAX) == 0, "repeat INT64_MAX");
    // pad
    eq(pl(mk("7"), 3, '0'), "007", "pad_left");
    eq(pr(mk("7"), 3, '.'), "7..", "pad_right");
    eq(pl(mk("abcd"), 2, '0'), "abcd", "pad no truncate");
    eq(pl(mk("a"), -1, '0'), "a", "pad negative width");
    eq(pl(mk(""), 2, ' '), "  ", "pad empty");
    check(pl(mk("a"), INT64_MAX, '0') == 0, "pad cap");
    // format_i64
    eq(fi(255, 16, 0, 0), "ff", "hex");
    eq(fi(255, 16, 4, 1), "00ff", "hex zero pad");
    eq(fi(5, 2, 8, 1), "00000101", "bin zero pad");
    eq(fi(8, 8, 0, 0), "10", "oct");
    eq(fi(42, 10, 6, 0), "    42", "dec space pad");
    eq(fi(-42, 10, 6, 1), "-00042", "neg zero pad");
    eq(fi(-42, 10, 6, 0), "   -42", "neg space pad");
    eq(fi(0, 10, 0, 0), "0", "zero");
    eq(fi(-1, 16, 0, 0), "-1", "neg hex");
    eq(fi(INT64_MIN, 10, 0, 0), "-9223372036854775808", "INT64_MIN");
    eq(fi(INT64_MIN, 16, 0, 0), "-8000000000000000", "INT64_MIN hex");
    eq(fi(7, 10, -3, 1), "7", "negative width");
    check(fi(1, 3, 0, 0) == 0, "bad base");
    check(fi(1, 10, INT64_MAX, 0) == 0, "width cap");
    // format_f64
    eq(ff(3.14159, 2), "3.14", "f64 2");
    eq(ff(2.5, 0), "2", "f64 0 (banker-free libc rounding)");
    eq(ff(1.0, -4), "1", "f64 clamp low");
    eq(ff(1.0, 99), "1.000000000000", "f64 clamp high");
    eq(ff(-1.5, 3), "-1.500", "f64 negative");
    double nan = std::numeric_limits<double>::quiet_NaN();
    double inf = std::numeric_limits<double>::infinity();
    eq(ff(nan, 2), "nan", "nan");
    eq(ff(inf, 2), "inf", "inf");
    eq(ff(-inf, 2), "-inf", "-inf");
    // a NaN as text has no sign: x86-64 sets it in the NaN it makes, AArch64 does not, and C would print "-nan" for the one and "nan" for the other
    auto s64 = fn<int64_t(*)(double)>("string_from_f64");
    auto s32 = fn<int64_t(*)(float)>("string_from_f32");
    eq(s64(nan), "nan", "string_from_f64 nan");
    eq(s64(std::copysign(nan, -1.0)), "nan", "string_from_f64 nan with its sign set");
    eq(s32(std::copysign(float(nan), -1.0f)), "nan", "string_from_f32 nan with its sign set");
    eq(s64(-inf), "-inf", "string_from_f64 -inf");
    int64_t minus_nan; { const double d = std::copysign(nan, -1.0); std::memcpy(&minus_nan, &d, 8); }
    eq(fn<int64_t(*)(int64_t, int64_t)>("fmt1")(mk("%f"), minus_nan), "nan", "fmt1 %f nan with its sign set");
    check(val(ff(1e308, 12)).size() > 300, "f64 huge fits");
    check(val(ff(-1.7976931348623157e308, 12)).size() > 300, "f64 max fits");

    // ---- math ----
    auto d1 = [](const char* n) { return fn<double(*)(double)>(n); };
    auto d2 = [](const char* n) { return fn<double(*)(double,double)>(n); };
    auto d3 = [](const char* n) { return fn<double(*)(double,double,double)>(n); };
    auto f1 = [](const char* n) { return fn<float(*)(float)>(n); };
    auto f2 = [](const char* n) { return fn<float(*)(float,float)>(n); };
    auto f3 = [](const char* n) { return fn<float(*)(float,float,float)>(n); };
    auto i1 = [](const char* n) { return fn<int64_t(*)(int64_t)>(n); };
    auto i2 = [](const char* n) { return fn<int64_t(*)(int64_t,int64_t)>(n); };
    auto i3 = [](const char* n) { return fn<int64_t(*)(int64_t,int64_t,int64_t)>(n); };
    if (g_fail) return 1;
    const double PI = 3.14159265358979323846;
    check(near(d2("atan2_f64")(1, 1), PI / 4), "atan2_f64");
    check(near(d1("asin_f64")(1), PI / 2), "asin_f64");
    check(near(d1("acos_f64")(1), 0), "acos_f64");
    check(std::isnan(d1("asin_f64")(2)), "asin domain");
    check(std::isnan(d1("acos_f64")(-2)), "acos domain");
    check(near(d1("atan_f64")(1), PI / 4), "atan_f64");
    check(near(d1("exp_f64")(0), 1), "exp_f64");
    check(near(d1("log_f64")(1), 0), "log_f64");
    check(std::isinf(d1("log_f64")(0)), "log(0) inf");
    check(std::isnan(d1("log_f64")(-1)), "log(-1) nan");
    check(near(d1("log2_f64")(8), 3), "log2_f64");
    check(near(d1("log10_f64")(1000), 3), "log10_f64");
    check(near(d2("fmod_f64")(10.5, 3), 1.5), "fmod_f64");
    check(std::isnan(d2("fmod_f64")(1, 0)), "fmod by zero");
    check(near(d1("round_f64")(-2.5), -3), "round_f64 half away");
    check(near(d1("trunc_f64")(-3.9), -3), "trunc_f64");
    check(near(d2("hypot_f64")(3, 4), 5), "hypot_f64");
    check(near(d2("min_f64")(1, 2), 1) && near(d2("max_f64")(1, 2), 2), "min/max f64");
    check(near(d3("clamp_f64")(5, 0, 1), 1) && near(d3("clamp_f64")(-5, 0, 1), 0) && near(d3("clamp_f64")(.5, 0, 1), .5), "clamp_f64");
    check(near(d3("lerp_f64")(0, 10, 0.25), 2.5), "lerp_f64");
    check(near(d3("lerp_f64")(0, 10, 0), 0) && near(d3("lerp_f64")(0, 10, 1), 10), "lerp_f64 ends");
    check(f1("floor")(1.5f) == 1.f && f1("ceil")(1.5f) == 2.f && f1("round")(1.5f) == 2.f && f1("abs")(-1.f) == 1.f, "f32 floor/ceil/round/abs");
    check(f2("pow")(2.f, 10.f) == 1024.f, "f32 pow");
    check(std::fabs(f2("atan2")(1.f, 1.f) - float(PI / 4)) < 1e-6f, "f32 atan2");
    check(std::fabs(f1("exp")(1.f) - 2.7182817f) < 1e-6f && f1("log")(1.f) == 0.f, "f32 exp/log");
    check(f2("fmod")(7.f, 4.f) == 3.f, "f32 fmod");
    check(f2("min_f32")(1.f, 2.f) == 1.f && f2("max_f32")(1.f, 2.f) == 2.f, "min/max f32");
    check(f3("clamp_f32")(9.f, 0.f, 1.f) == 1.f && f3("clamp_f32")(-9.f, 0.f, 1.f) == 0.f, "clamp_f32");
    check(f3("lerp_f32")(0.f, 4.f, 0.5f) == 2.f, "lerp_f32");
    check(i2("min_i64")(-1, 1) == -1 && i2("max_i64")(-1, 1) == 1, "min/max i64");
    check(i3("clamp_i64")(50, 0, 10) == 10 && i3("clamp_i64")(-50, 0, 10) == 0 && i3("clamp_i64")(5, 0, 10) == 5, "clamp_i64");
    check(i1("sign_i64")(-9) == -1 && i1("sign_i64")(0) == 0 && i1("sign_i64")(INT64_MAX) == 1 && i1("sign_i64")(INT64_MIN) == -1, "sign_i64");

    ember::ext_string::reset();
    std::printf(g_fail ? "ext_addons_test: FAIL\n" : "ext_addons_test: PASS\n");
    return g_fail;
}
