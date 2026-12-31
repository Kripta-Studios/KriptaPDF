/* SPDX-License-Identifier: AGPL-3.0-only */
/* Subtrayectos cerrados y diminutos de un trazo fino, enteros (Kripta Studios, 2026-12-25). Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). Lo incluye kripta_trazo_tramo_corto.inc, en arm64.
 *
 * Una rejilla vista de lejos es un trazo con cientos de miles de cuadriláteros de uno o dos píxeles. tramo4 pinta cada lado por
 * su cuenta: prepara, lee, compone y escribe los mismos píxeles cuatro o más veces. Aquí la ventana de 4 x 4 píxeles donde cabe
 * el subtrayecto se lee una vez, pasan por ella todos sus lados en su orden y se escribe al final. La cobertura es la de
 * tramo4, con otras cuentas: con la misma comprobación (si la cobertura menos e y más e dan el mismo float, es el de
 * raster_aa_segment) y las mismas de composición, los bits son los mismos; si alguna es dudosa, no se pinta nada y va lado a
 * lado. tests/dibujo/composicion.c compara los dos caminos. */

#define BUCLE4_LADOS 8 /* como mucho */

/* 0,5 + e y 0,5 - e menos la distancia al lado de dos píxeles de una fila; véase tramo4_dist. */
COMP4_INLINE void bucle4_dist(float64x2_t xo, float64x2_t xuy, float64x2_t yux, float64x2_t yuy, double ux, float64x2_t len,
                              float64x2_t half_w, float64x2_t *mas, float64x2_t *menos) {
    const float64x2_t cero = vdupq_n_f64(0.0);
    const float64x2_t t = vfmaq_n_f64(yuy, xo, ux);
    const float64x2_t largo = vmaxnmq_f64(vnegq_f64(t), vsubq_f64(t, len));
    const float64x2_t ancho = vsubq_f64(vabdq_f64(yux, xuy), half_w);
    const float64x2_t lp = vmaxnmq_f64(largo, cero), ap = vmaxnmq_f64(ancho, cero);
    const float64x2_t fuera = vsqrtq_f64(vfmaq_f64(vmulq_f64(lp, lp), ap, ap));
    const float64x2_t d = vaddq_f64(fuera, vminnmq_f64(vmaxnmq_f64(largo, ancho), cero));
    *mas = vsubq_f64(vdupq_n_f64(0.5 + 1e-14), d);
    *menos = vsubq_f64(vdupq_n_f64(0.5 - 1e-14), d);
}

/* Las nf filas desde y y las columnas x..x + 3. tapa: el alfa puede llegar a tapar. */
COMP4_INLINE bool bucle4_filas(bp_surface *surf, const uint8_t *clip_mask, const bp_pt *p, int n, int x, int y, const int nf,
                               double half_w, float r, float g, float b, float eff_a, const bool tapa) {
    const size_t w = (size_t)surf->w;
    float *const px0 = &surf->rgba[((size_t)y * w + (size_t)x) * 4u];
    const float32x4_t uno = vdupq_n_f32(1.0f), s[3] = {vdupq_n_f32(r), vdupq_n_f32(g), vdupq_n_f32(b)};
    float32x4x4_t d[4];
    uint32x4_t dentro[4], opaco = vdupq_n_u32(~0u), dudosa = vdupq_n_u32(0);
    for (int f = 0; f < nf; f++) {
        d[f] = vld4q_f32(px0 + (size_t)f * w * 4u);
        opaco = vandq_u32(opaco, vceqq_f32(d[f].val[3], uno));
        dentro[f] = vdupq_n_u32(~0u);
        if (clip_mask) {
            uint32_t m;
            memcpy(&m, clip_mask + ((size_t)(y + f) * w + (size_t)x), sizeof(m));
            dentro[f] = tramo4_recortar(dentro[f], m);
        }
    }
    if (!C4_TODOS(opaco)) return false;
    const float64x2_t vh = vdupq_n_f64(half_w);
    for (int i = 0; i < n; i++) {
        const bp_pt p0 = p[i], p1 = p[i + 1 == n ? 0 : i + 1];
        const double dx = p1.x - p0.x, dy = p1.y - p0.y, len2 = dx * dx + dy * dy;
        if (len2 < 1e-18) continue; /* sin remate no pinta nada */
        if (!(fabs(dx) >= 1e-6) || !(fabs(dy) >= 1e-6)) return false; /* por los ejes, como una caja */
        const double len = sqrt(len2), inv = 1.0 / len, ux = dx * inv, uy = dy * inv;
        const double ox = ((double)x + 0.5) - p0.x, oy = ((double)y + 0.5) - p0.y;
        const float64x2_t xa = {ox, ox + 1.0}, xb = {ox + 2.0, ox + 3.0}, vlen = vdupq_n_f64(len);
        const float64x2_t xauy = vmulq_n_f64(xa, uy), xbuy = vmulq_n_f64(xb, uy);
        for (int f = 0; f < nf; f++) {
            const double yo = oy + (double)f;
            const float64x2_t yux = vdupq_n_f64(yo * ux), yuy = vdupq_n_f64(yo * uy);
            float64x2_t a0, a1, b0, b1;
            bucle4_dist(xa, xauy, yux, yuy, ux, vlen, vh, &a0, &a1);
            bucle4_dist(xb, xbuy, yux, yuy, ux, vlen, vh, &b0, &b1);
            const float32x4_t mas = vcvt_high_f32_f64(vcvt_f32_f64(a0), b0), menos = vcvt_high_f32_f64(vcvt_f32_f64(a1), b1);
            dudosa = vorrq_u32(dudosa, vmvnq_u32(vceqq_f32(mas, menos)));
            const float32x4_t cob = comp4_01(mas);
            const uint32x4_t pinta = vandq_u32(vcgtq_f32(cob, vdupq_n_f32(1e-6f)), dentro[f]);
            /* comp4_px sobre un fondo opaco */
            float32x4_t sa = tramo4_alfa(cob, eff_a, pinta);
            const uint32x4_t se_ve = vcgtq_f32(sa, vdupq_n_f32(1e-7f));
            sa = vreinterpretq_f32_u32(vandq_u32(vreinterpretq_u32_f32(sa), se_ve));
            const uint32x4_t todo = vcgeq_f32(sa, vdupq_n_f32(0.9999f));
            for (int k = 0; k < 3; k++) {
                const float32x4_t v = vfmaq_f32(s[k] * sa, d[f].val[k], 1.0f - sa);
                d[f].val[k] = tapa ? vbslq_f32(todo, s[k], v) : v;
            }
        }
    }
    if (vmaxvq_u32(dudosa)) return false;
    for (int f = 0; f < nf; f++) vst4q_f32(px0 + (size_t)f * w * 4u, d[f]);
    return true;
}

/* Pinta en modo Normal los n lados, sin remates, del subtrayecto cerrado p en las filas [band_y0, band_y1) de surf, que no va
 * premultiplicada. [miny, maxy], las de sus puntos. half_w < 1. Devuelve false, sin pintar nada, si no cabe en 4 x 4 píxeles, si algún
 * lado va por los ejes, si el fondo no es opaco o si alguna cobertura es dudosa. */
static bool bucle4(bp_surface *surf, const uint8_t *clip_mask, const bp_pt *p, int n, double miny, double maxy, double half_w,
                   int band_y0, int band_y1, float r, float g, float b, float eff_a) {
    double minx = p[0].x, maxx = p[0].x;
    for (int i = 1; i < n; i++) {
        minx = p[i].x < minx ? p[i].x : minx;
        maxx = p[i].x > maxx ? p[i].x : maxx;
    }
    const double a = half_w + 0.5001; /* más lejos la cobertura es 0 */
    minx -= a, maxx += a, miny -= a, maxy += a;
    if (!(maxx - minx < 4.0) || !(maxy - miny < 4.0) || surf->w < 4) return false;
    if (!(maxx > 0.0 && minx < (double)surf->w && maxy > (double)band_y0 && miny < (double)band_y1)) return false;
    int x = (int)ceil(minx - 0.5), y0 = (int)ceil(miny - 0.5), y1 = (int)floor(maxy - 0.5) + 1;
    if (x > surf->w - 4) x = surf->w - 4;
    if (x < 0) x = 0;
    if (y0 < band_y0) y0 = band_y0;
    if (y1 > band_y1) y1 = band_y1;
#define BUCLE4_FILAS(nf) return bucle4_filas(surf, clip_mask, p, n, x, y0, nf, half_w, r, g, b, eff_a, eff_a >= 0.9999f)
    switch (y1 - y0) {
    case 4: BUCLE4_FILAS(4);
    case 3: BUCLE4_FILAS(3);
    case 2: BUCLE4_FILAS(2);
    case 1: BUCLE4_FILAS(1);
    default: return y1 <= y0;
    }
#undef BUCLE4_FILAS
}
#define BP_BUCLE4(...) bucle4(__VA_ARGS__)
