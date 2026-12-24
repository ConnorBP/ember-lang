/* The maths natives of Ember, one set of numbers on every platform (GA-POCKET-08). These are musl's functions
 * (thirdparty/musl_libm), compiled with -ffp-contract=off and no fused multiply-add, under a private prefix. */
#ifndef EMBER_MUSL_LIBM_H
#define EMBER_MUSL_LIBM_H
#ifdef __cplusplus
extern "C" {
#endif
double ember_musl_sin(double);   double ember_musl_cos(double);   double ember_musl_tan(double);
double ember_musl_asin(double);  double ember_musl_acos(double);  double ember_musl_atan(double);
double ember_musl_atan2(double, double);
double ember_musl_exp(double);   double ember_musl_log(double);   double ember_musl_log2(double);
double ember_musl_log10(double); double ember_musl_pow(double, double);
double ember_musl_hypot(double, double);
float ember_musl_sinf(float);    float ember_musl_cosf(float);    float ember_musl_tanf(float);
float ember_musl_atanf(float);   float ember_musl_atan2f(float, float);
float ember_musl_expf(float);    float ember_musl_logf(float);    float ember_musl_powf(float, float);
#ifdef __cplusplus
}
#endif
#endif
