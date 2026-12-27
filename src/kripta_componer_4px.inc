/* SPDX-License-Identifier: AGPL-3.0-only */
/* COMP4 (Kripta Studios, 2026-12-22). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). src/bp_rast.c lo incluye solo
 * con KRIPTA_Q1_TEXBIL en arm64 y x86-64.
 *
 * composite_straight_px sobre cuatro píxeles seguidos con NEON: las mismas operaciones con cada rama hecha máscara.
 * tests/composicion.c compara los dos caminos: los mismos bits, salvo en Luminosity en arm64, cuyas sumas ordena el
 * compilador a su manera en el camino de un píxel (unidades del último bit del float).
 *
 * x86-64 compila este mismo texto con las operaciones de NEON escritas con SSE2 (kripta_neon_x86.h). Las macros C4_*
 * son las expresiones corrientes con clang en arm64; con GCC y en x86-64, sus sumas fundidas escritas a mano, como las
 * de kripta_x86.h en composite_recto_px. */
#ifndef KRIPTA_COMP4_INC
#define KRIPTA_COMP4_INC
#define KRIPTA_COMP4 1
#if defined(__aarch64__)
#include <arm_neon.h>
#define C4_ALGUNO(m) vmaxvq_u32(m)
#define BP_FIJAR_D2(x) __asm__("" : "+w"(x))
#define C4_CORRER(v, n) vextq_u32(vdupq_n_u32(0), (v), 4 - (n)) /* n carriles hacia arriba, y ceros */
#define C4_TODOS(m) vminvq_u32(m)
static inline float32x4_t c4_fijo(float32x4_t v) { __asm__("" : "+w"(v)); return v; }
#else
#include "kripta_neon_x86.h"
#define C4_ALGUNO(m) nx_alguno(m)
#define BP_FIJAR_D2(x) __asm__("" : "+x"(x))
#define C4_CORRER(v, n) ((uint32x4_t)_mm_slli_si128((__m128i)(v), 4 * (n)))
#define C4_TODOS(m) nx_todos(m)
#define c4_fijo nx_fijo
#endif
/* c + a * b, c - a * b, d * wd + s * ws, el alfa sa + ba * (1 - sa), la luminosidad y c + n / d */
#if defined(__aarch64__) && defined(__clang__)
#define C4_FIJAS 0 /* ¿está fijado a mano el orden de las cuentas? */
#define C4_FIJO(v) (v)
#define C4_SUMA(c, a, b) ((c) + (a) * (b))
#define C4_RESTA(c, a, b) ((c) - (a) * (b))
#define C4_MEZCLA(d, wd, s, ws) ((d) * (wd) + (s) * (ws))
#define C4_ALFA(sa, ba) ((sa) + (ba) * (1.0f - (sa)))
#define C4_LUM(r, g, b) (0.30f * (r) + 0.59f * (g) + 0.11f * (b))
#define C4_SUMA_COC(c, n, d) ((c) + ((n) / (d)))
#else
#define C4_FIJAS 1
#define C4_FIJO(v) c4_fijo(v)
#define C4_SUMA(c, a, b) vfmaq_f32((c), (a), (b))
#define C4_RESTA(c, a, b) vfmaq_f32((c), -(a), (b))
#define C4_MEZCLA(d, wd, s, ws) vfmaq_f32((s) * (ws), (d), (wd))
#define C4_ALFA(sa, ba) c4_fijo((sa) + c4_fijo((ba) * (1.0f - (sa))))
#define C4_LUM(r, g, b) C4_SUMA(C4_SUMA(0.30f * (r), vdupq_n_f32(0.59f), g), vdupq_n_f32(0.11f), b)
#define C4_SUMA_COC(c, n, d) vfmaq_f32((c), (n), c4_fijo(1.0f / (d)))
#endif
/* a0 * b0 + a1 * b1 + a2 * b2, desde a1 * b1 */
#define C4_SP3(a0, b0, a1, b1, a2, b2) vfmaq_f32(vfmaq_f32((a1) * (b1), a0, b0), a2, b2)

#define COMP4_INLINE static inline __attribute__((always_inline))

/* Modos con versión de cuatro píxeles; con los demás, el llamador compone píxel a píxel. */
COMP4_INLINE bool comp4_admite(bp_blend_mode bm) {
    return bm == BP_BM_NORMAL || bm == BP_BM_MULTIPLY || bm == BP_BM_SCREEN || bm == BP_BM_DARKEN ||
           bm == BP_BM_LIGHTEN || bm == BP_BM_DIFFERENCE || bm == BP_BM_LUMINOSITY;
}

/* bp_clampf(v, 0, 1) */
COMP4_INLINE float32x4_t comp4_01(float32x4_t v) {
    return vminq_f32(vmaxq_f32(v, vdupq_n_f32(0.0f)), vdupq_n_f32(1.0f));
}

COMP4_INLINE float32x4_t comp4_lum(const float32x4_t c[3]) {
    return C4_LUM(c[0], c[1], c[2]);
}

/* blend_set_lum y blend_clip_color */
COMP4_INLINE void comp4_set_lum(float32x4_t c[3], float32x4_t l0) {
    const float32x4_t cero = vdupq_n_f32(0.0f), uno = vdupq_n_f32(1.0f), eps = vdupq_n_f32(1e-7f);
    const float32x4_t d = l0 - comp4_lum(c);
    for (int k = 0; k < 3; k++) c[k] = c[k] + d;
    const float32x4_t l = comp4_lum(c);
    const float32x4_t n = vminq_f32(c[0], vminq_f32(c[1], c[2])), x = vmaxq_f32(c[0], vmaxq_f32(c[1], c[2]));
    const uint32x4_t bajo = vcltq_f32(n, cero), alto = vcgtq_f32(x, uno);
    if (C4_ALGUNO(bajo)) {
        const float32x4_t dn = l - n;
        const uint32x4_t hay = vcgtq_f32(dn, eps);
        for (int k = 0; k < 3; k++) {
            const float32x4_t v = C4_SUMA_COC(l, (c[k] - l) * l, dn);
            c[k] = vbslq_f32(bajo, vbslq_f32(hay, v, l), c[k]);
        }
    }
    if (C4_ALGUNO(alto)) {
        const float32x4_t dx = x - l;
        const uint32x4_t hay = vcgtq_f32(dx, eps);
        for (int k = 0; k < 3; k++) {
            const float32x4_t v = C4_SUMA_COC(l, (c[k] - l) * (1.0f - l), dx);
            c[k] = vbslq_f32(alto, vbslq_f32(hay, v, l), c[k]);
        }
    }
}

/* blend_rgb_inline de los modos de comp4_admite (menos Normal), en o; s, ya en [0, 1]. */
COMP4_INLINE void comp4_fundir(bp_blend_mode bm, const float32x4_t d[3], const float32x4_t s[3], float32x4_t o[3]) {
    float32x4_t b[3];
    for (int k = 0; k < 3; k++) b[k] = comp4_01(d[k]);
    if (bm == BP_BM_LUMINOSITY) {
        for (int k = 0; k < 3; k++) o[k] = b[k];
        comp4_set_lum(o, comp4_lum(s));
        for (int k = 0; k < 3; k++) o[k] = comp4_01(o[k]);
        return;
    }
    for (int k = 0; k < 3; k++) {
        switch (bm) {
        case BP_BM_MULTIPLY:   o[k] = b[k] * s[k]; break;
        case BP_BM_SCREEN:     o[k] = C4_RESTA(b[k] + s[k], b[k], s[k]); break;
        case BP_BM_DARKEN:     o[k] = vminq_f32(b[k], s[k]); break;
        case BP_BM_LIGHTEN:    o[k] = vmaxq_f32(b[k], s[k]); break;
        default:               o[k] = vabsq_f32(b[k] - s[k]); break; /* Difference */
        }
    }
}

/* Los cuatro primeros valores de p o, si quedan menos (n), esos y ceros. */
COMP4_INLINE float32x4_t comp4_leer(const float *p, int n) {
    if (n >= 4) return vld1q_f32(p);
    float v[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    memcpy(v, p, (size_t)n * sizeof(float));
    return vld1q_f32(v);
}

/* Los cuatro píxeles RGBA de px (sin premultiplicar) con el color s (en [0, 1]) y el alfa sa; los de sa <= 1e-7 no
 * cambian. */
COMP4_INLINE void comp4_px(float *px, const float32x4_t s[3], float32x4_t sa, bp_blend_mode bm) {
    const float32x4_t eps = vdupq_n_f32(1e-7f), uno = vdupq_n_f32(1.0f), casi = vdupq_n_f32(0.9999f);
    const uint32x4_t pinta = vcgtq_f32(sa, eps);
    if (!C4_ALGUNO(pinta)) return;
    sa = vminq_f32(sa, uno);
    float32x4x4_t d = vld4q_f32(px), r = d;
    const float32x4_t ba = d.val[3];
    const uint32x4_t vacio = vcleq_f32(ba, eps); /* fondo transparente: el color y el alfa de la fuente */
    const uint32x4_t opaco = vcgeq_f32(ba, casi);
    if (bm == BP_BM_NORMAL && C4_TODOS(opaco)) { /* lo corriente en una página: sin la división */
        for (int k = 0; k < 3; k++) r.val[k] = vfmaq_f32(s[k] * sa, d.val[k], 1.0f - sa);
        r.val[3] = uno;
    } else if (!C4_TODOS(vacio)) {
        const float32x4_t ar = C4_ALFA(sa, ba), inv_ar = C4_FIJO(1.0f / ar);
        if (bm == BP_BM_NORMAL) {
            const float32x4_t inv_sa = 1.0f - sa, bw = ba * (1.0f - sa);
            for (int k = 0; k < 3; k++) {
                const float32x4_t v1 = C4_MEZCLA(d.val[k], inv_sa, s[k], sa);
                const float32x4_t v2 = C4_MEZCLA(d.val[k], bw, s[k], sa) * inv_ar;
                r.val[k] = vbslq_f32(opaco, v1, v2);
            }
            r.val[3] = vbslq_f32(opaco, uno, ar);
        } else {
            float32x4_t f[3];
            comp4_fundir(bm, d.val, s, f);
            const float32x4_t wb = (1.0f - sa) * ba, ws = (1.0f - ba) * sa, wbl = sa * ba;
            for (int k = 0; k < 3; k++) {
                r.val[k] = C4_SP3(d.val[k], wb, ws, s[k], wbl, f[k]) * inv_ar;
            }
            r.val[3] = ar;
        }
    }
    for (int k = 0; k < 3; k++) r.val[k] = vbslq_f32(vacio, s[k], r.val[k]);
    r.val[3] = vbslq_f32(vacio, sa, r.val[3]);
    if (bm == BP_BM_NORMAL) { /* fuente opaca: sustituye */
        const uint32x4_t tapa = vcgeq_f32(sa, casi);
        for (int k = 0; k < 3; k++) r.val[k] = vbslq_f32(tapa, s[k], r.val[k]);
        r.val[3] = vbslq_f32(tapa, uno, r.val[3]);
    }
    for (int k = 0; k < 4; k++) r.val[k] = vbslq_f32(pinta, r.val[k], d.val[k]);
    vst4q_f32(px, r);
}

/* comp4_px sobre los n primeros píxeles (los demás no se leen ni se escriben); los carriles sobrantes llevan sa = 0. */
COMP4_INLINE void comp4_px_n(float *px, int n, const float32x4_t s[3], float32x4_t sa, bp_blend_mode bm) {
    if (n >= 4) {
        comp4_px(px, s, sa, bm);
        return;
    }
    float v[16] = {0.0f};
    memcpy(v, px, (size_t)n * 4u * sizeof(float));
    comp4_px(v, s, sa, bm);
    memcpy(px, v, (size_t)n * 4u * sizeof(float));
}

#endif
