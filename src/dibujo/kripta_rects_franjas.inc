/* SPDX-License-Identifier: AGPL-3.0-only */
/* Kripta Studios, 2026-12-18. Contribution to the Kret 0.1.0 derivative (no0bie, 5b32cff).
 *
 * K42. Row-band execution of the axis-aligned rectangle batch flush.
 * Included by bp_render.c only with KRIPTA_K42, right after
 * bp_rect_batch_paint_stroke. Nothing here touches the content reader.
 *
 * Exactness argument. Every coverage cell and every surface pixel belongs to
 * exactly one row band. The owner of a band walks the whole batch in the
 * original order and applies, to its rows only, the same expressions that
 * bp_rect_batch_add_box_cov applies. Path selection (single cell or general)
 * is decided on the full box, before the row limits. Each cell therefore sees
 * the same sequence of saturating additions as in K0, with no reliance on
 * commutativity. The composite step reuses bp_rect_batch_composite, one row at
 * a time, on the columns and rows of the band that the batch can reach
 * (bp_k42_caja_px): outside that box every coverage cell is 0 and the K0
 * routine skips the pixel. Bands write disjoint rows, so there is no shared write.
 *
 * bp_k42_add_box_cov is a textual copy of the K0 kernel plus the row limits.
 * Under -ffast-math a copy may be contracted differently, so the coverage of a
 * box in a pixel comes from the shared bp_caja_* functions (bp_internal.h).
 *
 * Threads are created per qualifying flush and joined before returning, as
 * the final float to RGBA conversion already does. No spinning, no queue.
 * A flush too small for threads runs the same worker as a single band on the
 * caller, so it also composites only the box instead of the whole page.
 */
#if KRIPTA_K42_MAXT < 2 || KRIPTA_K42_MAXT > 16
#error "K42 supports 2..16 band threads"
#endif
/* Work estimate in rough nanoseconds below which the flush stays serial. */
#define BP_K42_RECT_COST 16u
#define BP_K42_MIN_ROWS 64

/* Same body as bp_rect_batch_add_box_cov, restricted to rows [r0, r1) and columns [c0, c1). The cell of
 * pixel (px, py) is cov[(py - f0) * paso + (px - c0)]: the plane holds the rows from f0 and the columns
 * [c0, c1), the only ones that are composited. Whether the box is a single cell is decided on the full box,
 * as in K0. */
static inline void bp_k42_add_box_cov(uint16_t *cov, size_t paso, int f0, int c0, int c1, int w, int h,
                                      float x0, float y0, float x1, float y1, int r0, int r1) {
    bp_caja_fijar(&x0, &y0, &x1, &y1);
    if (!(x1 > 0.0f) || !(x0 < (float)w) || !(y1 > 0.0f) || !(y0 < (float)h)) return;
    if (x0 < 0.0f) x0 = 0.0f;
    if (x1 > (float)w) x1 = (float)w;
    if (y0 < 0.0f) y0 = 0.0f;
    if (y1 > (float)h) y1 = (float)h;
    int ix0 = (int)x0;
    int iy0 = (int)y0;
    int ix1 = (int)x1;
    if ((float)ix1 < x1) ix1++;
    int iy1 = (int)y1;
    if ((float)iy1 < y1) iy1++;
    if (ix1 > w) ix1 = w;
    if (iy1 > h) iy1 = h;
    if (ix1 == ix0 + 1 && iy1 == iy0 + 1) {
        if (iy0 < r0 || iy0 >= r1 || ix0 < c0 || ix0 >= c1) return;
        uint16_t *cell = cov + (size_t)(iy0 - f0) * paso + (size_t)(ix0 - c0);
        if (*cell < 65535u) {
            uint32_t add = bp_caja_celda(x1 - x0, y1 - y0);
            uint32_t sum = (uint32_t)*cell + add;
            *cell = sum > 65535u ? 65535u : (uint16_t)sum;
        }
        return;
    }
    int pa = iy0 > r0 ? iy0 : r0;
    int pb = iy1 < r1 ? iy1 : r1;
    int qa = ix0 > c0 ? ix0 : c0;
    int qb = ix1 < c1 ? ix1 : c1;
    for (int py = pa; py < pb; py++) {
        float cy0 = (float)py;
        float cy1 = cy0 + 1.0f;
        float oy = (y1 < cy1 ? y1 : cy1) - (y0 > cy0 ? y0 : cy0);
        if (oy <= 0.0f) continue;
        float wy = bp_caja_fila(oy);
        bp_caja_sumar_fila(cov + (size_t)(py - f0) * paso, c0, x0, x1, ix0, ix1, qa, qb, wy);
    }
}

/* Device box of the rectangles of a batch. */
typedef struct bp_k42_caja {
    float x0, y0, x1, y1;
} bp_k42_caja;

static inline void bp_k42_caja_ini(bp_k42_caja *c) {
    c->x0 = c->y0 = 1e30f;
    c->x1 = c->y1 = -1e30f;
}

static inline void bp_k42_caja_mas(bp_k42_caja *c, float x0, float y0, float x1, float y1) {
    if (x0 > x1) { float t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { float t = y0; y0 = y1; y1 = t; }
    if (x0 < c->x0) c->x0 = x0;
    if (x1 > c->x1) c->x1 = x1;
    if (y0 < c->y0) c->y0 = y0;
    if (y1 > c->y1) c->y1 = y1;
}

/* Pixels [*ix0, *ix1) x [*iy0, *iy1) of a w x h surface that hold every coverage cell the boxes
 * (each grown by pad, the stroke half width) can reach: bp_k42_add_box_cov covers at most
 * [floor(x0), ceil(x1)), and the box keeps two more columns and rows on each side. False when
 * it is empty. */
static inline bool bp_k42_caja_px(const bp_k42_caja *c, float pad, int w, int h,
                                  int *ix0, int *iy0, int *ix1, int *iy1) {
    if (!(c->x0 <= c->x1) || !(c->y0 <= c->y1)) return false;
    float a;
    *ix0 = 0; *iy0 = 0; *ix1 = w; *iy1 = h;
    a = floorf(c->x0 - pad) - 2.0f; if (a > 0.0f) *ix0 = a >= (float)w ? w : (int)a;
    a = floorf(c->y0 - pad) - 2.0f; if (a > 0.0f) *iy0 = a >= (float)h ? h : (int)a;
    a = ceilf(c->x1 + pad) + 3.0f; if (a < (float)w) *ix1 = a <= 0.0f ? 0 : (int)a;
    a = ceilf(c->y1 + pad) + 3.0f; if (a < (float)h) *iy1 = a <= 0.0f ? 0 : (int)a;
    return *ix0 < *ix1 && *iy0 < *iy1;
}

typedef struct bp_k42_job {
    const bp_rect_batch *rb;
    const bp_surface *surf;
    const uint8_t *clip_mask;
    uint16_t *cov;       /* coverage plane: rows from fila0, columns [col0, col1), paso cells per row */
    size_t paso;
    int fila0, col0, col1;
    float r, g, b, alpha;
    float half_w; /* stroke only */
    bool stroke;
    int row0, row1;
} bp_k42_job;

static void *bp_k42_worker(void *arg) {
    const bp_k42_job *j = (const bp_k42_job *)arg;
    const bp_rect_batch *rb = j->rb;
    const int w = j->surf->w;
    const int h = j->surf->h;
    const int r0 = j->row0;
    const int r1 = j->row1;
    const float half_w = j->half_w;
    uint16_t *cov = j->cov;
    const size_t paso = j->paso;
    const int f0 = j->fila0, c0 = j->col0, c1 = j->col1;
    /* Conservative vertical reject with two rows of slack. It only skips boxes
     * that cannot reach this band, in either orientation. */
    const float lo = (float)r0 - (half_w + 2.0f);
    const float hi = (float)r1 + (half_w + 2.0f);
    bp_k42_caja caja;
    bp_k42_caja_ini(&caja);
    for (int i = 0; i < rb->len; i++) {
        float x0, y0, x1, y1;
        bp_rect_batch_get(rb, i, &x0, &y0, &x1, &y1);
        float ya = y0 < y1 ? y0 : y1;
        float yb = y0 < y1 ? y1 : y0;
        if (yb < lo || ya > hi) continue;
        bp_k42_caja_mas(&caja, x0, y0, x1, y1);
        if (!j->stroke) {
            bp_k42_add_box_cov(cov, paso, f0, c0, c1, w, h, x0, y0, x1, y1, r0, r1);
            continue;
        }
        /* Same four bars, same order and same operands as bp_rect_batch_paint_stroke. */
        bp_k42_add_box_cov(cov, paso, f0, c0, c1, w, h, x0 - half_w, y0 - half_w, x1 + half_w, y0 + half_w, r0, r1);
        bp_k42_add_box_cov(cov, paso, f0, c0, c1, w, h, x0 - half_w, y1 - half_w, x1 + half_w, y1 + half_w, r0, r1);
        if (y1 - y0 > 2.0f * half_w) {
            bp_k42_add_box_cov(cov, paso, f0, c0, c1, w, h, x0 - half_w, y0 + half_w, x0 + half_w, y1 - half_w, r0, r1);
            bp_k42_add_box_cov(cov, paso, f0, c0, c1, w, h, x1 - half_w, y0 + half_w, x1 + half_w, y1 - half_w, r0, r1);
        }
    }
    /* Composite the box rows of this band with the unmodified K0 routine, one row view at a time. */
    int ix0, iy0, ix1, iy1;
    if (!bp_k42_caja_px(&caja, half_w, w, h, &ix0, &iy0, &ix1, &iy1)) return NULL;
    if (iy0 < r0) iy0 = r0;
    if (iy1 > r1) iy1 = r1;
    if (ix0 < c0) ix0 = c0;
    if (ix1 > c1) ix1 = c1;
    for (int y = iy0; y < iy1 && ix0 < ix1; y++) {
        size_t off = (size_t)y * (size_t)w + (size_t)ix0;
        bp_surface fila = *j->surf;
        fila.w = ix1 - ix0;
        fila.h = 1;
        fila.rgba = j->surf->rgba + off * 4u;
        BP_X86_FN(bp_rect_batch_composite)(&fila, j->clip_mask ? j->clip_mask + off : NULL,
                                           cov + (size_t)(y - f0) * paso + (size_t)(ix0 - c0), j->r, j->g, j->b, j->alpha);
    }
    return NULL;
}
BP_X86_VERSION(void *, bp_k42_worker, (void *arg), (arg))

/* Number of bands for a flush whose coverage box is bw x bh pixels (1: a single band on the caller). */
static int bp_k42_plan(const bp_rect_batch *rb, int bw, int bh, int num_threads) {
    if (num_threads < 2 || rb->len <= 0 || bw <= 0 || bh < 2 * BP_K42_MIN_ROWS) return 1;
    uint64_t npx = (uint64_t)bw * (uint64_t)bh;
    uint64_t work = (uint64_t)rb->len * BP_K42_RECT_COST + npx;
    if (work < (uint64_t)KRIPTA_K42_MIN_WORK) return 1;
    int nt = num_threads < KRIPTA_K42_MAXT ? num_threads : KRIPTA_K42_MAXT;
    if (nt > bh / BP_K42_MIN_ROWS) nt = bh / BP_K42_MIN_ROWS;
    uint64_t by_work = work / ((uint64_t)KRIPTA_K42_MIN_WORK / 2u);
    if ((uint64_t)nt > by_work) nt = (int)by_work;
    return nt < 2 ? 1 : nt;
}

/* La caja del dispositivo a la que llega el lote; false si no llega a ninguna. */
static bool bp_k42_caja_lote(const bp_rect_batch *rb, float half_w, const bp_surface *surf, int c[4]) {
    bp_k42_caja caja;
    bp_k42_caja_ini(&caja);
    for (int i = 0; i < rb->len; i++) {
        float x0, y0, x1, y1;
        bp_rect_batch_get(rb, i, &x0, &y0, &x1, &y1);
        bp_k42_caja_mas(&caja, x0, y0, x1, y1);
    }
    return bp_k42_caja_px(&caja, half_w, surf->w, surf->h, &c[0], &c[1], &c[2], &c[3]);
}

/* Los píxeles que recorre el lote pieza a pieza, sin mirar el recorte. Si el recorte corta la caja, ir así solo sale a cuenta cuando no
 * son más que los de la caja cortada: unas líneas largas y separadas, sí; un fondo de página recortado a algo pequeño, no. */
static double bp_k42_suelto(const bp_rect_batch *rb, bool stroke, float half_w, const bp_surface *surf) {
    const double borde = 2.0 * half_w, grueso = borde + 2.0;
    double n = 0.0;
    for (int i = 0; i < rb->len; i++) {
        float x0, y0, x1, y1;
        bp_rect_batch_get(rb, i, &x0, &y0, &x1, &y1);
        const double w = fmin(fabs((double)x1 - x0) + borde, surf->w) + 2.0, h = fmin(fabs((double)y1 - y0) + borde, surf->h) + 2.0;
        n += stroke ? fmin(2.0 * grueso * (w + h), w * h) : w * h;
    }
    return n;
}

/* Returns false only when the coverage plane cannot be allocated, as K0 does. With the deferred canvas of
 * this interpreter pending (BG1), the batch goes to its display list instead; if it cannot, the canvas is
 * painted first. The plane covers only the device box of the batch (bp_k42_caja_px), which holds every cell
 * the rectangles reach, and the bands split the rows of that box. */
static bool bp_k42_run(const bp_rect_batch *rb, const bp_surface *surf, const bp_gstate *gs,
                       bool stroke, float half_w, float r, float g, float b, float alpha, int num_threads,
                       int depth) {
#if defined(KRIPTA_B1) || defined(KRIPTA_GU1)
    bp_bg1_lienzo *ld = bp_bg1_activo(surf, depth);
    if (ld) {
        if (bp_ld_meter_rects(ld, rb, gs->clip_mask, stroke, half_w, r, g, b, alpha)) return true;
        bp_ld_vaciar_para(ld, gs);
        if (!stroke && bp_c1_rects(rb, gs)) return true; /* con los recortes hechos, el lote puede estar abierto */
    }
#endif
    const uint8_t *const clip_mask = gs->clip_mask; /* al vaciar el lienzo pueden haberse hecho sus recortes */
    bp_k42_caja caja;
    bp_k42_caja_ini(&caja);
    for (int i = 0; i < rb->len; i++) {
        float x0, y0, x1, y1;
        bp_rect_batch_get(rb, i, &x0, &y0, &x1, &y1);
        bp_k42_caja_mas(&caja, x0, y0, x1, y1);
    }
    int bx0, by0, bx1, by1;
    if (!bp_k42_caja_px(&caja, half_w, surf->w, surf->h, &bx0, &by0, &bx1, &by1)) return true;
    bool corta = false; /* fuera de la caja del recorte la máscara es 0: un fondo de página recortado a algo pequeño cuesta lo pequeño */
    if (clip_mask && gs->clip_caja_de == clip_mask) {
        const int *c = gs->clip_caja;
        corta = c[0] > bx0 || c[1] > by0 || c[2] < bx1 || c[3] < by1;
        if (bx0 < c[0]) bx0 = c[0];
        if (by0 < c[1]) by0 = c[1];
        if (bx1 > c[2]) bx1 = c[2];
        if (by1 > c[3]) by1 = c[3];
        if (bx0 >= bx1 || by0 >= by1) return true;
    }
    int bw = bx1 - bx0, bh = by1 - by0;
    int nt = bp_k42_plan(rb, bw, bh, num_threads);
    /* Pocas piezas y quizá lejos unas de otras: solo sus filas. */
    if (nt == 1 && rb->len <= bh / 8 && (!corta || bp_k42_suelto(rb, stroke, half_w, surf) <= (double)bw * (double)bh)) {
        const float rgb[3] = {r, g, b};
        return stroke ? BP_X86_FN(bp_lote_px_trazar)(rb, clip_mask, surf, rgb, alpha, half_w, num_threads)
                      : BP_X86_FN(bp_lote_px_rellenar)(rb, clip_mask, surf, rgb, alpha, num_threads);
    }
    uint16_t *cov = (uint16_t *)calloc((size_t)bw * (size_t)bh, sizeof(uint16_t));
    if (!cov) return false;
    bp_k42_job jobs[KRIPTA_K42_MAXT];
    pthread_t tids[KRIPTA_K42_MAXT];
    bool tok[KRIPTA_K42_MAXT] = {0};
    for (int t = 0; t < nt; t++) {
        jobs[t] = (bp_k42_job){
            .rb = rb, .surf = surf, .clip_mask = clip_mask,
            .cov = cov, .paso = (size_t)bw, .fila0 = by0, .col0 = bx0, .col1 = bx1,
            .r = r, .g = g, .b = b, .alpha = alpha,
            .half_w = half_w, .stroke = stroke,
            .row0 = by0 + (int)(((int64_t)bh * t) / nt),
            .row1 = by0 + (int)(((int64_t)bh * (t + 1)) / nt)
        };
    }
    for (int t = 1; t < nt; t++) {
        if (bp_pthread_create_small(&tids[t], BP_X86_FN(bp_k42_worker), &jobs[t]) == 0) {
            tok[t] = true;
        } else {
            BP_X86_FN(bp_k42_worker)(&jobs[t]); /* Same result, this band just runs on the caller. */
        }
    }
    BP_X86_FN(bp_k42_worker)(&jobs[0]);
    for (int t = 1; t < nt; t++) {
        if (tok[t]) pthread_join(tids[t], NULL);
    }
    free(cov);
    return true;
}

/* Where bp_rect_batch_paint_fill / _stroke would paint the batch, the same coverage and composite
 * by bands; otherwise their K0 answer. */
static bool bp_k42_paint_fill(const bp_rect_batch *rb, const bp_gstate *gs, bp_surface *surf, int num_threads,
                              int depth) {
    if (rb->len <= 0 || gs->fill_cs == BP_CS_PATTERN || gs->smask_dict != NULL || gs->bm != BP_BM_NORMAL) {
        return bp_rect_batch_paint_fill(rb, gs, surf);
    }
    bp_rs_ante(gs);
    return bp_k42_run(rb, surf, gs, false, 0.0f,
                      gs->fill_rgb[0], gs->fill_rgb[1], gs->fill_rgb[2], gs->fill_alpha, num_threads, depth);
}

static bool bp_k42_paint_stroke(const bp_rect_batch *rb, const bp_gstate *gs, bp_surface *surf, int num_threads,
                                int depth) {
    if (rb->len <= 0 || rb->degenerados > 0 || gs->dash_len > 0 || gs->smask_dict != NULL || gs->bm != BP_BM_NORMAL ||
        bp_trazo_deformado(gs->ctm, gs->line_width, surf->muestras)) {
        return bp_rect_batch_paint_stroke(rb, gs, surf);
    }
    float half_w, eff_alpha;
    bp_trazo_grosor(gs, &half_w, &eff_alpha);
    if (eff_alpha <= 1e-6f) return true;
    if (gs->aplazado) {
        int c[4];
        if (!bp_k42_caja_lote(rb, half_w, surf, c) || bp_ld_ante(gs, surf, depth, c, BP_LD_DURO)) return true;
    }
    bp_rs_ante(gs);
    return bp_k42_run(rb, surf, gs, true, half_w,
                      gs->stroke_rgb[0], gs->stroke_rgb[1], gs->stroke_rgb[2], eff_alpha, num_threads, depth);
}
