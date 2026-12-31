/* SPDX-License-Identifier: AGPL-3.0-only */
/* V4G (Kripta Studios, 2026-12-18): trazos rectos sin suavizar pintados por
 * franjas de filas en paralelo, con la aritmética de K0 bit a bit. Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). src/dibujo/bp_rast.c lo incluye solo con KRIPTA_V4G, justo después de
 * bp_guion_efectivo (usa raster_aa_segment, raster_solid_rect, oblicua_columnas y stroke_span_solid).
 *
 * Qué reproduce. Para cada trazo, K0 (ruta rápida de bp_rast_stroke_path) llama a
 * raster_aa_segment(surf, NULL, NULL, 0, 0, 0, p0, p1, half_w, false, cap, 0, surf->h, ...). V4G solo
 * acepta las ramas sin suavizar (hard_butt) de esa función:
 *   - recta horizontal o vertical: raster_solid_rect. Cada fila es independiente y las columnas no
 *     dependen de la banda, así que llamarla con [Y0, Y1) pinta exactamente las filas de K0 que
 *     caen en la franja;
 *   - recta oblicua con inv_ux != 0 e inv_nx != 0: K0 inicia xt/xn en la primera fila by0 (con la
 *     banda 0..h) y suma dxt/dxn una vez por fila. Cada franja parte del mismo by0, con las mismas
 *     expresiones, y repite esas sumas sin pintar hasta su primera fila (oblicua_saltar); desde ahí
 *     ejecuta el cuerpo de K0 sin cambios.
 * Las rectas no van ya por ninguna de las dos, sino por área exacta (kripta_trazo_recta_area.inc), con cada fila calculada
 * aparte, y las paralelas que se tocan, juntas (kripta_trazo_trama.inc); sin suavizar quedan las de coordenadas enormes.
 * Cualquier otra rama (suavizada, punto, cap 1/2, oblicua casi alineada) no se acepta: el llamador
 * vacía el lote y usa K0.
 * Por qué el píxel es el de K0. Las franjas reparten filas disjuntas; en cada franja los trazos se
 * aplican en el orden del contenido; un píxel recibe, por tanto, la misma secuencia de
 * stroke_span_solid con los mismos operandos que en K0. */
#ifndef BP_V4G_INC
#define BP_V4G_INC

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
static void bp_v4g_segmento(bp_surface *surf, const uint8_t *clip_mask, const bp_v4_trazo *t, int Y0, int Y1) {
    if (t->fina && bp_trazo_en_textura(surf)) { /* cada fila sale de los extremos: da lo mismo cómo se repartan */
        raster_aa_segment(surf, clip_mask, NULL, 0, 0, 0, t->p0, t->p1, t->half_w, false, 0, Y0, Y1, t->r, t->g, t->b, t->a, t->bm);
        return;
    }
    if (t->fina || t->area) {
        recta_area_pintar(surf, clip_mask, t->p0, t->p1, t->half_w, Y0, Y1, t->r, t->g, t->b, t->a, t->bm, false);
        return;
    }
    const bp_pt p0 = t->p0, p1 = t->p1;
    const double half_w = t->half_w;
    const int line_cap = t->line_cap;
    const float r = t->r, g = t->g, b = t->b, eff_a = t->a;
    const bp_blend_mode bm = t->bm;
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

    int bx0 = bp_ent(floor(bminx));
    int bx1 = bp_ent(ceil(bmaxx));
    int by0 = bp_ent(floor(bminy));
    int by1 = bp_ent(ceil(bmaxy));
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
    if (py < y_pinta) { /* las sumas de K0, una por fila, sin pintar */
        oblicua_saltar(&xt, &xn, dxt, dxn, y_pinta - py);
        py = y_pinta;
    }
    for (; py < y_fin; py++) { /* cuerpo de K0 */
        const double xt_y = xt, xn_y = xn;
        xt += dxt;
        xn += dxn;
        int rx0, rx1;
        bool hay = oblicua_columnas(xt_y, xn_y, xt_w, xn_w, min_cx, max_cx, bx0, bx1, &rx0, &rx1);
        if (!hay) continue;
        BP_X86_FN(stroke_span_solid)(surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w,
                          py, rx0, rx1, r, g, b, eff_a, bm);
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
    if (bp_trazo_deformado(ctm, line_width, surf->muestras)) return false;
    line_width = bp_trazo_ancho(line_width, ctm, surf->muestras);

    double scale = bp_mat_scale(ctm);
    if (scale < 1e-12) scale = 1e-12;

    double lw_px = (line_width <= 0.0) ? 1.0 : (line_width * scale);
    double eff_w = (lw_px < 1.0) ? 1.0 : lw_px;
    float eff_a = (lw_px < 1.0) ? (a * (float)bp_clampd(lw_px, 0.0, 1.0)) : a;
    if (eff_a <= 1e-6f) return false;

    double half_w = 0.5 * eff_w;

    double tono;
    if (dash_len > BP_GUIONES_CORTO) return false; /* patrón largo: K0 */
    int eff_dash_len = bp_guion_efectivo(dash_arr, dash_len, scale, lw_px, line_cap, &tono);
    eff_a *= (float)tono;
    if (eff_a <= 1e-6f) return false;
    if (eff_dash_len > 0) return false; /* guiones reales: K0 */

    if (!(path->sub_len == 1 && !BP_SUB_CLOSED(&path->subs[0]) && BP_SUB_COUNT(&path->subs[0]) == 2)) {
        return false;
    }
    bp_pt sp0 = path->pts[path->subs[0].start];
    bp_pt sp1 = path->pts[path->subs[0].start + 1];
    bp_pt p0, p1;
    bp_mat_apply(ctm, sp0.x, sp0.y, &p0.x, &p0.y);
    bp_mat_apply(ctm, sp1.x, sp1.y, &p1.x, &p1.y);
    /* Las de menos de un píxel se pintan de uno con menos alfa, y las de grosor 0, de uno: no tienen un borde que integrar. */
    t->fina = line_width > 0.0 && lw_px >= 1.0 && half_w < 1.0 && !(surf->muestras > 1.0f) && recta_area_vale(p0, p1, half_w, line_cap, 0.5);
    if (!t->fina && bp_v4g_rama(p0, p1, half_w, line_cap) == 0) return false;
    t->p0 = p0;
    t->p1 = p1;
    t->half_w = half_w;
    t->line_cap = line_cap;
    t->area = !t->fina && recta_area_vale(p0, p1, half_w, line_cap, 1.0);
    if (clip_mask && !t->fina && !t->area) return false; /* de coordenadas enormes: K0 */
    t->r = r;
    t->g = g;
    t->b = b;
    t->a = eff_a;
    t->bm = bm;
    t->corta = false;
    return true;
}

#include "dibujo/kripta_trazo_trama.inc" /* las que se tocan */

static const bp_v4_trazo *bp_v4g_leer(const void *p, int i) { return (const bp_v4_trazo *)p + i; }

#define BP_V4G_FILAS_RECORTE 64
#define BP_V4G_COLUMNAS 32

/* Marca en toca los grupos de columnas en los que la serie puede pintar algo en las filas [y0, y1), en una superficie de w.
 * Los de en medio, entre dos rectas separadas, no: guardarlos y mezclarlos costaría la página por cada serie. Devuelve
 * cuántas columnas son. */
static int bp_v4g_trama_columnas(const bp_trama *tr, int y0, int y1, int w, uint8_t *toca) {
    const int nc = (w + BP_V4G_COLUMNAS - 1) / BP_V4G_COLUMNAS;
    memset(toca, 0, (size_t)nc);
    for (int k = 0; k < tr->datos->n; k++) {
        const trama_recta *q = &tr->datos->recta[k];
        const double m = 1.5 * q->h + 3.0, dy = q->p1.y - q->p0.y; /* el remate cuadrado llega a h·√2 del extremo */
        double t0 = 0.0, t1 = 1.0;
        if (fabs(dy) > 1e-9) { /* el trozo del eje cerca de esas filas */
            const double u = ((double)y0 - m - q->p0.y) / dy, v = ((double)y1 + m - q->p0.y) / dy;
            t0 = fmax(t0, fmin(u, v));
            t1 = fmin(t1, fmax(u, v));
        } else if (q->p0.y < (double)y0 - m || q->p0.y > (double)y1 + m) {
            continue;
        }
        if (t0 > t1) continue;
        const double xa = q->p0.x + t0 * (q->p1.x - q->p0.x), xb = q->p0.x + t1 * (q->p1.x - q->p0.x);
        if (!isfinite(xa) || !isfinite(xb)) continue;
        const int a = (int)floor(bp_clampd(fmin(xa, xb) - m, 0.0, w)), b = (int)ceil(bp_clampd(fmax(xa, xb) + m, 0.0, w));
        if (a < b) memset(toca + a / BP_V4G_COLUMNAS, 1, (size_t)((b - 1) / BP_V4G_COLUMNAS - a / BP_V4G_COLUMNAS + 1));
    }
    int n = 0;
    for (int c = 0; c < nc; c++) n += toca[c];
    return n * BP_V4G_COLUMNAS;
}

/* El siguiente tramo [x0, x1) de columnas con algo, desde x1; false si no hay más. */
static bool bp_v4g_trama_tramo(const uint8_t *toca, int w, int *x0, int *x1) {
    const int nc = (w + BP_V4G_COLUMNAS - 1) / BP_V4G_COLUMNAS;
    int c = (*x1 + BP_V4G_COLUMNAS - 1) / BP_V4G_COLUMNAS;
    while (c < nc && !toca[c]) c++;
    if (c >= nc) return false;
    *x0 = c * BP_V4G_COLUMNAS;
    while (c < nc && toca[c]) c++;
    *x1 = c * BP_V4G_COLUMNAS < w ? c * BP_V4G_COLUMNAS : w;
    return true;
}

/* Las filas [y0, y1) de la trama dentro de un recorte. En cada píxel, la parte que deja pasar la máscara lleva la trama
 * entera y el resto se queda como estaba (ISO 32000-1, 8.5.4). Es lo mismo que recortar cada trazo si solo cae uno; si se
 * juntan varios, recortarlos por separado dejaría ver el fondo entre ellos. Va por trozos de filas y solo por las columnas a
 * las que llega la serie en cada uno. Devuelve la fila en la que se queda: y1, o menos si no hay memoria. */
int bp_rast_v4_trama_recortada(bp_surface *surf, const uint8_t *clip_mask, const bp_trama *tr, int y0, int y1) {
    if (y0 < tr->y0) y0 = tr->y0;
    if (y1 > tr->y1) y1 = tr->y1;
    if (y0 >= y1) return y1;
    const size_t w = (size_t)surf->w;
    float *antes = NULL;
    size_t caben = 0;
    uint8_t *toca = (uint8_t *)malloc(w / BP_V4G_COLUMNAS + 1);
    if (!toca) return y0;
    for (int y = y0; y < y1; y += BP_V4G_FILAS_RECORTE) {
        const int fin = y1 - y < BP_V4G_FILAS_RECORTE ? y1 : y + BP_V4G_FILAS_RECORTE;
        const size_t n = (size_t)bp_v4g_trama_columnas(tr, y, fin, surf->w, toca);
        if (!n) continue;
        if (n > caben) {
            float *mas = (float *)realloc(antes, n * BP_V4G_FILAS_RECORTE * 4u * sizeof(float));
            if (!mas) {
                free(antes);
                free(toca);
                return y; /* de aquí en adelante, sin tocar */
            }
            antes = mas;
            caben = n;
        }
        float *g = antes;
        for (int x0 = 0, x1 = 0; bp_v4g_trama_tramo(toca, surf->w, &x0, &x1);) {
            const size_t l = (size_t)(x1 - x0) * 4u;
            for (int f = y; f < fin; f++, g += l) memcpy(g, surf->rgba + ((size_t)f * w + (size_t)x0) * 4u, l * sizeof(float));
        }
        bp_trama_pintar(tr, surf, y, fin, false);
        const float *a = antes;
        for (int x0 = 0, x1 = 0; bp_v4g_trama_tramo(toca, surf->w, &x0, &x1);) {
            for (int f = y; f < fin; f++) {
                const uint8_t *m = clip_mask + (size_t)f * w + (size_t)x0;
                float *q = surf->rgba + ((size_t)f * w + (size_t)x0) * 4u;
                for (int i = 0; i < x1 - x0; i++, q += 4, a += 4) {
                    if (m[i] == 255) continue;
                    const float c = (float)m[i] * (1.0f / 255.0f);
                    if (m[i] == 0) {
                        memcpy(q, a, 4u * sizeof(float));
                    } else if (surf->premul || a[3] == q[3]) {
                        for (int e = 0; e < 4; e++) q[e] = a[e] + (q[e] - a[e]) * c;
                    } else {
                        const float pa = a[3] * (1.0f - c), pq = q[3] * c, alfa = pa + pq;
                        for (int e = 0; e < 3 && alfa > 0.0f; e++) q[e] = (a[e] * pa + q[e] * pq) / alfa;
                        q[3] = alfa;
                    }
                }
            }
        }
    }
    free(toca);
    free(antes);
    return y1;
}

typedef struct bp_v4g_franja {
    const bp_trama *tramas;
    bp_surface *surf;
    const uint8_t *clip_mask;
    const bp_v4_trazo *t;
    int n;
    int y0, y1;
} bp_v4g_franja;

bp_trama *bp_rast_v4_tramas(const bp_surface *surf, const bp_v4_trazo *t, int n, int hilos) {
    return n > 1 ? bp_tramas_preparar(surf, t, n, bp_v4g_leer, hilos) : NULL;
}

void bp_rast_v4_filas(bp_surface *surf, const uint8_t *clip_mask, const bp_trama *tr, const bp_v4_trazo *t, int n, int y0,
                      int y1) {
    for (int k = 0; k < n; k++) {
        if (tr && tr->desde == k) {
            if (!clip_mask) {
                bp_trama_pintar(tr, surf, y0, y1, false);
            } else {
                const int y = bp_rast_v4_trama_recortada(surf, clip_mask, tr, y0, y1);
                for (; y < y1 && y < tr->y1 && k < tr->hasta; k++) bp_v4g_segmento(surf, clip_mask, &t[k], y, y1);
            }
            k = tr->hasta - 1;
            tr = tr->sig;
        } else {
            bp_v4g_segmento(surf, clip_mask, &t[k], y0, y1);
        }
    }
}

static void *bp_v4g_franja_tarea(void *arg) {
    const bp_v4g_franja *f = (const bp_v4g_franja *)arg;
    bp_rast_v4_filas(f->surf, f->clip_mask, f->tramas, f->t, f->n, f->y0, f->y1);
    return NULL;
}

void bp_rast_v4_pintar(bp_surface *surf, const uint8_t *clip_mask, const bp_v4_trazo *t, int n, int num_threads) {
    if (!surf || !t || n <= 0) return;
    int h = surf->h;
    int nb = num_threads;
    if (nb > BP_V4G_MAX_FRANJAS) nb = BP_V4G_MAX_FRANJAS;
    if (nb > h / BP_V4G_MIN_FILAS) nb = h / BP_V4G_MIN_FILAS;
    bp_trama *tramas = bp_rast_v4_tramas(surf, t, n, num_threads);
    if (n < BP_V4G_MIN_LOTE || nb < 2) {
        if (tramas) {
            bp_rast_v4_filas(surf, clip_mask, tramas, t, n, 0, h);
            bp_tramas_liberar(tramas);
            return;
        }
        /* En serie: exactamente las llamadas de K0, en su orden. */
        for (int k = 0; k < n; k++) {
            if (t[k].area || t[k].fina) {
                bp_v4g_segmento(surf, clip_mask, &t[k], 0, h);
                continue;
            }
            raster_aa_segment(surf, clip_mask, NULL, 0, 0, 0,
                              t[k].p0, t[k].p1, t[k].half_w, false, t[k].line_cap, 0, h,
                              t[k].r, t[k].g, t[k].b, t[k].a, t[k].bm);
        }
        return;
    }
    bp_v4g_franja fr[BP_V4G_MAX_FRANJAS];
    for (int i = 0; i < nb; i++) {
        fr[i].tramas = tramas;
        fr[i].surf = surf;
        fr[i].clip_mask = clip_mask;
        fr[i].t = t;
        fr[i].n = n;
        fr[i].y0 = (int)((int64_t)h * i / nb);
        fr[i].y1 = (int)((int64_t)h * (i + 1) / nb);
    }
    bp_v4_lanzar(bp_v4g_franja_tarea, fr, sizeof(fr[0]), nb);
    bp_tramas_liberar(tramas);
}

#endif /* BP_V4G_INC */
