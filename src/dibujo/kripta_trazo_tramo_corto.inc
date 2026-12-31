/* SPDX-License-Identifier: AGPL-3.0-only */
/* Tramos cortos de un trazo, de cuatro en cuatro píxeles (Kripta Studios, 2026-12-22). Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). src/dibujo/bp_rast.c lo incluye junto a kripta_componer_4px.inc, en arm64 y, con AVX2 y FMA,
 * en x86-64.
 *
 * El contorno de un texto trazado son miles de tramos de menos de un píxel, cada uno con dos o tres filas de dos o tres
 * píxeles: preparar cada fila y saltar en cada píxel cuesta más que las cuentas. tramo4 hace las de
 * raster_aa_segment para un tramo oblicuo sin remate, en el mismo orden y con los mismos redondeos, en los cuatro
 * píxeles de cada fila que puede tocar. tests/dibujo/composicion.c compara los dos caminos: los mismos bits. */
#ifndef KRIPTA_TRAMO4_INC
#define KRIPTA_TRAMO4_INC

/* Filas como mucho en tramo4. */
#define TRAMO4_FILAS 8

#if defined(__aarch64__)
#define BP_TRAMO4(...) tramo4(__VA_ARGS__)
#define TRAMO4_FN
#define TRAMO4_MIN fmin
#define TRAMO4_MAX fmax
/* 0,5 menos la distancia al tramo de los dos píxeles a xo del extremo p0 (xuy = xo · uy), en la fila a yo (yux = yo · ux,
 * yuy = yo · uy). En las esquinas es la raíz, que se aparta de hypot unas unidades del último bit del double. */
static inline float64x2_t tramo4_dist(float64x2_t xo, float64x2_t xuy, double yux, double yuy, double ux, double len,
                                      double half_w) {
    const float64x2_t cero = vdupq_n_f64(0.0);
    const float64x2_t t = vfmaq_n_f64(vdupq_n_f64(yuy), xo, ux);
    const float64x2_t largo = vmaxnmq_f64(vnegq_f64(t), vsubq_f64(t, vdupq_n_f64(len)));
    const float64x2_t ancho = vsubq_f64(vabdq_f64(vdupq_n_f64(yux), xuy), vdupq_n_f64(half_w));
    const uint64x2_t esquina = vandq_u64(vcgtq_f64(largo, cero), vcgtq_f64(ancho, cero));
    const float64x2_t raiz = vsqrtq_f64(vfmaq_f64(vmulq_f64(largo, largo), ancho, ancho));
    return vsubq_f64(vdupq_n_f64(0.5), vbslq_f64(esquina, raiz, vmaxnmq_f64(largo, ancho)));
}

/* En cob, la cobertura de los cuatro píxeles desde x en las filas [y0, y1); ox y oy, del origen de la superficie al
 * extremo p0 y al centro del píxel. false si alguna es dudosa. */
static inline bool tramo4_cobertura(float32x4_t cob[TRAMO4_FILAS], double ox, double oy, int x, int y0, int y1, double ux,
                                    double uy, double len, double half_w) {
    const float64x2_t xa = {ox + (double)x, ox + (double)(x + 1)}, xb = {ox + (double)(x + 2), ox + (double)(x + 3)};
    const float64x2_t xauy = vmulq_n_f64(xa, uy), xbuy = vmulq_n_f64(xb, uy);
    /* Si la cobertura menos e y más e dan el mismo float, también lo dan la de la raíz y la de hypot. */
    const float64x2_t e = vdupq_n_f64(1e-14);
    uint32x4_t dudosa = vdupq_n_u32(0);
    for (int y = y0; y < y1; y++) {
        const double yo = oy + (double)y, yux = yo * ux, yuy = yo * uy;
        const float64x2_t a = tramo4_dist(xa, xauy, yux, yuy, ux, len, half_w);
        const float64x2_t c = tramo4_dist(xb, xbuy, yux, yuy, ux, len, half_w);
        const float32x4_t mas = vcvt_high_f32_f64(vcvt_f32_f64(vaddq_f64(a, e)), vaddq_f64(c, e));
        const float32x4_t menos = vcvt_high_f32_f64(vcvt_f32_f64(vsubq_f64(a, e)), vsubq_f64(c, e));
        dudosa = vorrq_u32(dudosa, vmvnq_u32(vceqq_f32(mas, menos)));
        cob[y - y0] = comp4_01(mas);
    }
    return !vmaxvq_u32(dudosa);
}

/* v en los píxeles dentro del recorte m; 0 en los demás. */
static inline uint32x4_t tramo4_recortar(uint32x4_t v, uint32_t m) {
    const uint8x8_t dentro = vreinterpret_u8_u32(vdup_n_u32(m));
    return vandq_u32(v, vtstq_u32(vmovl_u16(vget_low_u16(vmovl_u8(dentro))), vdupq_n_u32(0xFFu)));
}
static inline float32x4_t tramo4_alfa(float32x4_t cob, float eff_a, uint32x4_t pinta) {
    return vreinterpretq_f32_u32(vandq_u32(vreinterpretq_u32_f32(vmulq_n_f32(cob, eff_a)), pinta));
}
#include "dibujo/kripta_trazo_bucle_corto.inc" /* define BP_BUCLE4 y BUCLE4_LADOS */
#else
#include <immintrin.h>
#define BP_BUCLE4(...) false
#define BUCLE4_LADOS 0
#define BP_TRAMO4(...) (bp_x86_v3() && tramo4(__VA_ARGS__))
#define TRAMO4_FN BP_X86_AVX2
/* Sin NaN: una instrucción, y no una llamada a libm. */
#define TRAMO4_MIN(a, b) ((a) < (b) ? (a) : (b))
#define TRAMO4_MAX(a, b) ((a) > (b) ? (a) : (b))
/* Las mismas cuentas, los cuatro píxeles en un registro. */
BP_X86_AVX2 static inline bool tramo4_cobertura(float32x4_t cob[TRAMO4_FILAS], double ox, double oy, int x, int y0, int y1,
                                                double ux, double uy, double len, double half_w) {
    const __m256d cero = _mm256_setzero_pd(), signo = _mm256_set1_pd(-0.0), medio = _mm256_set1_pd(0.5);
    const __m256d vux = _mm256_set1_pd(ux), vlen = _mm256_set1_pd(len), vh = _mm256_set1_pd(half_w);
    const __m256d xo = _mm256_add_pd(_mm256_set1_pd(ox), _mm256_cvtepi32_pd(_mm_setr_epi32(x, x + 1, x + 2, x + 3)));
    const __m256d xuy = _mm256_mul_pd(xo, _mm256_set1_pd(uy)), e = _mm256_set1_pd(1e-14);
    __m128 dudosa = _mm_setzero_ps();
    for (int y = y0; y < y1; y++) {
        const double yo = oy + (double)y;
        const __m256d t = _mm256_fmadd_pd(xo, vux, _mm256_set1_pd(yo * uy));
        const __m256d largo = _mm256_max_pd(_mm256_xor_pd(t, signo), _mm256_sub_pd(t, vlen));
        const __m256d ancho = _mm256_sub_pd(_mm256_andnot_pd(signo, _mm256_sub_pd(_mm256_set1_pd(yo * ux), xuy)), vh);
        const __m256d esquina = _mm256_and_pd(_mm256_cmp_pd(largo, cero, _CMP_GT_OQ), _mm256_cmp_pd(ancho, cero, _CMP_GT_OQ));
        const __m256d raiz = _mm256_sqrt_pd(_mm256_fmadd_pd(ancho, ancho, _mm256_mul_pd(largo, largo)));
        const __m256d d = _mm256_sub_pd(medio, _mm256_blendv_pd(_mm256_max_pd(largo, ancho), raiz, esquina));
        const __m128 mas = _mm256_cvtpd_ps(_mm256_add_pd(d, e));
        dudosa = _mm_or_ps(dudosa, _mm_cmpneq_ps(mas, _mm256_cvtpd_ps(_mm256_sub_pd(d, e))));
        cob[y - y0] = comp4_01(mas);
    }
    return _mm_movemask_ps(dudosa) == 0;
}
BP_X86_AVX2 static inline uint32x4_t tramo4_recortar(uint32x4_t v, uint32_t m) {
    const __m128i fuera = _mm_cmpeq_epi32(_mm_cvtepu8_epi32(_mm_cvtsi32_si128((int)m)), _mm_setzero_si128());
    return (uint32x4_t)_mm_andnot_si128(fuera, (__m128i)v);
}
BP_X86_AVX2 static inline float32x4_t tramo4_alfa(float32x4_t cob, float eff_a, uint32x4_t pinta) {
    return _mm_and_ps(nx_fijo(_mm_mul_ps(cob, _mm_set1_ps(eff_a))), (__m128)pinta);
}
#endif

/* Pinta en modo Normal el tramo oblicuo de p0 a p1 (dirección (ux, uy), largo len) sin remate en las filas
 * [band_y0, band_y1) de surf, que no va premultiplicada. Devuelve false, sin pintar nada, si su cobertura no cabe en
 * cuatro columnas y TRAMO4_FILAS filas o si es dudosa. Los extremos están a menos de half_w + 1 de surf. */
TRAMO4_FN static bool tramo4(bp_surface *surf, const uint8_t *clip_mask, bp_pt p0, bp_pt p1, double ux,
                             double uy, double len, double half_w, int band_y0, int band_y1, float r, float g, float b, float eff_a) {
    /* más lejos de los extremos, en cada eje, la cobertura es 0 */
    const double ax = half_w * fabs(uy) + 0.5001, ay = half_w * fabs(ux) + 0.5001;
    const double minx = TRAMO4_MIN(p0.x, p1.x) - ax, maxx = TRAMO4_MAX(p0.x, p1.x) + ax;
    const double miny = TRAMO4_MIN(p0.y, p1.y) - ay, maxy = TRAMO4_MAX(p0.y, p1.y) + ay;
    if (!(maxx - minx < 4.0) || !(maxy - miny < TRAMO4_FILAS) || surf->w < 4) return false;
    int x = (int)ceil(minx - 0.5);
    if (x > surf->w - 4) x = surf->w - 4;
    if (x < 0) x = 0;
    int y0 = (int)ceil(miny - 0.5), y1 = (int)floor(maxy - 0.5) + 1;
    if (y0 < band_y0) y0 = band_y0;
    if (y1 > band_y1) y1 = band_y1;

    float32x4_t cob[TRAMO4_FILAS];
    if (!tramo4_cobertura(cob, 0.5 - p0.x, 0.5 - p0.y, x, y0, y1, ux, uy, len, half_w)) return false;

    const float32x4_t color[3] = {vdupq_n_f32(r), vdupq_n_f32(g), vdupq_n_f32(b)};
    for (int y = y0; y < y1; y++) {
        const size_t idx = (size_t)y * (size_t)surf->w + (size_t)x;
        uint32x4_t pinta = vcgtq_f32(cob[y - y0], vdupq_n_f32(1e-6f));
        if (clip_mask) {
            uint32_t m;
            memcpy(&m, clip_mask + idx, sizeof(m));
            pinta = tramo4_recortar(pinta, m);
        }
        const float32x4_t sa = tramo4_alfa(cob[y - y0], eff_a, pinta);
        comp4_px(&surf->rgba[idx * 4u], color, sa, BP_BM_NORMAL);
    }
    return true;
}

#endif
