/* SPDX-License-Identifier: AGPL-3.0-only */
/* Tramos cortos de un trazo, de cuatro en cuatro píxeles (Kripta Studios, 2026-12-22). Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). src/bp_rast.c lo incluye junto a kripta_componer_4px.inc, en arm64.
 *
 * El contorno de un texto trazado son miles de tramos de menos de un píxel, cada uno con dos o tres filas de dos o tres
 * píxeles: preparar cada fila y saltar en cada píxel cuesta más que las cuentas. tramo4 hace las de
 * raster_aa_segment para un tramo oblicuo sin remate, en el mismo orden y con los mismos redondeos, en los cuatro
 * píxeles de cada fila que puede tocar. tests/composicion.c compara los dos caminos: los mismos bits. */
#ifndef KRIPTA_TRAMO4_INC
#define KRIPTA_TRAMO4_INC

/* Filas como mucho en tramo4. */
#define TRAMO4_FILAS 8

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

/* Pinta en modo Normal el tramo oblicuo de p0 a p1 (dirección (ux, uy), largo len) sin remate en las filas
 * [band_y0, band_y1) de surf, que no va premultiplicada. Devuelve false, sin pintar nada, si su cobertura no cabe en
 * cuatro columnas y TRAMO4_FILAS filas o si es dudosa. Los extremos están a menos de half_w + 1 de surf. */
static bool tramo4(bp_surface *surf, const uint8_t *clip_mask, bp_pt p0, bp_pt p1, double ux, double uy, double len,
                   double half_w, int band_y0, int band_y1, float r, float g, float b, float eff_a) {
    /* más lejos de los extremos, en cada eje, la cobertura es 0 */
    const double ax = half_w * fabs(uy) + 0.5001, ay = half_w * fabs(ux) + 0.5001;
    const double minx = fmin(p0.x, p1.x) - ax, maxx = fmax(p0.x, p1.x) + ax;
    const double miny = fmin(p0.y, p1.y) - ay, maxy = fmax(p0.y, p1.y) + ay;
    if (!(maxx - minx < 4.0) || !(maxy - miny < TRAMO4_FILAS) || surf->w < 4) return false;
    int x = (int)ceil(minx - 0.5);
    if (x > surf->w - 4) x = surf->w - 4;
    if (x < 0) x = 0;
    int y0 = (int)ceil(miny - 0.5), y1 = (int)floor(maxy - 0.5) + 1;
    if (y0 < band_y0) y0 = band_y0;
    if (y1 > band_y1) y1 = band_y1;

    const double ox = 0.5 - p0.x, oy = 0.5 - p0.y;
    const float64x2_t xa = {ox + (double)x, ox + (double)(x + 1)}, xb = {ox + (double)(x + 2), ox + (double)(x + 3)};
    const float64x2_t xauy = vmulq_n_f64(xa, uy), xbuy = vmulq_n_f64(xb, uy);
    float32x4_t cob[TRAMO4_FILAS];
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
    if (vmaxvq_u32(dudosa)) return false;

    const float32x4_t color[3] = {vdupq_n_f32(r), vdupq_n_f32(g), vdupq_n_f32(b)};
    for (int y = y0; y < y1; y++) {
        const size_t idx = (size_t)y * (size_t)surf->w + (size_t)x;
        uint32x4_t pinta = vcgtq_f32(cob[y - y0], vdupq_n_f32(1e-6f));
        if (clip_mask) {
            uint32_t m;
            memcpy(&m, clip_mask + idx, sizeof(m));
            const uint8x8_t dentro = vreinterpret_u8_u32(vdup_n_u32(m));
            pinta = vandq_u32(pinta, vtstq_u32(vmovl_u16(vget_low_u16(vmovl_u8(dentro))), vdupq_n_u32(0xFFu)));
        }
        const float32x4_t alfa = vmulq_n_f32(cob[y - y0], eff_a);
        const float32x4_t sa = vreinterpretq_f32_u32(vandq_u32(vreinterpretq_u32_f32(alfa), pinta));
        comp4_px(&surf->rgba[idx * 4u], color, sa, BP_BM_NORMAL);
    }
    return true;
}

#endif
