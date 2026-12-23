/* Force-included into every file of this folder (-include). It does three things so that the numbers are the same on
 * every platform and nothing clashes with the system's libm:
 *  1. includes the system headers first, so that their declarations (sin, cos, ...) are not renamed;
 *  2. gives every public and internal symbol the prefix ember_musl_ (sin -> ember_musl_sin, __sin -> ember_musl___sin);
 *  3. turns off the fused multiply-add paths (__FP_FAST_FMA is set by the compiler on AArch64 and with -mfma, never in
 *     the web build): the data tables and the code must all see the plain path. */
#ifndef EMBER_MUSL_PREFIX_H
#define EMBER_MUSL_PREFIX_H
#include <math.h>
#include <float.h>
#include <stdint.h>

/* strict C99 (CMAKE_C_STANDARD 99 with extensions off) does not define the M_ constants */
#ifndef M_PI_2
#define M_PI_2 1.57079632679489661923
#endif
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#undef __FP_FAST_FMA
#undef __FP_FAST_FMAF
#undef __FP_FAST_FMAL

#define hidden
#define weak_alias(a, b)

#define sin ember_musl_sin
#define cos ember_musl_cos
#define tan ember_musl_tan
#define asin ember_musl_asin
#define acos ember_musl_acos
#define atan ember_musl_atan
#define atan2 ember_musl_atan2
#define exp ember_musl_exp
#define log ember_musl_log
#define log2 ember_musl_log2
#define log10 ember_musl_log10
#define pow ember_musl_pow
#define hypot ember_musl_hypot
#define sinf ember_musl_sinf
#define cosf ember_musl_cosf
#define tanf ember_musl_tanf
#define atanf ember_musl_atanf
#define atan2f ember_musl_atan2f
#define expf ember_musl_expf
#define logf ember_musl_logf
#define powf ember_musl_powf

#define __sin ember_musl___sin
#define __cos ember_musl___cos
#define __tan ember_musl___tan
#define __sindf ember_musl___sindf
#define __cosdf ember_musl___cosdf
#define __tandf ember_musl___tandf
#define __rem_pio2 ember_musl___rem_pio2
#define __rem_pio2f ember_musl___rem_pio2f
#define __rem_pio2_large ember_musl___rem_pio2_large
#define __math_xflowf ember_musl___math_xflowf
#define __math_uflowf ember_musl___math_uflowf
#define __math_oflowf ember_musl___math_oflowf
#define __math_divzerof ember_musl___math_divzerof
#define __math_invalidf ember_musl___math_invalidf
#define __math_xflow ember_musl___math_xflow
#define __math_uflow ember_musl___math_uflow
#define __math_oflow ember_musl___math_oflow
#define __math_divzero ember_musl___math_divzero
#define __math_invalid ember_musl___math_invalid

#define __exp_data ember_musl___exp_data
#define __log_data ember_musl___log_data
#define __log2_data ember_musl___log2_data
#define __pow_log_data ember_musl___pow_log_data
#define __exp2f_data ember_musl___exp2f_data
#define __logf_data ember_musl___logf_data
#define __powf_log2_data ember_musl___powf_log2_data
/* the renamed public functions call each other (atan2 calls atan): declare them for strict C99 compilers */
#include "ember_musl_libm.h"
#endif
