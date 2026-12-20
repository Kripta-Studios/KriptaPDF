/* SPDX-License-Identifier: AGPL-3.0-only */
/* Contribución de optimización Kripta Studios (2026-12-18), encargo K27.
 *
 * Speculative band raster of immutable closed-subpath prefixes for the
 * "dense thin triangles" fill (try_fast_thin_fill, all_simple_tris branch).
 * Private include of bp_rast.c, compiled only with -DKRIPTA_K27.
 *
 * Invariants (see NOTAS.md):
 *  - Workers never read the live bp_path, the surface, the clip or the gstate
 *    while speculating. The producer (interpreter thread) copies the first
 *    three points of each closed subpath into a bounded ring slot.
 *  - Triangles are built with the same thin_extract_worker and rasterized with
 *    the same thin_raster_tri into a private area buffer of w*h floats (the
 *    same buffer K0 allocates, calloc'ed), using the same band cuts as K0.
 *    Each band is owned by one thread at a time and consumes batches strictly
 *    in subpath order, so every pixel receives the same float additions in
 *    the same order as K0's thin_fill_band.
 *  - The surface is touched only inside bp_rast_fill_path, after the exact
 *    K0 decision (all_simple_tris, nt > 1, same ctm/w/h/num_threads), through
 *    the original thin_composite_band with the original colour/alpha/clip.
 *  - Any other outcome (reset, free, ctm/size change, ineligible subpath,
 *    ineligible fill, allocation/thread failure) stops, joins and frees; K0
 *    then runs unchanged on the untouched path.
 */
#ifdef KRIPTA_K27

#ifndef BP_K27_BATCH
#define BP_K27_BATCH 16384          /* subpaths per ring slot */
#endif
#ifndef BP_K27_START
#define BP_K27_START (2 * BP_K27_BATCH) /* closed subpaths before activation */
#endif
#ifndef BP_K27_RING
#define BP_K27_RING 4               /* ring slots (bounded extra memory) */
#endif
#ifndef BP_K27_EXT_CHUNK
#define BP_K27_EXT_CHUNK 4096       /* extraction unit inside a slot */
#endif
#ifndef BP_K27_MAX_ABUF_BYTES
#define BP_K27_MAX_ABUF_BYTES ((size_t)256u * 1024u * 1024u)
#endif
#define BP_K27_MARK_OFF 0x7FFFFFFF

#if BP_K27_BATCH < 1 || BP_K27_RING < 2 || BP_K27_EXT_CHUNK < 1
#error "K27: invalid batch/ring configuration"
#endif

enum { K27_SLOT_FREE = 0, K27_SLOT_FILLED = 1, K27_SLOT_READY = 2 };
enum { K27_U_EXT = 1, K27_U_RAST = 2, K27_U_COMP = 3 };
enum {
    K27_WHY_FINISH = 0, K27_WHY_RESET = 1, K27_WHY_STATE = 2, K27_WHY_SUBPATH = 3,
    K27_WHY_FILL = 4, K27_WHY_OTHER_FILL = 5
};

typedef struct k27_slot {
    bp_pt *raw;        /* 3 user-space points per subpath */
    thin_tri *tris;    /* built triangles, index = subpath within slot */
    int n;
    int state;
    int ext_next, ext_done, ext_chunks;
    int bands_left;
    int seq;
} k27_slot;

struct bp_k27_spec {
    pthread_mutex_t mu;
    pthread_cond_t cv_work;   /* workers: new work or stop */
    pthread_cond_t cv_main;   /* finishing thread: a unit completed */
    bool alive;               /* threads running / buffers owned */

    bp_mat ctm;
    int w, h, num_threads, nb;
    float *area_buf;
    bp_subpath *view_subs;    /* subs[i].start = 3*i, shared by all slots */
    k27_slot slots[BP_K27_RING];

    int published_subs;       /* immutable prefix already copied */
    int pub_seq;              /* batches published */
    int *band_next;           /* per band: next batch to rasterize */
    unsigned char *band_busy;
    unsigned char *band_comp;
    int bands_composited;
    bool stop;
    bool finishing;
    bool main_waiting;
    int final_seq;

    bp_surface *surf;         /* set only while finishing */
    const uint8_t *clip_mask;
    float r, g, b, a;
    bp_blend_mode bm;

    int n_workers;
    pthread_t th[64];
#ifdef KRIPTA_K27_DIAG
    long d_units_ext, d_units_rast, d_units_comp, d_ring_full;
    int d_batches_at_fill;
#endif
};

typedef struct k27_unit {
    int kind;
    int slot;
    int band;
    int a, b;
} k27_unit;

static inline void k27_band_rows(const struct bp_k27_spec *s, int band, int *y0, int *y1) {
    *y0 = (int)((int64_t)s->h * band / s->nb);
    *y1 = (int)((int64_t)s->h * (band + 1) / s->nb);
}

/* Called with s->mu held. */
static bool k27_pick(struct bp_k27_spec *s, k27_unit *u) {
    /* 1. extraction chunks, oldest batch first */
    int best = -1;
    for (int i = 0; i < BP_K27_RING; i++) {
        const k27_slot *sl = &s->slots[i];
        if (sl->state == K27_SLOT_FILLED && sl->ext_next < sl->ext_chunks &&
            (best < 0 || sl->seq < s->slots[best].seq)) {
            best = i;
        }
    }
    if (best >= 0) {
        k27_slot *sl = &s->slots[best];
        int c = sl->ext_next++;
        u->kind = K27_U_EXT;
        u->slot = best;
        u->a = c * BP_K27_EXT_CHUNK;
        u->b = (u->a + BP_K27_EXT_CHUNK < sl->n) ? (u->a + BP_K27_EXT_CHUNK) : sl->n;
        return true;
    }
    /* 2. band raster: free band whose next batch is ready; oldest batch first
     * so ring slots are recycled quickly. Per-band order is strictly seq. */
    int bb = -1, bq = 0;
    for (int bnd = 0; bnd < s->nb; bnd++) {
        if (s->band_busy[bnd]) continue;
        int q = s->band_next[bnd];
        if (q >= s->pub_seq) continue;
        const k27_slot *sl = &s->slots[q % BP_K27_RING];
        if (sl->state != K27_SLOT_READY || sl->seq != q) continue;
        if (bb < 0 || q < bq) { bb = bnd; bq = q; }
    }
    if (bb >= 0) {
        s->band_busy[bb] = 1;
        u->kind = K27_U_RAST;
        u->band = bb;
        u->slot = bq % BP_K27_RING;
        return true;
    }
    /* 3. composite, only after the exact K0 decision was taken */
    if (s->finishing) {
        for (int bnd = 0; bnd < s->nb; bnd++) {
            if (!s->band_busy[bnd] && !s->band_comp[bnd] && s->band_next[bnd] == s->final_seq) {
                s->band_busy[bnd] = 1;
                u->kind = K27_U_COMP;
                u->band = bnd;
                return true;
            }
        }
    }
    return false;
}

/* Runs without the lock. Touches only the unit's slot or band rows. */
static void k27_run(struct bp_k27_spec *s, const k27_unit *u) {
    if (u->kind == K27_U_EXT) {
        k27_slot *sl = &s->slots[u->slot];
        bp_path view;
        memset(&view, 0, sizeof(view));
        view.pts = sl->raw;
        view.pt_len = 3 * sl->n;
        view.subs = s->view_subs;
        view.sub_len = sl->n;
        thin_extract_task t = {&view, s->ctm, sl->tris, s->w, s->h, u->a, u->b};
        thin_extract_worker(&t);
    } else if (u->kind == K27_U_RAST) {
        const k27_slot *sl = &s->slots[u->slot];
        int y0, y1;
        k27_band_rows(s, u->band, &y0, &y1);
        if (y1 > y0) {
            /* Same loop as thin_fill_band, restricted to this batch. */
            const thin_tri * restrict tris = sl->tris;
            const int n_tris = sl->n;
            float * restrict abuf = s->area_buf;
            const int w = s->w;
            for (int ti = 0; ti < n_tris; ti++) {
                thin_raster_tri(&tris[ti], abuf, w, y0, y1);
            }
        }
    } else {
        int y0, y1;
        k27_band_rows(s, u->band, &y0, &y1);
        if (y1 > y0) {
            thin_composite_band(s->area_buf, s->surf, s->clip_mask,
                                s->r, s->g, s->b, s->a, s->bm, y0, y1);
        }
    }
}

/* Called with s->mu held. */
static void k27_complete(struct bp_k27_spec *s, const k27_unit *u) {
    if (u->kind == K27_U_EXT) {
        k27_slot *sl = &s->slots[u->slot];
        if (++sl->ext_done == sl->ext_chunks) {
            sl->state = K27_SLOT_READY;
            pthread_cond_broadcast(&s->cv_work);
        }
#ifdef KRIPTA_K27_DIAG
        s->d_units_ext++;
#endif
    } else if (u->kind == K27_U_RAST) {
        k27_slot *sl = &s->slots[u->slot];
        s->band_busy[u->band] = 0;
        s->band_next[u->band]++;
        if (--sl->bands_left == 0) sl->state = K27_SLOT_FREE;
#ifdef KRIPTA_K27_DIAG
        s->d_units_rast++;
#endif
    } else {
        s->band_busy[u->band] = 0;
        s->band_comp[u->band] = 1;
        s->bands_composited++;
#ifdef KRIPTA_K27_DIAG
        s->d_units_comp++;
#endif
    }
    if (s->main_waiting) pthread_cond_signal(&s->cv_main);
}

static void *k27_worker(void *arg) {
    struct bp_k27_spec *s = (struct bp_k27_spec *)arg;
    pthread_mutex_lock(&s->mu);
    while (!s->stop) {
        k27_unit u;
        if (k27_pick(s, &u)) {
            pthread_mutex_unlock(&s->mu);
            k27_run(s, &u);
            pthread_mutex_lock(&s->mu);
            k27_complete(s, &u);
            continue;
        }
        pthread_cond_wait(&s->cv_work, &s->mu);
    }
    pthread_mutex_unlock(&s->mu);
    return NULL;
}

/* Called with s->mu held, only from the producer (path-owning) thread.
 * Copies up to one batch of immutable subpaths [published_subs, upto).
 * Returns 1 published, 0 nothing possible now (ring full), -1 ineligible. */
static int k27_publish_locked(struct bp_k27_spec *s, const bp_path *p, int upto) {
    int q = s->pub_seq;
    k27_slot *sl = &s->slots[q % BP_K27_RING];
    if (sl->state != K27_SLOT_FREE) {
#ifdef KRIPTA_K27_DIAG
        s->d_ring_full++;
#endif
        return 0;
    }
    int first = s->published_subs;
    int n = upto - first;
    if (n > BP_K27_BATCH) n = BP_K27_BATCH;
    if (n <= 0) return 0;
    /* A FREE slot is never read by workers, and only this thread publishes:
     * the copy can run without the lock. */
    pthread_mutex_unlock(&s->mu);
    bool ok = true;
    for (int i = 0; i < n; i++) {
        const bp_subpath *sub = &p->subs[first + i];
        int cnt = BP_SUB_COUNT(sub);
        if (sub->start < 0 || sub->start + cnt > p->pt_len) { ok = false; break; }
        const bp_pt *src = &p->pts[sub->start];
        if (cnt != 3) {
            /* Same eligibility test as K0's all_simple_tris. */
            if (cnt != 4 || !(fabs(src[3].x - src[0].x) < 1e-9 && fabs(src[3].y - src[0].y) < 1e-9)) {
                ok = false;
                break;
            }
        }
        sl->raw[3 * i + 0] = src[0];
        sl->raw[3 * i + 1] = src[1];
        sl->raw[3 * i + 2] = src[2];
    }
    pthread_mutex_lock(&s->mu);
    if (!ok) return -1;
    sl->n = n;
    sl->seq = q;
    sl->ext_chunks = (n + BP_K27_EXT_CHUNK - 1) / BP_K27_EXT_CHUNK;
    sl->ext_next = 0;
    sl->ext_done = 0;
    sl->bands_left = s->nb;
    sl->state = K27_SLOT_FILLED;
    s->pub_seq = q + 1;
    s->published_subs = first + n;
    pthread_cond_broadcast(&s->cv_work);
    return 1;
}

/* Stop, join and free everything except the header. Idempotent.
 * Only called from the path-owning thread. */
static void k27_shutdown(struct bp_k27_spec *s, int why) {
    if (!s || !s->alive) return;
    pthread_mutex_lock(&s->mu);
    s->stop = true;
    pthread_cond_broadcast(&s->cv_work);
    pthread_mutex_unlock(&s->mu);
    for (int i = 0; i < s->n_workers; i++) pthread_join(s->th[i], NULL);
#ifdef KRIPTA_K27_DIAG
    fprintf(stderr, "[K27] %s subs=%d batches=%d at_fill=%d bands=%d workers=%d ext=%ld rast=%ld comp=%ld ring_full=%ld\n",
            why == K27_WHY_FINISH ? "used" :
            why == K27_WHY_RESET ? "discard:reset" :
            why == K27_WHY_STATE ? "discard:ctm/size" :
            why == K27_WHY_SUBPATH ? "discard:subpath" :
            why == K27_WHY_FILL ? "discard:fill-route" : "discard:other-fill",
            s->published_subs, s->pub_seq, s->d_batches_at_fill, s->nb, s->n_workers,
            s->d_units_ext, s->d_units_rast, s->d_units_comp, s->d_ring_full);
#else
    (void)why;
#endif
    pthread_cond_destroy(&s->cv_main);
    pthread_cond_destroy(&s->cv_work);
    pthread_mutex_destroy(&s->mu);
    for (int i = 0; i < BP_K27_RING; i++) {
        free(s->slots[i].raw);
        free(s->slots[i].tris);
        s->slots[i].raw = NULL;
        s->slots[i].tris = NULL;
    }
    free(s->area_buf);
    free(s->view_subs);
    free(s->band_next);
    free(s->band_busy);
    free(s->band_comp);
    s->area_buf = NULL;
    s->view_subs = NULL;
    s->band_next = NULL;
    s->band_busy = NULL;
    s->band_comp = NULL;
    s->n_workers = 0;
    s->alive = false;
}

static void k27_release(struct bp_k27_spec *s) {
    if (!s) return;
    k27_shutdown(s, K27_WHY_RESET);
    free(s);
}

/* Partial cleanup for a spec whose sync objects/threads were never started. */
static void k27_free_unstarted(struct bp_k27_spec *s) {
    for (int i = 0; i < BP_K27_RING; i++) {
        free(s->slots[i].raw);
        free(s->slots[i].tris);
    }
    free(s->area_buf);
    free(s->view_subs);
    free(s->band_next);
    free(s->band_busy);
    free(s->band_comp);
    free(s);
}

/* Cheap gate: K0's own thinness sample on the first (immutable) subpaths. */
static bool k27_thin_gate(const bp_path *path, bp_mat ctm) {
    int sample_n = path->sub_len < 64 ? path->sub_len : 64;
    double sum_area = 0.0, sum_perim = 0.0;
    bp_pt stack_pts[64];
    for (int si = 0; si < sample_n; si++) {
        const bp_subpath *sub = &path->subs[si];
        int cnt = BP_SUB_COUNT(sub);
        if (cnt < 3 || cnt > 64) continue;
        for (int i = 0; i < cnt; i++) {
            bp_pt sp = path->pts[sub->start + i];
            bp_mat_apply(ctm, sp.x, sp.y, &stack_pts[i].x, &stack_pts[i].y);
        }
        double a2 = 0.0, perim = 0.0;
        for (int i = 0; i < cnt; i++) {
            int j = (i + 1 == cnt) ? 0 : i + 1;
            a2 += stack_pts[i].x * stack_pts[j].y - stack_pts[j].x * stack_pts[i].y;
            perim += hypot(stack_pts[j].x - stack_pts[i].x, stack_pts[j].y - stack_pts[i].y);
        }
        sum_area += 0.5 * fabs(a2);
        sum_perim += perim;
    }
    if (sum_perim <= 1e-9) return false;
    return (2.0 * sum_area / sum_perim) < 0.5;
}

static struct bp_k27_spec *k27_start(const bp_path *p, const bp_mat *ctm, int w, int h, int num_threads) {
    if (w <= 0 || h <= 0) return NULL;
    /* K0 band count, computed exactly as in try_fast_thin_fill. */
    int nt = num_threads > 1 ? num_threads : 1;
    if (nt > 64) nt = 64;
    if (nt < 4) return NULL;            /* need spare cores to overlap */
    int ntb = nt;
    if (ntb > h) ntb = h;
    int nb = (ntb == 1) ? 1 : (ntb * 2);
    if (nb > h / 16) nb = h / 16;
    if (nb < 1) nb = 1;
    size_t npx = (size_t)w * (size_t)h;
    if (npx > BP_K27_MAX_ABUF_BYTES / sizeof(float)) return NULL;
    if (!k27_thin_gate(p, *ctm)) return NULL;

    struct bp_k27_spec *s = (struct bp_k27_spec *)calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->ctm = *ctm;
    s->w = w;
    s->h = h;
    s->num_threads = num_threads;
    s->nb = nb;
    s->area_buf = (float *)calloc(npx, sizeof(float));
    s->view_subs = (bp_subpath *)malloc((size_t)BP_K27_BATCH * sizeof(bp_subpath));
    s->band_next = (int *)calloc((size_t)nb, sizeof(int));
    s->band_busy = (unsigned char *)calloc((size_t)nb, 1);
    s->band_comp = (unsigned char *)calloc((size_t)nb, 1);
    bool ok = s->area_buf && s->view_subs && s->band_next && s->band_busy && s->band_comp;
    for (int i = 0; ok && i < BP_K27_RING; i++) {
        s->slots[i].raw = (bp_pt *)malloc((size_t)BP_K27_BATCH * 3u * sizeof(bp_pt));
        s->slots[i].tris = (thin_tri *)malloc((size_t)BP_K27_BATCH * sizeof(thin_tri));
        s->slots[i].state = K27_SLOT_FREE;
        s->slots[i].seq = -1;
        ok = s->slots[i].raw && s->slots[i].tris;
    }
    if (!ok) { k27_free_unstarted(s); return NULL; }
    for (int i = 0; i < BP_K27_BATCH; i++) {
        s->view_subs[i].start = 3 * i;
        s->view_subs[i].count_closed = 3u;
    }
    if (pthread_mutex_init(&s->mu, NULL) != 0) { k27_free_unstarted(s); return NULL; }
    if (pthread_cond_init(&s->cv_work, NULL) != 0) {
        pthread_mutex_destroy(&s->mu);
        k27_free_unstarted(s);
        return NULL;
    }
    if (pthread_cond_init(&s->cv_main, NULL) != 0) {
        pthread_cond_destroy(&s->cv_work);
        pthread_mutex_destroy(&s->mu);
        k27_free_unstarted(s);
        return NULL;
    }
    s->alive = true;
    /* Leave two cores to the interpreter and the stream reader. */
    int want = nt - 2;
    if (want > 62) want = 62;
    for (int i = 0; i < want; i++) {
        if (bp_pthread_create_small(&s->th[s->n_workers], k27_worker, s) != 0) break;
        s->n_workers++;
    }
    if (s->n_workers == 0) {
        k27_shutdown(s, K27_WHY_OTHER_FILL);
        free(s);
        return NULL;
    }
    return s;
}

void bp_k27_note_slow(bp_path *p, const bp_mat *ctm, int w, int h, int num_threads) {
    if (p->k27_mark == BP_K27_MARK_OFF) return;
    struct bp_k27_spec *s = p->k27;
    if (s && !s->alive) { p->k27_mark = BP_K27_MARK_OFF; return; }
    int closed = p->sub_len - 1;      /* subs [0, closed) are immutable */
    if (!s) {
        if (closed < BP_K27_START) { p->k27_mark = BP_K27_START; return; }
        s = k27_start(p, ctm, w, h, num_threads);
        if (!s) { p->k27_mark = BP_K27_MARK_OFF; return; }
        p->k27 = s;
    } else if (memcmp(ctm, &s->ctm, sizeof(bp_mat)) != 0 || w != s->w || h != s->h ||
               num_threads != s->num_threads) {
        k27_shutdown(s, K27_WHY_STATE);
        p->k27_mark = BP_K27_MARK_OFF;
        return;
    }
    pthread_mutex_lock(&s->mu);
    int rc = 1;
    while (rc > 0 && closed - s->published_subs >= BP_K27_BATCH) {
        rc = k27_publish_locked(s, p, s->published_subs + BP_K27_BATCH);
    }
    int backlog = closed - s->published_subs;
    int published = s->published_subs;
    pthread_mutex_unlock(&s->mu);
    if (rc < 0) {
        k27_shutdown(s, K27_WHY_SUBPATH);
        p->k27_mark = BP_K27_MARK_OFF;
        return;
    }
    if (backlog >= BP_K27_BATCH) {
        /* Ring full: never block the interpreter, retry a little later. */
        int64_t m = (int64_t)p->sub_len + (BP_K27_BATCH / 8 > 0 ? BP_K27_BATCH / 8 : 1);
        p->k27_mark = (m >= BP_K27_MARK_OFF) ? BP_K27_MARK_OFF : (int)m;
    } else {
        int64_t m = (int64_t)published + BP_K27_BATCH;
        p->k27_mark = (m >= BP_K27_MARK_OFF) ? BP_K27_MARK_OFF : (int)m;
    }
}

/* Called with s->mu held by the finishing thread: run one unit or wait. */
static void k27_help_or_wait(struct bp_k27_spec *s) {
    k27_unit u;
    if (k27_pick(s, &u)) {
        pthread_mutex_unlock(&s->mu);
        k27_run(s, &u);
        pthread_mutex_lock(&s->mu);
        k27_complete(s, &u);
    } else {
        /* Nothing pickable: some unit is in flight on a worker and its
         * completion signals cv_main. */
        s->main_waiting = true;
        pthread_cond_wait(&s->cv_main, &s->mu);
        s->main_waiting = false;
    }
}

/* Called from try_fast_thin_fill once K0 has decided the multi-threaded
 * all_simple_tris route for this exact fill. Returns false (nothing touched
 * on the surface) if the speculation cannot be used; caller then discards. */
static bool k27_finish(const bp_path *path, bp_mat ctm, int num_threads,
                       float r, float g, float b, float a, bp_blend_mode bm,
                       const uint8_t *clip_mask, bp_surface *surf) {
    struct bp_k27_spec *s = path->k27;
    if (!s || !s->alive) return false;
    if (memcmp(&ctm, &s->ctm, sizeof(bp_mat)) != 0 || surf->w != s->w || surf->h != s->h ||
        num_threads != s->num_threads || path->sub_len < s->published_subs) {
        return false;
    }
    pthread_mutex_lock(&s->mu);
#ifdef KRIPTA_K27_DIAG
    s->d_batches_at_fill = s->pub_seq;
#endif
    /* Publish the suffix (path cannot change during the fill). */
    while (s->published_subs < path->sub_len) {
        int rc = k27_publish_locked(s, path, path->sub_len);
        if (rc < 0) {
            pthread_mutex_unlock(&s->mu);
            return false;   /* cannot happen when K0 said all_simple_tris */
        }
        if (rc == 0) k27_help_or_wait(s);
    }
    s->surf = surf;
    s->clip_mask = clip_mask;
    s->r = r; s->g = g; s->b = b; s->a = a;
    s->bm = bm;
    s->final_seq = s->pub_seq;
    s->finishing = true;
    pthread_cond_broadcast(&s->cv_work);
    while (s->bands_composited < s->nb) k27_help_or_wait(s);
    pthread_mutex_unlock(&s->mu);
    k27_shutdown(s, K27_WHY_FINISH);
    return true;
}

#endif /* KRIPTA_K27 */
