/* SPDX-License-Identifier: AGPL-3.0-only */
/* Kripta Studios, 2026-12-18. Contribution to the Kret 0.1.0 derivative (no0bie).
 *
 * A70. Row-band painting of the pbin replay, for pages with a lot of content.
 * Included by bp_render.c only with KRIPTA_A70, right after kripta_rects_franjas.inc. Forward
 * declarations live before bp_paint_fill.
 *
 * While a registry is active, the coordinating thread (the one that replays pbin chunks)
 * does not touch the page surface. Every paint operation that reaches the surface is
 * appended, already resolved, to a display log: single-pixel composites, path fills, thin
 * strokes, rectangle batches and dot runs, each with its colour, alpha, blend mode and the
 * clip mask pointer in force. N band workers own disjoint row bands [h*i/N, h*(i+1)/N) and
 * walk the same log in the same order, painting only their rows with the K0 routines (or
 * their band entry points in bp_rast.c).
 *
 * Why the RGB is K0's. A pixel belongs to exactly one band. Its owner applies to it the
 * operations of the log in log order, which is K0's order, through the same arithmetic:
 *   - PIX: the coordinator runs K0's code up to the final bp_composite_pixel call; the
 *     worker makes that call with the same arguments.
 *   - FILL: bp_a70_fill_band = K0's fast path 1 (one pixel) or K0's edge list over the
 *     whole surface plus scanline_fill_worker on the band rows, as K0 does with threads.
 *   - STROKE: only widths below 2 px and not the translucent union route; there every
 *     primitive evaluates each pixel from its own row (see bp_a70_stroke_band).
 *   - RECTS: bp_k42_worker (already exact against bp_rect_batch_paint_*) on the band,
 *     with a per-worker coverage plane; only the pixel box of the batch is written and
 *     zeroed after use.
 *   - PUNTOS / PUNTOS_FIN: a run of opaque sub-pixel round dots (kripta_puntos_racha.inc) as
 *     device centres; each worker ORs their masks into the plane of its band
 *     (bp_puntos_plano, the same per-dot masks as the other routes) and composites it at
 *     PUNTOS_FIN, which the coordinator queues when the run closes. TRAMOS: the same for
 *     dots whose covered samples a reader thread has already worked out, as spans. The run
 *     is closed before any other paint is queued, so FIN always follows its dots directly.
 *   - SERIE: straight butt strokes of one ink that are painted together (kripta_trazo_trama.inc),
 *     whatever their width, or a loose one; each row is worked out on its own.
 *   - CEDIDO: a huge thin opaque stroke that keeps its path (see "trazos cedidos"); each worker
 *     paints the pieces of its band, helped by a few extra threads, before going on.
 * Text outlines are queued as FILL and STROKE like any path.
 * Anything else that reaches the surface (patterns, soft masks, shadings, XObjects, wide
 * strokes, huge paths, other surfaces) takes the direct route: drain the log (every worker
 * has painted everything queued), clear the thread-local registry, run the K0 call on the
 * coordinator, restore it.
 * Clip masks: the coordinator still builds them (they are state, not surface). A mask
 * referenced by queued operations is never written or freed in place: a new clip on an
 * owned mask is applied to a copy (copy-on-write), and masks released by Q are retired
 * to the current log block and freed when every worker has left that block.
 * Floating point: the copied fragments (fast path 1, stroke preamble) are textual copies;
 * under -ffast-math a copy may in principle be contracted differently, so a change to them
 * must be checked by comparing the RGB byte by byte.
 *
 * Memory: log blocks of 1 MiB, bounded by KRIPTA_A70_MAX_MIB (backpressure: the
 * coordinator waits for the workers), plus one w*h uint16 coverage plane per worker and,
 * from the first dot run on, the dot mask tiles of each band (at most the lote's cap,
 * BP_PUNTOS_MAX_TESELAS, per worker). The paths of the CEDIDO strokes have a limit of their own.
 * Activation (a70_start): pbin page with at least KRIPTA_A70_MIN_COMP_MIB of compressed
 * content, num_threads >= 4, enough rows per band (A70_MIN_ROWS). */
#ifndef KRIPTA_K42
#error "A70 reuses the K42 band kernel: KRIPTA_A70 requires KRIPTA_K42"
#endif
#ifndef KRIPTA_PUNTOS
#error "A70 queues the dot runs of KRIPTA_PUNTOS: KRIPTA_A70 requires KRIPTA_PUNTOS"
#endif
#if KRIPTA_A70_MAXT < 2 || KRIPTA_A70_MAXT > 16
#error "A70 supports 2..16 band workers"
#endif
#if KRIPTA_A70_MAX_MIB < 8 || KRIPTA_A70_MAX_MIB > 512
#error "A70 log budget must be 8..512 MiB"
#endif
#if KRIPTA_A70_MIN_COMP_MIB < 0 || KRIPTA_A70_MIN_COMP_MIB > 4096
#error "A70 activation threshold must be 0..4096 MiB"
#endif

#define A70_BLOCK_BYTES ((size_t)1 << 20)
#define A70_BLK_SOBRAN  16 /* bloques ya pintados que se guardan: usar otra vez su memoria no cuesta fallos de página */
#define A70_PUB_OPS     64u   /* operaciones por publicación mientras todos los trabajadores pintan */
/* ... y como mucho, mientras haya que despertar a alguno. Solo crece en Linux, donde despertar a un hilo cuesta
 * decenas de microsegundos; donde es barato (macOS) compensa más que el trabajador empiece cuanto antes. */
#if defined(__linux__)
#define A70_PUB_OPS_MAX 4096u
#else
#define A70_PUB_OPS_MAX A70_PUB_OPS
#endif
#define A70_PUB_OP_LOG2 11    /* la publicación también se cierra a 2 KiB de registro por operación del lote */
#define A70_PIX_RUN     512u
#define A70_PUNTOS_RUN  4096u
#define A70_MAX_PTS     65536
#define A70_MIN_ROWS    64
#define A70_COV_MAX     ((size_t)128 << 20)
/* Trazos cedidos: trozos en que se parte la banda de cada trabajador, hilos de más y memoria de sus rutas. */
#define A70_CED_TROZOS  12
#define A70_CED_HILOS   8
#define A70_CED_BYTES   ((size_t)192 << 20)
#define A70_AL(n)       (((size_t)(n) + 7u) & ~(size_t)7u)

enum { A70_PIX = 1, A70_FILL, A70_STROKE, A70_RECTS, A70_PUNTOS, A70_TRAMOS, A70_PUNTOS_FIN, A70_SERIE, A70_CEDIDO, A70_CONTORNO };

typedef struct a70_hdr {
    uint32_t kind;
    uint32_t size;      /* bytes of this record, header included, multiple of 8 */
    int32_t y0, y1;     /* conservative row range [y0, y1) */
} a70_hdr;

typedef struct a70_px {
    int32_t idx;
    float r, g, b, a;
    int32_t bm;
} a70_px;

typedef struct a70_op_pix {
    a70_hdr h;
    uint32_t n, pad;    /* followed by a70_px[n] */
} a70_op_pix;

typedef struct a70_op_fill {
    a70_hdr h;
    bp_mat ctm;
    const uint8_t *clip;
    float r, g, b, a;
    int32_t bm, eo, pt_len, sub_len; /* followed by bp_pt[pt_len], bp_subpath[sub_len] */
} a70_op_fill;

/* Un contorno que se rellena de un color y no está en el registro: es de un trozo, y se retira con un bloque de después
 * (bp_texto_retirar). */
typedef struct a70_contorno {
    bp_mat ctm;
    int32_t pt_len, sub_len; /* followed by bp_pt[pt_len], bp_subpath[sub_len] */
} a70_contorno;
typedef struct a70_op_contorno {
    a70_hdr h;
    const a70_contorno *c;
    const uint8_t *clip;
    float r, g, b, a;
} a70_op_contorno;

typedef struct a70_op_stroke {
    a70_hdr h;
    bp_mat ctm;
    const uint8_t *clip;
    double lw, miter, phase;
    double dash[16];
    float r, g, b, a;
    bool borde_fino;
    int32_t bm, cap, join, dash_len, pt_len, sub_len; /* followed by points, subpaths */
} a70_op_stroke;

typedef struct a70_op_rects {
    a70_hdr h;
    const uint8_t *clip;
    float r, g, b, alpha, half_w;
    int32_t x0, x1;               /* columns the batch can reach; its rows, in h */
    int32_t stroke, use_f32, len; /* followed by bp_dev_rect[len] or bp_dev_rect16[len] */
} a70_op_rects;

typedef struct a70_op_puntos {
    a70_hdr h;
    const uint8_t *clip;
    bp_punto_forma forma;
    uint32_t forma_id;  /* that of the lote: a record holds dots of one shape */
    float r, g, b;
    uint32_t n;         /* followed by float[2 n]: device centres x, y */
} a70_op_puntos;

typedef struct a70_op_tramos {
    a70_hdr h;
    const uint8_t *clip;
    float r, g, b;
    uint32_t n;         /* followed by bp_punto_tramo[n] */
} a70_op_tramos;

typedef struct a70_op_serie {
    a70_hdr h;
    const uint8_t *clip;
    const bp_trama *tramas; /* its pieces are retired with the block */
    int32_t n, pad;         /* followed by bp_v4_trazo[n] */
} a70_op_serie;

/* Un trazo cedido: los trozos i*trozos .. (i+1)*trozos-1 son la banda del trabajador i. Todo, bajo mu_ced. */
typedef struct a70_cedido {
    struct a70_cedido *sig;
    bp_trazo_cedido *t;
    size_t bytes;
    int trozos;
    int prox[KRIPTA_A70_MAXT], hechos[KRIPTA_A70_MAXT];
    bool abierta[KRIPTA_A70_MAXT]; /* su trabajador ha llegado: lo anterior de esa banda ya está pintado */
    int pasados;                   /* trabajadores que han acabado su banda */
} a70_cedido;

typedef struct a70_op_cedido {
    a70_hdr h;
    a70_cedido *c;
} a70_op_cedido;

typedef struct a70_blk {
    struct a70_blk *next;
    size_t cap, used, sealed, acct;
    int done;
    int n_frees, cap_frees;
    void **frees;
    size_t frees_bytes;
} a70_blk;
#define A70_BLK_HDR A70_AL(sizeof(a70_blk))
#define A70_BLK_DATA(bk) ((uint8_t *)(bk) + A70_BLK_HDR)

typedef struct a70_worker {
    struct a70_reg *reg;
    pthread_t tid;
    bool started;
    int y0, y1;
    uint64_t done_seq;
    uint16_t *cov;
    bp_puntos_plano puntos; /* masks of the open dot run, band rows only */
} a70_worker;

struct a70_reg {
    bp_surface *surf;
    int nw;
    a70_worker w[KRIPTA_A70_MAXT];
    pthread_mutex_t mu;
    pthread_cond_t cv_work, cv_prog;
    /* coordinator only */
    a70_blk *first, *cur;
    a70_op_pix *run;
    a70_op_puntos *puntos;  /* unpublished dots record: it may grow in place */
    bool puntos_pend;       /* dots queued since the last PUNTOS_FIN */
    uint64_t seq;
    size_t unpub_bytes;
    uint32_t unpub_ops, pub_ops;
    /* shared, under mu */
    a70_blk *tail_blk;
    size_t tail_off;
    uint64_t tail_seq;
    size_t bytes_live, budget;
    int n_live_blocks, n_waiting;
    a70_blk *sobran; /* de A70_BLOCK_BYTES */
    int n_sobran;
    bool closing, coord_waiting;
    /* trazos cedidos */
    int hilos, n_ayuda; /* coordinator only */
    pthread_t ayuda[A70_CED_HILOS];
    pthread_mutex_t mu_ced;
    pthread_cond_t cv_trozos, cv_ced; /* hay trozos que tomar; se ha acabado una banda o un trazo */
    a70_cedido *cedidos;              /* en el orden del registro */
    size_t ced_bytes, ced_max;
    bool ced_fin;
};

static void a70_blk_free_locked(a70_reg *r, a70_blk *bk) {
    for (int i = 0; i < bk->n_frees; i++) free(bk->frees[i]);
    free(bk->frees);
    r->bytes_live -= bk->acct + bk->frees_bytes;
    r->n_live_blocks--;
    if (bk->cap == A70_BLOCK_BYTES && r->n_sobran < A70_BLK_SOBRAN) {
        bk->next = r->sobran;
        r->sobran = bk;
        r->n_sobran++;
        return;
    }
    free(bk);
}

/* Make the log visible to the workers up to the current end. Closes the open pixel run.
 * El lote entre publicaciones se adapta a los trabajadores: publicar con alguno dormido obliga
 * a despertarlo (una llamada al sistema), y un trabajador que duerme va al día con el
 * coordinador, así que el lote se dobla hasta A70_PUB_OPS_MAX; cuando todos están pintando
 * publicar no cuesta nada y el lote vuelve a A70_PUB_OPS. */
static void a70_publish(a70_reg *r) {
    r->run = NULL;
    r->puntos = NULL;
    pthread_mutex_lock(&r->mu);
    r->tail_blk = r->cur;
    r->tail_off = r->cur->used;
    r->tail_seq = r->seq;
    if (r->n_waiting == 0) {
        r->pub_ops = A70_PUB_OPS;
    } else {
        if (r->pub_ops < A70_PUB_OPS_MAX) r->pub_ops *= 2u;
        pthread_cond_broadcast(&r->cv_work);
    }
    pthread_mutex_unlock(&r->mu);
    r->unpub_bytes = 0;
    r->unpub_ops = 0;
}

/* Wait until every worker has painted everything queued so far. */
static void a70_drain(a70_reg *r) {
    a70_publish(r);
    pthread_mutex_lock(&r->mu);
    for (;;) {
        bool all = true;
        for (int i = 0; i < r->nw; i++) {
            if (r->w[i].done_seq < r->tail_seq) { all = false; break; }
        }
        if (all) break;
        r->coord_waiting = true;
        pthread_cond_wait(&r->cv_prog, &r->mu);
    }
    r->coord_waiting = false;
    pthread_mutex_unlock(&r->mu);
}

/* Seal the current block and open a new one of at least `sz` bytes. Before allocating,
 * wait (backpressure) while the live log plus retired masks exceed the budget. */
static bool a70_new_block(a70_reg *r, size_t sz) {
    a70_blk *c = r->cur;
    size_t cap = sz > A70_BLOCK_BYTES ? sz : A70_BLOCK_BYTES;
    size_t acct = A70_BLK_HDR + cap;
    a70_publish(r);
    pthread_mutex_lock(&r->mu);
    if (r->bytes_live + acct > r->budget && r->n_live_blocks > 1) {
        while (r->bytes_live + acct > r->budget && r->n_live_blocks > 1) {
            r->coord_waiting = true;
            pthread_cond_wait(&r->cv_prog, &r->mu);
        }
        r->coord_waiting = false;
    }
    a70_blk *nb = cap == A70_BLOCK_BYTES ? r->sobran : NULL;
    if (nb) {
        r->sobran = nb->next;
        r->n_sobran--;
    }
    pthread_mutex_unlock(&r->mu);
    if (!nb) nb = (a70_blk *)malloc(acct);
    if (!nb) return false;
    memset(nb, 0, sizeof(*nb));
    nb->cap = cap;
    nb->acct = acct;
    c->sealed = c->used;
    c->next = nb;
    r->cur = nb;
    pthread_mutex_lock(&r->mu);
    r->bytes_live += acct;
    r->n_live_blocks++;
    pthread_mutex_unlock(&r->mu);
    /* Moves the tail to the new block, as one more step of the sequence: workers that wait at the end of the old
     * block wake up and leave it, even if nothing is queued before the next block (masks retired by Q alone). */
    r->seq++;
    a70_publish(r);
    return true;
}

/* Room for `sz` more bytes at the end of the current block (new block if needed). */
static bool a70_reserve(a70_reg *r, size_t sz) {
    if (r->cur->used + sz <= r->cur->cap) return true;
    return a70_new_block(r, sz);
}

/* New record of `sz` bytes, or NULL (allocation failure: caller takes the direct route). */
static void *a70_begin(a70_reg *r, uint32_t kind, size_t sz, int y0, int y1) {
    sz = A70_AL(sz);
    if (sz > UINT32_MAX) return NULL;
    r->run = NULL;
    r->puntos = NULL;
    if (!a70_reserve(r, sz)) return NULL;
    a70_hdr *h = (a70_hdr *)(A70_BLK_DATA(r->cur) + r->cur->used);
    h->kind = kind;
    h->size = (uint32_t)sz;
    h->y0 = y0;
    h->y1 = y1;
    return h;
}

static void a70_commit(a70_reg *r, void *rec) {
    a70_hdr *h = (a70_hdr *)rec;
    r->cur->used += h->size;
    r->seq++;
    r->unpub_bytes += h->size;
    r->unpub_ops++;
    if (r->unpub_ops >= r->pub_ops || r->unpub_bytes >> A70_PUB_OP_LOG2 >= r->pub_ops) a70_publish(r);
}

static void a70_direct_begin(a70_reg *r) {
    a70_drain(r);
    a70_tls = NULL;
}

static void a70_direct_end(a70_reg *r) {
    a70_tls = r;
}

/* ---- coordinator side: recording ---- */

static void a70_pix(a70_reg *r, int idx, float cr, float cg, float cb, float ca, bp_blend_mode bm) {
    int row = idx / r->surf->w;
    a70_op_pix *run = r->run;
    if (run && run->n < A70_PIX_RUN && r->cur->used + sizeof(a70_px) <= r->cur->cap) {
        a70_px *e = (a70_px *)(A70_BLK_DATA(r->cur) + r->cur->used);
        *e = (a70_px){idx, cr, cg, cb, ca, (int32_t)bm};
        run->n++;
        run->h.size += (uint32_t)sizeof(a70_px);
        r->cur->used += sizeof(a70_px);
        r->unpub_bytes += sizeof(a70_px);
        if (row < run->h.y0) run->h.y0 = row;
        if (row + 1 > run->h.y1) run->h.y1 = row + 1;
        return;
    }
    a70_op_pix *op = (a70_op_pix *)a70_begin(r, A70_PIX, sizeof(a70_op_pix) + sizeof(a70_px), row, row + 1);
    if (!op) {
        /* No memory for the log: same composite on the coordinator, after a drain. */
        a70_direct_begin(r);
        bp_composite_pixel(r->surf, idx, cr, cg, cb, ca, bm);
        a70_direct_end(r);
        return;
    }
    op->n = 1;
    op->pad = 0;
    a70_px *e = (a70_px *)(op + 1);
    *e = (a70_px){idx, cr, cg, cb, ca, (int32_t)bm};
    a70_commit(r, op);
    if (r->unpub_ops != 0) r->run = op; /* still unpublished: it may grow in place */
}

/* Row range of a path under ctm, with two rows of slack, clamped to the surface. */
static void a70_path_rows(const bp_path *path, bp_mat ctm, double pad, int h, int *y0, int *y1) {
    double miny = 1e300, maxy = -1e300;
    for (int i = 0; i < path->pt_len; i++) {
        double dx, dy;
        bp_mat_apply(ctm, path->pts[i].x, path->pts[i].y, &dx, &dy);
        if (dy < miny) miny = dy;
        if (dy > maxy) maxy = dy;
    }
    if (!(miny <= maxy) || !(miny > -1e9) || !(maxy < 1e9)) {
        *y0 = 0;
        *y1 = h;
        return;
    }
    double a = floor(miny - pad) - 2.0;
    double b = ceil(maxy + pad) + 2.0;
    *y0 = a < 0.0 ? 0 : (a > (double)h ? h : (int)a);
    *y1 = b < 0.0 ? 0 : (b > (double)h ? h : (int)b);
}

static void a70_copy_path(void *dst, const bp_path *path) {
    uint8_t *p = (uint8_t *)dst;
    if (path->pt_len > 0) memcpy(p, path->pts, (size_t)path->pt_len * sizeof(bp_pt));
    p += A70_AL((size_t)path->pt_len * sizeof(bp_pt));
    if (path->sub_len > 0) memcpy(p, path->subs, (size_t)path->sub_len * sizeof(bp_subpath));
}

static size_t a70_path_bytes(const bp_path *path) {
    return A70_AL((size_t)path->pt_len * sizeof(bp_pt)) + A70_AL((size_t)path->sub_len * sizeof(bp_subpath));
}

/* True when the fill has been queued, or K0 would paint nothing. False: direct route. */
static bool a70_try_fill(a70_reg *r, const bp_gstate *gs, const bp_path *path, bool even_odd,
                         bp_surface *surf, int num_threads) {
    if (surf != r->surf) return false;
    if (gs->fill_cs == BP_CS_PATTERN && gs->fill_pat_name[0]) return false;
    if (gs->smask_dict != NULL) return false;
    if (path->sub_len >= 1000 || path->pt_len > A70_MAX_PTS) return false;
    if (bp_rast_caro(path, gs->ctm, surf->w, surf->h)) return false; /* con 1 hilo lo pinta KR */
    if (!(num_threads > 2 || path->pt_len < 200000 || surf->h < 256)) return false;
    if (path->sub_len == 0 || gs->fill_alpha <= 1e-7f) return true;
    int y0, y1;
    a70_path_rows(path, gs->ctm, 0.0, surf->h, &y0, &y1);
    if (y0 >= y1) return true;
    a70_op_fill *op = (a70_op_fill *)a70_begin(r, A70_FILL, A70_AL(sizeof(a70_op_fill)) + a70_path_bytes(path), y0, y1);
    if (!op) return false;
    op->ctm = gs->ctm;
    op->clip = gs->clip_mask;
    op->r = gs->fill_rgb[0];
    op->g = gs->fill_rgb[1];
    op->b = gs->fill_rgb[2];
    op->a = gs->fill_alpha;
    op->bm = (int32_t)gs->bm;
    op->eo = even_odd ? 1 : 0;
    op->pt_len = path->pt_len;
    op->sub_len = path->sub_len;
    a70_copy_path((uint8_t *)op + A70_AL(sizeof(a70_op_fill)), path);
    a70_commit(r, op);
    return true;
}

static bool a70_try_stroke(a70_reg *r, const bp_gstate *gs, const bp_path *path, bp_surface *surf) {
    if (surf != r->surf || gs->smask_dict != NULL) return false;
    if (path->pt_len > A70_MAX_PTS || gs->dash_len < 0 || gs->dash_len > 16) return false;
    double hw = 0.0;
    if (!bp_a70_stroke_band(path, gs->ctm, gs->line_width, gs->line_cap, gs->line_join, gs->miter_limit,
                            gs->dash_arr, gs->dash_len, gs->dash_phase,
                            gs->stroke_rgb[0], gs->stroke_rgb[1], gs->stroke_rgb[2], gs->stroke_alpha,
                            gs->bm, gs->clip_mask, surf, 0, surf->h, true, &hw)) {
        return false;
    }
    if (hw <= 0.0) return true; /* K0 paints nothing */
    int y0, y1;
    a70_path_rows(path, gs->ctm, 2.0 * hw + 2.0, surf->h, &y0, &y1);
    if (y0 >= y1) return true;
    a70_op_stroke *op = (a70_op_stroke *)a70_begin(r, A70_STROKE, A70_AL(sizeof(a70_op_stroke)) + a70_path_bytes(path), y0, y1);
    if (!op) return false;
    op->ctm = gs->ctm;
    op->clip = gs->clip_mask;
    op->lw = gs->line_width;
    op->miter = gs->miter_limit;
    op->phase = gs->dash_phase;
    memcpy(op->dash, gs->dash_arr, sizeof(op->dash));
    op->r = gs->stroke_rgb[0];
    op->g = gs->stroke_rgb[1];
    op->b = gs->stroke_rgb[2];
    op->a = gs->stroke_alpha;
    op->bm = (int32_t)gs->bm;
    op->cap = gs->line_cap;
    op->join = gs->line_join;
    op->dash_len = gs->dash_len;
    op->borde_fino = path->borde_fino;
    op->pt_len = path->pt_len;
    op->sub_len = path->sub_len;
    a70_copy_path((uint8_t *)op + A70_AL(sizeof(a70_op_stroke)), path);
    a70_commit(r, op);
    return true;
}

/* ---- trazos cedidos (Kripta Studios, 2026-12-25) ----
 * Un trazo de cientos de miles de tramos no se copia al registro, y por la ruta directa el coordinador esperaba a los
 * trabajadores y luego a que se pintara. Aquí la ruta cambia de dueño: el coordinador apunta qué subtrayectos tocan cada
 * trozo, encola el trazo y sigue con el contenido. Cada trabajador, al llegar a él, abre su banda, y sus trozos los toman él,
 * los demás que estén en el trazo y unos hilos de ayuda; no sigue hasta que su banda está entera, así que en cada píxel el
 * orden es el del registro. El último en acabar suelta la ruta. La máscara de recorte no se libera antes: el trazo está en
 * un bloque que ningún trabajador ha dejado. */

/* El primer trozo por tomar de una banda abierta, empezando por la banda pref. Bajo mu_ced. */
static a70_cedido *a70_ced_buscar(const a70_reg *r, int pref, int *banda) {
    for (a70_cedido *c = r->cedidos; c; c = c->sig) {
        for (int k = 0; k < r->nw; k++) {
            const int i = (pref + k) % r->nw;
            if (c->abierta[i] && c->prox[i] < c->trozos) {
                *banda = i;
                return c;
            }
        }
    }
    return NULL;
}

/* Pinta el siguiente trozo de la banda i. Entra y sale con mu_ced tomado. */
static void a70_ced_trozo(a70_reg *r, a70_cedido *c, int i) {
    const int q = i * c->trozos + c->prox[i]++;
    pthread_mutex_unlock(&r->mu_ced);
    bp_trazo_cedido_pintar(c->t, q);
    pthread_mutex_lock(&r->mu_ced);
    if (++c->hechos[i] == c->trozos) pthread_cond_broadcast(&r->cv_ced);
}

static void *a70_ced_ayudar(void *arg) {
    bp_hilo_ir_detras();
    a70_reg *r = (a70_reg *)arg;
    pthread_mutex_lock(&r->mu_ced);
    while (!r->ced_fin) {
        int i;
        a70_cedido *c = a70_ced_buscar(r, 0, &i);
        if (c) a70_ced_trozo(r, c, i);
        else pthread_cond_wait(&r->cv_trozos, &r->mu_ced);
    }
    pthread_mutex_unlock(&r->mu_ced);
    return NULL;
}

/* El trabajador yo llega al trazo c: vuelve con su banda pintada. */
static void a70_ced_pasar(a70_reg *r, a70_cedido *c, int yo) {
    pthread_mutex_lock(&r->mu_ced);
    c->abierta[yo] = true;
    pthread_cond_broadcast(&r->cv_trozos);
    while (c->hechos[yo] < c->trozos) {
        int i = yo;
        a70_cedido *o = c->prox[yo] < c->trozos ? c : a70_ced_buscar(r, yo, &i);
        if (o) a70_ced_trozo(r, o, i);
        else pthread_cond_wait(&r->cv_ced, &r->mu_ced);
    }
    const bool ultimo = ++c->pasados == r->nw;
    if (ultimo) {
        a70_cedido **p = &r->cedidos;
        while (*p != c) p = &(*p)->sig;
        *p = c->sig;
    }
    pthread_mutex_unlock(&r->mu_ced);
    if (!ultimo) return;
    const size_t bytes = c->bytes;
    bp_trazo_cedido_soltar(c->t);
    free(c);
    pthread_mutex_lock(&r->mu_ced);
    r->ced_bytes -= bytes;
    pthread_cond_broadcast(&r->cv_ced);
    pthread_mutex_unlock(&r->mu_ced);
}

/* true si el trazo ha quedado encolado con su ruta, que entonces está vacía. false: ruta directa, con path como estaba. */
static bool a70_ceder_trazo(a70_reg *r, const bp_gstate *gs, bp_path *path, bp_surface *surf) {
    if (bp_ruta_suelta != path || surf != r->surf || gs->smask_dict || gs->dash_len != 0 || gs->bm != BP_BM_NORMAL) return false;
    /* La ruta y las listas de sus trozos (trazo_bandas_preparar: dos bytes y hasta cuatro índices por subtrayecto). */
    const size_t bytes = a70_path_bytes(path) + (size_t)path->sub_len * (2u + 4u * sizeof(uint32_t));
    if (bytes > r->ced_max) return false;
    int trozos = surf->h / r->nw / 8;
    if (trozos > A70_CED_TROZOS) trozos = A70_CED_TROZOS;
    a70_op_cedido *op = (a70_op_cedido *)a70_begin(r, A70_CEDIDO, sizeof(*op), 0, surf->h);
    a70_cedido *c = op ? (a70_cedido *)calloc(1, sizeof(*c)) : NULL;
    if (!c) return false;
    /* Los anteriores están publicados: se acaban sin que haga falta nada más del coordinador. */
    pthread_mutex_lock(&r->mu_ced);
    while (r->ced_bytes + bytes > r->ced_max) pthread_cond_wait(&r->cv_ced, &r->mu_ced);
    r->ced_bytes += bytes;
    pthread_mutex_unlock(&r->mu_ced);
    c->t = bp_trazo_ceder(path, gs->ctm, gs->line_width, gs->line_cap, gs->line_join, gs->miter_limit, gs->stroke_rgb[0],
                          gs->stroke_rgb[1], gs->stroke_rgb[2], gs->stroke_alpha, gs->clip_mask, surf, r->nw * trozos, r->hilos);
    c->bytes = bytes;
    c->trozos = trozos;
    pthread_mutex_lock(&r->mu_ced);
    if (c->t) {
        a70_cedido **p = &r->cedidos;
        while (*p) p = &(*p)->sig;
        *p = c;
    } else {
        r->ced_bytes -= bytes;
    }
    pthread_mutex_unlock(&r->mu_ced);
    if (!c->t) {
        free(c);
        return false;
    }
    /* Los hilos de ayuda, con el primero. Si alguno no arranca, los trozos los pintan los demás. */
    int ayuda = r->hilos - 1 - r->nw;
    if (ayuda > A70_CED_HILOS) ayuda = A70_CED_HILOS;
    while (r->n_ayuda < ayuda && bp_pthread_create_small(&r->ayuda[r->n_ayuda], a70_ced_ayudar, r) == 0) r->n_ayuda++;
    op->c = c;
    a70_commit(r, op);
    a70_publish(r);
    return true;
}

/* Same contract as bp_rect_batch_paint_fill / _stroke (true = batch consumed). */
static bool a70_try_rects(a70_reg *r, const struct bp_rect_batch *rb, const bp_gstate *gs,
                          bp_surface *surf, bool stroke) {
    float cr, cg, cb, alpha, half_w = 0.0f;
    if (!stroke) {
        if (rb->len <= 0 || gs->fill_cs == BP_CS_PATTERN || gs->smask_dict != NULL || gs->bm != BP_BM_NORMAL) {
            return false;
        }
        cr = gs->fill_rgb[0]; cg = gs->fill_rgb[1]; cb = gs->fill_rgb[2];
        alpha = gs->fill_alpha;
    } else {
        if (rb->len <= 0 || gs->dash_len > 0 || gs->smask_dict != NULL || gs->bm != BP_BM_NORMAL ||
            bp_trazo_deformado(gs->ctm, gs->line_width, surf->muestras)) {
            return false;
        }
        bp_trazo_grosor(gs, &half_w, &alpha);
        if (alpha <= 1e-6f) return true;
        cr = gs->stroke_rgb[0]; cg = gs->stroke_rgb[1]; cb = gs->stroke_rgb[2];
    }
    bp_k42_caja caja;
    bp_k42_caja_ini(&caja);
    for (int i = 0; i < rb->len; i++) {
        float x0, y0, x1, y1;
        bp_rect_batch_get(rb, i, &x0, &y0, &x1, &y1);
        bp_k42_caja_mas(&caja, x0, y0, x1, y1);
    }
    int bx0, by0, bx1, by1;
    if (!bp_k42_caja_px(&caja, half_w, surf->w, surf->h, &bx0, &by0, &bx1, &by1)) return true;
    size_t esz = rb->use_f32 ? sizeof(bp_dev_rect) : sizeof(bp_dev_rect16);
    size_t bytes = (size_t)rb->len * esz;
    a70_op_rects *op = NULL;
    if (surf == r->surf && bytes <= r->budget / 4u) {
        op = (a70_op_rects *)a70_begin(r, A70_RECTS, A70_AL(sizeof(a70_op_rects)) + bytes, by0, by1);
    }
    if (!op) {
        a70_direct_begin(r);
        bool ok = stroke ? bp_rect_batch_paint_stroke(rb, gs, surf) : bp_rect_batch_paint_fill(rb, gs, surf);
        a70_direct_end(r);
        return ok;
    }
    op->clip = gs->clip_mask;
    op->r = cr; op->g = cg; op->b = cb;
    op->alpha = alpha;
    op->half_w = half_w;
    op->x0 = bx0;
    op->x1 = bx1;
    op->stroke = stroke ? 1 : 0;
    op->use_f32 = rb->use_f32 ? 1 : 0;
    op->len = rb->len;
    memcpy((uint8_t *)op + A70_AL(sizeof(a70_op_rects)),
           rb->use_f32 ? (const void *)rb->rects : (const void *)rb->rects16, bytes);
    a70_commit(r, op);
    return true;
}

/* Dot runs (kripta_puntos_racha.inc). Between the dots of a run and its PUNTOS_FIN nothing else is queued, but masks
 * other than the run's may be retired. */
static void a70_puntos_cerrar(a70_reg *r) {
    if (!r->puntos_pend) return;
    a70_hdr *h = (a70_hdr *)a70_begin(r, A70_PUNTOS_FIN, sizeof(a70_hdr), 0, r->surf->h);
    if (h) {
        a70_commit(r, h);
    } else { /* no memory for a new block: with the workers idle, their planes are composited here */
        a70_drain(r);
        for (int i = 0; i < r->nw; i++) bp_puntos_plano_componer(&r->w[i].puntos);
    }
    r->puntos_pend = false;
#if defined(KRIPTA_C1)
    /* An open C1 batch paints the surface from its own threads: nothing may be left queued. */
    if (bp_c1_tls && bp_c1_abierto(bp_c1_tls->lote, NULL, NULL)) a70_drain(r);
#endif
}

static void a70_puntos_registro(a70_reg *r, bp_puntos_lote *l, const float *c, uint32_t n) {
    const size_t e = 2u * sizeof(float) * n;
    /* Rows of the dots' boxes: the lote passes centres less than 2 px off the surface. */
    float fy0 = c[1], fy1 = c[1];
    for (uint32_t k = 1; k < n; k++) {
        if (c[2 * k + 1] < fy0) fy0 = c[2 * k + 1];
        if (c[2 * k + 1] > fy1) fy1 = c[2 * k + 1];
    }
    int y0 = (int)floor((double)fy0 - l->forma.ey), y1 = (int)floor((double)fy1 + l->forma.ey) + 1;
    if (y0 < 0) y0 = 0;
    if (y1 > r->surf->h) y1 = r->surf->h;
    a70_op_puntos *op = r->puntos;
    if (op && op->n + n <= A70_PUNTOS_RUN && op->forma_id == l->forma_id && r->cur->used + e <= r->cur->cap) {
        memcpy(A70_BLK_DATA(r->cur) + r->cur->used, c, e);
        op->n += n;
        op->h.size += (uint32_t)e;
        r->cur->used += e;
        r->unpub_bytes += e;
        if (y0 < op->h.y0) op->h.y0 = y0;
        if (y1 > op->h.y1) op->h.y1 = y1;
        return;
    }
    op = (a70_op_puntos *)a70_begin(r, A70_PUNTOS, sizeof(a70_op_puntos) + e, y0, y1);
    if (!op) {
        /* No memory for the log: close the queued run and paint these dots alone, after a drain. */
        a70_puntos_cerrar(r);
        a70_direct_begin(r);
        bp_puntos_plano_poner(&l->plano, &l->forma, c, n);
        bp_puntos_plano_componer(&l->plano);
        a70_direct_end(r);
        return;
    }
    op->clip = l->clip;
    op->forma = l->forma;
    op->forma_id = l->forma_id;
    op->r = l->r;
    op->g = l->g;
    op->b = l->b;
    op->n = n;
    memcpy(op + 1, c, e);
    a70_commit(r, op);
    r->puntos_pend = true;
    if (r->unpub_ops != 0) r->puntos = op; /* still unpublished: it may grow in place */
}

static void a70_puntos_poner(a70_reg *r, bp_puntos_lote *l, const float *c, uint32_t n) {
    for (uint32_t k; n > 0; c += 2 * k, n -= k) {
        k = n < A70_PUNTOS_RUN ? n : A70_PUNTOS_RUN;
        a70_puntos_registro(r, l, c, k);
    }
}

/* Dots of the open run whose sample spans are already known (ao_adelantar). */
static void a70_puntos_sumar(a70_reg *r, bp_puntos_lote *l, const bp_punto_tramo *v, uint32_t n) {
    for (uint32_t k; n > 0; v += k, n -= k) {
        k = n < A70_PUNTOS_RUN ? n : A70_PUNTOS_RUN;
        int y0 = bp_tramo_fila(v), y1 = y0; /* s is a sample row, or the complement of a pixel row (pieces) */
        for (uint32_t i = 1; i < k; i++) {
            const int y = bp_tramo_fila(&v[i]);
            if (y < y0) y0 = y;
            if (y > y1) y1 = y;
        }
        const size_t e = k * sizeof(*v);
        a70_op_tramos *op = (a70_op_tramos *)a70_begin(r, A70_TRAMOS, sizeof(a70_op_tramos) + e, y0, y1 + 1);
        if (!op) { /* no memory for the log: as in a70_puntos_registro */
            a70_puntos_cerrar(r);
            a70_direct_begin(r);
            bp_puntos_plano_sumar(&l->plano, v, k);
            bp_puntos_plano_componer(&l->plano);
            a70_direct_end(r);
            continue;
        }
        op->clip = l->clip;
        op->r = l->r;
        op->g = l->g;
        op->b = l->b;
        op->n = k;
        memcpy(op + 1, v, e);
        a70_commit(r, op);
        r->puntos_pend = true;
    }
}

/* The dots of the interpreter with registry r (NULL: none) go to the band workers. */
static void a70_puntos_destino(bp_puntos_lote *l, a70_reg *r) {
    l->a70 = r;
    l->a70_poner = a70_puntos_poner;
    l->a70_sumar = a70_puntos_sumar;
    l->a70_cerrar = a70_puntos_cerrar;
}

/* Free (or retire, while queued operations may still read it) a clip mask. */
static void a70_retire(a70_reg *r, void *p, size_t bytes) {
    a70_blk *c = r->cur;
    if (c->n_frees == c->cap_frees) {
        int ncap = c->cap_frees ? c->cap_frees * 2 : 8;
        void **nf = (void **)realloc(c->frees, (size_t)ncap * sizeof(void *));
        if (!nf) {
            a70_drain(r); /* nothing queued can read it any more */
            free(p);
            return;
        }
        c->frees = nf;
        c->cap_frees = ncap;
    }
    c->frees[c->n_frees++] = p;
    c->frees_bytes += bytes;
    pthread_mutex_lock(&r->mu);
    r->bytes_live += bytes;
    pthread_mutex_unlock(&r->mu);
    /* Retired masks are freed with their block: once they weigh an eighth of the budget,
     * close the block so that it can be left (and the backpressure applies to them). */
    if (c->frees_bytes >= r->budget / 8u && !a70_new_block(r, 0)) {
        a70_drain(r); /* no new block: wait until nothing queued can read the masks */
    }
}

static void a70_retirar(void *r, void *p, size_t bytes) { a70_retire((a70_reg *)r, p, bytes); }

/* ---- Contornos adelantados (kripta_texto_adelantado.inc) ---- */

/* true si lo que se pinta en surf se encola. */
static inline bool bp_bandas_en(const bp_surface *surf) { return a70_tls && a70_tls->surf == surf; }

/* Bytes de ruta guardada. */
static size_t bp_bandas_contorno_bytes(const bp_path *ruta) { return A70_AL(sizeof(a70_contorno)) + a70_path_bytes(ruta); }

/* Guarda en d la ruta, que se rellena con ctm en h filas, y dice las que toca. */
static void bp_bandas_contorno_guardar(uint8_t *d, const bp_path *ruta, bp_mat ctm, int h, int *y0, int *y1) {
    const a70_contorno c = {.ctm = ctm, .pt_len = ruta->pt_len, .sub_len = ruta->sub_len};
    a70_path_rows(ruta, ctm, 0.0, h, y0, y1);
    memcpy(d, &c, sizeof(c));
    a70_copy_path(d + A70_AL(sizeof(a70_contorno)), ruta);
}

/* Encola lo guardado en d con el color y el recorte de gs, si doc tiene con qué pagarlo; false, sin gastar nada, si no. */
static bool bp_bandas_contorno_pintar(bp_doc *doc, const bp_gstate *gs, const uint8_t *d, double coste, int y0, int y1) {
    a70_op_contorno *op = NULL;
    if (y0 < y1 && !(op = (a70_op_contorno *)a70_begin(a70_tls, A70_CONTORNO, sizeof(*op), y0, y1))) return false;
    if (!bp_kf_gastar(doc, coste)) return false; /* sin a70_commit, op no cuenta */
    if (!op) return true;
    op->c = (const a70_contorno *)d;
    op->clip = gs->clip_mask;
    op->r = gs->fill_rgb[0];
    op->g = gs->fill_rgb[1];
    op->b = gs->fill_rgb[2];
    op->a = gs->fill_alpha;
    a70_commit(a70_tls, op);
    return true;
}

/* Libera p, de bytes bytes, cuando nada encolado pueda leerlo. */
static void bp_bandas_soltar(void *p, size_t bytes) {
    if (a70_tls) a70_retire(a70_tls, p, bytes);
    else free(p);
}

/* Encola los n trazos de t, que forman una serie. */
static void a70_serie_pintar(a70_reg *r, const uint8_t *clip_mask, const bp_v4_trazo *t, int n, int num_threads) {
    const double h = (double)r->surf->h;
    double y0 = h, y1 = 0.0;
    for (int i = 0; i < n; i++) {
        y0 = fmin(y0, fmin(t[i].p0.y, t[i].p1.y) - t[i].half_w - 2.0);
        y1 = fmax(y1, fmax(t[i].p0.y, t[i].p1.y) + t[i].half_w + 2.0);
    }
    if (y0 >= h || y1 <= 0.0) return;
    const size_t bytes = (size_t)n * sizeof(*t);
    a70_op_serie *op = (a70_op_serie *)a70_begin(r, A70_SERIE, sizeof(*op) + bytes, (int)fmax(y0, 0.0), (int)ceil(fmin(y1, h)));
    if (!op) {
        a70_direct_begin(r);
        bp_rast_v4_pintar(r->surf, clip_mask, t, n, num_threads);
        a70_direct_end(r);
        return;
    }
    memcpy(op + 1, t, bytes);
    bp_trama *tramas = bp_rast_v4_tramas(r->surf, (const bp_v4_trazo *)(op + 1), n, 1); /* they point to the copy */
    op->clip = clip_mask;
    op->tramas = tramas;
    op->n = n;
    a70_commit(r, op);
    bp_tramas_soltar(tramas, a70_retirar, r);
}

/* The straight strokes of the interpreter with registry r (NULL: none) go to the band workers. */
static void a70_series_destino(bp_v4_lote *l, a70_reg *r) {
    l->a70 = r;
    l->a70_pintar = a70_serie_pintar;
}

/* Suelta la máscara propia de gs, si tiene. Con A70 nunca es del grupo (kripta_mascaras_recorte.inc). */
static void bp_gstate_clip_retirar(bp_gstate *gs) {
    a70_reg *r = a70_tls;
    if (!r) {
        bp_gstate_clip_soltar(gs);
        return;
    }
    if (gs->clip_owned && gs->clip_mask) a70_retire(r, gs->clip_mask, (size_t)r->surf->w * (size_t)r->surf->h);
}

/* Before a clip is intersected into an owned mask: give the gstate a private copy. */
static void a70_clip_cow(a70_reg *r, bp_gstate *gs, int w, int h) {
    if (!gs->clip_owned || !gs->clip_mask) return;
    size_t n = (size_t)w * (size_t)h;
    uint8_t *nb = (uint8_t *)malloc(n);
    if (!nb) {
        a70_drain(r); /* in-place update is then safe, as in K0 */
        return;
    }
    memcpy(nb, gs->clip_mask, n);
    if (gs->clip_caja_de == gs->clip_mask) gs->clip_caja_de = nb;
    a70_retire(r, gs->clip_mask, n);
    gs->clip_mask = nb;
}

/* ---- band workers ---- */

static void a70_exec(a70_worker *w, const a70_hdr *h) {
    a70_reg *r = w->reg;
    bp_surface *surf = r->surf;
    const int by0 = w->y0, by1 = w->y1;
    if (h->y1 <= by0 || h->y0 >= by1) return;
    switch (h->kind) {
    case A70_PIX: {
        const a70_op_pix *op = (const a70_op_pix *)h;
        const a70_px *e = (const a70_px *)(op + 1);
        const int lo = by0 * surf->w, hi = by1 * surf->w;
        for (uint32_t i = 0; i < op->n; i++) {
            if (e[i].idx >= lo && e[i].idx < hi) {
                bp_composite_pixel(surf, e[i].idx, e[i].r, e[i].g, e[i].b, e[i].a, (bp_blend_mode)e[i].bm);
            }
        }
        break;
    }
    case A70_FILL: {
        const a70_op_fill *op = (const a70_op_fill *)h;
        const uint8_t *p = (const uint8_t *)op + A70_AL(sizeof(a70_op_fill));
        bp_path path;
        memset(&path, 0, sizeof(path));
        path.pts = (bp_pt *)p;
        path.pt_len = path.pt_cap = op->pt_len;
        path.subs = (bp_subpath *)(p + A70_AL((size_t)op->pt_len * sizeof(bp_pt)));
        path.sub_len = path.sub_cap = op->sub_len;
        bp_a70_fill_band(&path, op->ctm, op->eo != 0, op->r, op->g, op->b, op->a, (bp_blend_mode)op->bm,
                         op->clip, surf, by0, by1);
        break;
    }
    case A70_CONTORNO: {
        const a70_op_contorno *op = (const a70_op_contorno *)h;
        const uint8_t *p = (const uint8_t *)op->c + A70_AL(sizeof(a70_contorno));
        bp_path path;
        memset(&path, 0, sizeof(path));
        path.pts = (bp_pt *)p;
        path.pt_len = path.pt_cap = op->c->pt_len;
        path.subs = (bp_subpath *)(p + A70_AL((size_t)op->c->pt_len * sizeof(bp_pt)));
        path.sub_len = path.sub_cap = op->c->sub_len;
        bp_a70_fill_band(&path, op->c->ctm, false, op->r, op->g, op->b, op->a, BP_BM_NORMAL, op->clip, surf, by0, by1);
        break;
    }
    case A70_STROKE: {
        const a70_op_stroke *op = (const a70_op_stroke *)h;
        const uint8_t *p = (const uint8_t *)op + A70_AL(sizeof(a70_op_stroke));
        bp_path path;
        memset(&path, 0, sizeof(path));
        path.borde_fino = op->borde_fino;
        path.pts = (bp_pt *)p;
        path.pt_len = path.pt_cap = op->pt_len;
        path.subs = (bp_subpath *)(p + A70_AL((size_t)op->pt_len * sizeof(bp_pt)));
        path.sub_len = path.sub_cap = op->sub_len;
        (void)bp_a70_stroke_band(&path, op->ctm, op->lw, op->cap, op->join, op->miter,
                                 op->dash, op->dash_len, op->phase, op->r, op->g, op->b, op->a,
                                 (bp_blend_mode)op->bm, op->clip, surf, by0, by1, false, NULL);
        break;
    }
    case A70_RECTS: {
        const a70_op_rects *op = (const a70_op_rects *)h;
        const uint8_t *p = (const uint8_t *)op + A70_AL(sizeof(a70_op_rects));
        bp_rect_batch rb;
        memset(&rb, 0, sizeof(rb));
        rb.use_f32 = op->use_f32 != 0;
        if (rb.use_f32) rb.rects = (bp_dev_rect *)p;
        else rb.rects16 = (bp_dev_rect16 *)p;
        rb.len = rb.cap = op->len;
        rb.surf_h = surf->h;
        bp_k42_job job = {
            .rb = &rb, .surf = surf, .clip_mask = op->clip,
            .cov = w->cov, .paso = (size_t)surf->w, .fila0 = 0, .col0 = op->x0, .col1 = op->x1,
            .r = op->r, .g = op->g, .b = op->b, .alpha = op->alpha,
            .half_w = op->half_w, .stroke = op->stroke != 0,
            .row0 = by0, .row1 = by1
        };
        BP_X86_FN(bp_k42_worker)(&job);
        for (int y = h->y0 > by0 ? h->y0 : by0; y < h->y1 && y < by1; y++) {
            memset(w->cov + (size_t)y * (size_t)surf->w, 0, (size_t)(op->x1 - op->x0) * sizeof(uint16_t));
        }
        break;
    }
    case A70_PUNTOS: {
        const a70_op_puntos *op = (const a70_op_puntos *)h;
        const float *c = (const float *)(op + 1);
        bp_puntos_plano_abrir(&w->puntos, surf, op->clip, op->r, op->g, op->b);
        bp_puntos_plano_poner(&w->puntos, &op->forma, c, op->n);
        break;
    }
    case A70_TRAMOS: {
        const a70_op_tramos *op = (const a70_op_tramos *)h;
        bp_puntos_plano_abrir(&w->puntos, surf, op->clip, op->r, op->g, op->b);
        bp_puntos_plano_sumar(&w->puntos, (const bp_punto_tramo *)(op + 1), op->n);
        break;
    }
    case A70_PUNTOS_FIN:
        bp_puntos_plano_componer(&w->puntos);
        break;
    case A70_SERIE: {
        const a70_op_serie *op = (const a70_op_serie *)h;
        bp_rast_v4_filas(surf, op->clip, op->tramas, (const bp_v4_trazo *)(op + 1), op->n, by0, by1);
        break;
    }
    case A70_CEDIDO:
        a70_ced_pasar(r, ((const a70_op_cedido *)h)->c, (int)(w - r->w));
        break;
    default:
        break;
    }
}

static void *a70_worker_main(void *arg) {
    a70_worker *w = (a70_worker *)arg;
    a70_reg *r = w->reg;
    a70_blk *blk = r->first;
    size_t off = 0;
    uint64_t seq = 0;
    pthread_mutex_lock(&r->mu);
    for (;;) {
        while (seq == r->tail_seq && !r->closing) {
            r->n_waiting++;
            pthread_cond_wait(&r->cv_work, &r->mu);
            r->n_waiting--;
        }
        if (seq == r->tail_seq) {
            /* Closing and caught up: leave the sealed blocks behind the tail, so that only
             * the tail block is left for a70_stop. */
            while (blk != r->tail_blk && off >= blk->sealed) {
                a70_blk *nx = blk->next;
                if (++blk->done == r->nw) a70_blk_free_locked(r, blk);
                blk = nx;
                off = 0;
            }
            break;
        }
        a70_blk *tb = r->tail_blk;
        size_t toff = r->tail_off;
        uint64_t tseq = r->tail_seq;
        pthread_mutex_unlock(&r->mu);
        a70_blk *start = blk;
        int left = 0;
        for (;;) {
            if (blk == tb && off >= toff) break;
            if (blk != tb && off >= blk->sealed) {
                blk = blk->next;
                off = 0;
                left++;
                continue;
            }
            const a70_hdr *h = (const a70_hdr *)(A70_BLK_DATA(blk) + off);
            a70_exec(w, h);
            off += h->size;
        }
        pthread_mutex_lock(&r->mu);
        a70_blk *bk = start;
        for (int i = 0; i < left; i++) {
            a70_blk *nx = bk->next;
            if (++bk->done == r->nw) a70_blk_free_locked(r, bk);
            bk = nx;
        }
        seq = tseq;
        w->done_seq = tseq;
        if (r->coord_waiting) pthread_cond_broadcast(&r->cv_prog);
    }
    pthread_mutex_unlock(&r->mu);
    return NULL;
}

static void a70_destroy(a70_reg *r) {
    while (r->sobran) {
        a70_blk *sig = r->sobran->next;
        free(r->sobran);
        r->sobran = sig;
    }
    for (int i = 0; i < r->nw; i++) {
        free(r->w[i].cov);
        bp_puntos_plano_liberar(&r->w[i].puntos);
    }
    pthread_cond_destroy(&r->cv_work);
    pthread_cond_destroy(&r->cv_prog);
    pthread_mutex_destroy(&r->mu);
    pthread_cond_destroy(&r->cv_trozos);
    pthread_cond_destroy(&r->cv_ced);
    pthread_mutex_destroy(&r->mu_ced);
    free(r);
}

/* Activation by size and shape only: a pbin page whose compressed content reaches the
 * threshold, enough threads, and at least A70_MIN_ROWS rows per band. */
static a70_reg *a70_start(bp_doc *doc, bp_surface *surf, int num_threads, uint64_t comp_bytes) {
    if (a70_tls || !surf || !surf->rgba || surf->w <= 0 || surf->h <= 0 || surf->premul) return NULL;
    if (num_threads < 4) return NULL;
    if (comp_bytes < ((uint64_t)KRIPTA_A70_MIN_COMP_MIB << 20)) return NULL;
    if ((uint64_t)surf->w * (uint64_t)surf->h > (uint64_t)INT_MAX) return NULL;
    int nw = KRIPTA_A70_MAXT;
    if (nw > num_threads - 1) nw = num_threads - 1;
    if (nw > surf->h / A70_MIN_ROWS) nw = surf->h / A70_MIN_ROWS;
    size_t npx = (size_t)surf->w * (size_t)surf->h;
    while (nw >= 2 && (size_t)nw * npx * sizeof(uint16_t) > A70_COV_MAX) nw--;
    if (nw < 2) return NULL;
    size_t budget = (size_t)KRIPTA_A70_MAX_MIB << 20;
    if (doc && doc->mem_budget_bytes > 0 &&
        budget + (size_t)nw * npx * sizeof(uint16_t) > doc->mem_budget_bytes / 4u) {
        return NULL;
    }
    a70_reg *r = (a70_reg *)calloc(1, sizeof(a70_reg));
    if (!r) return NULL;
    r->surf = surf;
    r->nw = nw;
    r->budget = budget;
    r->pub_ops = A70_PUB_OPS;
    pthread_mutex_init(&r->mu, NULL);
    pthread_cond_init(&r->cv_work, NULL);
    pthread_cond_init(&r->cv_prog, NULL);
    r->hilos = num_threads;
    r->ced_max = A70_CED_BYTES;
    if (doc && doc->mem_budget_bytes > 0 && r->ced_max > doc->mem_budget_bytes / 8u) r->ced_max = doc->mem_budget_bytes / 8u;
    pthread_mutex_init(&r->mu_ced, NULL);
    pthread_cond_init(&r->cv_trozos, NULL);
    pthread_cond_init(&r->cv_ced, NULL);
    for (int i = 0; i < nw; i++) {
        r->w[i].reg = r;
        r->w[i].y0 = (int)(((int64_t)surf->h * i) / nw);
        r->w[i].y1 = (int)(((int64_t)surf->h * (i + 1)) / nw);
        bp_puntos_plano_iniciar(&r->w[i].puntos, surf->w, r->w[i].y0, r->w[i].y1);
        r->w[i].cov = (uint16_t *)calloc(npx, sizeof(uint16_t));
        if (!r->w[i].cov) {
            a70_destroy(r);
            return NULL;
        }
    }
    size_t acct = A70_BLK_HDR + A70_BLOCK_BYTES;
    a70_blk *b0 = (a70_blk *)malloc(acct);
    if (!b0) {
        a70_destroy(r);
        return NULL;
    }
    memset(b0, 0, sizeof(*b0));
    b0->cap = A70_BLOCK_BYTES;
    b0->acct = acct;
    r->first = r->cur = r->tail_blk = b0;
    r->bytes_live = acct;
    r->n_live_blocks = 1;
    for (int i = 0; i < nw; i++) {
        if (bp_pthread_create_small(&r->w[i].tid, a70_worker_main, &r->w[i]) != 0) {
            pthread_mutex_lock(&r->mu);
            r->closing = true;
            pthread_cond_broadcast(&r->cv_work);
            pthread_mutex_unlock(&r->mu);
            for (int k = 0; k < i; k++) pthread_join(r->w[k].tid, NULL);
            free(b0);
            a70_destroy(r);
            return NULL;
        }
        r->w[i].started = true;
    }
    a70_tls = r;
    return r;
}

/* Paint everything queued, join the workers and release the log. NULL-safe. */
static void a70_stop(a70_reg *r) {
    if (!r) return;
    a70_drain(r);
    pthread_mutex_lock(&r->mu);
    r->closing = true;
    pthread_cond_broadcast(&r->cv_work);
    pthread_mutex_unlock(&r->mu);
    for (int i = 0; i < r->nw; i++) {
        if (r->w[i].started) pthread_join(r->w[i].tid, NULL);
    }
    pthread_mutex_lock(&r->mu_ced);
    r->ced_fin = true;
    pthread_cond_broadcast(&r->cv_trozos);
    pthread_mutex_unlock(&r->mu_ced);
    for (int i = 0; i < r->n_ayuda; i++) pthread_join(r->ayuda[i], NULL);
    a70_tls = NULL;
    /* Every worker is at the tail: all earlier blocks are gone; free what is left. */
    a70_blk *bk = r->cur;
    pthread_mutex_lock(&r->mu);
    while (bk) {
        a70_blk *nx = bk->next;
        a70_blk_free_locked(r, bk);
        bk = nx;
    }
    pthread_mutex_unlock(&r->mu);
    a70_destroy(r);
}
