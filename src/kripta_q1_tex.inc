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
 * mirar la vista. Devuelve false (y K0 hace la fila) si la textura o la matriz no caben en la coma
 * fija. */
#ifndef KRIPTA_Q1_TEX_INC
#define KRIPTA_Q1_TEX_INC

#if defined(__GNUC__) || defined(__clang__)
#define Q1T_INLINE static inline __attribute__((always_inline))
#else
#define Q1T_INLINE static inline
#endif

Q1T_INLINE int q1t_lim(int v, int n) { return v < 0 ? 0 : (v >= n ? n - 1 : v); }

Q1T_INLINE bool q1_tex_fila(bp_surface *dst, const bp_surface *src, bp_mat m, const float *smask_lum,
                            float alpha, bp_blend_mode bm, int py, int rx0, int rx1,
                            double sx_row, double sy_row, bool dst_premul, bool has_smask) {
    const uint8_t *s8 = src->rgba8_direct;
    if (src->rgba || !s8 || !src->premul) return false;
    const int sw = src->w, sh = src->h;
    if (sw > (1 << 15) || sh > (1 << 15)) return false;
    if (!(fabs(m.a) < 65536.0 && fabs(m.b) < 65536.0)) return false;
    const double cx0 = (double)rx0 + 0.5;
    const double u0 = (m.a * cx0 + sx_row) * 65536.0, v0 = (m.b * cx0 + sy_row) * 65536.0;
    if (!(fabs(u0) < 4.0e15 && fabs(v0) < 4.0e15)) return false;
    int64_t u = llrint(u0), v = llrint(v0);
    const int64_t du = llrint(m.a * 65536.0), dv = llrint(m.b * 65536.0);
    const int64_t uw = (int64_t)sw << 16, vh = (int64_t)sh << 16;
    float *dst_rgba = dst->rgba;
    const size_t row_di = (size_t)py * (size_t)dst->w;
    const float k = 1.0f / (255.0f * 65536.0f);
    for (int px = rx0; px < rx1; px++, u += du, v += dv) {
        if (u < 0 || u >= uw || v < 0 || v >= vh) continue;   /* sx, sy fuera de [0, sw) x [0, sh), como K0 */
        const int64_t fu = u - 32768, fv = v - 32768;         /* centro del texel: -0,5 */
        const int ix0 = (int)(fu >> 16), iy0 = (int)(fv >> 16);
        const uint32_t tx = (uint32_t)(fu >> 8) & 255u, ty = (uint32_t)(fv >> 8) & 255u;
        const uint32_t w00 = (256u - tx) * (256u - ty), w10 = tx * (256u - ty);
        const uint32_t w01 = (256u - tx) * ty, w11 = tx * ty;
        const uint8_t *a, *b, *c, *d;
        if (ix0 >= 0 && ix0 + 1 < sw && iy0 >= 0 && iy0 + 1 < sh) {
            a = s8 + ((size_t)iy0 * (size_t)sw + (size_t)ix0) * 4u;
            b = a + 4;
            c = a + (size_t)sw * 4u;
            d = c + 4;
            if ((a[3] | b[3] | c[3] | d[3]) == 0) continue;
        } else {
            const int x0 = q1t_lim(ix0, sw), x1 = q1t_lim(ix0 + 1, sw);
            const int y0 = q1t_lim(iy0, sh), y1 = q1t_lim(iy0 + 1, sh);
            a = s8 + ((size_t)y0 * (size_t)sw + (size_t)x0) * 4u;
            b = s8 + ((size_t)y0 * (size_t)sw + (size_t)x1) * 4u;
            c = s8 + ((size_t)y1 * (size_t)sw + (size_t)x0) * 4u;
            d = s8 + ((size_t)y1 * (size_t)sw + (size_t)x1) * 4u;
        }
        const uint32_t ia = a[3] * w00 + b[3] * w10 + c[3] * w01 + d[3] * w11;
        const float pa = (float)ia * k;
        if (pa <= 1e-7f) continue;
        const uint32_t ir = a[0] * w00 + b[0] * w10 + c[0] * w01 + d[0] * w11;
        const uint32_t ig = a[1] * w00 + b[1] * w10 + c[1] * w01 + d[1] * w11;
        const uint32_t ib = a[2] * w00 + b[2] * w10 + c[2] * w01 + d[2] * w11;
        /* Cocientes de enteros con ia > 0: nunca son negativos ni NaN y basta la cota de arriba (fminf es una
         * instrucción; con bp_clampf, que también lleva el NaN a 0, la fila costaba bastante más). */
        const float inv = BP_FIJOF(1.0f / (float)ia);
        const float sr = fminf((float)ir * inv, 1.0f);
        const float sg = fminf((float)ig * inv, 1.0f);
        const float sb = fminf((float)ib * inv, 1.0f);
        const size_t di = row_di + (size_t)px;
        float sa = fminf(pa, 1.0f) * alpha;
        if (has_smask) sa *= bp_clampf(smask_lum[di], 0.0f, 1.0f);
        if (sa <= 1e-7f) continue;
        if (!dst_premul) {
            composite_straight_px(&dst_rgba[di * 4], sr, sg, sb, sa, bm);
        } else {
            bp_composite_pixel(dst, (int)di, sr, sg, sb, sa, bm);
        }
    }
    return true;
}

#endif
