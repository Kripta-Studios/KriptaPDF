/* SPDX-License-Identifier: AGPL-3.0-only */
/* Contribucion de optimizacion (K36, activable con -DKRIPTA_K36 junto a
 * -DKRIPTA_K31): Kripta Studios, 2026-12-18. Solape de la descompresion PF de
 * la malla tipo 5 con su rasterizado mediante una cola acotada sobre los
 * slots ya reservados de ring_mem. Solo se incluye desde bp_mesh_pat.c. */
#ifndef KRIPTA_K36_INC
#define KRIPTA_K36_INC

#ifndef KRIPTA_K36_SLOTS
#define KRIPTA_K36_SLOTS 3      /* 2..BP_SH5_RING_SLOTS; RSS extra <= (S-1)*buf_bytes */
#endif
#if KRIPTA_K36_SLOTS < 2 || KRIPTA_K36_SLOTS > BP_SH5_RING_SLOTS
#error "KRIPTA_K36_SLOTS debe estar en [2, BP_SH5_RING_SLOTS]"
#endif

/* Cola acotada productor (hilo que ejecuta bp_par_flate_run y por tanto
 * on_wave) -> consumidor (hilo nuevo, coordinador del pool raster como tid 0).
 *
 * Propiedad de los slots (todo bajo mu):
 *   - el productor posee slot[tail] (la "stage" actual), nunca contado en count;
 *   - slots [head, head+count) son de la cola; el consumidor procesa head y
 *     solo lo libera (count--) al volver de bp_sh5_process_chunk;
 *   - el productor solo pasa a tail+1 cuando count <= S-2 (slot libre).
 * Un slot cedido no lo vuelve a tocar el productor hasta que el consumidor lo
 * libera. ctx y pool los escribe solo el consumidor mientras la cola vive. */
typedef struct bp_k36_q {
    pthread_mutex_t mu;
    pthread_cond_t cv_data;
    pthread_cond_t cv_space;
    uint8_t *slot[BP_SH5_RING_SLOTS];
    const uint8_t *buf[BP_SH5_RING_SLOTS]; /* inicio del tramo (slot o slot+row) */
    int rows[BP_SH5_RING_SLOTS];
    int n_slots;
    int head;
    int tail;
    int count;
    bool closed;
    /* Solo lectura para el consumidor tras el arranque. */
    bp_sh5_pool *pool;
    bp_sh5_ctx *ctx;
    int n_bg;
    int nt;
} bp_k36_q;

static void *bp_k36_consumer(void *arg) {
    bp_k36_q *q = (bp_k36_q *)arg;
    for (;;) {
        pthread_mutex_lock(&q->mu);
        while (q->count == 0 && !q->closed) {
            pthread_cond_wait(&q->cv_data, &q->mu);
        }
        if (q->count == 0) {            /* cerrada y drenada */
            pthread_mutex_unlock(&q->mu);
            break;
        }
        int h = q->head;
        const uint8_t *buf = q->buf[h];
        int rows = q->rows[h];
        pthread_mutex_unlock(&q->mu);

        /* Mismo orden FIFO y mismos (buf, rows) que la llamada sincrona K31. */
        bp_sh5_process_chunk(q->pool, q->ctx, buf, rows, q->n_bg, q->nt);

        pthread_mutex_lock(&q->mu);
        q->head = (h + 1) % q->n_slots;
        q->count--;
        pthread_cond_signal(&q->cv_space);
        pthread_mutex_unlock(&q->mu);
    }
    return NULL;
}

/* Equivalente a bp_sh5_pf_flush_stage, pero cediendo el tramo a la cola en
 * lugar de rasterizarlo aqui. Mismas filas, misma fila previa, mismo resto
 * (copiado al slot siguiente en vez de memmove dentro del mismo slot). */
static void bp_k36_flush_stage(bp_sh5_pf_ctx *pc, bp_k36_q *q) {
    size_t row_bytes = pc->row_bytes;
    int new_rows = (int)(pc->stage_got / row_bytes);
    if (new_rows <= 0) return;
    size_t used = (size_t)new_rows * row_bytes;
    size_t rem = pc->stage_got - used;

    uint8_t *base = pc->stage_buf;
    uint8_t *cur_buf = base;
    int cur_rows = 0;
    if (pc->has_prev) {
        memcpy(cur_buf, pc->prev_row, row_bytes);
        cur_rows = 1 + new_rows;
    } else {
        cur_buf += row_bytes;
        cur_rows = new_rows;
    }
    memcpy(pc->prev_row, cur_buf + (size_t)(cur_rows - 1) * row_bytes, row_bytes);
    pc->has_prev = true;

    /* Reserva el slot siguiente antes de ceder el actual: el resto se copia
     * desde un slot aun propio. El consumidor siempre progresa (no depende del
     * productor), asi que esta espera no puede bloquearse indefinidamente. */
    pthread_mutex_lock(&q->mu);
    while (q->count >= q->n_slots - 1) {
        pthread_cond_wait(&q->cv_space, &q->mu);
    }
    int cur = q->tail;
    int next = (cur + 1) % q->n_slots;
    pthread_mutex_unlock(&q->mu);

    uint8_t *nbase = q->slot[next];
    if (rem > 0) {
        memcpy(nbase + row_bytes, base + row_bytes + used, rem);
    }

    pthread_mutex_lock(&q->mu);
    q->buf[cur] = cur_buf;
    q->rows[cur] = cur_rows;
    q->tail = next;
    q->count++;
    pthread_cond_signal(&q->cv_data);
    pthread_mutex_unlock(&q->mu);

    pc->stage_buf = nbase;
    pc->stage_got = rem;
}

/* Arranque: devuelve true si la cola y el consumidor quedaron activos. Con
 * false no queda nada creado y el llamador sigue en modo sincrono (K31). */
static bool bp_k36_start(bp_k36_q *q, pthread_t *th, uint8_t *ring_mem, size_t buf_bytes,
                         int ring_slots, bp_sh5_pool *pool, bp_sh5_ctx *ctx, int n_bg, int nt) {
    memset(q, 0, sizeof(*q));
    int s = KRIPTA_K36_SLOTS;
    if (s > ring_slots) s = ring_slots;
    if (s < 2 || !ring_mem) return false;
    q->n_slots = s;
    for (int i = 0; i < s; i++) q->slot[i] = ring_mem + (size_t)i * buf_bytes;
    q->pool = pool;
    q->ctx = ctx;
    q->n_bg = n_bg;
    q->nt = nt;
    if (pthread_mutex_init(&q->mu, NULL) != 0) return false;
    if (pthread_cond_init(&q->cv_data, NULL) != 0) {
        pthread_mutex_destroy(&q->mu);
        return false;
    }
    if (pthread_cond_init(&q->cv_space, NULL) != 0) {
        pthread_cond_destroy(&q->cv_data);
        pthread_mutex_destroy(&q->mu);
        return false;
    }
    if (bp_pthread_create_small(th, bp_k36_consumer, q) != 0) {
        pthread_cond_destroy(&q->cv_space);
        pthread_cond_destroy(&q->cv_data);
        pthread_mutex_destroy(&q->mu);
        return false;
    }
    return true;
}

/* Cierre con drenaje completo: todo tramo cedido se rasteriza (igual que en
 * K31, donde cada tramo cedido ya se habia pintado al ceder). Tras el join el
 * pool, ctx y todos los slots vuelven a ser exclusivos del llamador. */
static void bp_k36_finish(bp_k36_q *q, pthread_t th) {
    pthread_mutex_lock(&q->mu);
    q->closed = true;
    pthread_cond_signal(&q->cv_data);
    pthread_mutex_unlock(&q->mu);
    pthread_join(th, NULL);
    pthread_cond_destroy(&q->cv_space);
    pthread_cond_destroy(&q->cv_data);
    pthread_mutex_destroy(&q->mu);
}

#endif /* KRIPTA_K36_INC */
