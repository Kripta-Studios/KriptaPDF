/* SPDX-License-Identifier: AGPL-3.0-only */
/* BG1 (Kripta Studios, 2026-12-18; lista de dibujo LD1, 2026-12-20): tubería por franjas del lienzo
 * diferido. Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). src/bp_render.c lo incluye solo con
 * KRIPTA_B1 o KRIPTA_GU1, después de bp_conv_worker.
 *
 * Antes de repartir: las aristas de los rellenos guardados (una vez, en paralelo por rellenos), la geometría
 * y las sumas por fila de los trazos de GU1, y la memoria de trabajo de cada tarea (tesela, planos de
 * cobertura de los lotes de rectángulos y teselas de los grupos), reservada entera: una tarea sin memoria no
 * toma franjas, así que ninguna operación se queda sin pintar a medias.
 *
 * Cada franja de KRIPTA_BG1_FILAS filas: (1) el fondo, con el mismo valor en cada píxel que el bucle de
 * bp_render_page; (2) las operaciones guardadas, en su orden, restringidas a sus filas, con las funciones de
 * fila de K0; (3) si es el final del contenido, bp_conv_worker sobre sus píxeles. Las franjas son disjuntas y
 * las toma el primer hilo libre del grupo de V4P (contador atómico), así que la franja cabe en la caché
 * mientras se pinta y los núcleos lentos no retrasan a los rápidos. Ningún paso lee filas de otra franja. */
typedef struct bp_bg1_tub {
    bp_bg1_lienzo *ld;
    int filas, nb;
    bool fondo, final;
    int sig;   /* siguiente franja (atómico) */
    int sig_t; /* siguiente trazo de las sumas previas (atómico) */
} bp_bg1_tub;

/* Memoria de trabajo de una tarea de franjas, por nivel de anidamiento de lienzos (0: el que se vacía). */
typedef struct bp_ld_memoria {
    bp_bg1_tub *tb;
    float *tesela;                       /* final: filas x w x 4 */
    uint16_t *cobertura[BP_LD_NIVELES];  /* plano de los lotes de rectángulos del nivel, filas x anchura, a cero */
    float *grupo[BP_LD_NIVELES];         /* tesela del lienzo hijo del nivel, filas x anchura x 4 */
} bp_ld_memoria;

typedef struct bp_ld_medidas {
    size_t cobertura[BP_LD_NIVELES], grupo[BP_LD_NIVELES]; /* elementos */
} bp_ld_medidas;

static void bp_ld_medir(const bp_bg1_lienzo *ld, int nivel, size_t filas, bp_ld_medidas *m) {
    for (int k = 0; k < ld->n; k++) {
        const bp_bg1_item *it = &ld->it[k];
        if (it->tipo == BP_LD_RECTS) {
            size_t n = filas * (size_t)ld->surf->w;
            if (n > m->cobertura[nivel]) m->cobertura[nivel] = n;
        } else if (it->tipo == BP_LD_GRUPO) {
            const bp_bg1_lienzo *c = it->u.grupo.hijo;
            size_t n = filas * (size_t)c->surf->w * 4u;
            if (n > m->grupo[nivel + 1]) m->grupo[nivel + 1] = n;
            bp_ld_medir(c, nivel + 1, filas, m);
        }
    }
}

static void bp_ld_memoria_liberar(bp_ld_memoria *m) {
    free(m->tesela);
    for (int i = 0; i < BP_LD_NIVELES; i++) {
        free(m->cobertura[i]);
        free(m->grupo[i]);
    }
}

static bool bp_ld_memoria_reservar(bp_ld_memoria *m, bp_bg1_tub *tb, const bp_ld_medidas *md) {
    memset(m, 0, sizeof(*m));
    m->tb = tb;
    bool ok = true;
    if (tb->final) {
        m->tesela = (float *)malloc((size_t)tb->filas * (size_t)tb->ld->surf->w * 4u * sizeof(float));
        ok = m->tesela != NULL;
    }
    for (int i = 0; ok && i < BP_LD_NIVELES; i++) {
        if (md->cobertura[i]) {
            m->cobertura[i] = (uint16_t *)calloc(md->cobertura[i], sizeof(uint16_t));
            ok = m->cobertura[i] != NULL;
        }
        if (ok && md->grupo[i]) {
            m->grupo[i] = (float *)malloc(md->grupo[i] * sizeof(float));
            ok = m->grupo[i] != NULL;
        }
    }
    if (!ok) bp_ld_memoria_liberar(m);
    return ok;
}

/* Vista con las coordenadas de una superficie de w columnas cuyas filas [y0, ...) viven en la tesela t
 * (aritmética de enteros: el motor solo indexa las filas de la franja). */
static inline float *bp_ld_vista(float *t, int y0, int w) {
    return (float *)(void *)((uintptr_t)t - (uintptr_t)((size_t)y0 * (size_t)w * 4u * sizeof(float)));
}

/* Los rellenos guardados de ld y de sus lienzos hijos, en v (si cabe) y su número. */
static int bp_ld_rellenos(bp_bg1_lienzo *ld, bp_bg1_item **v, int n) {
    for (int k = 0; k < ld->n; k++) {
        if (ld->it[k].tipo == BP_LD_RELLENO) {
            if (v) v[n] = &ld->it[k];
            n++;
        } else if (ld->it[k].tipo == BP_LD_GRUPO) {
            n = bp_ld_rellenos(ld->it[k].u.grupo.hijo, v, n);
        }
    }
    return n;
}

typedef struct bp_ld_aristas_rep {
    bp_bg1_item **v;
    int n;
    int sig; /* siguiente relleno (atómico) */
} bp_ld_aristas_rep;

/* Las aristas de cada relleno, una vez, en el primer hilo libre; quedan fijadas sus filas. */
static void *bp_ld_aristas_tarea(void *arg) {
    bp_ld_aristas_rep *rep = (bp_ld_aristas_rep *)arg;
    for (;;) {
        int i = __atomic_fetch_add(&rep->sig, 1, __ATOMIC_RELAXED);
        if (i >= rep->n) break;
        bp_bg1_item *it = rep->v[i];
        bp_ld_relleno_aristas(it->u.relleno, &it->y0, &it->y1);
    }
    return NULL;
}

static void bp_ld_aristas(bp_bg1_lienzo *ld) {
    bp_ld_aristas_rep rep = {NULL, bp_ld_rellenos(ld, NULL, 0), 0};
    if (rep.n == 0) return;
    rep.v = (bp_bg1_item **)malloc((size_t)rep.n * sizeof(*rep.v));
    if (!rep.v) { /* en este hilo */
        for (int k = 0; k < ld->n; k++) {
            bp_bg1_item *it = &ld->it[k];
            if (it->tipo == BP_LD_RELLENO) bp_ld_relleno_aristas(it->u.relleno, &it->y0, &it->y1);
            else if (it->tipo == BP_LD_GRUPO) bp_ld_aristas(it->u.grupo.hijo);
        }
        return;
    }
    bp_ld_rellenos(ld, rep.v, 0);
    int np = rep.n / 2 < ld->num_threads ? rep.n / 2 : ld->num_threads;
    if (np > 16) np = 16;
    if (np < 1) np = 1;
    bp_v4_lanzar(bp_ld_aristas_tarea, &rep, 0, np);
    free(rep.v);
}

static void *bp_bg1_tub_snap(void *arg) {
    bp_bg1_tub *tb = (bp_bg1_tub *)arg;
    bp_bg1_lienzo *ld = tb->ld;
    for (;;) {
        int i0 = __atomic_fetch_add(&tb->sig_t, 16, __ATOMIC_RELAXED);
        if (i0 >= ld->n) break;
        int i1 = i0 + 16 < ld->n ? i0 + 16 : ld->n;
        for (int i = i0; i < i1; i++) {
            if (ld->it[i].tipo == BP_BG1_TRAZO) bp_rast_bg1_snap(&ld->it[i].u.trazo.g, tb->filas);
        }
    }
    return NULL;
}

static void bp_b2_conv8(const float *src, uint8_t *dst, size_t npx) {
    bp_conv_job job = {src, dst, 0, npx};
    bp_conv_worker(&job);
}

/* B2 (Kripta Studios, 2026-12-19): franja directa. Si la última operación que toca la franja es un
 * relleno con periodo que escribe todos sus píxeles opacos (bp_b2_patron_opaco), lo anterior (fondo y
 * operaciones) queda tapado y cada píxel termina en bp_conv_worker(r, g, b, 1) de su fase: se copian
 * las filas del periodo ya convertido a la salida, sin pasar por float. Mismos bytes. */
static bool bp_b2_franja_directa(bp_bg1_tub *tb, int Y0, int Y1) {
    bp_bg1_lienzo *ld = tb->ld;
    const bp_surface *surf = ld->surf;
    int k = ld->n - 1;
    while (k >= 0 && (ld->it[k].y1 <= Y0 || ld->it[k].y0 >= Y1)) k--;
    if (k < 0 || ld->it[k].tipo != BP_BG1_PATRON) return false;
    int px0, py0, P, Q;
    const uint8_t *per8 = bp_b2_patron_opaco(ld->it[k].u.patron.pj, surf, Y0, Y1, &px0, &py0, &P, &Q);
    if (!per8) return false;
    const int w = surf->w;
    int fx = (0 - px0) % P;
    if (fx < 0) fx += P;
    for (int y = Y0; y < Y1; y++) {
        int fy = (y - py0) % Q;
        if (fy < 0) fy += Q;
        const uint8_t *fila = per8 + (size_t)fy * (size_t)P * 4u;
        uint8_t *d = ld->rgba_out + (size_t)y * (size_t)w * 4u;
        int x = 0, q = fx;
        while (x < w) {
            int n = P - q;
            if (n > w - x) n = w - x;
            memcpy(d + (size_t)x * 4u, fila + (size_t)q * 4u, (size_t)n * 4u);
            x += n;
            q = 0;
        }
    }
    return true;
}

static void bp_ld_liso(float *rgba, size_t i0, size_t i1, const float c[4]) {
    for (size_t i = i0; i < i1; i++) {
        rgba[i * 4u + 0u] = c[0];
        rgba[i * 4u + 1u] = c[1];
        rgba[i * 4u + 2u] = c[2];
        rgba[i * 4u + 3u] = c[3];
    }
}

static void bp_ld_pintar(bp_bg1_lienzo *ld, bp_surface *ts, int Y0, int Y1, int filas, bp_ld_memoria *m, int nivel);

/* Un lienzo hijo en las filas [Y0, Y1) de ts: su tesela a cero (la superficie de K0), sus operaciones y la
 * composición de bp_composite_surface_offset. */
static void bp_ld_pintar_grupo(const bp_bg1_item *it, bp_surface *ts, int Y0, int Y1, int filas, bp_ld_memoria *m,
                               int nivel) {
    bp_bg1_lienzo *c = it->u.grupo.hijo;
    const int cw = c->surf->w;
    int cy0 = Y0 - it->u.grupo.dy0, cy1 = Y1 - it->u.grupo.dy0;
    if (cy0 < 0) cy0 = 0;
    if (cy1 > c->surf->h) cy1 = c->surf->h;
    if (cy0 >= cy1) return;
    bp_surface cs = *c->surf;
    cs.rgba = bp_ld_vista(m->grupo[nivel + 1], cy0, cw);
    memset(cs.rgba + (size_t)cy0 * (size_t)cw * 4u, 0, (size_t)(cy1 - cy0) * (size_t)cw * 4u * sizeof(float));
    bp_ld_pintar(c, &cs, cy0, cy1, filas, m, nivel + 1);
    bp_ld_componer_filas(ts, &cs, it->u.grupo.dx0, it->u.grupo.dy0, it->a, it->bm, Y0, Y1, 0, cw);
}

/* Las operaciones de ld, en su orden, en las filas [Y0, Y1) de ts (la superficie de ld o una vista de una
 * tesela con sus coordenadas). */
static void bp_ld_pintar(bp_bg1_lienzo *ld, bp_surface *ts, int Y0, int Y1, int filas, bp_ld_memoria *m, int nivel) {
    const int w = ts->w;
    for (int k = 0; k < ld->n; k++) {
        bp_bg1_item *it = &ld->it[k];
        if (it->y1 <= Y0 || it->y0 >= Y1) continue;
        switch (it->tipo) {
        case BP_BG1_TRAZO:
            bp_rast_bg1_franja(ts, &it->u.trazo.t, &it->u.trazo.g, filas, Y0, Y1);
            break;
        case BP_BG1_PATRON:
            bp_bg1_patron_franja(it->u.patron.pj, ts, Y0, Y1);
            break;
        case BP_LD_RELLENO:
            bp_ld_relleno_filas(it->u.relleno, ts, Y0, Y1);
            break;
        case BP_LD_RECTS: {
            uint16_t *cov = m->cobertura[nivel];
            bp_rect_batch rb;
            memset(&rb, 0, sizeof(rb));
            rb.use_f32 = it->u.rects.f32;
            if (rb.use_f32) rb.rects = (bp_dev_rect *)it->u.rects.rects;
            else rb.rects16 = (bp_dev_rect16 *)it->u.rects.rects;
            rb.len = rb.cap = it->u.rects.n;
            rb.surf_h = ts->h;
            bp_k42_job job = {
                .rb = &rb, .surf = ts, .clip_mask = NULL,
                .cov = (uint16_t *)(void *)((uintptr_t)cov - (uintptr_t)((size_t)Y0 * (size_t)w * sizeof(uint16_t))),
                .r = it->r, .g = it->g, .b = it->b, .alpha = it->a,
                .half_w = it->u.rects.half_w, .stroke = it->u.rects.trazo, .row0 = Y0, .row1 = Y1
            };
            bp_k42_worker(&job);
            /* el plano vuelve a cero: solo la caja del lote tiene cobertura */
            int f0 = it->y0 > Y0 ? it->y0 : Y0, f1 = it->y1 < Y1 ? it->y1 : Y1;
            for (int y = f0; y < f1; y++) {
                memset(cov + (size_t)(y - Y0) * (size_t)w + (size_t)it->x0, 0,
                       (size_t)(it->x1 - it->x0) * sizeof(uint16_t));
            }
            break;
        }
        case BP_LD_PIXEL:
            bp_composite_pixel(ts, it->u.pixel, it->r, it->g, it->b, it->a, it->bm);
            break;
        case BP_LD_FORMULARIO: {
            const bp_fj_rec *R = it->u.formulario;
            for (int i = 0; i < R->nops; i++) bp_fj_componer(ts, &R->ops[i], NULL, Y0, Y1);
            break;
        }
        case BP_LD_GRUPO:
            bp_ld_pintar_grupo(it, ts, Y0, Y1, filas, m, nivel);
            break;
        case BP_LD_SUPERFICIE: {
            bp_surface src = {it->u.superficie.w, it->u.superficie.h, it->u.superficie.rgba, false, NULL};
            bp_ld_componer_filas(ts, &src, it->u.superficie.dx0, it->u.superficie.dy0, it->a, it->bm, Y0, Y1,
                                 0, it->u.superficie.w);
            break;
        }
        }
    }
}

static void *bp_bg1_tub_franjas(void *arg) {
    bp_ld_memoria *m = (bp_ld_memoria *)arg;
    bp_bg1_tub *tb = m->tb;
    bp_bg1_lienzo *ld = tb->ld;
    bp_surface *surf = ld->surf;
    const int w = surf->w, h = surf->h;
    /* Al final del contenido nadie más va a leer la superficie de la página: cada tarea pinta sus franjas
     * en su tesela de filas x w píxeles (en la caché), y la superficie de la página (16 MiB a 1000 px) no se
     * llega a tocar, ni a fallar sus páginas de memoria. */
    for (;;) {
        int b = __atomic_fetch_add(&tb->sig, 1, __ATOMIC_RELAXED);
        if (b >= tb->nb) break;
        int Y0 = b * tb->filas;
        int Y1 = Y0 + tb->filas < h ? Y0 + tb->filas : h;
        if (tb->final && bp_b2_franja_directa(tb, Y0, Y1)) continue;
        bp_surface ts = *surf;
        if (tb->final) ts.rgba = bp_ld_vista(m->tesela, Y0, w);
        if (tb->fondo) bp_ld_liso(ts.rgba, (size_t)Y0 * (size_t)w, (size_t)Y1 * (size_t)w, ld->bg);
        bp_ld_pintar(ld, &ts, Y0, Y1, tb->filas, m, 0);
        if (tb->final) {
            bp_conv_job job = {ts.rgba, ld->rgba_out, (size_t)Y0 * (size_t)w, (size_t)Y1 * (size_t)w};
            bp_conv_worker(&job);
        }
    }
    return NULL;
}

static void bp_bg1_vaciar(bp_bg1_lienzo *ld, bool final) {
    bp_surface *surf = ld->surf;
    const int filas = KRIPTA_BG1_FILAS;
    bp_bg1_tub tb;
    memset(&tb, 0, sizeof(tb));
    tb.ld = ld;
    tb.filas = filas;
    tb.nb = (surf->h + filas - 1) / filas;
    tb.fondo = ld->pendiente && !ld->hijo; /* la superficie de un hijo ya está a cero, como en K0 */
    tb.final = final && ld->rgba_out != NULL;
    int nt = ld->num_threads;
    if (nt > 64) nt = 64; /* el tope de bp_v4_lanzar */
    if (nt > tb.nb) nt = tb.nb;
    if (nt < 1) nt = 1;

    /* Aristas de los rellenos, repartidas entre a lo sumo 16 tareas (dos rellenos por tarea como mínimo). */
    bp_ld_aristas(ld);

    double *snaps = NULL;
    /* Geometría de cada trazo (en serie, es poco) y sus sumas por fila (en paralelo por trazos). */
    size_t nsnap = 0;
    for (int k = 0; k < ld->n; k++) {
        bp_bg1_item *it = &ld->it[k];
        if (it->tipo != BP_BG1_TRAZO) continue;
        int ns = bp_rast_bg1_geo(surf, &it->u.trazo.t, filas, &it->u.trazo.g);
        if (it->u.trazo.g.tipo == 2) {
            it->y0 = it->u.trazo.g.by0;
            it->y1 = it->u.trazo.g.by1;
        } else if (it->u.trazo.g.tipo == 0) {
            it->y0 = it->y1 = 0;
        }
        nsnap += (size_t)ns * 2u;
    }
    if (nsnap > 0) {
        /* Sin memoria para las sumas, snap queda a NULL y cada franja repite las sumas como V4G
         * (bp_v4g_segmento): la misma salida, más lenta. */
        snaps = (double *)malloc(nsnap * sizeof(double));
        if (snaps) {
            size_t off = 0;
            for (int k = 0; k < ld->n; k++) {
                bp_bg1_item *it = &ld->it[k];
                if (it->tipo != BP_BG1_TRAZO || it->u.trazo.g.tipo != 2) continue;
                it->u.trazo.g.snap = snaps + off;
                off += (size_t)(((it->u.trazo.g.by1 - 1) / filas - it->u.trazo.g.by0 / filas + 1) * 2);
            }
            bp_v4_lanzar(bp_bg1_tub_snap, &tb, 0, nt);
        }
    }

    bp_ld_medidas md;
    memset(&md, 0, sizeof(md));
    bp_ld_medir(ld, 0, (size_t)filas, &md);
    bp_ld_memoria mem[64];
    int nm = 0;
    while (nm < nt && bp_ld_memoria_reservar(&mem[nm], &tb, &md)) nm++;
    if (nm > 0) {
        bp_v4_lanzar(bp_bg1_tub_franjas, mem, sizeof(mem[0]), nm);
    } else {
        /* Sin memoria de trabajo: la página fallará (bp_render_page devuelve -1). La superficie queda con
         * valores definidos para lo que siga. */
        ld->pagina->sin_memoria = true;
        if (tb.fondo) bp_ld_liso(surf->rgba, 0, (size_t)surf->w * (size_t)surf->h, ld->bg);
    }
    for (int i = 0; i < nm; i++) bp_ld_memoria_liberar(&mem[i]);

    free(snaps);
    for (int k = 0; k < ld->n; k++) bp_bg1_item_liberar(ld, &ld->it[k]);
    ld->n = 0;
    ld->clip_bytes = 0;
    if (ld->pagina == ld) ld->copias = 0;
    ld->pendiente = false;
    if (tb.final && nm > 0) ld->convertido = true;
}

