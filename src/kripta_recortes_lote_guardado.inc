/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un lote de C1 guardado para pintarlo por franjas del lienzo diferido (Kripta Studios, 2026-12-25). Lo incluye
 * kripta_recortes_lote_franjas.inc al final.
 *
 * Es un bp_c1_lote que no ejecuta nada: solo guarda sus operaciones (bp_c1_guardar y las bp_c1_meter_* de siempre). Al vaciar el
 * lienzo se hacen sus aristas (la fase A), y cada franja ejecuta las operaciones en sus filas con c1_tarea_franja y las cierra con
 * c1_tarea_cerrar, sobre su tesela y con el estado de esas filas en la memoria del hilo. Las franjas de C1 y las del lienzo son las
 * mismas filas, y C1 no lee otras: el resultado es el de ejecutar el lote entero. */
_Static_assert(KRIPTA_C1_FILAS == KRIPTA_BG1_FILAS, "una franja del lienzo es una franja del lote");

struct bp_c1_hilo {
    bp_c1_lote l; /* solo lo que miran las tareas; tmp[0] es del hilo */
    c1_fila F[KRIPTA_C1_FILAS];
    struct c1_vacio V[KRIPTA_C1_FILAS * C1_HUECOS];
    c1_banda B;
    uint8_t *mask; /* KRIPTA_C1_FILAS x w */
};

bp_c1_lote *bp_c1_guardar(int w, int h, int num_threads) {
    bp_c1_lote *l = (bp_c1_lote *)calloc(1, sizeof(*l));
    if (!l) return NULL;
    l->activo = l->guarda = true;
    l->w = w;
    l->h = h;
    l->nt = num_threads;
    l->bh = KRIPTA_C1_FILAS;
    return l;
}

size_t bp_c1_guardado_bytes(int puntos, int trayectos, int cajas) {
    if (puntos < 0) return sizeof(bp_c1_lote) + C1_GUARDA_BYTES + C1_GUARDA_OPS * (sizeof(c1_op) + sizeof(c1_breve)); /* vacío */
    return 2u * (sizeof(c1_op) + sizeof(c1_breve)) + (size_t)puntos * (2u * sizeof(bp_pt) + sizeof(bp_edge)) +
           (size_t)trayectos * (2u * sizeof(bp_subpath) + sizeof(bp_edge)) + (size_t)cajas * 8u * sizeof(float);
}

int bp_c1_guardado_preparar(bp_c1_lote *l) {
    if (l->nops > 0) c1_tanda_tomar(l, &l->x);
    l->a = &l->x;
    return l->x.nops;
}

/* Solo lleva, además de recortes, un relleno blanco opaco y Normal (bp_ld_quitar_blancos). Antes de bp_c1_guardado_preparar. */
bool bp_c1_guardado_blanco(const bp_c1_lote *l) {
    int n = 0;
    for (int k = 0; k < l->nops && n < 2; k++) {
        const c1_op *o = &l->ops[k];
        if (o->tipo == C1_RECORTE) continue;
        if (o->r != 1.0f || o->g != 1.0f || o->b != 1.0f || !(o->a >= 0.0f && o->a <= 1.0f) || (o->tipo == C1_RUTA && o->bm != BP_BM_NORMAL)) return false;
        n++;
    }
    return n == 1;
}

void bp_c1_guardado_aristas(bp_c1_lote *l, int k) { c1_aristas(l, 0, k); }

int bp_c1_guardado_ancho(const bp_c1_lote *l) {
    int n = 256;
    for (int k = 0; k < l->x.nops; k++) if (l->x.ops[k].ne + 1 > n) n = l->x.ops[k].ne + 1;
    return n;
}

void bp_c1_guardado_liberar(bp_c1_lote *l) {
    if (!l) return;
    l->activo = false;
    l->nops = 0;
    c1_tanda_liberar(&l->x);
    bp_c1_lote_destruir(l);
}

bp_c1_hilo *bp_c1_hilo_crear(int ancho, int w) {
    bp_c1_hilo *m = (bp_c1_hilo *)calloc(1, sizeof(*m));
    if (!m) return NULL;
    m->mask = (uint8_t *)malloc((size_t)KRIPTA_C1_FILAS * (size_t)w);
    if (m->mask && c1_tmp_asegurar(&m->l.tmp[0], ancho, w)) return m;
    bp_c1_hilo_liberar(m);
    return NULL;
}

void bp_c1_hilo_liberar(bp_c1_hilo *m) {
    if (!m) return;
    c1_tmp_liberar(&m->l.tmp[0]);
    free(m->mask);
    free(m);
}

/* p, que empieza en la fila y0 de elementos de n bytes, visto con las filas de la página. */
static void *c1_virtual(void *p, int y0, size_t n) { return (void *)((uintptr_t)p - (uintptr_t)y0 * n); }

void bp_c1_guardado_filas(const bp_c1_lote *g, bp_c1_hilo *m, const uint8_t *clip, float *rgba, const int caja[4], int Y0, int Y1) {
    bp_c1_lote *l = &m->l;
    const size_t w = (size_t)g->w;
    const int bi = Y0 / KRIPTA_C1_FILAS;
    l->mask = (uint8_t *)c1_virtual(m->mask, Y0, w);
    for (int y = Y0 > caja[1] ? Y0 : caja[1]; y < Y1 && y < caja[3]; y++) {
        uint8_t *d = l->mask + (size_t)y * w + (size_t)caja[0];
        const size_t n = (size_t)(caja[2] - caja[0]);
        if (clip) memcpy(d, clip + (size_t)y * w + (size_t)caja[0], n);
        else memset(d, 255, n);
    }
    l->F = (c1_fila *)c1_virtual(m->F, Y0, sizeof(c1_fila));
    l->V = (struct c1_vacio *)c1_virtual(m->V, Y0, C1_HUECOS * sizeof(struct c1_vacio));
    l->B = (c1_banda *)c1_virtual(&m->B, bi, sizeof(c1_banda));
    l->rgba = rgba;
    l->w = g->w;
    l->h = g->h;
    l->bh = KRIPTA_C1_FILAS;
    l->np = l->nt = 1;
    l->x = g->x;
    l->xk0 = 0;
    l->xk1 = g->x.nops;
    l->filas_listas = false;
    memcpy(l->caja, caja, sizeof(l->caja));
    BP_X86_FN(c1_tarea_franja)(l, 0, bi);
    l->seq_cierre = g->seq + 1;
    BP_X86_FN(c1_tarea_cerrar)(l, 0, bi);
}

int bp_c1_guardado_n(const bp_c1_lote *l) { return l->nops; }

void bp_c1_guardado_dejar(bp_c1_lote *l, int n) {
    if (n < l->nops) l->nops = n;
    if (n == 0) l->arena_len = 0;
}

void bp_c1_guardado_pasar(const bp_c1_lote *g, bp_c1_lote *l, const uint8_t *mask, bp_surface *surf, int num_threads) {
    if (l && !l->activo) l = NULL;
    const c1_tanda t = {.arena = g->arena};
    for (int k = 0; k < g->nops; k++) {
        const c1_op *o = &g->ops[k];
        if (o->tipo == C1_RECORTE) continue;
        const float *R = (const float *)(g->arena + o->o_rect);
        bp_path p;
        if (l) l->vx0 = o->vx0, l->vx1 = o->vx1;
        if (o->tipo == C1_RUTA) {
            c1_ruta_de(&t, o, &p);
            if (l && bp_c1_meter_ruta(l, &p, o->ctm, o->eo, o->r, o->g, o->b, o->a, o->bm)) continue;
        } else {
            float *q = l ? bp_c1_rects_reservar(l, o->nrect) : NULL;
            if (q) memcpy(q, R, (size_t)o->nrect * 4u * sizeof(float));
            if (q && bp_c1_meter_rects(l, o->nrect, o->r, o->g, o->b, o->a)) continue;
        }
        if (l) bp_c1_vaciar(l); /* sin memoria: con la máscara */
        l = NULL;
        if (o->tipo == C1_RUTA) {
            bp_rast_fill_path(&p, o->ctm, o->eo, o->r, o->g, o->b, o->a, o->bm, mask, surf, num_threads);
            continue;
        }
        bp_path_init(&p);
        for (int i = 0; i < o->nrect; i++, R += 4) bp_path_rect(&p, R[0], R[1], R[2] - R[0], R[3] - R[1]);
        bp_rast_fill_path(&p, bp_mat_identity(), false, o->r, o->g, o->b, o->a, o->bm, mask, surf, num_threads);
        bp_path_free(&p);
    }
}
