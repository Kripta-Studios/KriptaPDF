/* SPDX-License-Identifier: AGPL-3.0-only */
/* Trazos de menos de un píxel que hay que componer de una vez (Kripta Studios, 2026-12-24; ISO 32000-1, 8.4.3.2, 8.5.3.1 y
 * 11.7.4.4). Incluido por bp_rast.c.
 *
 * Una línea así se pinta de un píxel con la opacidad por su grosor. Tramo a tramo, el fondo recibe la opacidad en cada uno, y
 * una curva, que son tramos de menos de un píxel, sale casi opaca. Con la mayor cobertura de los tramos, que es lo que se hace
 * con los trazos gruesos (kripta_trazo_cobertura.inc), se pierde tinta: dos tramos seguidos se reparten el largo de un píxel, y
 * dos pasadas del trazo por el mismo píxel casi nunca se pisan. Lo que lleva cada píxel de un trazo tan fino es su área, el
 * largo que cae en él por el grosor, y las áreas se suman, sin pasar de un píxel entero. Con esa cobertura se compone una vez. */

typedef struct trazo_fino {
    float *tinta;       /* de cada píxel de la caja, en grosores */
    int *lim;           /* de cada fila, las columnas [lim[0], lim[1]) con algo */
    int x0, y0, x1, y1; /* la caja, dentro de la superficie y de la banda */
} trazo_fino;

static inline void fino_dejar(trazo_fino *c, int px, int py, float v) {
    int *l = c->lim + 2 * (py - c->y0);
    if (px < l[0]) l[0] = px;
    if (px >= l[1]) l[1] = px + 1;
    c->tinta[(size_t)(py - c->y0) * (size_t)(c->x1 - c->x0) + (size_t)(px - c->x0)] += v;
}

/* Un tramo: en cada píxel, el largo que cae en él por lo que cubre de él una línea de un píxel de ancho en el mismo eje. */
static void fino_tramo(trazo_fino *c, bp_pt p0, bp_pt p1) {
    const double dx = p1.x - p0.x, dy = p1.y - p0.y, len = hypot(dx, dy);
    if (!(len > 1e-9) || !bp_finito(len)) return;
    const double ux = dx / len, uy = dy / len;
    const double ax = 0.5 * fabs(ux) + fabs(uy), ay = 0.5 * fabs(uy) + fabs(ux); /* más lejos no llega */
    const double minx = fmin(p0.x, p1.x) - ax, maxx = fmax(p0.x, p1.x) + ax;
    const int y0 = bp_ent(floor(bp_clampd(fmin(p0.y, p1.y) - ay, c->y0, c->y1)));
    const int y1 = bp_ent(ceil(bp_clampd(fmax(p0.y, p1.y) + ay, c->y0, c->y1)));
    for (int py = y0; py < y1; py++) {
        const double yo = (double)py + 0.5 - p0.y;
        double x0 = minx, x1 = maxx;
        if (fabs(uy) > 1e-6) { /* a menos de un píxel del eje */
            const double eje = p0.x + yo * ux / uy, lado = 1.0 / fabs(uy);
            x0 = fmax(x0, eje - lado);
            x1 = fmin(x1, eje + lado);
        }
        const int cx0 = bp_ent(floor(bp_clampd(x0 - 0.5, c->x0, c->x1))), cx1 = bp_ent(ceil(bp_clampd(x1 + 0.5, c->x0, c->x1)));
        for (int px = cx0; px < cx1; px++) {
            const double xo = (double)px + 0.5 - p0.x, t = xo * ux + yo * uy, d = fabs(yo * ux - xo * uy);
            const double largo = fmin(t + 0.5, len) - fmax(t - 0.5, 0.0);
            if (largo > 0.0 && d < 1.0) fino_dejar(c, px, py, (float)(largo * (1.0 - d)));
        }
    }
}

/* Los tramos de n puntos seguidos, llevados al dispositivo por ctm, con sus remates, que alargan las puntas `remate`. */
static void fino_poligonal(trazo_fino *c, const bp_pt *u, int n, bool cerrada, bp_mat ctm, double remate) {
    const int tramos = cerrada ? n : n - 1;
    bp_pt p1;
    bp_mat_apply(ctm, u[0].x, u[0].y, &p1.x, &p1.y);
    for (int i = 0; i < tramos; i++) {
        const bp_pt v = u[i + 1 == n ? 0 : i + 1];
        bp_pt p0 = p1, q;
        bp_mat_apply(ctm, v.x, v.y, &p1.x, &p1.y);
        q = p1;
        if (!cerrada && remate > 0.0 && (i == 0 || i == tramos - 1)) {
            const double dx = p1.x - p0.x, dy = p1.y - p0.y, l = hypot(dx, dy), k = l > 1e-9 ? remate / l : 0.0;
            if (i == 0) p0 = (bp_pt){p0.x - dx * k, p0.y - dy * k};
            if (i == tramos - 1) q = (bp_pt){p1.x + dx * k, p1.y + dy * k};
        }
        fino_tramo(c, p0, q);
    }
}

/* Un punto (8.5.3.2: solo con remate redondo), con la cobertura de raster_punto. */
static void fino_punto(trazo_fino *c, const stroke_puntos *pt, const bp_surface *surf, bp_pt p, double grosor) {
    punto_mascara pm;
    if (!pt->forma) { /* sin KRIPTA_PUNTOS: un tramo de su área */
        fino_tramo(c, (bp_pt){p.x - 0.125 * M_PI * grosor, p.y}, (bp_pt){p.x + 0.125 * M_PI * grosor, p.y});
        return;
    }
    if (pt->vacio || !bp_punto_cerca(p.x, p.y, surf->w, c->y0, c->y1) ||
        !punto_mascaras(pt->forma, (float)p.x, (float)p.y, surf->w, c->y0, c->y1, &pm)) return;
    for (int y = 0; y < BP_PUNTO_LADO; y++) {
        for (int x = 0; x < BP_PUNTO_LADO; x++) {
            const int px = pm.x0 + x;
            if (pm.m[y][x] == 0 || px < c->x0 || px >= c->x1) continue;
            fino_dejar(c, px, pm.y0 + y, (float)((double)__builtin_popcountll(pm.m[y][x]) / 64.0 / grosor));
        }
    }
}

/* ¿Hay que componer de una vez el trazo continuo de path, de menos de un píxel, con opacidad a? El borde de una letra, también opaco: son
 * curvas, y tramo a tramo saldría con tinta de más. */
static bool trazo_fino_junto(const bp_path *path, float a, bp_blend_mode bm) {
    if (path->sub_len == 1 && (BP_SUB_COUNT(&path->subs[0]) < 2 || (BP_SUB_COUNT(&path->subs[0]) == 2 && !BP_SUB_CLOSED(&path->subs[0])))) return false;
    return a < 0.999f || bm != BP_BM_NORMAL || path->borde_fino;
}

typedef struct trazo_fino_tarea {
    const bp_path *path;
    const bp_seg *segs; /* los guiones, ya en el dispositivo, o NULL */
    int n_segs;
    bp_mat ctm;
    double grosor; /* en píxeles, menos de uno */
    int line_cap;
    const stroke_puntos *pt;
    float r, g, b, a;
    bp_blend_mode bm;
    const uint8_t *clip_mask;
    bp_surface *surf;
    int y0, y1, m; /* las filas, y en cuántos trozos */
    bool falla[64];
} trazo_fino_tarea;

/* Las filas del trozo k. En falla[k], sin pintar nada, si no hay memoria. */
static void trazo_fino_filas(void *ctx, int k) {
    trazo_fino_tarea *t = (trazo_fino_tarea *)ctx;
    bp_surface *surf = t->surf;
    const int f0 = t->y0 + (int)((int64_t)(t->y1 - t->y0) * k / t->m), f1 = t->y0 + (int)((int64_t)(t->y1 - t->y0) * (k + 1) / t->m);
    double minx = 1e300, miny = 1e300, maxx = -1e300, maxy = -1e300;
    for (int i = 0, n = t->segs ? 2 * t->n_segs : t->path->pt_len; i < n; i++) {
        bp_pt p;
        if (t->segs) p = i & 1 ? t->segs[i >> 1].p1 : t->segs[i >> 1].p0;
        else bp_mat_apply(t->ctm, t->path->pts[i].x, t->path->pts[i].y, &p.x, &p.y);
        if (p.x < minx) minx = p.x;
        if (p.x > maxx) maxx = p.x;
        if (p.y < miny) miny = p.y;
        if (p.y > maxy) maxy = p.y;
    }
    trazo_fino c = {.x0 = bp_ent(floor(bp_clampd(minx - 2.0, 0.0, surf->w))), .x1 = bp_ent(ceil(bp_clampd(maxx + 2.0, 0.0, surf->w))),
                    .y0 = bp_ent(floor(bp_clampd(miny - 2.0, f0, f1))), .y1 = bp_ent(ceil(bp_clampd(maxy + 2.0, f0, f1)))};
    if (c.x0 >= c.x1 || c.y0 >= c.y1) return;
    const size_t bw = (size_t)(c.x1 - c.x0), bh = (size_t)(c.y1 - c.y0);
    c.tinta = (float *)calloc(bw * bh, sizeof(float));
    c.lim = (int *)malloc(2 * bh * sizeof(int));
    if (!c.tinta || !c.lim) {
        free(c.tinta);
        free(c.lim);
        t->falla[k] = true;
        return;
    }
    for (size_t i = 0; i < bh; i++) c.lim[2 * i] = c.x1, c.lim[2 * i + 1] = c.x0;
    /* El cuadrado alarga la punta medio grosor; el redondo, lo que da el área de su medio círculo. */
    const double remate = t->line_cap == 2 ? 0.5 * t->grosor : t->line_cap == 1 ? 0.125 * M_PI * t->grosor : 0.0;
    if (t->segs) {
        for (int i = 0; i < t->n_segs; i++) {
            bp_pt p0 = t->segs[i].p0, p1 = t->segs[i].p1;
            if (p0.x == p1.x && p0.y == p1.y) {
                if (t->line_cap == 1) fino_punto(&c, t->pt, surf, p0, t->grosor);
                continue;
            }
            const double dx = p1.x - p0.x, dy = p1.y - p0.y, l = hypot(dx, dy), q = l > 1e-9 ? remate / l : 0.0;
            if (!t->segs[i].sigue) p0 = (bp_pt){p0.x - dx * q, p0.y - dy * q};
            if (i + 1 == t->n_segs || !t->segs[i + 1].sigue) p1 = (bp_pt){p1.x + dx * q, p1.y + dy * q};
            fino_tramo(&c, p0, p1);
        }
    } else {
        for (int i = 0; i < t->path->sub_len; i++) {
            const bp_subpath *sub = &t->path->subs[i];
            const int cnt = BP_SUB_COUNT(sub);
            if (cnt <= 0) continue;
            if (stroke_es_punto(t->pt, t->path, sub)) {
                bp_pt p;
                bp_mat_apply(t->ctm, t->path->pts[sub->start].x, t->path->pts[sub->start].y, &p.x, &p.y);
                if (t->line_cap == 1) fino_punto(&c, t->pt, surf, p, t->grosor);
            } else {
                fino_poligonal(&c, t->path->pts + sub->start, cnt, BP_SUB_CLOSED(sub), t->ctm, remate);
            }
        }
    }
    const float grosor = (float)t->grosor;
    for (int py = c.y0; py < c.y1; py++) {
        const float *fila = c.tinta + (size_t)(py - c.y0) * bw;
        for (int px = c.lim[2 * (py - c.y0)], fin = c.lim[2 * (py - c.y0) + 1]; px < fin; px++) {
            const float v = fila[px - c.x0];
            if (v > 0.0f) stroke_put_px(surf, t->clip_mask, NULL, 0, 0, 0, px, py, v * grosor, t->r, t->g, t->b, t->a, t->bm);
        }
    }
    free(c.tinta);
    free(c.lim);
}
BP_X86_VERSION(void, trazo_fino_filas, (void *ctx, int k), (ctx, k))

/* El trazo de path, o el de los guiones segs, en las filas [y0, y1). false, sin pintar nada, si no hay memoria. */
static bool trazo_fino_pintar(const bp_path *path, const bp_seg *segs, int n_segs, bp_mat ctm, double grosor, int line_cap,
                              const stroke_puntos *pt, float r, float g, float b, float a, bp_blend_mode bm, const uint8_t *clip_mask,
                              bp_surface *surf, int y0, int y1, int num_threads) {
    trazo_fino_tarea t = {.path = path, .segs = segs, .n_segs = n_segs, .ctm = ctm, .grosor = grosor, .line_cap = line_cap, .pt = pt,
                          .r = r, .g = g, .b = b, .a = a, .bm = bm, .clip_mask = clip_mask, .surf = surf, .y0 = y0, .y1 = y1, .m = 1};
    int nt = num_threads > 1 ? num_threads : 1;
    if (nt > 32) nt = 32;
    if ((segs ? n_segs >= 512 : path->sub_len >= 512 || path->pt_len >= 2048) && y1 - y0 >= 32 && nt > 1)
        t.m = 2 * nt < (y1 - y0) / 8 ? 2 * nt : (y1 - y0) / 8;
    bp_p_repartir(BP_X86_FN(trazo_fino_filas), &t, t.m, nt);
    for (int k = 0; k < t.m; k++) {
        if (!t.falla[k]) continue;
        if (t.m == 1) return false;
        /* Los demás trozos ya están pintados: este, en trozos más pequeños o, si tampoco caben, sin pintar. */
        const int64_t f = y1 - y0;
        trazo_fino_tarea s = t;
        s.y0 = y0 + (int)(f * k / t.m);
        s.y1 = y0 + (int)(f * (k + 1) / t.m);
        s.m = s.y1 - s.y0 < 64 ? s.y1 - s.y0 : 64;
        for (int j = 0; j < s.m; j++) BP_X86_FN(trazo_fino_filas)(&s, j);
    }
    return true;
}
