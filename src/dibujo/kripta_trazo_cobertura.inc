/* SPDX-License-Identifier: AGPL-3.0-only */
/* La cobertura de un trazo, para componerlo de una vez (Kripta Studios, 2026-12-24; ISO 32000-1, 8.5.3.1, 11.3.3 y
 * 11.7.4.4). Incluido por bp_rast.c.
 *
 * Un trazo es un solo objeto: su forma es la unión de sus tramos, uniones y remates, y la opacidad y el modo de fusión se
 * aplican una vez a esa forma. Pintadas una a una, donde dos piezas se pisan (las cápsulas de una unión redonda, la cara
 * interior de un giro, un cruce del trazo consigo mismo) el fondo recibiría el trazo dos veces. Con un trazo opaco y el modo
 * Normal da igual; con cualquier otro, no.
 *
 * Aquí cada pieza deja su cobertura en una máscara de la caja del trazo, que guarda la mayor de cada píxel, y el color se
 * compone con ella al final. La máscara mide lo que la caja, no lo que el trayecto: los puntos se llevan al dispositivo según
 * se usan. Como la mayor no depende del orden, las filas se reparten en trozos y cada uno pinta y compone las suyas: sale
 * igual con cualquier reparto. */

typedef struct trazo_cob {
    const bp_path *path;
    bp_mat ctm;
    double half_w, miter_limit;
    bool fino;
    int line_cap, line_join;
    bp_surface *surf;
    const uint8_t *clip_mask;
    float *cob;         /* la máscara: las filas y columnas de la caja */
    int x0, y0, x1, y1; /* la caja, dentro de la superficie */
    int m;              /* trozos de filas */
    float r, g, b, eff_a;
    bp_blend_mode bm;
} trazo_cob;

static inline bp_pt trazo_cob_punto(const trazo_cob *c, bp_pt u) {
    bp_pt p;
    bp_mat_apply(c->ctm, u.x, u.y, &p.x, &p.y);
    return p;
}

/* La caja del trazo c en la superficie: los tramos, remates, discos y biseles caen a menos de 2 · half_w + 2 de algún
 * punto, y la punta de un inglete, que llega a miter_limit · half_w, se añade aparte (raster_aa_convex_tri recorre su
 * triángulo con un píxel de margen). false si no tiene píxeles. */
static bool trazo_cob_caja(trazo_cob *c) {
    const bp_path *path = c->path;
    double minx = 1e300, miny = 1e300, maxx = -1e300, maxy = -1e300;
    for (int i = 0; i < path->pt_len; i++) {
        const bp_pt p = trazo_cob_punto(c, path->pts[i]);
        if (p.x < minx) minx = p.x;
        if (p.x > maxx) maxx = p.x;
        if (p.y < miny) miny = p.y;
        if (p.y > maxy) maxy = p.y;
    }
    const double pad = c->half_w * 2.0 + 2.0;
    int bx0 = bp_ent(floor(minx - pad));
    int by0 = bp_ent(floor(miny - pad));
    int bx1 = bp_ent(ceil(maxx + pad));
    int by1 = bp_ent(ceil(maxy + pad));
    if (c->line_join == 0 && c->half_w > 1.0) {
        for (int si = 0; si < path->sub_len; si++) {
            const bp_subpath *sub = &path->subs[si];
            const int cnt = BP_SUB_COUNT(sub);
            if (cnt < 3) continue;
            const bp_pt *u = path->pts + sub->start;
            const int n_joins = BP_SUB_CLOSED(sub) ? cnt : (cnt - 2);
            bp_pt d0 = trazo_cob_punto(c, u[0]), d1 = trazo_cob_punto(c, u[1]);
            for (int i = 0; i < n_joins; i++) {
                const bp_pt d2 = trazo_cob_punto(c, u[(i + 2) % cnt]);
                bp_pt j0, j1, m;
                if (line_join_geom(d0, d1, d2, c->half_w, 0, c->miter_limit, &j0, &j1, &m) == 2) {
                    int mx0 = bp_ent(floor(m.x - 1.0)), mx1 = bp_ent(ceil(m.x + 1.0));
                    int my0 = bp_ent(floor(m.y - 1.0)), my1 = bp_ent(ceil(m.y + 1.0));
                    if (mx0 < bx0) bx0 = mx0;
                    if (mx1 > bx1) bx1 = mx1;
                    if (my0 < by0) by0 = my0;
                    if (my1 > by1) by1 = my1;
                }
                d0 = d1;
                d1 = d2;
            }
        }
    }
    if (bx0 < 0) bx0 = 0;
    if (by0 < 0) by0 = 0;
    if (bx1 > c->surf->w) bx1 = c->surf->w;
    if (by1 > c->surf->h) by1 = c->surf->h;
    c->x0 = bx0;
    c->y0 = by0;
    c->x1 = bx1;
    c->y1 = by1;
    return bx0 < bx1 && by0 < by1;
}

/* Una pieza de una unión en inglete o en bisel: el triángulo (a, b, d), del que son borde del trazo los lados que diga
 * `borde` (bit 0, de a a b; bit 1, de b a d; bit 2, de d a a). Los demás los comparte con los rectángulos de los dos tramos, que
 * toman los píxeles por su centro, o con la otra pieza de la unión: ahí la cobertura no se difumina, para que entre las piezas
 * no quede un píxel a medias, y los de dentro van enteros. Toca los mismos píxeles que raster_aa_convex_tri, con sus cuentas. */
static void trazo_cob_cuna(const trazo_cob *c, bp_pt a, bp_pt b, bp_pt d, unsigned borde, int f0, int f1) {
    const double area2 = (b.x - a.x) * (d.y - a.y) - (b.y - a.y) * (d.x - a.x);
    if (fabs(area2) < 1e-9) return;
    if (area2 < 0.0) {
        const bp_pt tmp = b;
        b = d;
        d = tmp;
        borde = (borde & 2u) | (borde & 1u) << 2 | (borde & 4u) >> 2;
    }
    const double minx = fmin(a.x, fmin(b.x, d.x)) - 1.0, maxx = fmax(a.x, fmax(b.x, d.x)) + 1.0;
    const double miny = fmin(a.y, fmin(b.y, d.y)) - 1.0, maxy = fmax(a.y, fmax(b.y, d.y)) + 1.0;
    int bx0 = bp_ent(floor(minx)), bx1 = bp_ent(ceil(maxx)), by0 = bp_ent(floor(miny)), by1 = bp_ent(ceil(maxy));
    if (bx0 < 0) bx0 = 0;
    if (bx1 > c->surf->w) bx1 = c->surf->w;
    if (by0 < f0) by0 = f0;
    if (by1 > f1) by1 = f1;
    for (int py = by0; py < by1; py++) {
        const double cy = (double)py + 0.5;
        for (int px = bx0; px < bx1; px++) {
            const double cx = (double)px + 0.5;
            const double d0 = edge_signed_dist(cx, cy, a, b), d1 = edge_signed_dist(cx, cy, b, d), d2 = edge_signed_dist(cx, cy, d, a);
            double sd = fmax(d0, fmax(d1, d2));
            if (sd <= 0.0) sd = fmax(borde & 1u ? d0 : -1.0, fmax(borde & 2u ? d1 : -1.0, borde & 4u ? d2 : -1.0));
            const float cov = (float)bp_clampd(0.5 - sd, 0.0, 1.0);
            if (cov > 1e-6f) {
                stroke_put_px(c->surf, c->clip_mask, c->cob, c->x0, c->y0, c->x1 - c->x0, px, py, cov, c->r, c->g, c->b, c->eff_a, c->bm);
            }
        }
    }
}

/* Las filas del trozo k: la cobertura de cada pieza y, con todas puestas, el color. */
static void trazo_cob_filas(void *ctx, int k) {
    const trazo_cob *c = (const trazo_cob *)ctx;
    const bp_path *path = c->path;
    bp_surface *surf = c->surf;
    const uint8_t *clip_mask = c->clip_mask;
    float *cob = c->cob;
    const int bx0 = c->x0, by0 = c->y0, bw = c->x1 - c->x0;
    const int f0 = by0 + (int)((int64_t)(c->y1 - by0) * k / c->m), f1 = by0 + (int)((int64_t)(c->y1 - by0) * (k + 1) / c->m);
    const double half_w = c->half_w;
    const int line_cap = c->line_cap, line_join = c->line_join;
    const float r = c->r, g = c->g, b = c->b, eff_a = c->eff_a;
    const bp_blend_mode bm = c->bm;
    /* Ninguna pieza llega más lejos de sus puntos: las de fuera de estas filas se saltan. */
    const double lejos = half_w * 1.42 + 2.0;
    const double lejos_union = half_w * fmax(1.42, line_join == 0 ? c->miter_limit : 0.0) + 2.0;
    const double y_min = (double)f0 - lejos, y_max = (double)f1 + lejos;

    for (int si = 0; si < path->sub_len; si++) {
        const bp_subpath *sub = &path->subs[si];
        int cnt = BP_SUB_COUNT(sub);
        const bool closed = BP_SUB_CLOSED(sub);
        if (cnt <= 0) continue;
        const bp_pt *u = path->pts + sub->start;
        if (bp_sub_degenerado(path, sub)) { /* 8.5.3.2: solo con remate redondo, un círculo */
            if (line_cap == 1) {
                const bp_pt p = trazo_cob_punto(c, u[0]);
                raster_aa_disk(surf, clip_mask, cob, bx0, by0, bw, p.x, p.y, half_w, f0, f1, r, g, b, eff_a, bm);
            }
            continue;
        }
        if (cnt == 1) continue;
        if (!closed) { /* un extremo repetido no tiene dirección: como en stroke_path_worker */
            while (cnt > 2 && u[cnt - 1].x == u[cnt - 2].x && u[cnt - 1].y == u[cnt - 2].y) cnt--;
            while (cnt > 2 && u[0].x == u[1].x && u[0].y == u[1].y) u++, cnt--;
        }
        const int n_segs = closed ? cnt : (cnt - 1);
        bp_pt p1 = trazo_cob_punto(c, u[0]);
        for (int i = 0; i < n_segs; i++) {
            const bp_pt p0 = p1;
            p1 = trazo_cob_punto(c, u[(i + 1 == cnt) ? 0 : (i + 1)]);
            if ((p0.y < y_min && p1.y < y_min) || (p0.y >= y_max && p1.y >= y_max)) continue;
            /* Con dos píxeles de grosor o menos no se dibujan uniones: los tramos llegan al vértice con un círculo. */
            const int sc = (!closed && n_segs == 1) ? line_cap : (line_join == 1 || half_w <= 1.0 ? 1 : 0);
            if (!closed && n_segs > 1 && i == 0 && line_cap != 0) {
                const double dx = p1.x - p0.x, dy = p1.y - p0.y, l = hypot(dx, dy);
                if (l > 1e-9) {
                    if (line_cap == 1) {
                        raster_aa_disk(surf, clip_mask, cob, bx0, by0, bw, p0.x, p0.y, half_w, f0, f1, r, g, b, eff_a, bm);
                    } else {
                        const bp_pt ext = {p0.x - (dx / l) * half_w, p0.y - (dy / l) * half_w};
                        raster_aa_segment(surf, clip_mask, cob, bx0, by0, bw, ext, p0, half_w, c->fino, 0, f0, f1,
                                          r, g, b, eff_a, bm);
                    }
                }
            }
            if (!closed && n_segs > 1 && i == n_segs - 1 && line_cap != 0) {
                const double dx = p1.x - p0.x, dy = p1.y - p0.y, l = hypot(dx, dy);
                if (l > 1e-9) {
                    if (line_cap == 1) {
                        raster_aa_disk(surf, clip_mask, cob, bx0, by0, bw, p1.x, p1.y, half_w, f0, f1, r, g, b, eff_a, bm);
                    } else {
                        const bp_pt ext = {p1.x + (dx / l) * half_w, p1.y + (dy / l) * half_w};
                        raster_aa_segment(surf, clip_mask, cob, bx0, by0, bw, p1, ext, half_w, c->fino, 0, f0, f1,
                                          r, g, b, eff_a, bm);
                    }
                }
            }
            raster_aa_segment(surf, clip_mask, cob, bx0, by0, bw, p0, p1, half_w, c->fino, sc, f0, f1, r, g, b, eff_a, bm);
        }
        if (half_w > 1.0 && cnt >= 3) {
            const int n_joins = closed ? cnt : (cnt - 2);
            bp_pt d0 = trazo_cob_punto(c, u[0]), d1 = trazo_cob_punto(c, u[1]);
            for (int i = 0; i < n_joins; i++) {
                const bp_pt d2 = trazo_cob_punto(c, u[(i + 2) % cnt]);
                bp_pt j0, j1, m;
                int partes = 0;
                if (!(d1.y < (double)f0 - lejos_union) && !(d1.y >= (double)f1 + lejos_union)) {
                    partes = line_join_geom(d0, d1, d2, half_w, line_join, c->miter_limit, &j0, &j1, &m);
                }
                if (partes > 0 && line_join == 1) {
                    raster_aa_disk(surf, clip_mask, cob, bx0, by0, bw, d1.x, d1.y, half_w, f0, f1, r, g, b, eff_a, bm);
                } else if (partes > 0) { /* el bisel, de j0 a j1, o la punta del inglete, que va por fuera de él */
                    trazo_cob_cuna(c, d1, j0, j1, partes == 2 ? 0u : 2u, f0, f1);
                    if (partes == 2) trazo_cob_cuna(c, j0, m, j1, 3u, f0, f1);
                }
                d0 = d1;
                d1 = d2;
            }
        }
    }

    if (!surf->premul) {
        for (int py = f0; py < f1; py++) {
            const float *fila = cob + (size_t)(py - by0) * (size_t)bw;
            float *dst = surf->rgba + ((size_t)py * (size_t)surf->w + (size_t)bx0) * 4u;
            for (int i = 0; i < bw; i++) {
                if (fila[i] > 1e-6f) composite_straight_px(dst + 4 * (size_t)i, r, g, b, eff_a * fila[i], bm);
            }
        }
    } else {
        for (int py = f0; py < f1; py++) {
            const float *fila = cob + (size_t)(py - by0) * (size_t)bw;
            for (int i = 0; i < bw; i++) {
                if (fila[i] > 1e-6f) bp_composite_pixel(surf, py * surf->w + bx0 + i, r, g, b, eff_a * fila[i], bm);
            }
        }
    }
}

/* El trazo de path, sin guiones, compuesto de una vez. false, sin pintar nada, si no hay memoria para la máscara. */
static bool trazo_cobertura_pintar(const bp_path *path, bp_mat ctm, double half_w, bool fino, int line_cap, int line_join,
                                   double miter_limit, float r, float g, float b, float eff_a, bp_blend_mode bm,
                                   const uint8_t *clip_mask, bp_surface *surf, int num_threads) {
    trazo_cob c = {.path = path, .ctm = ctm, .half_w = half_w, .miter_limit = miter_limit, .fino = fino,
                   .line_cap = line_cap, .line_join = line_join, .surf = surf, .clip_mask = clip_mask, .m = 1,
                   .r = r, .g = g, .b = b, .eff_a = eff_a, .bm = bm};
    if (!trazo_cob_caja(&c)) return true; /* fuera de la superficie: nada que pintar */
    const int filas = c.y1 - c.y0;
    c.cob = (float *)calloc((size_t)(c.x1 - c.x0) * (size_t)filas, sizeof(float));
    if (!c.cob) return false;
    int nt = num_threads > 1 ? num_threads : 1;
    if (nt > 64) nt = 64;
    /* Cada trozo recorre el trayecto entero: solo con muchos tramos, y con filas para todos. */
    if ((path->sub_len >= 512 || path->pt_len >= 2048) && filas >= 32 && nt > 1) c.m = 2 * nt < filas / 8 ? 2 * nt : filas / 8;
    bp_p_repartir(trazo_cob_filas, &c, c.m, nt);
    free(c.cob);
    return true;
}
