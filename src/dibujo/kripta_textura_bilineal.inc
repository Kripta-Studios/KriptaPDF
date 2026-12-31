/* SPDX-License-Identifier: AGPL-3.0-only */
/* Q1_TEXBIL (Kripta Studios, 2026-12-19). Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). src/dibujo/bp_rast.c lo incluye solo con KRIPTA_Q1_TEXBIL.
 *
 * Muestreo de texturas u8 premultiplicadas (las de la caché de formularios) en el compuesto afín,
 * con la política de Quijote 2 v2.0.0 (compone.c; MIT, (c) 2026 Damián Verde; reimplementado, sin
 * código copiado): coordenadas de textura en coma fija 16.16 que avanzan sumando un paso por píxel
 * (en lugar de dos productos en double por píxel) y pesos bilineales de 8 bits con sumas enteras.
 * Mismos cuatro vecinos, mismo recorte por bordes y misma composición que K0; cambia el redondeo de
 * la posición (error <= 1/512 de texel por el peso de 8 bits, más la deriva del paso: < 0,13 texel
 * en 16 384 píxeles) y de los pesos. Se aplica siempre que la fuente sea u8 premultiplicada, sin
 * mirar la vista. Con una reducción (bp_reduccion), cada píxel suma sus nx × ny muestras del nivel de la
 * pirámide. Los píxeles van de cuatro en cuatro (COMP4). Devuelve false, sin pintar nada, si la textura o la
 * matriz no caben en la coma fija: la fila la hace comp_affine_fila_reducida. */
#ifndef KRIPTA_Q1_TEX_INC
#define KRIPTA_Q1_TEX_INC

typedef struct q1_tex {
    const uint8_t *t; /* texels del nivel */
    int w, h;
    int64_t uw, vh;   /* tamaño de la textura en 16.16 de texel del nivel */
    int64_t ru, rv;   /* con una muestra por píxel, la mitad de lo que mide su huella en cada eje; con varias repartidas por él, 0 */
    int64_t u0, u1, v0, v1; /* dónde caen las muestras con los cuatro vecinos, y la huella, dentro */
} q1_tex;

#if defined(__aarch64__)
COMP4_INLINE uint32x4_t q1t_pesar(uint8x8_t f0, uint8x8_t f1, int64_t fu, int64_t fv) {
    /* Izquierda y derecha de las dos filas a la vez. La suma a · (256 − tx) + b · tx cabe en 16 bits,
     * y la resta intermedia es módulo 2^16. */
    const uint8x8_t a = vreinterpret_u8_u32(vzip1_u32(vreinterpret_u32_u8(f0), vreinterpret_u32_u8(f1)));
    const uint8x8_t b = vreinterpret_u8_u32(vzip2_u32(vreinterpret_u32_u8(f0), vreinterpret_u32_u8(f1)));
    const uint8x8_t tx = vdup_n_u8((uint8_t)(fu >> 8));
    const uint16_t ty = (uint16_t)((fv >> 8) & 255);
    const uint16x8_t h = vmlal_u8(vmlsl_u8(vshll_n_u8(a, 8), a, tx), b, tx);
    return vmlal_n_u16(vmull_n_u16(vget_low_u16(h), (uint16_t)(256 - ty)), vget_high_u16(h), ty);
}
#define Q1T_CANALES(q, u, v, du, dv, p) false
#else
#define q1t_pesar nx_bilineal
#include <immintrin.h>
/* q1t_muestra de los cuatro píxeles desde (u, v), todos dentro, con las cuentas de nx_bilineal: en *rg, los canales
 * r0 r1 g0 g1 | r2 r3 g2 g3 y en *ba, los otros dos en el mismo orden. Dentro, las coordenadas caben en 32 bits. */
BP_X86_AVX2 static inline void q1t_canales(const q1_tex *q, int64_t u, int64_t v, int64_t du, int64_t dv, __m256i *rg, __m256i *ba) {
    const __m128i cuantos = _mm_setr_epi32(0, 1, 2, 3), bajos = _mm_set1_epi32(255);
    const __m128i fu = _mm_add_epi32(_mm_set1_epi32((int)(u - 32768)), _mm_mullo_epi32(_mm_set1_epi32((int)du), cuantos));
    const __m128i fv = _mm_add_epi32(_mm_set1_epi32((int)(v - 32768)), _mm_mullo_epi32(_mm_set1_epi32((int)dv), cuantos));
    const __m128i pos = _mm_add_epi32(_mm_mullo_epi32(_mm_srli_epi32(fv, 16), _mm_set1_epi32(q->w)), _mm_srli_epi32(fu, 16));
    const uint64_t p01 = (uint64_t)_mm_cvtsi128_si64(pos), p23 = (uint64_t)_mm_extract_epi64(pos, 1);
    const uint8_t *a[4] = {q->t + (p01 & 0xFFFFFFFFu) * 4u, q->t + (p01 >> 32) * 4u, q->t + (p23 & 0xFFFFFFFFu) * 4u,
                           q->t + (p23 >> 32) * 4u};
    const size_t paso = (size_t)q->w * 4u;
#define Q1T_DOS(p, q) _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i *)(const void *)(p)), \
        _mm_loadl_epi64((const __m128i *)(const void *)(q)))
#define Q1T_FILA(d) _mm256_inserti128_si256(_mm256_castsi128_si256(Q1T_DOS(a[0] + (d), a[1] + (d))), \
        Q1T_DOS(a[2] + (d), a[3] + (d)), 1)
    const __m256i f0 = Q1T_FILA(0), f1 = Q1T_FILA(paso);
#undef Q1T_FILA
#undef Q1T_DOS
    /* En cada mitad, de los dos píxeles: r r g g b b a a. El texel izquierdo por 256 y la pareja (izquierdo, derecho). */
    const __m256i por256 = _mm256_broadcastsi128_si256(_mm_setr_epi8(-1, 0, -1, 8, -1, 1, -1, 9, -1, 2, -1, 10, -1, 3, -1, 11));
    const __m256i pareja = _mm256_broadcastsi128_si256(_mm_setr_epi8(0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15));
    const __m256i resta = _mm256_set1_epi16(0x01FF), signo = _mm256_set1_epi16(-32768); /* -1 y 1 */
    const __m128i tx = _mm_and_si128(_mm_srli_epi32(fu, 8), bajos), ty = _mm_and_si128(_mm_srli_epi32(fv, 8), bajos);
    const __m256i px = _mm256_permutevar8x32_epi32(_mm256_castsi128_si256(_mm_packs_epi32(tx, tx)),
                                                   _mm256_setr_epi32(0, 0, 0, 0, 1, 1, 1, 1));
    const __m256i py = _mm256_permutevar8x32_epi32(
        _mm256_castsi128_si256(_mm_or_si128(_mm_slli_epi32(ty, 16), _mm_sub_epi32(_mm_set1_epi32(256), ty))),
        _mm256_setr_epi32(0, 1, 0, 1, 2, 3, 2, 3));
#define Q1T_HORIZONTAL(f) _mm256_xor_si256(signo, _mm256_add_epi16(_mm256_shuffle_epi8(f, por256), \
        _mm256_mullo_epi16(_mm256_maddubs_epi16(_mm256_shuffle_epi8(f, pareja), resta), px)))
    const __m256i h0 = Q1T_HORIZONTAL(f0), h1 = Q1T_HORIZONTAL(f1), base = _mm256_set1_epi32(1 << 23);
#undef Q1T_HORIZONTAL
    *rg = _mm256_add_epi32(_mm256_madd_epi16(_mm256_unpacklo_epi16(h0, h1), py), base);
    *ba = _mm256_add_epi32(_mm256_madd_epi16(_mm256_unpackhi_epi16(h0, h1), py), base);
}
/* Los cuatro rojos, los verdes, los azules y los alfas. */
BP_X86_AVX2 static inline void q1t_separar(const q1_tex *q, int64_t u, int64_t v, int64_t du, int64_t dv, uint32x4_t c[4]) {
    __m256i rg, ba;
    q1t_canales(q, u, v, du, dv, &rg, &ba);
    rg = _mm256_permute4x64_epi64(rg, _MM_SHUFFLE(3, 1, 2, 0));
    ba = _mm256_permute4x64_epi64(ba, _MM_SHUFFLE(3, 1, 2, 0));
    c[0] = (uint32x4_t)_mm256_castsi256_si128(rg);
    c[1] = (uint32x4_t)_mm256_extracti128_si256(rg, 1);
    c[2] = (uint32x4_t)_mm256_castsi256_si128(ba);
    c[3] = (uint32x4_t)_mm256_extracti128_si256(ba, 1);
}
/* q1t_vacio en x86-64. */
BP_X86_AVX2 static inline bool q1t_vacio(const q1_tex *q, int64_t u, int64_t v, int64_t du, int64_t dv, float norma,
                                         float alpha, float *d) {
    const __m128 hay = _mm_movehl_ps(_mm_unpackhi_ps(_mm_loadu_ps(d + 8), _mm_loadu_ps(d + 12)),
                                     _mm_unpackhi_ps(_mm_loadu_ps(d), _mm_loadu_ps(d + 4)));
    if (_mm_movemask_ps(_mm_cmple_ps(hay, _mm_set1_ps(1e-7f))) != 15) return false;
    __m256i rg, ba;
    q1t_canales(q, u, v, du, dv, &rg, &ba);
    const __m256 uno = _mm256_set1_ps(1.0f), fba = _mm256_cvtepi32_ps(ba), fa = _mm256_permute_ps(fba, _MM_SHUFFLE(3, 2, 3, 2));
    __m256 inv = _mm256_div_ps(uno, fa), sa = _mm256_min_ps(_mm256_mul_ps(fa, _mm256_set1_ps(norma)), uno);
    BP_FIJARF(inv);
    BP_FIJARF(sa);
    sa = _mm256_min_ps(_mm256_mul_ps(sa, _mm256_set1_ps(alpha)), uno);
    const int pinta = _mm256_movemask_ps(_mm256_cmp_ps(sa, _mm256_set1_ps(1e-7f), _CMP_GT_OQ));
    if (pinta != 255) return pinta == 0;
    const __m256 a = _mm256_min_ps(_mm256_mul_ps(_mm256_cvtepi32_ps(rg), inv), uno);
    const __m256 b = _mm256_blend_ps(_mm256_min_ps(_mm256_mul_ps(fba, inv), uno), sa, 0xCC);
    const __m256 p02 = _mm256_shuffle_ps(a, b, _MM_SHUFFLE(2, 0, 2, 0)), p13 = _mm256_shuffle_ps(a, b, _MM_SHUFFLE(3, 1, 3, 1));
    _mm256_storeu_ps(d, _mm256_permute2f128_ps(p02, p13, 0x20));
    _mm256_storeu_ps(d + 8, _mm256_permute2f128_ps(p02, p13, 0x31));
    return true;
}
#define Q1T_CANALES(q, u, v, du, dv, p) (bp_x86_v3() ? (q1t_separar(q, u, v, du, dv, p), true) : false)
#define Q1T_VACIO(q, u, v, du, dv, norma, alpha, d) (bp_x86_v3() && q1t_vacio(q, u, v, du, dv, norma, alpha, d))
#endif

/* RGBA premultiplicado por 65536 de la muestra bilineal en (u, v), 16.16; cero fuera de [0, uw) × [0, vh). Con dentro,
 * el llamador sabe que los cuatro vecinos están en la textura. */
COMP4_INLINE uint32x4_t q1t_muestra(const q1_tex *q, int64_t u, int64_t v, bool dentro) {
    if (!dentro && (u < 0 || u >= q->uw || v < 0 || v >= q->vh)) return vdupq_n_u32(0);
    const int64_t fu = u - 32768, fv = v - 32768; /* centro del texel: -0,5 */
    const int ix = (int)(fu >> 16), iy = (int)(fv >> 16);
    if (dentro || (ix >= 0 && ix + 1 < q->w && iy >= 0 && iy + 1 < q->h)) {
        const uint8_t *a = q->t + ((size_t)iy * (size_t)q->w + (size_t)ix) * 4u;
        return q1t_pesar(vld1_u8(a), vld1_u8(a + (size_t)q->w * 4u), fu, fv);
    }
    const int x0 = bp_tex_lim(ix, q->w), x1 = bp_tex_lim(ix + 1, q->w);
    const int y0 = bp_tex_lim(iy, q->h), y1 = bp_tex_lim(iy + 1, q->h);
    uint8_t f[16];
    memcpy(f, q->t + ((size_t)y0 * (size_t)q->w + (size_t)x0) * 4u, 4);
    memcpy(f + 4, q->t + ((size_t)y0 * (size_t)q->w + (size_t)x1) * 4u, 4);
    memcpy(f + 8, q->t + ((size_t)y1 * (size_t)q->w + (size_t)x0) * 4u, 4);
    memcpy(f + 12, q->t + ((size_t)y1 * (size_t)q->w + (size_t)x1) * 4u, 4);
    return q1t_pesar(vld1_u8(f), vld1_u8(f + 8), fu, fv);
}

static inline int64_t bp_min64(int64_t a, int64_t b) { return a < b ? a : b; }

/* Con el tamaño y la huella puestos, los límites de q1t_interior. */
static inline void q1t_limites(q1_tex *q) {
    q->u0 = q->ru > 32768 ? q->ru : 32768;
    q->v0 = q->rv > 32768 ? q->rv : 32768;
    q->u1 = bp_min64(((int64_t)(q->w - 1) << 16) + 32767, bp_min64(q->uw - 1, q->uw - q->ru));
    q->v1 = bp_min64(((int64_t)(q->h - 1) << 16) + 32767, bp_min64(q->vh - 1, q->vh - q->rv));
}

/* (u, v) tiene sus cuatro vecinos, y la huella de su píxel, dentro de la textura. */
COMP4_INLINE bool q1t_interior(const q1_tex *q, int64_t u, int64_t v) {
    return u >= q->u0 && u <= q->u1 && v >= q->v0 && v <= q->v1;
}

/* La muestra única de un píxel cuya huella cruza el borde de la textura, que es la /BBox del formulario: se toma en medio
 * de la parte de dentro y pesa lo que esa parte (bp_tex_borde). */
static inline uint32x4_t q1t_borde(const q1_tex *q, int64_t u, int64_t v) {
    const int64_t a = u - q->ru > 0 ? u - q->ru : 0, b = u + q->ru < q->uw ? u + q->ru : q->uw;
    const int64_t c = v - q->rv > 0 ? v - q->rv : 0, d = v + q->rv < q->vh ? v + q->rv : q->vh;
    if (a >= b || c >= d) return vdupq_n_u32(0);
    const float parte = (float)(b - a) * (float)(d - c) / (4.0f * (float)q->ru * (float)q->rv);
    /* 255 · 65536 · 256 cabe en 32 bits */
    return q1t_muestra(q, (a + b) >> 1, (c + d) >> 1, false) * vdupq_n_u32((uint32_t)(parte * 256.0f + 0.5f)) >> 8;
}

/* De cuatro píxeles RGBA a los cuatro canales. */
COMP4_INLINE void q1t_trasponer(uint32x4_t p[4]) {
    const uint32x4x2_t a = vtrnq_u32(p[0], p[1]), b = vtrnq_u32(p[2], p[3]);
    p[0] = vcombine_u32(vget_low_u32(a.val[0]), vget_low_u32(b.val[0]));
    p[1] = vcombine_u32(vget_low_u32(a.val[1]), vget_low_u32(b.val[1]));
    p[2] = vcombine_u32(vget_high_u32(a.val[0]), vget_high_u32(b.val[0]));
    p[3] = vcombine_u32(vget_high_u32(a.val[1]), vget_high_u32(b.val[1]));
}

/* Con una muestra por píxel y los dos extremos dentro, los cuatro centros están en el rectángulo
 * interior. Las coordenadas avanzan en la misma coma fija que al sumar varias muestras. En p, los cuatro píxeles o, si pone
 * *canales, ya traspuestos. */
COMP4_INLINE bool q1t_cuatro(const q1_tex *q, int64_t u, int64_t v, int64_t du, int64_t dv, uint32x4_t p[4], bool *canales) {
    if (!q1t_interior(q, u, v) || !q1t_interior(q, u + 3 * du, v + 3 * dv)) return false;
    *canales = Q1T_CANALES(q, u, v, du, dv, p);
    if (*canales) return true;
    /* sin bucle: GCC no lo desenrolla */
    p[0] = q1t_muestra(q, u, v, true);
    p[1] = q1t_muestra(q, u + du, v + dv, true);
    p[2] = q1t_muestra(q, u + 2 * du, v + 2 * dv, true);
    p[3] = q1t_muestra(q, u + 3 * du, v + 3 * dv, true);
    return true;
}

#if defined(__aarch64__)
/* Los cuatro píxeles de d están vacíos y el modo no es Normal, lo corriente al empezar un grupo: les tocan el color y el
 * alfa de la muestra, como en q1_tex_fila y comp4_px pero sin separar los canales. false, sin pintar nada, si no es el
 * caso o si alguno, y no todos, se queda como está. Los cuatro están dentro de la textura. */
COMP4_INLINE bool q1t_vacio(const q1_tex *q, int64_t u, int64_t v, int64_t du, int64_t dv, float norma, float alpha, float *d) {
    const float32x4_t uno = vdupq_n_f32(1.0f);
    const float32x4_t hay = vuzp2q_f32(vuzp2q_f32(vld1q_f32(d), vld1q_f32(d + 4)), vuzp2q_f32(vld1q_f32(d + 8), vld1q_f32(d + 12)));
    if (!C4_TODOS(vcleq_f32(hay, vdupq_n_f32(1e-7f)))) return false;
    const uint32x4_t p0 = q1t_muestra(q, u, v, true), p1 = q1t_muestra(q, u + du, v + dv, true);
    const uint32x4_t p2 = q1t_muestra(q, u + 2 * du, v + 2 * dv, true), p3 = q1t_muestra(q, u + 3 * du, v + 3 * dv, true);
    const float32x4_t fa = vcvtq_f32_u32(vuzp2q_u32(vuzp2q_u32(p0, p1), vuzp2q_u32(p2, p3)));
    const float32x4_t inv = C4_FIJO(1.0f / fa), sa = vminq_f32(C4_FIJO(vminq_f32(fa * norma, uno)) * alpha, uno);
    const uint32x4_t pinta = vcgtq_f32(sa, vdupq_n_f32(1e-7f));
    if (!C4_TODOS(pinta)) return !C4_ALGUNO(pinta);
    vst1q_f32(d, vcopyq_laneq_f32(vminq_f32(vmulq_laneq_f32(vcvtq_f32_u32(p0), inv, 0), uno), 3, sa, 0));
    vst1q_f32(d + 4, vcopyq_laneq_f32(vminq_f32(vmulq_laneq_f32(vcvtq_f32_u32(p1), inv, 1), uno), 3, sa, 1));
    vst1q_f32(d + 8, vcopyq_laneq_f32(vminq_f32(vmulq_laneq_f32(vcvtq_f32_u32(p2), inv, 2), uno), 3, sa, 2));
    vst1q_f32(d + 12, vcopyq_laneq_f32(vminq_f32(vmulq_laneq_f32(vcvtq_f32_u32(p3), inv, 3), uno), 3, sa, 3));
    return true;
}
/* Con clang, el orden de las cuentas de aquí y el de comp4_px pueden no ser el mismo: solo donde está fijado. */
#define Q1T_VACIO(q, u, v, du, dv, norma, alpha, d) (C4_FIJAS && q1t_vacio(q, u, v, du, dv, norma, alpha, d))
#endif

static bool q1_tex_fila(bp_surface *dst, const bp_surface *src, bp_mat m, const float *smask_lum, float alpha,
                        bp_blend_mode bm, int py, int rx0, int rx1, bp_reduccion red, const int *solo) {
    if (src->rgba || !src->rgba8_direct || !src->premul) return false;
    if (src->w > (1 << 15) || src->h > (1 << 15)) return false;
    q1_tex q = {.t = src->rgba8_direct, .w = src->w, .h = src->h};
    for (int l = 0; l < red.nivel; l++) {
        q.t += (size_t)q.w * (size_t)q.h * 4u;
        q.w = (q.w + 1) / 2;
        q.h = (q.h + 1) / 2;
    }
    const double fu = ldexp(65536.0, -red.nivel);
    q.uw = llrint((double)src->w * fu);
    q.vh = llrint((double)src->h * fu);
    if (!(fabs(m.a) < 65536.0 && fabs(m.b) < 65536.0)) return false;
    const int nt = red.nx * red.ny;
    const int64_t du = llrint(m.a * fu), dv = llrint(m.b * fu);
    const bool juntas = red.sx > 0.0; /* varias, alrededor del centro: en el borde, como la única */
    if (nt == 1 || juntas) {
        const double ru = bp_tex_huella(m.a, m.c) * fu, rv = bp_tex_huella(m.b, m.d) * fu;
        if (!(ru < 4.0e15 && rv < 4.0e15)) return false;
        q.ru = ru > 1.0 ? llrint(ru) : 1;
        q.rv = rv > 1.0 ? llrint(rv) : 1;
    }
    q1t_limites(&q);
    int64_t u[BP_TEX_MUESTRAS_MAX], v[BP_TEX_MUESTRAS_MAX], uc = 0, vc = 0;
    for (int j = 0, k = 0; j < red.ny; j++) {
        const double cy = (double)py + bp_tex_toma(j, red.ny, red.sy);
        const double sx_row = m.c * cy + m.e, sy_row = m.d * cy + m.f;
        for (int i = 0; i < red.nx; i++, k++) {
            const double cx = (double)rx0 + bp_tex_toma(i, red.nx, red.sx);
            const double u0 = (m.a * cx + sx_row) * fu, v0 = (m.b * cx + sy_row) * fu;
            if (!(fabs(u0) < 4.0e15 && fabs(v0) < 4.0e15)) return false;
            u[k] = llrint(u0);
            v[k] = llrint(v0);
        }
    }
    if (juntas) { /* el centro del píxel */
        const double u0 = (m.a * ((double)rx0 + 0.5) + m.c * ((double)py + 0.5) + m.e) * fu;
        const double v0 = (m.b * ((double)rx0 + 0.5) + m.d * ((double)py + 0.5) + m.f) * fu;
        if (!(fabs(u0) < 4.0e15 && fabs(v0) < 4.0e15)) return false;
        uc = llrint(u0);
        vc = llrint(v0);
    }
    if (solo) { /* de cuatro en cuatro desde rx0, y las coordenadas son enteras: las mismas muestras que sin él */
        const int salto = solo[0] > rx0 ? (solo[0] - rx0) & ~3 : 0;
        if (solo[2] < rx1) rx1 = rx0 + ((solo[2] - rx0 + 3) & ~3) < rx1 ? rx0 + ((solo[2] - rx0 + 3) & ~3) : rx1;
        rx0 += salto;
        for (int k = 0; k < nt; k++) {
            u[k] += salto * du;
            v[k] += salto * dv;
        }
        uc += salto * du;
        vc += salto * dv;
    }
    const float *lum = smask_lum ? smask_lum + (size_t)py * (size_t)dst->w : NULL;
    const float norma = 1.0f / ((float)nt * 255.0f * 65536.0f);
    float *fila = dst->rgba + (size_t)py * (size_t)dst->w * 4u;
    const bool de_cuatro = !dst->premul && comp4_admite(bm), en_vacio = nt == 1 && de_cuatro && bm != BP_BM_NORMAL && !lum;
    for (int px = rx0; px < rx1; px += 4) {
        const int n = rx1 - px < 4 ? rx1 - px : 4;
        if (en_vacio && n == 4 && q1t_interior(&q, u[0], v[0]) && q1t_interior(&q, u[0] + 3 * du, v[0] + 3 * dv) &&
            Q1T_VACIO(&q, u[0], v[0], du, dv, norma, alpha, fila + (size_t)px * 4u)) {
            u[0] += 4 * du;
            v[0] += 4 * dv;
            continue;
        }
        uint32x4_t p[4] = {vdupq_n_u32(0), vdupq_n_u32(0), vdupq_n_u32(0), vdupq_n_u32(0)};
        bool canales = false;
        if (nt == 1 && n == 4 && q1t_cuatro(&q, u[0], v[0], du, dv, p, &canales)) {
            u[0] += 4 * du;
            v[0] += 4 * dv;
        } else if (juntas) {
            bool dentro = n == 4;
            for (int k = 0; dentro && k < nt; k++) {
                dentro = q1t_interior(&q, u[k], v[k]) && q1t_interior(&q, u[k] + 3 * du, v[k] + 3 * dv);
            }
            for (int k = 0; dentro && k < nt; k++) {
                uint32x4_t t[4];
                if (q1t_cuatro(&q, u[k], v[k], du, dv, t, &canales)) {
                    for (int i = 0; i < 4; i++) p[i] += t[i];
                }
            }
            for (int i = 0; !dentro && i < n; i++) {
                const int64_t ui = uc + i * du, vi = vc + i * dv;
                if (q1t_interior(&q, ui, vi)) {
                    for (int k = 0; k < nt; k++) p[i] += q1t_muestra(&q, u[k] + i * du, v[k] + i * dv, false);
                } else {
                    p[i] = q1t_borde(&q, ui, vi) * vdupq_n_u32((uint32_t)nt);
                }
            }
            uc += 4 * du;
            vc += 4 * dv;
            for (int k = 0; k < nt; k++) {
                u[k] += 4 * du;
                v[k] += 4 * dv;
            }
        } else {
            for (int k = 0; k < nt; k++) {
                const bool dentro = q1t_interior(&q, u[k], v[k]) && q1t_interior(&q, u[k] + 3 * du, v[k] + 3 * dv);
                for (int i = 0; i < n; i++) {
                    const int64_t ui = u[k] + i * du, vi = v[k] + i * dv;
                    p[i] += nt > 1 || dentro || q1t_interior(&q, ui, vi) ? q1t_muestra(&q, ui, vi, dentro) : q1t_borde(&q, ui, vi);
                }
                u[k] += 4 * du;
                v[k] += 4 * dv;
            }
        }
        if (!canales) q1t_trasponer(p);
        const uint32x4_t ia = p[3];
        if (!C4_ALGUNO(ia)) continue;
        /* Cocientes de enteros: nunca son negativos y basta la cota de arriba; con ia = 0, el alfa es 0 y el píxel no
         * cambia. */
        const float32x4_t uno = vdupq_n_f32(1.0f), fa = vcvtq_f32_u32(ia), inv = C4_FIJO(1.0f / fa);
        const float32x4_t s[3] = {
            vminq_f32(vcvtq_f32_u32(p[0]) * inv, uno), vminq_f32(vcvtq_f32_u32(p[1]) * inv, uno),
            vminq_f32(vcvtq_f32_u32(p[2]) * inv, uno)};
        float32x4_t sa = C4_FIJO(vminq_f32(fa * norma, uno) * alpha);
        if (lum) sa = sa * comp4_01(comp4_leer(lum + px, n));
        if (de_cuatro) {
            comp4_px_n(fila + (size_t)px * 4u, n, s, sa, bm);
        } else {
            for (int i = 0; i < n; i++) {
                if (sa[i] > 1e-7f) bp_composite_pixel(dst, py * dst->w + px + i, s[0][i], s[1][i], s[2][i], sa[i], bm);
            }
        }
    }
    return true;
}
BP_X86_VERSION(bool, q1_tex_fila, (bp_surface *dst, const bp_surface *src, bp_mat m, const float *smask_lum, float alpha,
                                   bp_blend_mode bm, int py, int rx0, int rx1, bp_reduccion red, const int *solo),
               (dst, src, m, smask_lum, alpha, bm, py, rx0, rx1, red, solo))

#endif
