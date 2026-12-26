// native_call_generic_test: the general native call against the compiler's own call, for about 40 signatures.
//
// Every function mixes all its arguments (so a swapped, dropped or misplaced one changes the result), and each is called
// twice with the same values: directly through its C type, and through native_call_generic. The shapes cover the
// register/stack boundary of both supported conventions (6 or 8 whole-number registers, 8 float registers), f32 and f64
// in every position, pointers, up to 16 arguments, and every return kind.
//
//   native_call_generic_test            exits 0 when every signature agrees
//   native_call_generic_test --swap     control: the generic call gets the first two floating arguments of the same size
//                                       swapped; the table must then FAIL (exit 1), which is what the CTest expects.
#include "native_call_generic.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

using namespace ember;

namespace {

double g_sink = 0;   // what a void function leaves behind

template <class T> constexpr GenArgK kind_of() {
    if constexpr (std::is_same_v<T, float>) return GenArgK::F32;
    else if constexpr (std::is_same_v<T, double>) return GenArgK::F64;
    else return GenArgK::Int;
}
template <class T> constexpr GenRetK ret_kind_of() {
    if constexpr (std::is_void_v<T>) return GenRetK::Void;
    else if constexpr (std::is_same_v<T, float>) return GenRetK::F32;
    else if constexpr (std::is_same_v<T, double>) return GenRetK::F64;
    else return GenRetK::Int;
}

// Folds every argument, in order and with its position, into one result.
template <class R, class... A> R body(A... a) {
    uint64_t ai = 0x1234567;   // unsigned: the folding wraps and must not be a signed overflow
    double af = 0.5;
    size_t idx = 0;
    auto mix = [&](auto v) {
        ++idx;
        using V = decltype(v);
        if constexpr (std::is_pointer_v<V>) ai = ai * 131 + uint64_t(reinterpret_cast<uintptr_t>(v)) * uint64_t(idx);
        else if constexpr (std::is_floating_point_v<V>) af = af * 1.25 + double(v) * double(idx);
        else ai = ai * 131 + uint64_t(int64_t(v)) * uint64_t(idx);
    };
    (mix(a), ...);
    if constexpr (std::is_void_v<R>) g_sink = double(ai % 1000003u) + af;
    else if constexpr (std::is_same_v<R, float>) return float(double(ai % 100003u) * 0.001 + af);
    else if constexpr (std::is_same_v<R, double>) return double(ai % 100003u) * 0.001 + af;
    else return int64_t(ai ^ uint64_t(int64_t(af * 1000.0)));
}

// The test value of argument i of kind T.
template <class T> T value_of(size_t i) {
    if constexpr (std::is_same_v<T, float>) return float(0.37 * double(i) + 0.11);
    else if constexpr (std::is_same_v<T, double>) return 1.5 + 0.77 * double(i);
    else if constexpr (std::is_pointer_v<T>) return reinterpret_cast<T>(uintptr_t(0x10000 + 24 * i));
    else return T(int64_t(i) * 1000003 + 7 - int64_t(i % 3) * 5000000000ll);
}

struct Case {
    std::string name;
    void* fn;
    std::vector<GenArgK> kinds;
    GenRetK ret;
    std::vector<GenArg> args;
    // Calls the function directly with the case's values; stores its result.
    void (*direct)(void* fn, GenRet& out) = nullptr;
};

template <class R, class... A, size_t... I> void direct_impl(void* fn, GenRet& out, std::index_sequence<I...>) {
    using F = R (*)(A...);
    if constexpr (std::is_void_v<R>) {
        g_sink = 0;
        reinterpret_cast<F>(fn)(value_of<A>(I)...);
        out.f = g_sink;
    } else if constexpr (std::is_same_v<R, float> || std::is_same_v<R, double>) {
        out.f = double(reinterpret_cast<F>(fn)(value_of<A>(I)...));
    } else {
        out.i = uint64_t(reinterpret_cast<F>(fn)(value_of<A>(I)...));
    }
}
template <class R, class... A> void direct_call(void* fn, GenRet& out) {
    direct_impl<R, A...>(fn, out, std::index_sequence_for<A...>{});
}

template <class T> uint64_t bits_of(T v) {
    if constexpr (std::is_same_v<T, float>) { uint32_t b; std::memcpy(&b, &v, 4); return b; }
    else if constexpr (std::is_same_v<T, double>) { uint64_t b; std::memcpy(&b, &v, 8); return b; }
    else if constexpr (std::is_pointer_v<T>) return uint64_t(reinterpret_cast<uintptr_t>(v));
    else return uint64_t(int64_t(v));
}

template <class R, class... A> Case make(const char* name) {
    Case c;
    c.name = name;
    c.fn = reinterpret_cast<void*>(&body<R, A...>);
    c.ret = ret_kind_of<R>();
    c.direct = &direct_call<R, A...>;
    size_t i = 0;
    ((c.kinds.push_back(kind_of<A>()), c.args.push_back(GenArg{kind_of<A>(), bits_of<A>(value_of<A>(i++))})), ...);
    return c;
}

using I = int64_t;
using F = float;
using D = double;
using P = void*;

#define SIG(R, ...) cases.push_back(make<R, ##__VA_ARGS__>(#R "(" #__VA_ARGS__ ")"))

std::vector<Case> all_cases() {
    std::vector<Case> cases;
    SIG(I);
    SIG(D);
    SIG(F);
    SIG(void);
    SIG(I, I);
    SIG(I, P, I);
    SIG(I, P, I, P, I);
    SIG(I, I, I, I, I, I);                      // five whole numbers
    SIG(I, I, I, I, I, I, I);                   // six: every integer register of x86-64
    SIG(I, I, I, I, I, I, I, I);                // seven: the first on the stack on x86-64
    SIG(I, I, I, I, I, I, I, I, I);             // eight: every integer register of AArch64
    SIG(I, I, I, I, I, I, I, I, I, I);          // nine: the first on the stack on AArch64
    SIG(I, I, I, I, I, I, I, I, I, I, I, I, I, I, I, I, I);   // sixteen
    SIG(void, I, I, I, I, I, I, I, I, I, I);
    SIG(I, I, F);                               // the shader failure: whole number then float
    SIG(I, F, I);
    SIG(I, F, F, F, F);                         // four floats
    SIG(I, F, F, F, F, F, F, F, F);             // eight floats: every vector register
    SIG(I, F, F, F, F, F, F, F, F, F);          // nine: the last on the stack
    SIG(I, D, D, D, D, D, D, D, D, D, D);       // ten doubles
    SIG(F, F, F);
    SIG(F, I, I, F);
    SIG(F, F, I, F, I, F, I);
    SIG(F, D, F, D, F, D, F, D, F, D, F);
    SIG(D, D);
    SIG(D, D, D);
    SIG(D, F, D);
    SIG(D, D, F);
    SIG(D, I, D, I, D, I, D, I, D);
    SIG(D, I, I, I, I, I, I, I, I, D, D);       // whole numbers fill, doubles stay in vector registers
    SIG(D, I, I, I, I, I, I, I, I, I, I, D, D, D);
    SIG(void, I, I, F);
    SIG(void, I, I, I, F);
    SIG(void, I, I, I, D);
    SIG(void, F, F);
    SIG(void, D, I, F, P);
    SIG(I, P, I, F, D, P, I, F, D);
    SIG(I, I, D, I, F, I, D, I, F, I, D, I, F, I, D, I);      // sixteen, alternating
    SIG(I, F, F, F, F, F, F, F, F, I, I, I, I, I, I, I);      // 8 floats, 7 whole numbers
    SIG(I, F, F, F, F, F, F, F, F, I, I, I, I, I, I, I, I);   // sixteen: floats full, whole numbers spill on AArch64
    SIG(I, D, D, D, D, D, D, D, D, I, I, I, I, I, I, I, I);   // sixteen with doubles
    SIG(F, I, I, I, I, I, I, I, I, I, F, F, F, F, F, F, F);   // sixteen mixed, both classes on the stack
    SIG(D, D, D, D, D, D, D, D, D, D, D, D, D, D, D, D, D);   // sixteen doubles
    SIG(F, F, F, F, F, F, F, F, F, F, F, F, F, F, F, F, F);   // sixteen floats
    return cases;
}

struct ThrownThroughCall { int64_t sum; };
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
int64_t throws_twelve(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, int64_t f, int64_t g, int64_t h, int64_t i, int64_t j,
                      int64_t k, int64_t l) {
    throw ThrownThroughCall{a + b + c + d + e + f + g + h + i + j + k + l};
}

bool close_enough(const Case& c, const GenRet& a, const GenRet& b) {
    switch (c.ret) {
        case GenRetK::Void: return std::memcmp(&a.f, &b.f, 8) == 0;
        case GenRetK::Int: return a.i == b.i;
        default: return std::memcmp(&a.f, &b.f, 8) == 0;   // identical bits, not "nearly"
    }
}

}  // namespace

int main(int argc, char** argv) {
    const bool swap = argc > 1 && std::strcmp(argv[1], "--swap") == 0;
    if (!native_call_generic_available()) { std::printf("native_call_generic: not available on this platform: nothing to test\n"); return 0; }
    std::vector<Case> cases = all_cases();
    int bad = 0, swapped = 0;
    for (Case& c : cases) {
        std::vector<GenArg> args = c.args;
        if (swap) {   // the control: two floating arguments of one size trade places
            size_t first = args.size();
            for (size_t i = 0; i < args.size(); ++i) {
                if (args[i].k == GenArgK::Int) continue;
                if (first == args.size()) { first = i; continue; }
                if (args[i].k == args[first].k) { std::swap(args[i].bits, args[first].bits); ++swapped; break; }
            }
        }
        GenRet want, got;
        c.direct(c.fn, want);
        GenRet tmp;
        g_sink = 0;
        if (!native_call_generic(c.fn, args.data(), args.size(), c.ret, tmp)) { std::printf("FAIL %s: not called\n", c.name.c_str()); ++bad; continue; }
        got = tmp;
        if (c.ret == GenRetK::Void) got.f = g_sink;
        if (!close_enough(c, want, got)) {
            std::printf("FAIL %s: direct %lld / %.17g, generic %lld / %.17g\n", c.name.c_str(), (long long)want.i, want.f, (long long)got.i, got.f);
            ++bad;
        }
    }
    // More than 16 arguments are refused, nothing is called.
    GenArg many[17];
    GenRet r;
    if (native_call_generic(cases[0].fn, many, 17, GenRetK::Int, r)) { std::printf("FAIL: 17 arguments were accepted\n"); ++bad; }
    // An exception a native throws passes through the general call to the caller (a native may refuse an allocation or run
    // script code that traps), with arguments on the stack, and the values the caller keeps over the call are still there.
    {
        GenArg a[12];
        for (int i = 0; i < 12; ++i) a[i] = GenArg{GenArgK::Int, uint64_t(i + 1)};
        volatile uint64_t k1 = 0x1111, k2 = 0x2222, k3 = 0x3333;
        uint64_t l1 = k1, l2 = k2, l3 = k3;
        bool caught = false;
        try {
            GenRet er;
            native_call_generic(reinterpret_cast<void*>(&throws_twelve), a, 12, GenRetK::Int, er);
        } catch (const ThrownThroughCall& e) {
            caught = e.sum == 78;   // 1 + 2 + ... + 12: every argument arrived before the throw
        }
        if (!caught) { std::printf("FAIL: an exception thrown by the callee did not arrive with its value\n"); ++bad; }
        if (l1 + l2 + l3 != k1 + k2 + k3 || l1 != 0x1111 || l3 != 0x3333) { std::printf("FAIL: the caller's values changed over a throwing call\n"); ++bad; }
    }
    std::printf("native_call_generic: %zu signatures, %d failed%s\n", cases.size(), bad, swap ? " (swap control)" : "");
    if (swap && swapped == 0) { std::printf("control did not swap anything\n"); return 2; }
    return bad ? 1 : 0;
}
