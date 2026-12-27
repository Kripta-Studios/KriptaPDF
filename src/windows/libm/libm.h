/* Copyright (c) 2026 Kripta Studios
 * SPDX-License-Identifier: AGPL-3.0-only */
/* KX: lo que piden las funciones de Arm (SPDX MIT, cada una en su fichero) para compilarse solas. */
#ifndef KW_LIBM_H
#define KW_LIBM_H
#include <float.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

#define WANT_ROUNDING 1
#define TOINT_INTRINSICS 0
#define predict_false(x) __builtin_expect(!!(x), 0)
#define eval_as_double(x) ((double)(x))
#define eval_as_float(x) ((float)(x))
#define fp_force_eval(x) ((void)(x))
#define KW_UNIR(a, b) a##b
#define KW_UNIR2(a, b) KW_UNIR(a, b)
#define KW(f) KW_UNIR2(kw_##f, KW_VARIANTE)

static inline uint64_t asuint64(double x) { uint64_t u; memcpy(&u, &x, 8); return u; }
static inline double asdouble(uint64_t u) { double x; memcpy(&x, &u, 8); return x; }
static inline uint32_t asuint(float x) { uint32_t u; memcpy(&u, &x, 4); return u; }
static inline float asfloat(uint32_t u) { float x; memcpy(&x, &u, 4); return x; }
static inline double fp_barrier(double x) { volatile double y = x; return y; }
static inline float fp_barrierf(float x) { volatile float y = x; return y; }
static inline int issignaling_inline(double x) { (void)x; return 0; }
static inline int issignalingf_inline(float x) { (void)x; return 0; }
static inline double __math_oflow(uint32_t s) { return s ? -HUGE_VAL : HUGE_VAL; }
static inline double __math_uflow(uint32_t s) { return s ? -0.0 : 0.0; }
static inline float __math_oflowf(uint32_t s) { return s ? -HUGE_VALF : HUGE_VALF; }
static inline float __math_uflowf(uint32_t s) { return s ? -0.0f : 0.0f; }
static inline double __math_divzero(uint32_t s) { return s ? -HUGE_VAL : HUGE_VAL; }
static inline double __math_invalid(double x) { return isnan(x) ? x : asdouble(0xfff8000000000000u); }
static inline float __math_invalidf(float x) { return isnan(x) ? x : asfloat(0xffc00000u); }

#define KW_LISTA(v) \
    double kw_exp##v(double); double kw_log##v(double); double kw_log2##v(double); \
    double kw_pow##v(double, double); float kw_powf##v(float, float); \
    double kw_sin##v(double); double kw_cos##v(double); void kw_sincos##v(double, double *, double *);
KW_LISTA(_sse2)
KW_LISTA(_fma)
double kw_exp2_sse2(double);
#endif
