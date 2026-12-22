/* SPDX-License-Identifier: AGPL-3.0-only */
/* x86-64: el mismo dibujo y la misma velocidad con cualquier -march (Kripta Studios).
 *
 * 1. Variantes elegidas al ejecutar. BP_X86_VERSION(tipo, f, (parámetros), (argumentos)), detrás de la función
 *    estática f, compila otra copia de f, con todo lo que llama, para AVX2 y FMA; BP_X86_FN(f) es la que conviene a la
 *    CPU y BP_X86_LLAMAR(f, (argumentos)) la llama (el compilador puede integrarla). Si el build ya es para AVX2 y FMA, o no es x86-64, no hay copia y BP_X86_FN(f) es f.
 *    BP_X86_INTEGRAR, delante de una función a la que f llama a través de otra: clang solo integra en la copia las
 *    llamadas directas de f, y las demás quedarían sin FMA.
 * 2. Sumas fundidas escritas a mano. Con -ffast-math, clang y GCC funden a * b + c en una sola instrucción si la CPU
 *    de destino tiene FMA, cada uno a su manera, y el resultado cambia en el último bit: un build x86-64 genérico, uno
 *    nativo, el de arm64 con GCC y el de arm64 con clang daban píxeles distintos. En las cuentas donde ese bit llega
 *    al píxel, x86-64 y arm64 con GCC funden siempre y en el orden de clang en arm64. En lo demás (clang en arm64,
 *    otras arquitecturas), las macros son la expresión de siempre y decide el compilador. Sin FMA en la CPU, GCC llama
 *    a libm en x86-64: más lento, pero con el mismo resultado; arm64 siempre tiene FMA. */
#ifndef KRIPTA_X86_H
#define KRIPTA_X86_H

#if defined(__x86_64__) && defined(__GNUC__)
#if defined(__AVX2__) && defined(__FMA__)
static inline int bp_x86_v3(void) { return 1; }
#define BP_X86_VERSION(tipo, f, params, args)
#define BP_X86_FN(f) f
#define BP_X86_INTEGRAR
#define BP_X86_LLAMAR(f, args) f args
#else
#define BP_X86_ELEGIR 1
static inline int bp_x86_v3(void) { return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma"); }
#define BP_X86_VERSION(tipo, f, params, args) \
    __attribute__((target("avx2,fma"), flatten)) static tipo f##_v3 params { return f args; }
#define BP_X86_FN(f) (bp_x86_v3() ? f##_v3 : f)
#define BP_X86_INTEGRAR __attribute__((always_inline))
#define BP_X86_LLAMAR(f, args) do { if (bp_x86_v3()) f##_v3 args; else f args; } while (0)
#endif
#else
#define BP_X86_VERSION(tipo, f, params, args)
#define BP_X86_FN(f) f
#define BP_X86_INTEGRAR
#define BP_X86_LLAMAR(f, args) f args
#endif

#if (defined(__x86_64__) && defined(__GNUC__)) || (defined(__aarch64__) && defined(__GNUC__) && !defined(__clang__))
/* El valor ya redondeado: el compilador no puede reasociarlo ni fundirlo con lo que sigue. */
#if defined(__x86_64__)
#define BP_FIJARF(x) __asm__("" : "+x"(x))
/* El orden de clang en arm64: el producto de BP_ALFAF, que quien llama usa otra vez, sin fundir */
#define BP_ALFAF(sa, ba) bp_fijo_f((sa) + bp_fijo_f((ba) * (1.0f - (sa))))
#define BP_SOBREF(d, wd, s, ws) __builtin_fmaf((d), (wd), (s) * (ws))
#else
#define BP_FIJARF(x) __asm__("" : "+w"(x))
#define BP_ALFAF(sa, ba) BP_SUMAF(sa, ba, 1.0f - (sa))
#define BP_SOBREF(d, wd, s, ws) BP_SP2F(d, wd, s, ws)
#endif
static inline float bp_fijo_f(float x) { BP_FIJARF(x); return x; }
#define BP_FIJOF(x) bp_fijo_f(x)
#define BP_MASF(a, b, c) __builtin_fmaf((a), (b), (c))
#define BP_MAS(a, b, c) __builtin_fma((a), (b), (c))
/* c + a * b */
#define BP_SUMAF(c, a, b) __builtin_fmaf((a), (b), (c))
#define BP_SUMA(c, a, b) __builtin_fma((a), (b), (c))
/* c - a * b */
#define BP_RESTAF(c, a, b) __builtin_fmaf(-(a), (b), (c))
/* c + n / d */
#define BP_SUMA_COCF(c, n, d) __builtin_fmaf(bp_fijo_f(n), bp_fijo_f(1.0f / (d)), (c))
/* 1 - p - q */
#define BP_RESTOF(p, q) bp_fijo_f(1.0f - bp_fijo_f((p) + (q)))
/* a * x + b * y + c */
#define BP_AFIN(a, x, b, y, c) BP_SUMA(BP_MAS(a, x, c), b, y)
/* a * b + c * d * e */
#define BP_SP23F(a, b, c, d, e) BP_SUMAF((a) * (b), (d) * (e), c)
/* d * inv_a + s * a, con inv_a = 1 - a */
#define BP_MEZCLAF(d, inv_a, s, a) BP_MASF(d, inv_a, (s) * (a))
/* Composición sobre un fondo no opaco: BP_ALFAF, el alfa sa + ba * (1 - sa); BP_SOBREF, d * wd + s * ws */
#else
#define BP_FIJARF(x) ((void)0)
#define BP_FIJOF(x) (x)
#define BP_MASF(a, b, c) ((a) * (b) + (c))
#define BP_MAS(a, b, c) ((a) * (b) + (c))
#define BP_SUMAF(c, a, b) ((c) + (a) * (b))
#define BP_SUMA(c, a, b) ((c) + (a) * (b))
#define BP_RESTAF(c, a, b) ((c) - (a) * (b))
#define BP_SUMA_COCF(c, n, d) ((c) + ((n) / (d)))
#define BP_RESTOF(p, q) (1.0f - (p) - (q))
#define BP_AFIN(a, x, b, y, c) ((a) * (x) + (b) * (y) + (c))
#define BP_SP23F(a, b, c, d, e) ((a) * (b) + (c) * (d) * (e))
#define BP_MEZCLAF(d, inv_a, s, a) ((d) * (inv_a) + (s) * (a))
#define BP_ALFAF(sa, ba) ((sa) + (ba) * (1.0f - (sa)))
#define BP_SOBREF(d, wd, s, ws) ((d) * (wd) + (s) * (ws))
#endif
/* a0 * b0 + a1 * b1 (+ a2 * b2 (+ a3 * b3)) */
#define BP_SP2F(a0, b0, a1, b1) BP_SUMAF((a0) * (b0), a1, b1)
#define BP_SP3F(a0, b0, a1, b1, a2, b2) BP_SUMAF(BP_SP2F(a0, b0, a1, b1), a2, b2)
#define BP_SP4F(a0, b0, a1, b1, a2, b2, a3, b3) BP_SUMAF(BP_SP3F(a0, b0, a1, b1, a2, b2), a3, b3)
#define BP_LUMF(r, g, b) BP_SP3F(0.30f, r, 0.59f, g, 0.11f, b)

#endif /* KRIPTA_X86_H */
