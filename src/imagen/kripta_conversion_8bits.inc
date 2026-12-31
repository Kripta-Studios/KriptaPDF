/* SPDX-License-Identifier: AGPL-3.0-only */
/* De RGBA en float a 8 bits, varios píxeles a la vez (Kripta Studios). src/contenido/bp_render.c lo incluye. tests/imagen/conversion.c
 * compara cada camino con el de un canal.
 *
 * bp_conv_bloques: los primeros píxeles RGBA de una conversión a 8 bits, con los mismos bytes que bp_canal8 canal a canal
 * para cualquier float que salga de una operación aritmética (con un NaN señalizador, que ninguna produce, en arm64 sale
 * 0 y en bp_canal8 255); devuelve cuántos hizo (0 donde no hay versión vectorial). bp_conv_premul_bloques: lo mismo con
 * los de bp_p6_k_u8, que además multiplica el color por el alfa. En arm64 no hace falta acotar a [0, 1]: la conversión a
 * entero sin signo satura (negativos y NaN dan 0) y los estrechamientos dejan en 255 lo que pasa. */
#if KRIPTA_NEON
#include "sistema/kripta_neon_wasm.h"
static inline uint16x8_t bp_conv_2px(const float *s) {
    const float32x4_t medio = vdupq_n_f32(0.5f), escala = vdupq_n_f32(255.0f);
    uint32x4_t a = vcvtq_u32_f32(vfmaq_f32(medio, vld1q_f32(s), escala));
    uint32x4_t b = vcvtq_u32_f32(vfmaq_f32(medio, vld1q_f32(s + 4), escala));
    return vqmovn_high_u32(vqmovn_u32(a), b);
}

static inline size_t bp_conv_bloques(const float *s, uint8_t *d, size_t n) {
    size_t i = 0;
    for (; i + 4u <= n; i += 4u) {
        uint16x8_t a = bp_conv_2px(s + i * 4u), b = bp_conv_2px(s + i * 4u + 8u);
        vst1q_u8(d + i * 4u, vqmovn_high_u16(vqmovn_u16(a), b));
    }
    return i;
}
#if !defined(__clang__)
static inline float32x4_t bp_conv_premul(const float *s) {
    const float32x4_t v = vld1q_f32(s), uno = vdupq_n_f32(1.0f);
    const float32x4_t a = vminnmq_f32(vmaxnmq_f32(vdupq_laneq_f32(v, 3), vdupq_n_f32(0.0f)), uno);
    return vmulq_f32(v, vsetq_lane_f32(1.0f, a, 3));
}
static inline size_t bp_conv_premul_bloques(const float *s, uint8_t *d, size_t n) {
    const float32x4_t medio = vdupq_n_f32(0.5f), escala = vdupq_n_f32(255.0f);
    size_t i = 0;
    for (; i + 4u <= n; i += 4u, s += 16, d += 16) {
        uint32x4_t v[4];
        for (int k = 0; k < 4; k++) v[k] = vcvtq_u32_f32(vfmaq_f32(medio, bp_conv_premul(s + 4 * k), escala));
        vst1q_u8(d, vqmovn_high_u16(vqmovn_u16(vqmovn_high_u32(vqmovn_u32(v[0]), v[1])), vqmovn_high_u32(vqmovn_u32(v[2]), v[3])));
    }
    return i;
}
#else /* clang vectoriza el bucle */
static inline size_t bp_conv_premul_bloques(const float *s, uint8_t *d, size_t n) { (void)s, (void)d, (void)n; return 0; }
#endif
#elif defined(__x86_64__)
#include <immintrin.h>
/* Dos píxeles, en enteros de 32 bits. _mm256_max_ps da el segundo si el primero es NaN: sale 0. */
BP_X86_AVX2 static inline __m256i bp_conv_2px(__m256 v) {
    v = _mm256_min_ps(_mm256_max_ps(v, _mm256_setzero_ps()), _mm256_set1_ps(1.0f));
    return _mm256_cvttps_epi32(_mm256_fmadd_ps(v, _mm256_set1_ps(255.0f), _mm256_set1_ps(0.5f)));
}
/* Los estrechamientos van por mitades de 128 bits: los píxeles salen en el orden 0 2 4 6 1 3 5 7. */
BP_X86_AVX2 static inline void bp_conv_8px(uint8_t *d, __m256 a, __m256 b, __m256 c, __m256 e) {
    const __m256i v = _mm256_packus_epi16(_mm256_packs_epi32(bp_conv_2px(a), bp_conv_2px(b)),
                                          _mm256_packs_epi32(bp_conv_2px(c), bp_conv_2px(e)));
    _mm256_storeu_si256((__m256i *)(void *)d, _mm256_permutevar8x32_epi32(v, _mm256_setr_epi32(0, 4, 1, 5, 2, 6, 3, 7)));
}
BP_X86_AVX2 static inline size_t bp_conv_avx2(const float *s, uint8_t *d, size_t n) {
    size_t i = 0;
    for (; i + 8u <= n; i += 8u, s += 32, d += 32) {
        bp_conv_8px(d, _mm256_loadu_ps(s), _mm256_loadu_ps(s + 8), _mm256_loadu_ps(s + 16), _mm256_loadu_ps(s + 24));
    }
    return i;
}
BP_X86_AVX2 static inline __m256 bp_conv_premul(const float *s) {
    const __m256 v = _mm256_loadu_ps(s), uno = _mm256_set1_ps(1.0f);
    const __m256 a = _mm256_min_ps(_mm256_max_ps(_mm256_permute_ps(v, 0xFF), _mm256_setzero_ps()), uno);
    return _mm256_mul_ps(v, _mm256_blend_ps(a, uno, 0x88));
}
BP_X86_AVX2 static inline size_t bp_conv_premul_avx2(const float *s, uint8_t *d, size_t n) {
    size_t i = 0;
    for (; i + 8u <= n; i += 8u, s += 32, d += 32) {
        bp_conv_8px(d, bp_conv_premul(s), bp_conv_premul(s + 8), bp_conv_premul(s + 16), bp_conv_premul(s + 24));
    }
    return i;
}
static inline size_t bp_conv_bloques(const float *s, uint8_t *d, size_t n) { return bp_x86_v3() ? bp_conv_avx2(s, d, n) : 0; }
static inline size_t bp_conv_premul_bloques(const float *s, uint8_t *d, size_t n) {
    return bp_x86_v3() ? bp_conv_premul_avx2(s, d, n) : 0;
}
#else
static inline size_t bp_conv_bloques(const float *s, uint8_t *d, size_t n) { (void)s, (void)d, (void)n; return 0; }
static inline size_t bp_conv_premul_bloques(const float *s, uint8_t *d, size_t n) { (void)s, (void)d, (void)n; return 0; }
#endif
