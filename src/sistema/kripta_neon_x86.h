/* SPDX-License-Identifier: AGPL-3.0-only */
/* Las operaciones de arm_neon.h que usan COMP4 y las texturas (kripta_componer_4px.inc, kripta_textura_bilineal.inc,
 * bp_rast.c), con SSE2, para que x86-64 compile el mismo texto (Kripta Studios). Mismo resultado que en arm64, salvo lo
 * que se dice en cada una. Las sumas fundidas (vfmaq_f32) usan FMA donde lo haya: ver kripta_x86.h. Los vectores de 64
 * bits ocupan la mitad baja de un registro. */
#ifndef KRIPTA_NEON_X86_H
#define KRIPTA_NEON_X86_H
#include <emmintrin.h>
#include <stdint.h>
#include "sistema/kripta_x86.h"

#define NX_INLINE static inline __attribute__((always_inline))

typedef __m128 float32x4_t;
typedef uint8_t uint8x16_t __attribute__((vector_size(16)));
typedef uint16_t uint16x8_t __attribute__((vector_size(16)));
typedef uint32_t uint32x4_t __attribute__((vector_size(16)));
typedef struct { __m128i v; } uint8x8_t;
typedef struct { __m128i v; } uint16x4_t;
typedef struct { __m128i v; } uint32x2_t;
typedef struct { float32x4_t val[4]; } float32x4x4_t;
typedef struct { uint32x4_t val[2]; } uint32x4x2_t;

/* El valor ya redondeado: con -ffast-math, GCC no puede reasociarlo ni fundirlo con lo que sigue. */
NX_INLINE float32x4_t nx_fijo(float32x4_t v) { __asm__("" : "+x"(v)); return v; }
/* Algún carril, o todos, distintos de cero. */
NX_INLINE bool nx_alguno(uint32x4_t v) {
    return _mm_movemask_epi8(_mm_cmpeq_epi32((__m128i)v, _mm_setzero_si128())) != 0xFFFF;
}
NX_INLINE bool nx_todos(uint32x4_t v) {
    return _mm_movemask_epi8(_mm_cmpeq_epi32((__m128i)v, _mm_setzero_si128())) == 0;
}

/* ---- float ---- */
NX_INLINE float32x4_t vdupq_n_f32(float x) { return _mm_set1_ps(x); }
NX_INLINE float32x4_t vld1q_f32(const float *p) { return _mm_loadu_ps(p); }
NX_INLINE float32x4_t vabsq_f32(float32x4_t v) { return _mm_andnot_ps(_mm_set1_ps(-0.0f), v); }
/* Con un NaN en a, b (arm64: NaN) */
NX_INLINE float32x4_t vminq_f32(float32x4_t a, float32x4_t b) { return _mm_min_ps(a, b); }
NX_INLINE float32x4_t vmaxq_f32(float32x4_t a, float32x4_t b) { return _mm_max_ps(a, b); }
NX_INLINE uint32x4_t vcltq_f32(float32x4_t a, float32x4_t b) { return (uint32x4_t)_mm_cmplt_ps(a, b); }
NX_INLINE uint32x4_t vcleq_f32(float32x4_t a, float32x4_t b) { return (uint32x4_t)_mm_cmple_ps(a, b); }
NX_INLINE uint32x4_t vcgtq_f32(float32x4_t a, float32x4_t b) { return (uint32x4_t)_mm_cmpgt_ps(a, b); }
NX_INLINE uint32x4_t vcgeq_f32(float32x4_t a, float32x4_t b) { return (uint32x4_t)_mm_cmpge_ps(a, b); }
NX_INLINE float32x4_t vbslq_f32(uint32x4_t m, float32x4_t a, float32x4_t b) {
    return _mm_or_ps(_mm_and_ps((__m128)m, a), _mm_andnot_ps((__m128)m, b));
}
#if !defined(__FMA__)
NX_INLINE __m128d nx_fijo_d(__m128d v) { __asm__("" : "+x"(v)); return v; }
/* c + a * b de dos carriles: el producto cabe exacto en un double; la suma se redondea a impar (su último bit, a 1 si
 * no es exacta) para que el paso a float sea el único redondeo. */
NX_INLINE __m128 nx_fundir2(__m128 c, __m128 a, __m128 b) {
    const __m128d p = nx_fijo_d(_mm_mul_pd(_mm_cvtps_pd(a), _mm_cvtps_pd(b))), d = _mm_cvtps_pd(c);
    const __m128d s = nx_fijo_d(_mm_add_pd(p, d)), v = nx_fijo_d(_mm_sub_pd(s, p));
    const __m128d e = nx_fijo_d(_mm_add_pd(nx_fijo_d(_mm_sub_pd(p, nx_fijo_d(_mm_sub_pd(s, v)))),
                                           nx_fijo_d(_mm_sub_pd(d, v)))); /* p + d - s, exacto */
    const __m128d cero = _mm_setzero_pd();
    const __m128i falta = _mm_castpd_si128(_mm_or_pd(_mm_cmplt_pd(e, cero), _mm_cmpgt_pd(e, cero)));
    /* s par e inexacta: el vecino hacia e, que en módulo es el siguiente si e y s tienen el mismo signo */
    const __m128i si = _mm_castpd_si128(s), uno = _mm_set1_epi64x(1);
    const __m128i par = _mm_sub_epi64(_mm_and_si128(si, uno), uno); /* todo unos si es par */
    const __m128i signo = _mm_shuffle_epi32(_mm_srai_epi32(_mm_xor_si128(si, _mm_castpd_si128(e)), 31), _MM_SHUFFLE(3, 3, 1, 1));
    const __m128i paso = _mm_or_si128(signo, uno); /* -1 o 1 */
    return _mm_cvtpd_ps(_mm_castsi128_pd(_mm_add_epi64(si, _mm_and_si128(paso, _mm_and_si128(falta, par)))));
}
/* c + a * b con un solo redondeo, sin FMA. GCC llamaría a libm en cada carril y clang, con -ffast-math, redondearía dos
 * veces. */
static __attribute__((noinline, unused)) float32x4_t nx_fundir(float32x4_t c, float32x4_t a, float32x4_t b) {
    return _mm_movelh_ps(nx_fundir2(c, a, b),
                         nx_fundir2(_mm_movehl_ps(c, c), _mm_movehl_ps(a, a), _mm_movehl_ps(b, b)));
}
#endif
/* c + a * b con un solo redondeo. En un build sin FMA, la copia para AVX2 y FMA (BP_X86_VERSION) hace de las cuatro
 * cuentas un vfmadd. */
NX_INLINE float32x4_t vfmaq_f32(float32x4_t c, float32x4_t a, float32x4_t b) {
    a = nx_fijo(a);
    b = nx_fijo(b);
    c = nx_fijo(c);
#if !defined(__FMA__)
    if (!bp_x86_v3()) return nx_fundir(c, a, b);
#endif
    return (float32x4_t){BP_SUMAF(c[0], a[0], b[0]), BP_SUMAF(c[1], a[1], b[1]), BP_SUMAF(c[2], a[2], b[2]),
                         BP_SUMAF(c[3], a[3], b[3])};
}
/* Solo para enteros menores que 2^31 */
NX_INLINE float32x4_t vcvtq_f32_u32(uint32x4_t v) { return _mm_cvtepi32_ps((__m128i)v); }
NX_INLINE float32x4x4_t vld4q_f32(const float *p) {
    float32x4x4_t r = {{_mm_loadu_ps(p), _mm_loadu_ps(p + 4), _mm_loadu_ps(p + 8), _mm_loadu_ps(p + 12)}};
    _MM_TRANSPOSE4_PS(r.val[0], r.val[1], r.val[2], r.val[3]);
    return r;
}
NX_INLINE float32x4_t vpaddq_f32(float32x4_t a, float32x4_t b) {
    return nx_fijo(_mm_shuffle_ps(a, b, _MM_SHUFFLE(2, 0, 2, 0)) + _mm_shuffle_ps(a, b, _MM_SHUFFLE(3, 1, 3, 1)));
}
NX_INLINE void vst4q_f32(float *p, float32x4x4_t r) {
    _MM_TRANSPOSE4_PS(r.val[0], r.val[1], r.val[2], r.val[3]);
    for (int k = 0; k < 4; k++) _mm_storeu_ps(p + 4 * k, r.val[k]);
}

/* ---- enteros ---- */
NX_INLINE uint32x4_t vdupq_n_u32(uint32_t x) { return (uint32x4_t)_mm_set1_epi32((int)x); }
NX_INLINE uint32x2_t vget_low_u32(uint32x4_t v) { return (uint32x2_t){(__m128i)v}; }
NX_INLINE uint32x2_t vget_high_u32(uint32x4_t v) { return (uint32x2_t){_mm_unpackhi_epi64((__m128i)v, (__m128i)v)}; }
NX_INLINE uint32x4_t vcombine_u32(uint32x2_t a, uint32x2_t b) { return (uint32x4_t)_mm_unpacklo_epi64(a.v, b.v); }
NX_INLINE uint32x4x2_t vtrnq_u32(uint32x4_t a, uint32x4_t b) {
    const __m128i x = _mm_shuffle_epi32((__m128i)a, _MM_SHUFFLE(3, 1, 2, 0));
    const __m128i y = _mm_shuffle_epi32((__m128i)b, _MM_SHUFFLE(3, 1, 2, 0));
    return (uint32x4x2_t){{(uint32x4_t)_mm_unpacklo_epi32(x, y), (uint32x4_t)_mm_unpackhi_epi32(x, y)}};
}
NX_INLINE uint32x4x2_t vld2q_u32(const uint32_t *p) {
    const __m128 a = _mm_loadu_ps((const float *)(const void *)p), b = _mm_loadu_ps((const float *)(const void *)(p + 4));
    return (uint32x4x2_t){{(uint32x4_t)_mm_shuffle_ps(a, b, _MM_SHUFFLE(2, 0, 2, 0)),
                           (uint32x4_t)_mm_shuffle_ps(a, b, _MM_SHUFFLE(3, 1, 3, 1))}};
}
NX_INLINE uint16x4_t vget_low_u16(uint16x8_t v) { return (uint16x4_t){(__m128i)v}; }
NX_INLINE uint16x4_t vget_high_u16(uint16x8_t v) { return (uint16x4_t){_mm_unpackhi_epi64((__m128i)v, (__m128i)v)}; }
NX_INLINE uint16x4_t vadd_u16(uint16x4_t a, uint16x4_t b) { return (uint16x4_t){_mm_add_epi16(a.v, b.v)}; }
NX_INLINE uint32x4_t vmull_n_u16(uint16x4_t a, uint16_t x) {
    const __m128i b = _mm_set1_epi16((short)x);
    return (uint32x4_t)_mm_unpacklo_epi16(_mm_mullo_epi16(a.v, b), _mm_mulhi_epu16(a.v, b));
}
NX_INLINE uint32x4_t vmlal_n_u16(uint32x4_t c, uint16x4_t a, uint16_t x) { return c + vmull_n_u16(a, x); }
NX_INLINE uint8x8_t vld1_u8(const uint8_t *p) { return (uint8x8_t){_mm_loadl_epi64((const __m128i *)(const void *)p)}; }
NX_INLINE uint8x8_t vdup_n_u8(uint8_t x) { return (uint8x8_t){_mm_set1_epi8((char)x)}; }
NX_INLINE uint8x8_t vget_low_u8(uint8x16_t v) { return (uint8x8_t){(__m128i)v}; }
NX_INLINE uint16x8_t nx_ancho(uint8x8_t a) { return (uint16x8_t)_mm_unpacklo_epi8(a.v, _mm_setzero_si128()); }
NX_INLINE uint16x8_t nx_ancho_alto(uint8x16_t a) { return (uint16x8_t)_mm_unpackhi_epi8((__m128i)a, _mm_setzero_si128()); }
NX_INLINE uint16x8_t vmull_u8(uint8x8_t a, uint8x8_t b) { return nx_ancho(a) * nx_ancho(b); }
NX_INLINE uint16x8_t vmlsl_u8(uint16x8_t c, uint8x8_t a, uint8x8_t b) { return c - vmull_u8(a, b); }
NX_INLINE uint16x8_t vaddl_u8(uint8x8_t a, uint8x8_t b) { return nx_ancho(a) + nx_ancho(b); }
NX_INLINE uint16x8_t vaddl_high_u8(uint8x16_t a, uint8x16_t b) { return nx_ancho_alto(a) + nx_ancho_alto(b); }
#define vshll_n_u8(a, n) ((uint16x8_t)_mm_slli_epi16((__m128i)nx_ancho(a), (n)))
/* Solo si el resultado cabe en 8 bits (arm64 lo trunca; aquí satura) */
#define vrshrn_n_u16(a, n) nx_estrecho((a) + (uint16_t)(1u << ((n) - 1)), (n))
NX_INLINE uint8x8_t nx_estrecho(uint16x8_t a, int n) {
    const __m128i v = _mm_srli_epi16((__m128i)a, n);
    return (uint8x8_t){_mm_packus_epi16(v, v)};
}
NX_INLINE uint8x16_t vcombine_u8(uint8x8_t a, uint8x8_t b) { return (uint8x16_t)_mm_unpacklo_epi64(a.v, b.v); }
NX_INLINE void vst1q_u8(uint8_t *p, uint8x16_t v) { _mm_storeu_si128((__m128i *)(void *)p, (__m128i)v); }
#define vreinterpretq_u8_u32(v) ((uint8x16_t)(v))

/* q1t_pesar (kripta_textura_bilineal.inc) con menos productos: a · 256 + (b - a) · tx en las dos filas a la vez, módulo
 * 2^16, y las dos filas por sus pesos con pmaddwd, que pide valores con signo: restar 2^15 a cada una quita 2^15 ·
 * 256. */
NX_INLINE uint32x4_t nx_bilineal(uint8x8_t f0, uint8x8_t f1, int64_t fu, int64_t fv) {
    const __m128i r0 = (__m128i)nx_ancho(f0), r1 = (__m128i)nx_ancho(f1);
    const __m128i a = _mm_unpacklo_epi64(r0, r1), b = _mm_unpackhi_epi64(r0, r1);
    const __m128i tx = _mm_set1_epi16((short)((fu >> 8) & 255));
    const int ty = (int)((fv >> 8) & 255);
    __m128i h = _mm_add_epi16(_mm_slli_epi16(a, 8), _mm_mullo_epi16(_mm_sub_epi16(b, a), tx));
    h = _mm_xor_si128(h, _mm_set1_epi16(-32768));
    h = _mm_madd_epi16(_mm_unpacklo_epi16(h, _mm_unpackhi_epi64(h, h)), _mm_set1_epi32(ty << 16 | (256 - ty)));
    return (uint32x4_t)_mm_add_epi32(h, _mm_set1_epi32(1 << 23));
}

#endif /* KRIPTA_NEON_X86_H */
