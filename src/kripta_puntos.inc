/* SPDX-License-Identifier: AGPL-3.0-only */
/* Puntos (Kripta Studios, 2026-12-21): cobertura real de los puntos de menos de un píxel. Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). src/bp_rast.c lo incluye después de raster_aa_disk (usa stroke_put_px).
 *
 * ISO 32000-1, 8.5.3.2: un subcamino degenerado con remate redondo se pinta como un círculo de diámetro igual
 * al grosor (en el espacio de usuario; en el dispositivo, una elipse si la CTM no es una semejanza). Para
 * grosores de un píxel o más, K0 lo pinta con raster_aa_disk. Por debajo, K0 pintaba un disco de un píxel con
 * el alfa multiplicado por el grosor, la compensación de las líneas (área proporcional al grosor), que en un
 * punto (área proporcional al cuadrado del grosor) sobrepinta. Aquí la cobertura de cada píxel es la fracción
 * de sus 8 x 8 muestras regulares, en (i + 1/2) / 8, que caen dentro de la elipse: una máscara de 64 bits por
 * píxel (bit 8 j + i para la muestra de la columna i y la fila j) y cobertura popcount / 64. La máscara de un
 * punto la calcula una sola función (punto_mascaras), con el centro redondeado a float, en todas las rutas: el
 * mismo punto da los mismos bits pintado solo, en una racha (bp_puntos_plano) o por bandas. */

/* Lado, en píxeles, de la caja de un punto: la elipse mide menos de 2 px en cada eje (ex, ey < 1). */
#define BP_PUNTO_LADO 3

typedef struct punto_mascara {
    int x0, y0;                                /* píxel de la esquina de la caja */
    uint64_t m[BP_PUNTO_LADO][BP_PUNTO_LADO];  /* [fila][columna] */
} punto_mascara;

bool bp_punto_forma_de(bp_mat ctm, double line_width, bp_punto_forma *f) {
    /* u = M^-1 (d - c) con M la parte lineal de la CTM: |u|² <= r² es (d - c)^T M^-T M^-1 (d - c) <= r². */
    double r = 0.5 * line_width;
    double det = ctm.a * ctm.d - ctm.b * ctm.c;
    double k = 1.0 / (det * det * r * r);
    f->qa = (ctm.d * ctm.d + ctm.b * ctm.b) * k;
    f->qb = -(ctm.c * ctm.d + ctm.a * ctm.b) * k;
    f->qc = (ctm.c * ctm.c + ctm.a * ctm.a) * k;
    f->ex = r * hypot(ctm.a, ctm.c);
    f->ey = r * hypot(ctm.b, ctm.d);
    return r > 0.0 && isfinite(k) && isfinite(f->qa) && isfinite(f->qb) && isfinite(f->qc) && f->qa > 0.0 &&
           f->qc > 0.0 && isfinite(f->ex) && isfinite(f->ey);
}

/* Máscaras del punto de centro (fx, fy), limitadas a las columnas [0, w) y las filas [y0, y1). El llamador
 * garantiza un centro finito a menos de 2 px de esas columnas y filas. false si no cubre ninguna muestra.
 * Fuera de línea: el mismo código, y así los mismos bits, para todos los llamadores. */
__attribute__((noinline))
static bool punto_mascaras(const bp_punto_forma *f, float fx, float fy, int w, int y0, int y1,
                           punto_mascara *pm) {
    const double cx = fx, cy = fy;
    const int64_t px0 = (int64_t)floor(cx - f->ex);
    const int64_t py0 = (int64_t)floor(cy - f->ey);
    pm->x0 = (int)px0;
    pm->y0 = (int)py0;
    memset(pm->m, 0, sizeof(pm->m));
    int64_t s0 = (int64_t)ceil((cy - f->ey) * 8.0 - 0.5);
    int64_t s1 = (int64_t)floor((cy + f->ey) * 8.0 - 0.5);
    if (s0 < py0 * 8) s0 = py0 * 8;
    if (s0 < (int64_t)y0 * 8) s0 = (int64_t)y0 * 8;
    if (s1 > py0 * 8 + 8 * BP_PUNTO_LADO - 1) s1 = py0 * 8 + 8 * BP_PUNTO_LADO - 1;
    if (s1 > (int64_t)y1 * 8 - 1) s1 = (int64_t)y1 * 8 - 1;
    const int64_t kmin = px0 * 8 > 0 ? px0 * 8 : 0;
    int64_t kmax = px0 * 8 + 8 * BP_PUNTO_LADO - 1;
    if (kmax > (int64_t)w * 8 - 1) kmax = (int64_t)w * 8 - 1;
    bool algo = false;
    for (int64_t s = s0; s <= s1; s++) {
        /* La fila de muestras y = (s + 1/2) / 8 corta la elipse en [xl, xr]. */
        double dy = ((double)s + 0.5) * 0.125 - cy;
        double bq = f->qb * dy;
        double disc = bq * bq - f->qa * (f->qc * dy * dy - 1.0);
        if (!(disc >= 0.0)) continue;
        double sq = sqrt(disc);
        double xl = cx + (-bq - sq) / f->qa;
        double xr = cx + (-bq + sq) / f->qa;
        int64_t k0 = (int64_t)ceil(xl * 8.0 - 0.5);
        int64_t k1 = (int64_t)floor(xr * 8.0 - 0.5);
        if (k0 < kmin) k0 = kmin;
        if (k1 > kmax) k1 = kmax;
        if (k0 > k1) continue;
        uint64_t *fila = pm->m[s / 8 - py0];
        const int j = (int)(s & 7);
        for (int64_t c = k0 / 8; c <= k1 / 8; c++) {
            int lo = (int)((k0 > c * 8 ? k0 : c * 8) - c * 8);
            int hi = (int)((k1 < c * 8 + 7 ? k1 : c * 8 + 7) - c * 8);
            uint64_t bits = (uint64_t)((0xFFu >> (7 - hi)) & (0xFFu << lo) & 0xFFu);
            fila[c - px0] |= bits << (8 * j);
        }
        algo = true;
    }
    return algo;
}

/* ¿Centro (cx, cy) a menos de 2 px de las columnas [0, w) y las filas [y0, y1)? (falso con NaN o infinitos):
 * fuera no cubre nada, y dentro las cuentas de punto_mascaras caben en int64. */
static inline bool punto_cerca(double cx, double cy, int w, int y0, int y1) {
    return cx > -2.0 && cx < (double)w + 2.0 && cy > (double)y0 - 2.0 && cy < (double)y1 + 2.0;
}

/* Un punto suelto, compuesto con su cobertura en las filas [band_y0, band_y1). */
static void raster_punto(bp_surface *surf, const uint8_t *clip_mask, double cx, double cy,
                         const bp_punto_forma *f, int band_y0, int band_y1,
                         float r, float g, float b, float a, bp_blend_mode bm) {
    if (!punto_cerca(cx, cy, surf->w, band_y0, band_y1)) return;
    punto_mascara pm;
    if (!punto_mascaras(f, (float)cx, (float)cy, surf->w, band_y0, band_y1, &pm)) return;
    for (int fy = 0; fy < BP_PUNTO_LADO; fy++) {
        for (int fx = 0; fx < BP_PUNTO_LADO; fx++) {
            uint64_t m = pm.m[fy][fx];
            if (m == 0) continue;
            stroke_put_px(surf, clip_mask, NULL, 0, 0, 0, pm.x0 + fx, pm.y0 + fy,
                          (float)__builtin_popcountll(m) * (1.0f / 64.0f), r, g, b, a, bm);
        }
    }
}
