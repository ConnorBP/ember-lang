// native_call_generic: one general call of a native function by the machine's own calling rules.
//
// The ThinIR interpreter calls natives through a list of typed shapes (call_native_typed in thin_interp.cpp). That list is
// the only way in WebAssembly, where a call through a pointer must match the callee's exact types. Natively the machine's
// rules can be applied directly: this file places up to 16 arguments (whole numbers and pointers as 64-bit words, f32 and
// f64) in the registers and stack slots the platform's C calling convention names, calls, and returns the value.
//
// Supported: x86-64 System V and AArch64 AAPCS on Linux (native_call_generic_available()). Win64 and the Apple
// AArch64 convention (stack arguments packed by size) are not built here: they report "unavailable" and the typed list
// stays the only way. WebAssembly reports "unavailable".
#pragma once
#include <cstddef>
#include <cstdint>

namespace ember {

enum class GenArgK : uint8_t { Int, F32, F64 };   // Int: a 64-bit whole number or a pointer
enum class GenRetK : uint8_t { Void, Int, F32, F64 };

struct GenArg {
    GenArgK k = GenArgK::Int;
    uint64_t bits = 0;   // Int: the word; F32: the float's bits in the low 32; F64: the double's bits
};
struct GenRet {
    uint64_t i = 0;   // Int result (rax / x0)
    double f = 0.0;   // F32 result widened to double, or the F64 result
};

constexpr size_t kGenericNativeMaxArgs = 16;

// True when this build has a general call for the platform's rules.
bool native_call_generic_available();
// Calls fn with the arguments. Returns false (nothing called) when unavailable or n > kGenericNativeMaxArgs.
bool native_call_generic(void* fn, const GenArg* args, size_t n, GenRetK ret, GenRet& out);

}  // namespace ember
