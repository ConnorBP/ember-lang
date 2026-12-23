# musl_libm

The C files of musl libc (1.2.x, as shipped with Emscripten) for sin, cos, tan, asin, acos, atan, atan2, exp, log,
log2, log10, pow, hypot and the float versions sinf, cosf, tanf, atanf, atan2f, expf, logf, powf, with the helpers
(`__sin`, `__cos`, `__tan`, `__sindf`, `__cosdf`, `__tandf`, `__rem_pio2*`, `__math_*`) and the data tables they need.
They are the maths natives of Ember (`extensions/math/ext_math.cpp`), so a cart gets the same bits from glibc, macOS,
MinGW, the JIT on ARM64 and the web modules (GA-POCKET-08). Licence: `COPYRIGHT` (MIT, with the notices of the parts
derived from FreeBSD msun and the ARM Optimized Routines).

Changes against musl, none that touches a result (in a function body only the one line named last):

- `libm.h` is a small own file with only what these files use (no `<endian.h>`, no `fp_arch.h`, no long double).
- `ember_musl_prefix.h` is force-included (`-include`): it includes the system headers first, gives every symbol the
  prefix `ember_musl_` (no clash with the system libm), empties `hidden` and `weak_alias`, and undefines
  `__FP_FAST_FMA`, which the compiler sets on AArch64 and with `-mfma`, so every platform takes the plain path.
- `<features.h>` and `hidden` are removed from the `*_data.h` headers.
- Build with `-ffp-contract=off` on every compiler, never with fast-math (see `CMakeLists.txt`, `ember_musl_libm`).
- `ember_musl_libm.h` declares the exported functions.
- `atanf.c` calls `fp_force_evalf` where musl has `FORCE_EVAL`: the same call, without the macro's unused double branch,
  which a scanner takes for an overflow.

sqrt, floor, ceil, trunc, round, fabs and fmod are exact in every libm and stay the system's.
