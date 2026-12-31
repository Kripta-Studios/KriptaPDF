/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un trazo preparado para pintarlo más tarde por filas (Kripta Studios, 2026-12-25). bp_rast.c lo incluye antes de
 * kripta_trazo_elipse.inc.
 *
 * bp_trazo_diferir recorre bp_rast_stroke_path con una captura puesta: donde rellenaría el contorno del trazo por su área exacta
 * (trazo_elipse_pintar), una recta (recta_area_pintar) o sus tramos uno a uno (stroke_path_worker; los de menos de un píxel que
 * comparten cobertura, trazo_fino_pintar), no pinta y se queda con lo que iba a pintar. Todas dan lo mismo en unas filas que en la
 * superficie entera. Tras un contorno puede ir una lista de tramos: los guiones que doblan un vértice y los rectos. Con cualquier otra
 * ruta, o con más de una en el mismo trazo, no se difiere. */
#define TRAZO_TRAMOS 4096 /* cada franja los mira todos: con más, no se difiere */
struct bp_trazo_plan {
    bp_path contorno; /* en el dispositivo; vacío: la recta */
    bp_pt p0, p1;
    double half_w;
    float r, g, b, a;
    bp_blend_mode bm;
    int cortes;
    int caja[4]; /* píxeles a los que llega */
    bool tramos, finos;     /* tras el contorno, si lo hay, los tramos de tarea; finos: con trazo_fino_pintar */
    bool punto;             /* un punto suelto, de centro p0: stroke_punto con pt */
    stroke_path_task tarea; /* sus punteros, a lo que sigue */
    bp_seg *segs;
    bp_path ruta;
    stroke_puntos pt;
};

typedef struct trazo_captura {
    bp_trazo_plan *plan;
    bool no;
} trazo_captura;
static _Thread_local trazo_captura *trazo_cap;

static bool trazo_area_pintar(const bp_path *out, float r, float g, float b, float a, bp_blend_mode bm,
                              const uint8_t *clip_mask, bp_surface *surf, int b0, int b1, int num_threads, int cortes);
static bool trazo_fino_pintar(const bp_path *path, const bp_seg *segs, int n_segs, bp_mat ctm, double grosor, int line_cap,
                              const stroke_puntos *pt, float r, float g, float b, float a, bp_blend_mode bm, const uint8_t *clip_mask,
                              bp_surface *surf, int y0, int y1, int num_threads);
static void recta_area_pintar(bp_surface *surf, const uint8_t *clip_mask, bp_pt p0, bp_pt p1, double half_w, int Y0, int Y1, float r,
                              float g, float b, float eff_a, bp_blend_mode bm, bool opaca);

/* Con una captura en marcha, lo que sigue no se sabe pintar por filas: true, y no hay que pintarlo. */
static inline bool trazo_no_captura(void) {
    if (!trazo_cap) return false;
    trazo_cap->no = true;
    return true;
}

static void trazo_plan_caja(int c[4], const bp_surface *surf, double x0, double y0, double x1, double y1) {
    c[0] = bp_ent(floor(bp_clampd(x0 - 1.0, 0.0, (double)surf->w)));
    c[1] = bp_ent(floor(bp_clampd(y0 - 1.0, 0.0, (double)surf->h)));
    c[2] = bp_ent(ceil(bp_clampd(x1 + 1.0, 0.0, (double)surf->w)));
    c[3] = bp_ent(ceil(bp_clampd(y1 + 1.0, 0.0, (double)surf->h)));
}

static bp_trazo_plan *trazo_plan_nuevo(float r, float g, float b, float a, bp_blend_mode bm) {
    bp_trazo_plan *p = trazo_cap->no || trazo_cap->plan ? NULL : (bp_trazo_plan *)calloc(1, sizeof(*p));
    if (!p) {
        trazo_cap->no = true;
        return NULL;
    }
    bp_path_init(&p->contorno);
    p->r = r;
    p->g = g;
    p->b = b;
    p->a = a;
    p->bm = bm;
    return trazo_cap->plan = p;
}

/* El contorno out, que pasa a ser del plan. */
static void trazo_capturar_contorno(bp_path *out, float r, float g, float b, float a, bp_blend_mode bm, const bp_surface *surf, int cortes) {
    double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
    bool finito = true; /* con cortes == 0 no va por filas: lo rellena entero quien lo pidió (bp_trazo_plan_relleno) */
    for (int i = 0; i < out->pt_len; i++) {
        finito = finito && bp_finito(out->pts[i].x) && bp_finito(out->pts[i].y);
        x0 = fmin(x0, out->pts[i].x);
        y0 = fmin(y0, out->pts[i].y);
        x1 = fmax(x1, out->pts[i].x);
        y1 = fmax(y1, out->pts[i].y);
    }
    if (!finito) trazo_cap->no = true;
    if (!finito || out->pt_len == 0) return;
    bp_trazo_plan *p = trazo_plan_nuevo(r, g, b, a, bm);
    if (!p) return;
    p->contorno = *out;
    bp_path_init(out);
    p->cortes = cortes;
    trazo_plan_caja(p->caja, surf, x0, y0, x1, y1);
}

static void trazo_capturar_recta(const bp_surface *surf, bp_pt p0, bp_pt p1, double half_w, float r, float g, float b, float a,
                                 bp_blend_mode bm) {
    bp_trazo_plan *p = trazo_plan_nuevo(r, g, b, a, bm);
    if (!p) return;
    p->p0 = p0;
    p->p1 = p1;
    p->half_w = half_w;
    trazo_plan_caja(p->caja, surf, fmin(p0.x, p1.x) - half_w, fmin(p0.y, p1.y) - half_w, fmax(p0.x, p1.x) + half_w, fmax(p0.y, p1.y) + half_w);
}

/* El punto de centro c (un subcamino de longitud cero con remate redondo), como lo pinta stroke_punto. */
static void trazo_capturar_punto(const bp_surface *surf, const stroke_puntos *pt, bp_pt c, double half_w, float r, float g, float b, float a,
                                 bp_blend_mode bm) {
    if (!bp_finito(c.x) || !bp_finito(c.y) || !bp_finito(half_w)) {
        trazo_cap->no = true;
        return;
    }
    bp_trazo_plan *p = trazo_plan_nuevo(r, g, b, a, bm);
    if (!p) return;
    p->punto = true;
    p->p0 = c;
    p->half_w = half_w;
    p->pt = *pt;
    if (p->pt.forma) p->pt.forma = &p->pt.f;
    const double m = fmax(half_w, p->pt.forma ? fmax(p->pt.f.ex, p->pt.f.ey) : 0.0) + 2.0; /* con lo que suaviza el borde */
    trazo_plan_caja(p->caja, surf, c.x - m, c.y - m, c.x + m, c.y + m);
}

bp_trazo_plan *bp_trazo_diferir(const bp_path *path, bp_mat ctm, double line_width, int line_cap, int line_join, double miter_limit,
                                const double *dash_arr, int dash_len, double dash_phase, const bp_guiones_largo *largo, float r, float g,
                                float b, float a, bp_blend_mode bm, bp_surface *surf, int num_threads, bool *cabe) {
    trazo_captura c = {NULL, false};
    trazo_cap = &c;
    bp_rast_stroke_path(path, ctm, line_width, line_cap, line_join, miter_limit, dash_arr, dash_len, dash_phase, largo, r, g, b, a, bm,
                        NULL, surf, num_threads);
    trazo_cap = NULL;
    *cabe = !c.no;
    if (!c.no) return c.plan;
    bp_trazo_plan_liberar(c.plan);
    return NULL;
}

void bp_trazo_plan_caja(const bp_trazo_plan *p, int caja[4]) { memcpy(caja, p->caja, sizeof(p->caja)); }

const bp_path *bp_trazo_plan_relleno(const bp_trazo_plan *p, float rgba[4], bp_blend_mode *bm) {
    if (p->contorno.pt_len <= 0 || p->cortes > 0 || p->tramos) return NULL;
    rgba[0] = p->r;
    rgba[1] = p->g;
    rgba[2] = p->b;
    rgba[3] = p->a;
    *bm = p->bm;
    return &p->contorno;
}

/* Los tramos de t: sus guiones, que pasan a ser del plan, o los de una copia de su trayecto. */
static void trazo_capturar_tramos(const stroke_path_task *t, bp_seg *segs, bool finos, double alcance) {
    bp_trazo_plan *p = trazo_cap->plan && !trazo_cap->no && !trazo_cap->plan->tramos && trazo_cap->plan->contorno.pt_len > 0 &&
                       trazo_cap->plan->cortes > 0 /* tras un contorno entero no va nada */
                           ? trazo_cap->plan : trazo_plan_nuevo(t->r, t->g, t->b, t->eff_a, t->bm);
    const bool junto = p && p->contorno.pt_len > 0;
    double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
    bool finito = p != NULL;
    const int n = segs ? 2 * t->num_segs : t->path->pt_len;
    for (int i = 0; i < n && finito; i++) {
        bp_pt q;
        if (segs) q = i & 1 ? segs[i >> 1].p1 : segs[i >> 1].p0;
        else bp_mat_apply(t->ctm, t->path->pts[i].x, t->path->pts[i].y, &q.x, &q.y);
        finito = bp_finito(q.x) && bp_finito(q.y);
        x0 = fmin(x0, q.x);
        y0 = fmin(y0, q.y);
        x1 = fmax(x1, q.x);
        y1 = fmax(y1, q.y);
    }
    if (finito && !segs) {
        const size_t np = (size_t)t->path->pt_len, ns = (size_t)t->path->sub_len;
        p->ruta.pts = (bp_pt *)malloc(np * sizeof(bp_pt) + 1u);
        p->ruta.subs = (bp_subpath *)malloc(ns * sizeof(bp_subpath) + 1u);
        finito = p->ruta.pts && p->ruta.subs;
        if (finito) {
            memcpy(p->ruta.pts, t->path->pts, np * sizeof(bp_pt));
            memcpy(p->ruta.subs, t->path->subs, ns * sizeof(bp_subpath));
            p->ruta.pt_len = p->ruta.pt_cap = t->path->pt_len;
            p->ruta.sub_len = p->ruta.sub_cap = t->path->sub_len;
        }
    }
    if (!finito) {
        trazo_cap->no = true;
        free(segs);
        return;
    }
    p->tramos = true;
    p->finos = finos;
    p->segs = segs;
    p->pt = *t->pt;
    if (p->pt.forma) p->pt.forma = &p->pt.f;
    p->tarea = *t;
    p->tarea.segs = segs;
    p->tarea.path = &p->ruta;
    p->tarea.pt = &p->pt;
    p->tarea.surf = NULL;
    p->tarea.clip_mask = NULL;
    int caja[4];
    trazo_plan_caja(caja, t->surf, x0 - alcance, y0 - alcance, x1 + alcance, y1 + alcance);
    for (int k = 0; k < 4; k++) p->caja[k] = !junto ? caja[k] : k < 2 ? (caja[k] < p->caja[k] ? caja[k] : p->caja[k]) : (caja[k] > p->caja[k] ? caja[k] : p->caja[k]);
}

size_t bp_trazo_plan_bytes(const bp_trazo_plan *p) {
    return sizeof(*p) + (p->segs ? (size_t)p->tarea.num_segs * sizeof(bp_seg) : 0) + (size_t)p->ruta.pt_cap * sizeof(bp_pt) +
           (size_t)p->ruta.sub_cap * sizeof(bp_subpath) + (size_t)p->contorno.pt_cap * sizeof(bp_pt) + (size_t)p->contorno.sub_cap * sizeof(bp_subpath);
}

bool bp_trazo_plan_filas(const bp_trazo_plan *p, bp_surface *surf, const uint8_t *clip_mask, int y0, int y1) {
    if (p->punto) {
        stroke_punto(&p->pt, surf, clip_mask, p->p0, p->half_w, y0, y1, p->r, p->g, p->b, p->a, p->bm);
        return true;
    }
    if (p->contorno.pt_len > 0 && !trazo_area_pintar(&p->contorno, p->r, p->g, p->b, p->a, p->bm, clip_mask, surf, y0, y1, 1, p->cortes)) return false;
    if (p->tramos) {
        stroke_path_task t = p->tarea;
        if (p->finos) /* half_w: aquí, el grosor */
            return trazo_fino_pintar(t.path, t.segs, t.num_segs, t.ctm, t.half_w, t.line_cap, t.pt, t.r, t.g, t.b, t.eff_a, t.bm, clip_mask, surf, y0, y1, 1);
        t.surf = surf;
        t.clip_mask = clip_mask;
        t.band_y0 = y0;
        t.band_y1 = y1;
        stroke_path_worker(&t);
        return true;
    }
    if (p->contorno.pt_len > 0) return true;
    recta_area_pintar(surf, clip_mask, p->p0, p->p1, p->half_w, y0, y1, p->r, p->g, p->b, p->a, p->bm, false);
    return true;
}

void bp_trazo_plan_liberar(bp_trazo_plan *p) {
    if (!p) return;
    bp_path_free(&p->contorno);
    free(p->segs);
    free(p->ruta.pts);
    free(p->ruta.subs);
    free(p);
}
