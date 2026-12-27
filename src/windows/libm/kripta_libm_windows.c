/* Copyright (c) 2026 Kripta Studios
 * SPDX-License-Identifier: AGPL-3.0-only */
/* KX: las funciones matemáticas de Windows (UCRT) no redondean como las de glibc: en unas pocas páginas cambiaba algún píxel de
 * un degradado o de una curva. Aquí están las que usa el motor, con las cuentas de glibc 2.28 en adelante, para que un
 * documento se dibuje igual en Windows y en Linux x86-64, bit a bit. exp, exp2, log, log2, pow y powf son las de Arm, que son
 * las de glibc, y como allí hay dos variantes: con FMA y sin él, según el procesador. hypot y log10 repiten sus cuentas.
 * sin, cos y sincos son las de glibc, también con sus dos variantes. tan, asin, acos y atan2 se calculan con 64 bits de mantisa
 * y se redondean: coinciden con glibc salvo en uno de cada mil valores, en el último bit.
 *
 * Tienen el nombre de siempre a propósito: el enlazador las prefiere a las del sistema y el motor no cambia. Se compilan sin
 * -ffast-math (CMakeLists.txt), que desharía las compensaciones. */
#include "libm.h"

#define KW_ELIGE(f) (kw_fma() ? kw_##f##_fma : kw_##f##_sse2)
static inline int kw_fma(void) {
    static int sabe; /* 0 sin mirar, 1 no, 2 sí. Dos hilos a la vez escriben lo mismo. */
    int s = __atomic_load_n(&sabe, __ATOMIC_RELAXED);
    if (__builtin_expect(!s, 0)) {
        __builtin_cpu_init();
        s = __builtin_cpu_supports("fma") && __builtin_cpu_supports("avx2") ? 2 : 1;
        __atomic_store_n(&sabe, s, __ATOMIC_RELAXED);
    }
    return s == 2;
}

double exp(double x) { return KW_ELIGE(exp)(x); }
double exp2(double x) { return kw_exp2_sse2(x); } /* glibc no tiene variante con FMA */
double log(double x) { return KW_ELIGE(log)(x); }
double log2(double x) { return KW_ELIGE(log2)(x); }
double pow(double x, double y) { return KW_ELIGE(pow)(x, y); }
float powf(float x, float y) { return KW_ELIGE(powf)(x, y); }

double log10(double x) {
    uint64_t u = asuint64(x);
    int k = 0;
    if (u >> 63 || u == 0) return u << 1 ? __math_invalid(x) : -HUGE_VAL;
    if (u >= 0x7ff0000000000000u) return x + x;
    if (u < 0x0010000000000000u) {
        k = -54;
        u = asuint64(x * 0x1p54);
    }
    k += (int)(u >> 52) - 1023;
    const int i = k < 0;
    const double y = (double)(k + i);
    x = asdouble((u & 0x000fffffffffffffu) | (uint64_t)(0x3ff - i) << 52);
    const double z = y * 3.69423907715893078616e-13 + 4.34294481903251816668e-01 * log(x);
    return z + y * 3.01029995663611771306e-01;
}

/* Borges, «An Improved Algorithm for hypot(a,b)», 2019. */
static double kw_hypot(double a, double b) {
    const double h = sqrt(a * a + b * b);
    double t1, t2;
    if (h <= 2.0 * b) {
        const double d = h - b;
        t1 = a * (2.0 * d - a);
        t2 = (d - 2.0 * (a - b)) * d;
    } else {
        const double d = h - a;
        t1 = 2.0 * d * (a - 2.0 * b);
        t2 = (4.0 * d - b) * b + d * d;
    }
    return h - (t1 + t2) / (2.0 * h);
}
double hypot(double x, double y) {
    x = fabs(x);
    y = fabs(y);
    if (isinf(x) || isinf(y)) return HUGE_VAL;
    if (isnan(x) || isnan(y)) return x + y;
    const double a = x < y ? y : x, b = x < y ? x : y;
    if (a > 0x1p+511) return b <= a * 0x1p-54 ? a + b : kw_hypot(a * 0x1p-600, b * 0x1p-600) * 0x1p+600;
    if (b < 0x1p-459) return b <= a * 0x1p-54 ? a + b : kw_hypot(a * 0x1p+600, b * 0x1p+600) * 0x1p-600;
    return b <= a * 0x1p-54 ? a + b : kw_hypot(a, b);
}

double sin(double x) { return KW_ELIGE(sin)(x); }
double cos(double x) { return KW_ELIGE(cos)(x); }
void sincos(double x, double *s, double *c) { KW_ELIGE(sincos)(x, s, c); }
double tan(double x) { return (double)tanl(x); }
double asin(double x) { return (double)asinl(x); }
double acos(double x) { return (double)acosl(x); }
double atan2(double y, double x) { return (double)atan2l(y, x); }
