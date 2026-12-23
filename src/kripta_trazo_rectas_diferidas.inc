/* SPDX-License-Identifier: AGPL-3.0-only */
/* GU1 (Kripta Studios, 2026-12-18): trazos de V4G por franjas del
 * lienzo diferido. Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). src/bp_rast.c lo incluye solo
 * con KRIPTA_GU1, justo después de kripta_trazo_guiones_franjas.inc (usa bp_v4g_segmento, BP_V4G_OPACO,
 * oblicua_columnas y stroke_span_solid).
 *
 * V4G pinta cada trazo oblicuo en una franja repitiendo, sin pintar, las sumas xt += dxt, xn += dxn
 * de K0 desde la primera fila del trazo hasta la de la franja. Con BP_V4G_MAX_FRANJAS cuesta poco; las
 * del lienzo diferido, de KRIPTA_BG1_FILAS filas, son muchas más. GU1 hace esas sumas una sola vez por trazo
 * (bp_rast_bg1_snap, en paralelo por trazos) y guarda el par (xt, xn) que K0 tiene en la primera
 * fila de cada franja; cada franja arranca de su par. Son las mismas sumas, en el mismo orden y con
 * la misma barrera contra la reasociación, así que el par es el de K0 bit a bit, y desde ahí el
 * cuerpo es el de K0 sin cambios. Las rectas horizontales y verticales son la rama de V4G. */
#ifndef BP_BG1_RAST_INC
#define BP_BG1_RAST_INC

int bp_rast_bg1_geo(const bp_surface *surf, const bp_v4_trazo *t, int filas, bp_bg1_geo *g) {
    memset(g, 0, sizeof(*g));
    const bp_pt p0 = t->p0, p1 = t->p1;
    const double half_w = t->half_w;
    const int line_cap = t->line_cap;
    const int band_y0 = 0, band_y1 = surf->h; /* la banda de K0 */

    double dx = p1.x - p0.x;
    double dy = p1.y - p0.y;
    if (fabs(dy) < 1e-6 || fabs(dx) < 1e-6) { /* bp_v4g_segmento: raster_solid_rect */
        g->tipo = 1;
        return 0;
    }

    /* Oblicua: mismas expresiones que raster_aa_segment con la banda (0, h). */
    double pad = (line_cap == 2 ? half_w * 1.41421356237 : half_w) + 1.0;
    double bminx = fmin(p0.x, p1.x) - pad;
    double bmaxx = fmax(p0.x, p1.x) + pad;
    double bminy = fmin(p0.y, p1.y) - pad;
    double bmaxy = fmax(p0.y, p1.y) + pad;

    if (bmaxx <= 0.0 || bminx >= (double)surf->w ||
        bmaxy <= (double)band_y0 || bminy >= (double)band_y1) {
        return 0;
    }

    int bx0 = bp_ent(floor(bminx));
    int bx1 = bp_ent(ceil(bmaxx));
    int by0 = bp_ent(floor(bminy));
    int by1 = bp_ent(ceil(bmaxy));
    if (bx0 < 0) bx0 = 0;
    if (bx1 > surf->w) bx1 = surf->w;
    if (by0 < band_y0) by0 = band_y0;
    if (by1 > band_y1) by1 = band_y1;
    if (bx0 >= bx1 || by0 >= by1) return 0;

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
    if (!(inv_ux != 0.0 && inv_nx != 0.0)) return 0; /* no llega: bp_v4g_rama lo excluye */

    double xt = (ux > 0.0 ? (-yoff0 * uy) : (len - yoff0 * uy)) * inv_ux + p0.x;
    double dxt = -uy * inv_ux;
    double xt_w = fabs(len * inv_ux);

    double xn = (nx > 0.0 ? (-half_w - yoff0 * ny) : (half_w - yoff0 * ny)) * inv_nx + p0.x;
    double dxn = -ny * inv_nx;
    double xn_w = fabs(2.0 * half_w * inv_nx);

    g->tipo = 2;
    g->bx0 = bx0; g->bx1 = bx1; g->by0 = by0; g->by1 = by1;
    g->min_cx = min_cx; g->max_cx = max_cx;
    g->xt0 = xt; g->xn0 = xn; g->dxt = dxt; g->dxn = dxn; g->xt_w = xt_w; g->xn_w = xn_w;
    return (by1 - 1) / filas - by0 / filas + 1;
}

void bp_rast_bg1_snap(bp_bg1_geo *g, int filas) {
    if (g->tipo != 2 || !g->snap) return;
    double xt = g->xt0, xn = g->xn0;
    const double dxt = g->dxt, dxn = g->dxn;
    double *s = g->snap;
    int py = g->by0;
    int sig = (py / filas + 1) * filas; /* primera fila de la franja siguiente */
    *s++ = xt;
    *s++ = xn;
    for (; py < g->by1; py++) {
        if (py == sig) {
            *s++ = xt;
            *s++ = xn;
            sig += filas;
        }
        xt += dxt; /* las sumas de K0, una por fila */
        xn += dxn;
        BP_V4G_OPACO(xt);
        BP_V4G_OPACO(xn);
    }
}

void bp_rast_bg1_franja(bp_surface *surf, const bp_v4_trazo *t, const bp_bg1_geo *g, int filas,
                        int Y0, int Y1) {
    if (g->tipo == 1) {
        bp_v4g_segmento(surf, t, Y0, Y1);
        return;
    }
    if (g->tipo != 2) return;
    if (!g->snap) { /* sin memoria para las sumas: la ruta de V4G */
        bp_v4g_segmento(surf, t, Y0, Y1);
        return;
    }
    int py = Y0 > g->by0 ? Y0 : g->by0;
    int y_fin = Y1 < g->by1 ? Y1 : g->by1;
    if (py >= y_fin) return;
    const int k = py / filas - g->by0 / filas;
    double xt = g->snap[2 * k];
    double xn = g->snap[2 * k + 1];

    const double min_cx = g->min_cx, max_cx = g->max_cx;
    const double dxt = g->dxt, dxn = g->dxn, xt_w = g->xt_w, xn_w = g->xn_w;
    const int bx0 = g->bx0, bx1 = g->bx1;
    const float r = t->r, gg = t->g, b = t->b, eff_a = t->a;
    const bp_blend_mode bm = t->bm;
    const uint8_t *clip_mask = NULL;
    float *cov_buf = NULL;
    const int cov_x0 = 0, cov_y0 = 0, cov_w = 0;
    /* La composición normal de stroke_span_solid cuando el alfa del fondo es 1, con el mismo
     * recorte de columnas y las mismas sumas por fila. El cuarto canal conserva su valor. */
    if (g->opaca && eff_a < 0.9999f) {
        const float sr = r * eff_a, sg = gg * eff_a, sb = b * eff_a, inv = 1.0f - eff_a;
        for (; py < y_fin; py++) {
            int rx0, rx1;
            const bool hay = oblicua_columnas(xt, xn, xt_w, xn_w, min_cx, max_cx, bx0, bx1, &rx0, &rx1);
            xt += dxt;
            xn += dxn;
            if (!hay) continue;
            float *dst = surf->rgba + ((size_t)py * (size_t)surf->w + (size_t)rx0) * 4u;
            for (int i = rx0; i < rx1; i++, dst += 4) {
                dst[0] = BP_MASF(dst[0], inv, sr);
                dst[1] = BP_MASF(dst[1], inv, sg);
                dst[2] = BP_MASF(dst[2], inv, sb);
            }
        }
        return;
    }
    for (; py < y_fin; py++) { /* cuerpo de K0 */
        int rx0, rx1;
        bool hay = oblicua_columnas(xt, xn, xt_w, xn_w, min_cx, max_cx, bx0, bx1, &rx0, &rx1);
        xt += dxt;
        xn += dxn;
        if (hay) {
            BP_X86_FN(stroke_span_solid)(surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w,
                              py, rx0, rx1, r, gg, b, eff_a, bm);
        }
    }
}

#endif /* BP_BG1_RAST_INC */
