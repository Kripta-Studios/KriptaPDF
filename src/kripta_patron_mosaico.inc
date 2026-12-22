/* SPDX-License-Identifier: AGPL-3.0-only */
/* Patrones de mosaico por el intérprete (Kripta Studios, 2026-12-22; ISO 32000-1, 8.7.3). Incluido por bp_render.c
 * después de bp_exec_content_stream_impl.
 *
 * bp_mesh_pat.c dibuja las celdas de trayectos opacos con un árbol que evalúa por muestras. Una celda con cualquier otra
 * cosa (imágenes, sombreados, texto, transparencia, guiones, recortes que no son rectángulos…) la rechaza y se pinta
 * aquí: su contenido se ejecuta con el intérprete en una superficie transparente, como un grupo aislado (11.6.7), y el
 * resultado se compone una vez con el recorte, el alfa, el modo de fusión y la máscara suave del relleno. Según cómo
 * caiga la rejilla en los píxeles:
 *   - paso y origen de píxeles enteros, en los ejes: se pinta un periodo y se copia; es la celda repetida, exacta;
 *   - si no, se pinta un periodo a BP_PATRON_MUESTRAS veces la resolución, con el borde de la celda en el borde de la
 *     superficie (dos celdas vecinas no dejan junta), y cada píxel es la media de 4 x 4 muestras;
 *   - si la celda es tan grande que esa superficie no cabe, se pinta cada celda visible en su sitio. */

#define BP_PATRON_MUESTRAS 4.0
#define BP_PATRON_TEXELES  4194304.0  /* de la superficie de una celda ampliada */
#define BP_PATRON_TESELAS  64         /* celdas por eje que se pueden pintar una a una */
#define BP_PATRON_LADO     16384.0

/* Presupuesto de pintura por página, en píxeles, como el de las imágenes en línea (kripta_imagen_inline.inc): cada
 * celda pintada cuenta su superficie, un mínimo y lo que se interpreta. Patrones dentro de patrones multiplican las
 * celdas. */
#define BP_PATRON_MAX_PINTURA 1073741824.0
#define BP_PATRON_PINTURA_MIN 16384.0

typedef struct bp_patron_celda {
    const bp_val *res;
    const uint8_t *datos;
    size_t len;
    double bx0, by0, bx1, by1, xs, ys;
    float color[3]; /* el de un patrón incoloro */
} bp_patron_celda;

/* Patrones que se están pintando en este hilo: uno que se usa a sí mismo no pinta nada. */
typedef struct bp_patron_en_curso {
    int obj_num;
    const struct bp_patron_en_curso *padre;
} bp_patron_en_curso;
static _Thread_local const bp_patron_en_curso *bp_patron_pila;

static void bp_patron_pagina(bp_doc *doc) {
    __atomic_store_n(&doc->pat_pintura, 0, __ATOMIC_RELAXED);
}

static bool bp_patron_gastar(bp_doc *doc, double px) {
    if ((double)__atomic_load_n(&doc->pat_pintura, __ATOMIC_RELAXED) > BP_PATRON_MAX_PINTURA) return false;
    int64_t coste = (int64_t)fmin(px + BP_PATRON_PINTURA_MIN, 2.0 * BP_PATRON_MAX_PINTURA);
    return (double)__atomic_add_fetch(&doc->pat_pintura, coste, __ATOMIC_RELAXED) <= BP_PATRON_MAX_PINTURA;
}

/* Caja en el dispositivo de [x0, x1] x [y0, y1] por m. */
static void bp_patron_caja_dev(bp_mat m, double x0, double y0, double x1, double y1, double c[4]) {
    c[0] = c[1] = 1e300;
    c[2] = c[3] = -1e300;
    for (int i = 0; i < 4; i++) {
        double x, y;
        bp_mat_apply(m, (i & 1) ? x1 : x0, (i & 2) ? y1 : y0, &x, &y);
        c[0] = fmin(c[0], x);
        c[1] = fmin(c[1], y);
        c[2] = fmax(c[2], x);
        c[3] = fmax(c[3], y);
    }
}

/* Celdas [*k0, *k1] cuya caja [b0, b1] + k·paso corta (lo, hi). */
static void bp_patron_celdas(double lo, double hi, double b0, double b1, double paso, double *k0, double *k1) {
    const double tol = 1e-9 * (hi - lo);
    *k0 = floor((lo + tol - b1) / paso) + 1.0;
    *k1 = ceil((hi - tol - b0) / paso) - 1.0;
}

/* Pinta en s, con m del espacio del patrón al de s, las celdas que caen en ella, cada una recortada a su /BBox. Con más
 * de BP_PATRON_TESELAS por eje, las últimas (las que quedan encima). */
static void bp_patron_pintar(bp_doc *doc, bp_arena *arena, const bp_patron_celda *c, bp_mat m, bp_surface *s,
                             int num_threads, int depth) {
    bp_mat inv;
    if (!bp_mat_invert(m, &inv)) return;
    double u[4], i0, i1, j0, j1;
    bp_patron_caja_dev(inv, 0.0, 0.0, s->w, s->h, u);
    bp_patron_celdas(u[0], u[2], c->bx0, c->bx1, c->xs, &i0, &i1);
    bp_patron_celdas(u[1], u[3], c->by0, c->by1, c->ys, &j0, &j1);
    i0 = fmax(i0, i1 - (BP_PATRON_TESELAS - 1));
    j0 = fmax(j0, j1 - (BP_PATRON_TESELAS - 1));
    const size_t npx = (size_t)s->w * (size_t)s->h;
    const bool ejes = (m.b == 0.0 && m.c == 0.0) || (m.a == 0.0 && m.d == 0.0);
    bp_path borde;
    bp_path_init(&borde);
    bp_path_rect(&borde, c->bx0, c->by0, c->bx1 - c->bx0, c->by1 - c->by0);
    for (double j = j0; j <= j1; j += 1.0) {
        for (double i = i0; i <= i1; i += 1.0) {
            const bp_mat t = {1.0, 0.0, 0.0, 1.0, i * c->xs, j * c->ys};
            bp_gstate gs;
            bp_gstate_init_default(&gs, bp_mat_mul(t, m));
            double b[4];
            bp_patron_caja_dev(gs.ctm, c->bx0, c->by0, c->bx1, c->by1, b);
            if (b[0] >= s->w || b[1] >= s->h || b[2] <= 0.0 || b[3] <= 0.0) continue;
            if (!bp_patron_gastar(doc, (double)npx + 16.0 * (double)c->len)) goto fin;
            memcpy(gs.fill_rgb, c->color, sizeof(gs.fill_rgb));
            memcpy(gs.stroke_rgb, c->color, sizeof(gs.stroke_rgb));
            uint8_t *mascara = NULL;
            const double tol = 1e-6;
            if (!(ejes && b[0] <= tol && b[1] <= tol && b[2] >= s->w - tol && b[3] >= s->h - tol)) {
                mascara = (uint8_t *)malloc(npx);
                if (!mascara) goto fin;
                memset(mascara, 255, npx);
                bp_rast_clip_path(&borde, gs.ctm, false, mascara, s->w, s->h, num_threads);
                gs.clip_mask = mascara;
            }
            bp_t3_semilla = &gs;
            bp_exec_content_stream(doc, arena, c->datos, c->len, c->res, gs.ctm, s, num_threads, depth + 1);
            bp_t3_semilla = NULL;
            free(mascara);
        }
    }
fin:
    bp_path_free(&borde);
}

/* v en píxeles enteros, sin que el error se note tras n repeticiones; 0 si no lo es. */
static int bp_patron_entero(double v, double n) {
    double r = floor(v + 0.5);
    return r >= 1.0 && r < 1e9 && fabs(v - r) * n < 0.01 ? (int)r : 0;
}

/* Rejilla de píxeles enteros en los ejes: pinta un periodo (o, en un eje cuyo periodo no cabe en la zona, la zona) y lo
 * repite en dst, que es la zona del dispositivo que empieza en (x0, y0). false si la rejilla no es así. */
static bool bp_patron_periodo(bp_doc *doc, bp_arena *arena, const bp_patron_celda *c, bp_mat m, bp_surface *dst, int x0,
                              int y0, int num_threads, int depth) {
    const bool recta = m.b == 0.0 && m.c == 0.0, girada = m.a == 0.0 && m.d == 0.0;
    if (!recta && !girada) return false;
    const double px = recta ? fabs(m.a) * c->xs : fabs(m.c) * c->ys;
    const double py = recta ? fabs(m.d) * c->ys : fabs(m.b) * c->xs;
    double b[4];
    bp_patron_caja_dev(m, c->bx0, c->by0, c->bx0 + c->xs, c->by0 + c->ys, b);
    const double lejos_x = (fabs(b[0]) + x0 + dst->w) / px + 1.0, lejos_y = (fabs(b[1]) + y0 + dst->h) / py + 1.0;
    const int P = bp_patron_entero(px, lejos_x), Q = bp_patron_entero(py, lejos_y);
    if (P == 0 || Q == 0 || fabs(b[0]) > 1e9 || fabs(b[1]) > 1e9) return false;
    const double ox = floor(b[0] + 0.5), oy = floor(b[1] + 0.5);
    if (fabs(b[0] - ox) > 1e-3 || fabs(b[1] - oy) > 1e-3) return false;

    const bool rep_x = P < dst->w, rep_y = Q < dst->h;
    const int zx = rep_x ? (int)ox : x0, zy = rep_y ? (int)oy : y0;
    bp_surface s = {rep_x ? P : dst->w, rep_y ? Q : dst->h, NULL, false, NULL, dst->muestras};
    s.rgba = (float *)calloc((size_t)s.w * (size_t)s.h * 4u, sizeof(float));
    if (!s.rgba) return true;
    bp_mat ms = m;
    ms.e -= (double)zx;
    ms.f -= (double)zy;
    bp_patron_pintar(doc, arena, c, ms, &s, num_threads, depth);
    int fx = (int)(((int64_t)x0 - zx) % s.w);
    if (fx < 0) fx += s.w;
    for (int y = 0; y < dst->h; y++) {
        int fy = (int)(((int64_t)y0 + y - zy) % s.h);
        if (fy < 0) fy += s.h;
        const float *fila = s.rgba + (size_t)fy * (size_t)s.w * 4u;
        float *d = dst->rgba + (size_t)y * (size_t)dst->w * 4u;
        for (int x = 0, q = fx; x < dst->w;) {
            int n = s.w - q < dst->w - x ? s.w - q : dst->w - x;
            memcpy(d + (size_t)x * 4u, fila + (size_t)q * 4u, (size_t)n * 4u * sizeof(float));
            x += n;
            q = 0;
        }
    }
    free(s.rgba);
    return true;
}

/* Fracción de vuelta de v en 32 bits: las sumas dan la vuelta solas. */
static inline uint32_t bp_patron_fase(double v) {
    return (uint32_t)(uint64_t)((v - floor(v)) * 4294967296.0);
}

/* Cualquier rejilla: un periodo ampliado, por muestras. false si la superficie ampliada no cabe. */
static bool bp_patron_muestreo(bp_doc *doc, bp_arena *arena, const bp_patron_celda *c, bp_mat m, bp_mat inv,
                               bp_surface *dst, int x0, int y0, int num_threads, int depth) {
    const double cw = c->xs * hypot(m.a, m.b), ch = c->ys * hypot(m.c, m.d);
    const double k = fmin(BP_PATRON_MUESTRAS, sqrt(BP_PATRON_TEXELES / (cw * ch)));
    if (!(k >= 2.0) || k * cw > BP_PATRON_LADO || k * ch > BP_PATRON_LADO) return false;
    bp_surface s = {(int)fmax(ceil(k * cw), 8.0), (int)fmax(ceil(k * ch), 8.0), NULL, false, NULL, 0.0f};
    const size_t n = (size_t)s.w * (size_t)s.h;
    s.rgba = (float *)calloc(n * 4u, sizeof(float));
    if (!s.rgba) return true;
    /* con los ejes hacia donde van en el dispositivo: el intérprete empieza los guiones de `re` según él */
    const double sx = m.a < 0.0 ? -1.0 : 1.0, sy = m.d < 0.0 ? -1.0 : 1.0;
    const double ex = sx * s.w / c->xs, ey = sy * s.h / c->ys;
    const bp_mat ms = {ex, 0.0, 0.0, ey, (sx < 0.0 ? s.w : 0.0) - c->bx0 * ex, (sy < 0.0 ? s.h : 0.0) - c->by0 * ey};
    bp_patron_pintar(doc, arena, c, ms, &s, num_threads, depth);
    for (size_t i = 0; i < n; i++) {
        float *p = s.rgba + i * 4u;
        p[0] *= p[3];
        p[1] *= p[3];
        p[2] *= p[3];
    }
    /* del dispositivo a vueltas de la superficie */
    const double ux = sx * inv.a / c->xs, uy = sx * inv.c / c->xs, vx = sy * inv.b / c->ys, vy = sy * inv.d / c->ys;
    const uint32_t dux = bp_patron_fase(ux), dvx = bp_patron_fase(vx);
    for (int y = 0; y < dst->h; y++) {
        uint32_t fu[16], fv[16];
        for (int q = 0; q < 16; q++) {
            double px = x0 + 0.125 + 0.25 * (q & 3), py = y0 + y + 0.125 + 0.25 * (q >> 2);
            fu[q] = bp_patron_fase(ux * px + uy * py + sx * (inv.e - c->bx0) / c->xs);
            fv[q] = bp_patron_fase(vx * px + vy * py + sy * (inv.f - c->by0) / c->ys);
        }
        float *d = dst->rgba + (size_t)y * (size_t)dst->w * 4u;
        for (int x = 0; x < dst->w; x++, d += 4) {
            float a[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            for (int q = 0; q < 16; q++) {
                const size_t tx = (size_t)(((uint64_t)fu[q] * (uint64_t)s.w) >> 32);
                const size_t ty = (size_t)(((uint64_t)fv[q] * (uint64_t)s.h) >> 32);
                const float *p = s.rgba + (ty * (size_t)s.w + tx) * 4u;
                for (int e = 0; e < 4; e++) a[e] += p[e];
                fu[q] += dux;
                fv[q] += dvx;
            }
            if (a[3] <= 1e-6f) continue;
            d[0] = a[0] / a[3];
            d[1] = a[1] / a[3];
            d[2] = a[2] / a[3];
            d[3] = a[3] * (1.0f / 16.0f);
        }
    }
    free(s.rgba);
    return true;
}

/* Rellena con el patrón pat_stm lo que deja clip (el recorte por la ruta) en la caja [x0, y0, x1, y1) de surf. */
static void bp_patron_general(bp_doc *doc, bp_arena *arena, bp_func_cache *fc, const bp_val *pat_stm,
                              const bp_val *resources, bp_mat base_ctm, const bp_gstate *gs, const uint8_t *clip,
                              const int caja[4], bp_surface *surf, int num_threads, int depth) {
    const int x0 = caja[0] > 0 ? caja[0] : 0, y0 = caja[1] > 0 ? caja[1] : 0;
    const int x1 = caja[2] < surf->w ? caja[2] : surf->w, y1 = caja[3] < surf->h ? caja[3] : surf->h;
    if (x0 >= x1 || y0 >= y1 || depth >= 46) return;
    const bp_patron_en_curso yo = {pat_stm->u.stream.obj_num, bp_patron_pila};
    for (const bp_patron_en_curso *p = yo.padre; p && yo.obj_num > 0; p = p->padre) {
        if (p->obj_num == yo.obj_num) return;
    }

    bp_val *dict = pat_stm->u.stream.dict;
    bp_patron_celda c;
    memset(&c, 0, sizeof(c));
    double b[4];
    if (!bp_read_rect(doc, arena, bp_dict_get_resolved(doc, arena, dict, "BBox"), b)) return;
    c.bx0 = fmin(b[0], b[2]);
    c.by0 = fmin(b[1], b[3]);
    c.bx1 = fmax(b[0], b[2]);
    c.by1 = fmax(b[1], b[3]);
    c.xs = fabs(bp_val_num(bp_dict_get_resolved(doc, arena, dict, "XStep"), 0.0));
    c.ys = fabs(bp_val_num(bp_dict_get_resolved(doc, arena, dict, "YStep"), 0.0));
    if (c.xs <= 1e-30) c.xs = c.bx1 - c.bx0;
    if (c.ys <= 1e-30) c.ys = c.by1 - c.by0;
    if (!(c.xs > 1e-30) || !(c.ys > 1e-30) || !(c.bx1 > c.bx0) || !(c.by1 > c.by0)) return;
    bp_mat m = bp_mat_identity(), inv;
    bp_val *mv = bp_dict_get_resolved(doc, arena, dict, "Matrix");
    if (mv) bp_read_matrix(doc, arena, mv, &m);
    m = bp_mat_mul(m, base_ctm);
    if (!bp_mat_razonable(m, 1e12) || !bp_mat_invert(m, &inv)) return;
    if (bp_val_int(bp_dict_get_resolved(doc, arena, dict, "PaintType"), 1) == 2) memcpy(c.color, gs->fill_rgb, sizeof(c.color));
    const bp_val *res = bp_dict_get_resolved(doc, arena, dict, "Resources");
    c.res = res && res->type == BP_VAL_DICT ? res : resources;

    bp_surface zona = {x1 - x0, y1 - y0, NULL, false, NULL, surf->muestras};
    const size_t npx = (size_t)zona.w * (size_t)zona.h;
    if (!bp_patron_gastar(doc, (double)npx)) return;
    uint8_t *datos = bp_decode_stream(doc, arena, pat_stm, &c.len);
    zona.rgba = (float *)calloc(npx * 4u, sizeof(float));
    if (datos && c.len > 0 && zona.rgba) {
        c.datos = datos;
        bp_patron_pila = &yo;
        if (!bp_patron_periodo(doc, arena, &c, m, &zona, x0, y0, num_threads, depth) &&
            !bp_patron_muestreo(doc, arena, &c, m, inv, &zona, x0, y0, num_threads, depth)) {
            bp_mat mz = m;
            mz.e -= (double)x0;
            mz.f -= (double)y0;
            bp_patron_pintar(doc, arena, &c, mz, &zona, num_threads, depth);
        }
        bp_patron_pila = yo.padre;
        float *mascara = NULL;
        if (gs->smask_dict)
            mascara = bp_render_smask_lum(doc, arena, fc, gs->smask_dict, resources, gs->smask_ctm, NULL, surf, caja,
                                          num_threads, depth);
        float *lum = bp_form_lum_caja(mascara, clip, surf->w, surf->h, x0, y0, x1, y1, num_threads);
        if (lum) bp_composite_surface_offset(surf, &zona, x0, y0, lum, gs->fill_alpha, gs->bm, num_threads);
        free(lum);
        free(mascara);
    }
    free(zona.rgba);
    free(datos);
}
