/* SPDX-License-Identifier: AGPL-3.0-only */
/* V4G (Kripta Studios, 2026-12-18; brecha_v/PLAN.md §4): trazos rectos sin suavizar pintados por
 * franjas de filas en paralelo, con la aritmética de K0 bit a bit. Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). src/bp_rast.c lo incluye solo con KRIPTA_V4G, justo después de
 * raster_aa_segment (usa raster_solid_rect y stroke_span_solid, que van antes).
 *
 * Qué reproduce. Para cada trazo, K0 (ruta rápida de bp_rast_stroke_path) llama a
 * raster_aa_segment(surf, NULL, NULL, 0, 0, 0, p0, p1, half_w, cap, 0, surf->h, ...). V4G solo
 * acepta las ramas sin suavizar (hard_butt) de esa función:
 *   - recta horizontal o vertical: raster_solid_rect. Cada fila es independiente y las columnas no
 *     dependen de la banda, así que llamarla con [Y0, Y1) pinta exactamente las filas de K0 que
 *     caen en la franja;
 *   - recta oblicua con inv_ux != 0 e inv_nx != 0: K0 inicia xt/xn en la primera fila by0 (con la
 *     banda 0..h) y suma dxt/dxn una vez por fila. Cada franja parte del mismo by0, con las mismas
 *     expresiones, y repite esas sumas sin pintar hasta su primera fila (BP_V4G_OPACO impide que
 *     -ffast-math las reasocie o vectorice); desde ahí ejecuta el cuerpo de K0 sin cambios.
 * Cualquier otra rama (suavizada, punto, cap 1/2, oblicua casi alineada) no se acepta: el llamador
 * vacía el lote y usa K0.
 * Por qué el píxel es el de K0. Las franjas reparten filas disjuntas; en cada franja los trazos se
 * aplican en el orden del contenido; un píxel recibe, por tanto, la misma secuencia de
 * stroke_span_solid con los mismos operandos que en K0. */
#ifndef BP_V4G_INC
#define BP_V4G_INC

#if defined(__GNUC__) || defined(__clang__)
#if defined(__aarch64__)
#define BP_V4G_OPACO(x) __asm__ __volatile__("" : "+w"(x))
#elif defined(__x86_64__) || defined(__i386__)
#define BP_V4G_OPACO(x) __asm__ __volatile__("" : "+x"(x))
#else
#define BP_V4G_OPACO(x) __asm__ __volatile__("" : "+m"(x))
#endif
#else
#define BP_V4G_OPACO(x) do { volatile double bp_v4g_v = (x); (x) = bp_v4g_v; } while (0)
#endif

#define BP_V4G_MIN_LOTE 32   /* por debajo, en serie (la ruta de K0) */
#define BP_V4G_MIN_FILAS 32  /* filas mínimas por franja */
#define BP_V4G_MAX_FRANJAS 16

/* Clasificación idéntica a raster_aa_segment. 1 = recta horizontal/vertical sin suavizar,
 * 2 = oblicua sin suavizar con los dos inversos != 0, 0 = otra rama (no aceptada). */
static int bp_v4g_rama(bp_pt p0, bp_pt p1, double half_w, int line_cap) {
    double dx = p1.x - p0.x;
    double dy = p1.y - p0.y;
    double len2 = dx * dx + dy * dy;
    if (len2 < 1e-18) return 0;
    bool hard_butt = (line_cap == 0 && half_w >= 1.0);
    if (!hard_butt) return 0;
    if (fabs(dy) < 1e-6 || fabs(dx) < 1e-6) return 1;
    double len = sqrt(len2);
    double inv_len = 1.0 / len;
    double ux = dx * inv_len;
    double uy = dy * inv_len;
    double nx = -uy;
    double inv_ux = (fabs(ux) > 1e-12) ? (1.0 / ux) : 0.0;
    double inv_nx = (fabs(nx) > 1e-12) ? (1.0 / nx) : 0.0;
    return (inv_ux != 0.0 && inv_nx != 0.0) ? 2 : 0;
}

/* El trazo t de K0 restringido a las filas [Y0, Y1). */
static void bp_v4g_segmento(bp_surface *surf, const bp_v4_trazo *t, int Y0, int Y1) {
    const bp_pt p0 = t->p0, p1 = t->p1;
    const double half_w = t->half_w;
    const int line_cap = t->line_cap;
    const float r = t->r, g = t->g, b = t->b, eff_a = t->a;
    const bp_blend_mode bm = t->bm;
    const uint8_t *clip_mask = NULL;
    float *cov_buf = NULL;
    const int cov_x0 = 0, cov_y0 = 0, cov_w = 0;
    const int band_y0 = 0, band_y1 = surf->h; /* la banda de K0 */

    double dx = p1.x - p0.x;
    double dy = p1.y - p0.y;

    /* Rectas horizontales y verticales: raster_solid_rect con la franja (ver cabecera). */
    if (fabs(dy) < 1e-6) {
        double xmin = fmin(p0.x, p1.x);
        double xmax = fmax(p0.x, p1.x);
        double yc = 0.5 * (p0.y + p1.y);
        raster_solid_rect(surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w,
                          xmin, yc - half_w, xmax, yc + half_w,
                          Y0, Y1, r, g, b, eff_a, bm);
        return;
    }
    if (fabs(dx) < 1e-6) {
        double ymin = fmin(p0.y, p1.y);
        double ymax = fmax(p0.y, p1.y);
        double xc = 0.5 * (p0.x + p1.x);
        raster_solid_rect(surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w,
                          xc - half_w, ymin, xc + half_w, ymax,
                          Y0, Y1, r, g, b, eff_a, bm);
        return;
    }

    /* Oblicua: mismas expresiones que raster_aa_segment con la banda (0, h). */
    double pad = (line_cap == 2 ? half_w * 1.41421356237 : half_w) + 1.0;
    double bminx = fmin(p0.x, p1.x) - pad;
    double bmaxx = fmax(p0.x, p1.x) + pad;
    double bminy = fmin(p0.y, p1.y) - pad;
    double bmaxy = fmax(p0.y, p1.y) + pad;

    if (bmaxx <= 0.0 || bminx >= (double)surf->w ||
        bmaxy <= (double)band_y0 || bminy >= (double)band_y1) {
        return;
    }

    int bx0 = (int)floor(bminx);
    int bx1 = (int)ceil(bmaxx);
    int by0 = (int)floor(bminy);
    int by1 = (int)ceil(bmaxy);
    if (bx0 < 0) bx0 = 0;
    if (bx1 > surf->w) bx1 = surf->w;
    if (by0 < band_y0) by0 = band_y0;
    if (by1 > band_y1) by1 = band_y1;
    if (bx0 >= bx1 || by0 >= by1) return;

    double len2 = dx * dx + dy * dy;
    double len = sqrt(len2);
    double inv_len = 1.0 / len;
    double ux = dx * inv_len;
    double uy = dy * inv_len;
    double nx = -uy;
    double ny = ux;

    double min_cx = (double)bx0 + 0.5;
    double max_cx = (double)(bx1 - 1) + 0.5;
    double inv_ux = (fabs(ux) > 1e-12) ? (1.0 / ux) : 0.0;
    double inv_nx = (fabs(nx) > 1e-12) ? (1.0 / nx) : 0.0;
    double yoff0 = ((double)by0 + 0.5) - p0.y;
    if (!(inv_ux != 0.0 && inv_nx != 0.0)) return; /* no llega: bp_v4g_rama lo excluye */

    double xt = (ux > 0.0 ? (-yoff0 * uy) : (len - yoff0 * uy)) * inv_ux + p0.x;
    double dxt = -uy * inv_ux;
    double xt_w = fabs(len * inv_ux);

    double xn = (nx > 0.0 ? (-half_w - yoff0 * ny) : (half_w - yoff0 * ny)) * inv_nx + p0.x;
    double dxn = -ny * inv_nx;
    double xn_w = fabs(2.0 * half_w * inv_nx);

    int py = by0;
    int y_pinta = Y0 > by0 ? Y0 : by0;
    if (y_pinta > by1) y_pinta = by1;
    int y_fin = Y1 < by1 ? Y1 : by1;
    for (; py < y_pinta; py++) { /* las sumas de K0, una por fila, sin pintar */
        xt += dxt;
        xn += dxn;
        BP_V4G_OPACO(xt);
        BP_V4G_OPACO(xn);
    }
    for (; py < y_fin; py++) { /* cuerpo de K0 */
        double x_lo = xt > xn ? xt : xn;
        if (min_cx > x_lo) x_lo = min_cx;
        double xt_hi = xt + xt_w;
        double xn_hi = xn + xn_w;
        double x_hi = xt_hi < xn_hi ? xt_hi : xn_hi;
        if (max_cx < x_hi) x_hi = max_cx;
        xt += dxt;
        xn += dxn;
        if (x_lo > x_hi) continue;
        double v0 = x_lo - 0.5;
        int rx0 = (int)v0;
        if ((double)rx0 < v0) rx0++;
        int rx1 = (int)(x_hi + 0.5);
        if (rx0 < bx0) rx0 = bx0;
        if (rx1 > bx1) rx1 = bx1;
        if (rx0 < rx1) {
            stroke_span_solid(surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w,
                              py, rx0, rx1, r, g, b, eff_a, bm);
        }
    }
}

bool bp_rast_v4_preparar(const bp_path *path, bp_mat ctm, double line_width, int line_cap,
                         const double *dash_arr, int dash_len,
                         float r, float g, float b, float a, bp_blend_mode bm,
                         const uint8_t *clip_mask, const bp_surface *surf, bp_v4_trazo *t) {
    /* Prólogo de bp_rast_stroke_path, sin cambios, hasta su ruta rápida. */
    if (!path || path->sub_len == 0 || !surf || !surf->rgba ||
        surf->w <= 0 || surf->h <= 0 || a <= 1e-7f) {
        return false;
    }
    if (clip_mask) return false;

    double scale = bp_mat_scale(ctm);
    if (scale < 1e-12) scale = 1e-12;

    double lw_px = (line_width <= 0.0) ? 1.0 : (line_width * scale);
    double eff_w = (lw_px < 1.0) ? 1.0 : lw_px;
    float eff_a = (lw_px < 1.0) ? (a * (float)bp_clampd(lw_px, 0.0, 1.0)) : a;
    if (eff_a <= 1e-6f) return false;

    double half_w = 0.5 * eff_w;

    int eff_dash_len = dash_len;
    if (dash_arr && dash_len > 0) {
        double P = 0.0;
        for (int i = 0; i < dash_len; i++) {
            if (dash_arr[i] > 0.0) P += dash_arr[i];
        }
        if (P <= 1e-12) {
            eff_dash_len = 0;
        } else {
            double P_px = P * scale;
            if (P_px < 0.25) {
                double duty;
                if (dash_len % 2 == 1) {
                    duty = 0.5;
                } else {
                    double on_sum = 0.0;
                    for (int i = 0; i < dash_len; i += 2) {
                        if (dash_arr[i] > 0.0) on_sum += dash_arr[i];
                    }
                    duty = on_sum / P;
                }
                eff_a *= (float)bp_clampd(duty, 0.0, 1.0);
                if (eff_a <= 1e-6f) return false;
                eff_dash_len = 0;
            }
        }
    } else {
        eff_dash_len = 0;
    }
    if (eff_dash_len > 0) return false; /* guiones reales: K0 */

    if (!(path->sub_len == 1 && !BP_SUB_CLOSED(&path->subs[0]) && BP_SUB_COUNT(&path->subs[0]) == 2)) {
        return false;
    }
    bp_pt sp0 = path->pts[path->subs[0].start];
    bp_pt sp1 = path->pts[path->subs[0].start + 1];
    bp_pt p0, p1;
    bp_mat_apply(ctm, sp0.x, sp0.y, &p0.x, &p0.y);
    bp_mat_apply(ctm, sp1.x, sp1.y, &p1.x, &p1.y);
    if (bp_v4g_rama(p0, p1, half_w, line_cap) == 0) return false;
    t->p0 = p0;
    t->p1 = p1;
    t->half_w = half_w;
    t->line_cap = line_cap;
    t->r = r;
    t->g = g;
    t->b = b;
    t->a = eff_a;
    t->bm = bm;
    return true;
}

typedef struct bp_v4g_franja {
    bp_surface *surf;
    const bp_v4_trazo *t;
    int n;
    int y0, y1;
} bp_v4g_franja;

static void *bp_v4g_franja_tarea(void *arg) {
    const bp_v4g_franja *f = (const bp_v4g_franja *)arg;
    for (int k = 0; k < f->n; k++) bp_v4g_segmento(f->surf, &f->t[k], f->y0, f->y1);
    return NULL;
}

void bp_rast_v4_pintar(bp_surface *surf, const bp_v4_trazo *t, int n, int num_threads) {
    if (!surf || !t || n <= 0) return;
    int h = surf->h;
    int nb = num_threads;
    if (nb > BP_V4G_MAX_FRANJAS) nb = BP_V4G_MAX_FRANJAS;
    if (nb > h / BP_V4G_MIN_FILAS) nb = h / BP_V4G_MIN_FILAS;
    if (n < BP_V4G_MIN_LOTE || nb < 2) {
        /* En serie: exactamente las llamadas de K0, en su orden. */
        for (int k = 0; k < n; k++) {
            raster_aa_segment(surf, NULL, NULL, 0, 0, 0,
                              t[k].p0, t[k].p1, t[k].half_w, t[k].line_cap, 0, h,
                              t[k].r, t[k].g, t[k].b, t[k].a, t[k].bm);
        }
        return;
    }
    bp_v4g_franja fr[BP_V4G_MAX_FRANJAS];
    for (int i = 0; i < nb; i++) {
        fr[i].surf = surf;
        fr[i].t = t;
        fr[i].n = n;
        fr[i].y0 = (int)((int64_t)h * i / nb);
        fr[i].y1 = (int)((int64_t)h * (i + 1) / nb);
    }
#if defined(KRIPTA_V4P)
    bp_v4_lanzar(bp_v4g_franja_tarea, fr, sizeof(fr[0]), nb);
#else
    pthread_t th[BP_V4G_MAX_FRANJAS];
    bool ok[BP_V4G_MAX_FRANJAS] = {0};
    for (int i = 1; i < nb; i++) {
        if (bp_pthread_create_small(&th[i], bp_v4g_franja_tarea, &fr[i]) == 0) {
            ok[i] = true;
        } else {
            bp_v4g_franja_tarea(&fr[i]);
        }
    }
    bp_v4g_franja_tarea(&fr[0]);
    for (int i = 1; i < nb; i++) {
        if (ok[i]) pthread_join(th[i], NULL);
    }
#endif
}

#endif /* BP_V4G_INC */
