/* SPDX-License-Identifier: AGPL-3.0-only */
/* x86-64: el mismo dibujo y la misma velocidad con cualquier -march (Kripta Studios).
 *
 * 1. Variantes elegidas al ejecutar. BP_X86_VERSION(tipo, f, (parámetros), (argumentos)), detrás de la función
 *    estática f, compila otra copia de f, con todo lo que llama, para AVX2 y FMA; BP_X86_FN(f) es la que conviene a la
 *    CPU. f##_v0 es la corriente, que no se integra en las copias de quien la llama: allí no se usa. Si el build ya es
 *    para AVX2 y FMA, o no es x86-64, no hay copias y BP_X86_FN(f) es f.
 *    BP_X86_VERSION_512 y BP_X86_FN_512, lo mismo con otra copia más, para AVX-512: donde el doble de ancho o sus
 *    máscaras se notan.
 *    BP_X86_AVX2, delante de una función escrita con intrínsecos de AVX2 y FMA: quien la llama mira bp_x86_v3().
 *    BP_X86_APARTE, delante de una función que ya elige su núcleo: no se integra en las copias de quien la llama.
 *    BP_X86_SUELTA, delante de una f que no debe integrarse en quien la llama: «noinline» a secas dejaría sus copias
 *    vacías, llamando a la corriente.
 *    Una copia no puede pasar ni recibir por valor vectores de más de 16 bytes de una función que no se integre en ella:
 *    sin AVX van por memoria y con AVX, en registros.
 *    BP_X86_FIRMA, delante de una función a la que una copia le pasa la dirección de uno de esos vectores: ni se integra
 *    ni cambia de parámetros. Con «noinline» a secas, GCC puede pasar el vector en lugar de su dirección (IPA-SRA).
 *    BP_X86_INTEGRAR, delante de una función a la que f llama a través de otra: clang solo integra en la copia las
 *    llamadas directas de f, y las demás quedarían sin FMA.
 * 2. Sumas fundidas escritas a mano. Con -ffast-math, clang y GCC funden a * b + c en una sola instrucción si la CPU
 *    de destino tiene FMA, cada uno a su manera, y el resultado cambia en el último bit según la CPU y el compilador.
 *    En las cuentas donde ese bit llega al píxel, x86-64 y arm64 con GCC funden siempre y en el orden de clang en
 *    arm64. Con clang en arm64 las macros hacen lo que clang elegía, salvo BP_LUMF, BP_SP4F y BP_FIJOF_GCC: en unos bucles
 *    las ordena de una forma y en otros de otra, y ahí se queda la expresión corriente, como en las demás arquitecturas.
 *    Sin FMA en la CPU, GCC llama a libm en x86-64: más lento, pero con el mismo resultado; arm64 siempre tiene FMA. */
#ifndef KRIPTA_X86_H
#define KRIPTA_X86_H

#include "kripta_profile.h"

#define BP_X86_FIRMA __attribute__((noinline))

#if defined(__x86_64__) && defined(__GNUC__)
#ifdef __clang__
/* Las sumas fundidas, antes del pragma: si clang las puede reordenar, las parte en un producto y una suma donde no hay FMA.
 * Lo demás sí se reordena (-fno-associative-math está en CMakeLists.txt). */
static inline __attribute__((always_inline)) float bp_fmaf(float a, float b, float c) { return __builtin_fmaf(a, b, c); }
static inline __attribute__((always_inline)) double bp_fma(double a, double b, double c) { return __builtin_fma(a, b, c); }
#pragma clang fp reassociate(on)
/* Al principio de una función: sus sumas, en el orden en que están escritas. GCC ya las deja así donde se usa. */
#define BP_EN_ORDEN _Pragma("clang fp reassociate(off)")
#else
#define bp_fmaf __builtin_fmaf
#define bp_fma __builtin_fma
#define BP_EN_ORDEN
#endif
/* Lo que se usa de la CPU: 0, SSE2; 1, SSSE3; 2, AVX2, FMA, BMI y POPCNT (toda CPU con AVX2 los tiene, y sin POPCNT cada cuenta
 * de bits es una llamada a libgcc); 3, también AVX-512 F, BW, DQ y VL. Se mira una vez, antes de main (kripta_x86.c). Las
 * pruebas lo bajan para comparar las rutas (tests/nivel.h). */
extern int bp_x86_nivel;
static inline int bp_x86_v2(void) { return bp_x86_nivel >= 1; }
static inline int bp_x86_v4(void) { return bp_x86_nivel >= 3; }
#if defined(__AVX2__) && defined(__FMA__)
static inline int bp_x86_v3(void) { return 1; }
#define BP_X86_AVX2
#define BP_X86_VERSION(tipo, f, params, args)
#define BP_X86_FN(f) f
#define BP_X86_INTEGRAR
#define BP_X86_APARTE
#define BP_X86_SUELTA __attribute__((noinline))
#else
#define BP_X86_ELEGIR 1
#define BP_X86_OBJETIVO "avx2,fma,bmi,bmi2,popcnt"
#define BP_X86_AVX2 __attribute__((target(BP_X86_OBJETIVO)))
static inline int bp_x86_v3(void) { return bp_x86_nivel >= 2; }
#define BP_X86_VERSION(tipo, f, params, args) \
    __attribute__((target(BP_X86_OBJETIVO), flatten)) static tipo f##_v3 params { return f args; } \
    __attribute__((noinline)) static tipo f##_v0 params { return f args; }
#define BP_X86_FN(f) (bp_x86_v3() ? f##_v3 : f##_v0)
#define BP_X86_INTEGRAR __attribute__((always_inline))
#define BP_X86_APARTE __attribute__((noinline))
#define BP_X86_SUELTA
#endif
#if defined(__AVX512F__) && defined(__AVX512BW__) && defined(__AVX512DQ__) && defined(__AVX512VL__)
#define BP_X86_VERSION_512(tipo, f, params, args) BP_X86_VERSION(tipo, f, params, args)
#define BP_X86_FN_512(f) BP_X86_FN(f)
#else
#define BP_X86_OBJETIVO_512 "avx512f,avx512bw,avx512dq,avx512vl,avx2,fma,bmi,bmi2,popcnt"
#define BP_X86_VERSION_512(tipo, f, params, args) BP_X86_VERSION(tipo, f, params, args) \
    __attribute__((target(BP_X86_OBJETIVO_512), flatten)) static tipo f##_v4 params { return f args; }
#define BP_X86_FN_512(f) (bp_x86_v4() ? f##_v4 : BP_X86_FN(f))
#endif
#else
/* WebAssembly no tiene sumas fundidas, y las de libm salen caras. En double el producto de dos float es exacto. */
static inline float bp_fmaf_en_double(float a, float b, float c) {
    float r = (float)((double)a * (double)b + (double)c);
    __asm__("" : "+" KRIPTA_REG_V(r));
    return r;
}
#define bp_fmaf(a, b, c) (KRIPTA_WEB ? bp_fmaf_en_double(a, b, c) : __builtin_fmaf(a, b, c))
#define bp_fma __builtin_fma
#define BP_EN_ORDEN
#define BP_X86_VERSION_512(tipo, f, params, args)
#define BP_X86_FN_512(f) BP_X86_FN(f)
#define BP_X86_VERSION(tipo, f, params, args)
#define BP_X86_FN(f) f
#define BP_X86_INTEGRAR
#define BP_X86_APARTE
#define BP_X86_SUELTA __attribute__((noinline))
#endif
/* s += p * w en un vector de cuatro float (bp_v4f). Sin fundir en x86-64, como el resto del motor (CMakeLists.txt); en arm64,
 * bp_stream.c lo define fundido. */
#define BP_MAS4(s, p, w) ((s) += (p) * (w))

#define BP_CLANG_A64 0 /* 1: clang en arm64 */
#if (defined(__x86_64__) || defined(__aarch64__) || KRIPTA_WEB) && defined(__GNUC__)
/* El valor ya redondeado: el compilador no puede reasociarlo ni fundirlo con lo que sigue. */
#if defined(__x86_64__)
#define BP_FIJARF(x) __asm__("" : "+x"(x))
#define BP_SUMA4_ORDEN 0
#define BP_PRODUCTO_SUELTO(v) ((void)0)
#define BP_INVERSO(d) (d)
#define BP_ENTRE(n, d, inv) ((void)(inv), (n) / (d))
#else
#define BP_FIJARF(x) __asm__("" : "+" KRIPTA_REG_V(x))
#define BP_SUMA4_ORDEN (KRIPTA_WEB ? 1 : 3) /* en la web, como clang en arm64 */
#define BP_PRODUCTO_SUELTO(v) BP_FIJARF(v)
static inline double bp_fijo_d(double x) { BP_FIJARF(x); return x; }
#define BP_INVERSO(d) bp_fijo_d(1.0 / (d))
#define BP_ENTRE(n, d, inv) ((n) * (inv))
#endif
static inline float bp_fijo_f(float x) { BP_FIJARF(x); return x; }
#if defined(__aarch64__) && defined(__clang__)
#undef BP_CLANG_A64
#define BP_CLANG_A64 1
#undef BP_SUMA4_ORDEN
#define BP_SUMA4_ORDEN 1
#undef BP_PRODUCTO_SUELTO
#define BP_PRODUCTO_SUELTO(v) __asm__("" : "+w"(v))
#undef BP_INVERSO
#define BP_INVERSO(d) (d)
#undef BP_ENTRE
#define BP_ENTRE(n, d, inv) ((void)(inv), (n) / (d))
/* Las barreras sueltas de los .c son para GCC: clang da lo mismo sin ellas, y añaden instrucciones en el texto y en las transparencias */
#undef BP_FIJARF
#define BP_FIJARF(x) ((void)0)
#endif
#define BP_FIJOF(x) bp_fijo_f(x)
#define BP_MASF(a, b, c) bp_fmaf((a), (b), (c))
#define BP_MAS(a, b, c) bp_fma((a), (b), (c))
/* c + a * b */
#define BP_SUMAF(c, a, b) bp_fmaf((a), (b), (c))
#define BP_SUMA(c, a, b) bp_fma((a), (b), (c))
/* c - a * b */
#define BP_RESTAF(c, a, b) bp_fmaf(-(a), (b), (c))
/* c + n / d */
#define BP_SUMA_COCF(c, n, d) bp_fmaf(bp_fijo_f(n), bp_fijo_f(1.0f / (d)), (c))
/* 1 - p - q */
#define BP_RESTOF(p, q) bp_fijo_f(1.0f - bp_fijo_f((p) + (q)))
/* a * x + b * y + c */
#define BP_AFIN(a, x, b, y, c) BP_SUMA(BP_MAS(a, x, c), b, y)
/* a * b + c * d * e */
#define BP_SP23F(a, b, c, d, e) BP_SUMAF((a) * (b), (d) * (e), c)
/* n / d para varios n, como lo deja cada compilador con -ffast-math: los float, por el inverso, salvo en clang para arm64; los double
 * (BP_INVERSO y BP_ENTRE), dividiendo, salvo en GCC para arm64. BP_PRODUCTO_SUELTO: el vector v no se funde con la suma que sigue; en
 * x86-64 nunca se funde. */
#define BP_INVERSOF(d) (BP_CLANG_A64 ? (d) : bp_fijo_f(1.0f / (d)))
#define BP_ENTREF(n, inv) (BP_CLANG_A64 ? (n) / (inv) : (n) * (inv))
/* d * inv_a + s * a, con inv_a = 1 - a */
#define BP_MEZCLAF(d, inv_a, s, a) BP_MASF(d, inv_a, (s) * (a))
/* cb + cs - 2 * cb * cs: clang en arm64 redondea el producto antes de restarlo */
#define BP_EXCLUSIONF(cb, cs) \
    (BP_CLANG_A64 ? bp_fijo_f((cb) + (cs)) - bp_fijo_f(2.0f * (cb) * (cs)) : BP_RESTAF((cb) + (cs), 2.0f * (cb), cs))
/* La luminosidad de p menos la de q: clang suma las diferencias de cada canal */
#define BP_DIFLUMF(p, q) \
    BP_SP3F(0.30f, bp_fijo_f((p)[0] - (q)[0]), 0.59f, bp_fijo_f((p)[1] - (q)[1]), 0.11f, bp_fijo_f((p)[2] - (q)[2]))
/* Lo mismo en Color y Luminosity: ahí clang en arm64 redondea los tres productos y suma verde, rojo y azul */
#define BP_DIFLUM_SUELTAF(p, q) (BP_CLANG_A64 ? \
    bp_fijo_f(bp_fijo_f(0.59f * ((p)[1] - (q)[1])) + bp_fijo_f(0.30f * ((p)[0] - (q)[0]))) + bp_fijo_f(0.11f * ((p)[2] - (q)[2])) : BP_DIFLUMF(p, q))
/* Composición sobre un fondo no opaco: el alfa sa + ba * (1 - sa), con el producto sin fundir porque quien llama lo usa
 * otra vez, y d * wd + s * ws */
#define BP_ALFAF(sa, ba) bp_fijo_f((sa) + bp_fijo_f((ba) * (1.0f - (sa))))
#define BP_SOBREF(d, wd, s, ws) bp_fmaf((d), (wd), (s) * (ws))
#else
#define BP_SUMA4_ORDEN 1
#define BP_FIJARF(x) ((void)0)
#define BP_FIJOF(x) (x)
#define BP_MASF(a, b, c) ((a) * (b) + (c))
#define BP_MAS(a, b, c) ((a) * (b) + (c))
#define BP_SUMAF(c, a, b) ((c) + (a) * (b))
#define BP_SUMA(c, a, b) ((c) + (a) * (b))
#define BP_RESTAF(c, a, b) ((c) - (a) * (b))
#define BP_SUMA_COCF(c, n, d) ((c) + ((n) / (d)))
#define BP_INVERSOF(d) (d)
#define BP_ENTREF(n, inv) ((n) / (inv))
/* en ARM de 32 bits puede no haber registro para el vector */
#define BP_PRODUCTO_SUELTO(v) do { if (sizeof(void *) > 4u) __asm__("" : "+w"(v)); } while (0)
#define BP_INVERSO(d) (d)
#define BP_ENTRE(n, d, inv) ((void)(inv), (n) / (d))
#define BP_RESTOF(p, q) (1.0f - (p) - (q))
#define BP_EXCLUSIONF(cb, cs) ((cb) + (cs) - 2.0f * (cb) * (cs))
#define BP_AFIN(a, x, b, y, c) ((a) * (x) + (b) * (y) + (c))
#define BP_SP23F(a, b, c, d, e) ((a) * (b) + (c) * (d) * (e))
#define BP_MEZCLAF(d, inv_a, s, a) ((d) * (inv_a) + (s) * (a))
#define BP_DIFLUMF(p, q) (BP_LUMF((p)[0], (p)[1], (p)[2]) - BP_LUMF((q)[0], (q)[1], (q)[2]))
#define BP_DIFLUM_SUELTAF(p, q) BP_DIFLUMF(p, q)
#define BP_ALFAF(sa, ba) ((sa) + (ba) * (1.0f - (sa)))
#define BP_SOBREF(d, wd, s, ws) ((d) * (wd) + (s) * (ws))
#endif
/* BP_SUMA4_ORDEN: cómo agrupa el compilador a * b + c * d + e * f + g * h con -ffast-math: 1, en cadena (clang en arm64); 2,
 * por parejas (GCC en x86-64); 3, en cadena desde c * d (GCC en arm64); 0, según el juego de instrucciones (clang en x86-64). */
/* a0 * b0 + a1 * b1 (+ a2 * b2 (+ a3 * b3)) */
#define BP_SP2F(a0, b0, a1, b1) BP_SUMAF((a0) * (b0), a1, b1)
#define BP_SP3F(a0, b0, a1, b1, a2, b2) BP_SUMAF(BP_SP2F(a0, b0, a1, b1), a2, b2)
#define BP_SP4F(a0, b0, a1, b1, a2, b2, a3, b3) \
    (BP_CLANG_A64 ? (a0) * (b0) + (a1) * (b1) + (a2) * (b2) + (a3) * (b3) : BP_SUMAF(BP_SP3F(a0, b0, a1, b1, a2, b2), a3, b3))
#define BP_LUMF(r, g, b) (BP_CLANG_A64 ? 0.30f * (r) + 0.59f * (g) + 0.11f * (b) : BP_SP3F(0.30f, r, 0.59f, g, 0.11f, b))

/* BP_FIJOF, salvo con clang en arm64, que junta esa cuenta con las que siguen y con la barrera daría otro último bit */
#define BP_FIJOF_GCC(x) (BP_CLANG_A64 ? (x) : BP_FIJOF(x))

/* fmin y fmax. Con -fno-finite-math-only, GCC llama a libm en x86-64 (clang las integra, y arm64 tiene la instrucción).
 * Lo mismo que libm: con un NaN, el otro; con dos iguales, el segundo, también entre 0 y -0. */
#if defined(__x86_64__) && defined(__GNUC__) && !defined(__clang__)
#undef BP_SUMA4_ORDEN
#define BP_SUMA4_ORDEN 2
#undef BP_X86_FIRMA
#define BP_X86_FIRMA __attribute__((noipa))
#include <math.h>
static inline __attribute__((always_inline)) double bp_fmin(double a, double b) { return b != b ? a : a < b ? a : b; }
static inline __attribute__((always_inline)) double bp_fmax(double a, double b) { return b != b ? a : a > b ? a : b; }
static inline __attribute__((always_inline)) float bp_fminf(float a, float b) { return b != b ? a : a < b ? a : b; }
static inline __attribute__((always_inline)) float bp_fmaxf(float a, float b) { return b != b ? a : a > b ? a : b; }
#define fmin(a, b) bp_fmin((a), (b))
#define fmax(a, b) bp_fmax((a), (b))
#define fminf(a, b) bp_fminf((a), (b))
#define fmaxf(a, b) bp_fmaxf((a), (b))
#endif

#endif /* KRIPTA_X86_H */
