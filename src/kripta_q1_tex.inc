/* SPDX-License-Identifier: AGPL-3.0-only */
/* Q1_TEXBIL (Kripta Studios, 2026-12-19). Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). src/bp_rast.c lo incluye solo con KRIPTA_Q1_TEXBIL.
 *
 * Muestreo de texturas u8 premultiplicadas (las de la caché de formularios) en el compuesto afín,
 * con la política de Quijote 2 v2.0.0 (compone.c; MIT, (c) 2026 Damián Verde; reimplementado, sin
 * código copiado): coordenadas de textura en coma fija 16.16 que avanzan sumando un paso por píxel
 * (en lugar de dos productos en double por píxel) y pesos bilineales de 8 bits con sumas enteras.
 * Mismos cuatro vecinos, mismo recorte por bordes y misma composición que K0; cambia el redondeo de
 * la posición (error <= 1/512 de texel por el peso de 8 bits, más la deriva del paso: < 0,13 texel
 * en 16 384 píxeles) y de los pesos. Se aplica siempre que la fuente sea u8 premultiplicada, sin
 * mirar la vista. Con una reducción (bp_reduccion), cada píxel suma sus nx × ny muestras del nivel de la
 * pirámide. En arm64 y x86-64 los píxeles van de cuatro en cuatro (COMP4). Devuelve false (y K0
 * hace la fila) si la textura o la matriz no caben en la coma fija. */
#ifndef KRIPTA_Q1_TEX_INC
#define KRIPTA_Q1_TEX_INC

typedef struct q1_tex {
    const uint8_t *t; /* texels del nivel */
    int w, h;
    int64_t uw, vh;   /* tamaño de la textura en 16.16 de texel del nivel */
} q1_tex;

#if defined(KRIPTA_COMP4)
#if defined(__aarch64__)
COMP4_INLINE uint32x4_t q1t_pesar(uint8x8_t f0, uint8x8_t f1, int64_t fu, int64_t fv) {
    const uint8x8_t tx = vdup_n_u8((uint8_t)(fu >> 8));
    const uint16_t ty = (uint16_t)((fv >> 8) & 255);
    /* a · (256 - tx) + b · tx, que cabe en 16 bits; la resta intermedia es módulo 2^16 */
    const uint16x8_t a0 = vmlsl_u8(vshll_n_u8(f0, 8), f0, tx), a1 = vmlsl_u8(vshll_n_u8(f1, 8), f1, tx);
    const uint16x4_t h0 = vadd_u16(vget_low_u16(a0), vget_high_u16(vmull_u8(f0, tx)));
    const uint16x4_t h1 = vadd_u16(vget_low_u16(a1), vget_high_u16(vmull_u8(f1, tx)));
    return vmlal_n_u16(vmull_n_u16(h0, (uint16_t)(256 - ty)), h1, ty);
}
#else
#define q1t_pesar nx_bilineal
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

/* (u, v) tiene sus cuatro vecinos dentro de la textura. */
COMP4_INLINE bool q1t_interior(const q1_tex *q, int64_t u, int64_t v) {
    return u >= 32768 && v >= 32768 && u - 32768 < ((int64_t)(q->w - 1) << 16) &&
           v - 32768 < ((int64_t)(q->h - 1) << 16) && u < q->uw && v < q->vh;
}
#else
/* Suma a s la muestra bilineal en (u, v), 16.16: RGBA premultiplicado por 65536; nada fuera de [0, uw) × [0, vh). */
static inline void q1t_sumar(const q1_tex *q, int64_t u, int64_t v, uint32_t s[4]) {
    if (u < 0 || u >= q->uw || v < 0 || v >= q->vh) return;
    const int64_t fu = u - 32768, fv = v - 32768; /* centro del texel: -0,5 */
    const int ix = (int)(fu >> 16), iy = (int)(fv >> 16);
    const uint32_t tx = (uint32_t)(fu >> 8) & 255u, ty = (uint32_t)(fv >> 8) & 255u;
    const uint32_t w00 = (256u - tx) * (256u - ty), w10 = tx * (256u - ty);
    const uint32_t w01 = (256u - tx) * ty, w11 = tx * ty;
    const uint8_t *f0 = q->t + (size_t)bp_tex_lim(iy, q->h) * (size_t)q->w * 4u;
    const uint8_t *f1 = q->t + (size_t)bp_tex_lim(iy + 1, q->h) * (size_t)q->w * 4u;
    const size_t x0 = (size_t)bp_tex_lim(ix, q->w) * 4u, x1 = (size_t)bp_tex_lim(ix + 1, q->w) * 4u;
    for (int c = 0; c < 4; c++) {
        s[c] += f0[x0 + (size_t)c] * w00 + f0[x1 + (size_t)c] * w10 + f1[x0 + (size_t)c] * w01 +
                f1[x1 + (size_t)c] * w11;
    }
}
#endif

static bool q1_tex_fila(bp_surface *dst, const bp_surface *src, bp_mat m, const float *smask_lum, float alpha,
                        bp_blend_mode bm, int py, int rx0, int rx1, bp_reduccion red) {
    if (src->rgba || !src->rgba8_direct || !src->premul) return false;
    if (src->w > (1 << 15) || src->h > (1 << 15)) return false;
    q1_tex q = {src->rgba8_direct, src->w, src->h, 0, 0};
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
    int64_t u[BP_TEX_MUESTRAS_MAX], v[BP_TEX_MUESTRAS_MAX];
    for (int j = 0, k = 0; j < red.ny; j++) {
        const double cy = (double)py + ((double)j + 0.5) / (double)red.ny;
        const double sx_row = m.c * cy + m.e, sy_row = m.d * cy + m.f;
        for (int i = 0; i < red.nx; i++, k++) {
            const double cx = (double)rx0 + ((double)i + 0.5) / (double)red.nx;
            const double u0 = (m.a * cx + sx_row) * fu, v0 = (m.b * cx + sy_row) * fu;
            if (!(fabs(u0) < 4.0e15 && fabs(v0) < 4.0e15)) return false;
            u[k] = llrint(u0);
            v[k] = llrint(v0);
        }
    }
    const float *lum = smask_lum ? smask_lum + (size_t)py * (size_t)dst->w : NULL;
    const float norma = 1.0f / ((float)nt * 255.0f * 65536.0f);
#if defined(KRIPTA_COMP4)
    float *fila = dst->rgba + (size_t)py * (size_t)dst->w * 4u;
    const bool de_cuatro = !dst->premul && comp4_admite(bm);
    for (int px = rx0; px < rx1; px += 4) {
        const int n = rx1 - px < 4 ? rx1 - px : 4;
        uint32x4_t p[4] = {vdupq_n_u32(0), vdupq_n_u32(0), vdupq_n_u32(0), vdupq_n_u32(0)};
        for (int k = 0; k < nt; k++) {
            const bool dentro = q1t_interior(&q, u[k], v[k]) && q1t_interior(&q, u[k] + 3 * du, v[k] + 3 * dv);
            for (int i = 0; i < n; i++) p[i] += q1t_muestra(&q, u[k] + i * du, v[k] + i * dv, dentro);
            u[k] += 4 * du;
            v[k] += 4 * dv;
        }
        const uint32x4x2_t a = vtrnq_u32(p[0], p[1]), b = vtrnq_u32(p[2], p[3]);
        const uint32x4_t ia = vcombine_u32(vget_high_u32(a.val[1]), vget_high_u32(b.val[1]));
        if (!C4_ALGUNO(ia)) continue;
        /* Cocientes de enteros: nunca son negativos y basta la cota de arriba; con ia = 0, el alfa es 0 y el píxel no
         * cambia. */
        const float32x4_t uno = vdupq_n_f32(1.0f), fa = vcvtq_f32_u32(ia), inv = C4_FIJO(1.0f / fa);
        const float32x4_t s[3] = {
            vminq_f32(vcvtq_f32_u32(vcombine_u32(vget_low_u32(a.val[0]), vget_low_u32(b.val[0]))) * inv, uno),
            vminq_f32(vcvtq_f32_u32(vcombine_u32(vget_low_u32(a.val[1]), vget_low_u32(b.val[1]))) * inv, uno),
            vminq_f32(vcvtq_f32_u32(vcombine_u32(vget_high_u32(a.val[0]), vget_high_u32(b.val[0]))) * inv, uno)};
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
#else
    for (int px = rx0; px < rx1; px++) {
        uint32_t s[4] = {0u, 0u, 0u, 0u};
        for (int k = 0; k < nt; k++) {
            q1t_sumar(&q, u[k], v[k], s);
            u[k] += du;
            v[k] += dv;
        }
        if (s[3] == 0u) continue;
        const float inv = BP_FIJOF(1.0f / (float)s[3]);
        float sa = fminf((float)s[3] * norma, 1.0f) * alpha;
        if (lum) sa *= bp_clampf(lum[px], 0.0f, 1.0f);
        if (sa <= 1e-7f) continue;
        bp_composite_pixel(dst, py * dst->w + px, fminf((float)s[0] * inv, 1.0f), fminf((float)s[1] * inv, 1.0f),
                           fminf((float)s[2] * inv, 1.0f), sa, bm);
    }
#endif
    return true;
}
BP_X86_VERSION(bool, q1_tex_fila, (bp_surface *dst, const bp_surface *src, bp_mat m, const float *smask_lum, float alpha,
                                   bp_blend_mode bm, int py, int rx0, int rx1, bp_reduccion red),
               (dst, src, m, smask_lum, alpha, bm, py, rx0, rx1, red))

#endif
