/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un trazo de muchos subtrayectos, repartido por filas (Kripta Studios, 2026-12-23). Obra derivada de Kret-PDF-Engine
 * v0.1.0 (no0bie). src/bp_rast.c lo incluye antes de bp_rast_stroke_path.
 *
 * Con una banda por hilo, cada hilo recorre el trayecto entero para pintar su parte, y el trazo dura lo que la banda
 * más cargada en el núcleo más lento. Aquí se mira una sola vez, en paralelo, qué bandas toca cada subtrayecto, y las
 * bandas, más que hilos, se toman de una en una. Cada banda pinta sus subtrayectos en el orden del trayecto y con las
 * mismas cuentas: solo se salta los que stroke_path_worker descartaría en ella. */
#if defined(KRIPTA_P6)

#define TB_MIN_SUBS 4096 /* con menos, repartirlos no compensa */
#define TB_BANDAS 64
#define TB_TROZOS 16
#define TB_FILAS_MIN 8
#define TB_NINGUNA 255u

typedef struct trazo_bandas {
    stroke_path_task t; /* de la superficie entera */
    int m, trozos;
    uint8_t *de_fila;   /* banda de cada fila */
    uint8_t (*toca)[2]; /* primera y última banda de cada subtrayecto, o TB_NINGUNA */
    uint32_t *lista;    /* los de cada banda, seguidos y en orden */
    uint32_t n[TB_TROZOS][TB_BANDAS];
    size_t ini[TB_BANDAS + 1];
} trazo_bandas;

static void trazo_bandas_mirar(void *ctx, int k) {
    trazo_bandas *b = (trazo_bandas *)ctx;
    const bp_path *path = b->t.path;
    const bp_mat m = b->t.ctm;
    const double pad = STROKE_PAD(b->t.half_w), h = (double)b->t.band_y1;
    int s0, s1;
    bp_p_banda(0, path->sub_len, b->trozos, k, &s0, &s1);
    for (int si = s0; si < s1; si++) {
        const bp_subpath *sub = &path->subs[si];
        const bp_pt *p = path->pts + sub->start;
        double miny = 1e300, maxy = -1e300;
        for (int i = 0, cnt = BP_SUB_COUNT(sub); i < cnt; i++) {
            const double dy = m.b * p[i].x + m.d * p[i].y + m.f;
            if (dy < miny) miny = dy;
            if (dy > maxy) maxy = dy;
        }
        b->toca[si][0] = TB_NINGUNA;
        if (!(maxy + pad >= 0.0) || !(miny - pad < h)) continue;
        const int b0 = b->de_fila[miny - pad > 0.0 ? (int)(miny - pad) : 0];
        const int b1 = b->de_fila[maxy + pad < h ? (int)(maxy + pad) : b->t.band_y1 - 1];
        b->toca[si][0] = (uint8_t)b0;
        b->toca[si][1] = (uint8_t)b1;
        for (int q = b0; q <= b1; q++) b->n[k][q]++;
    }
}

static void trazo_bandas_apuntar(void *ctx, int k) {
    trazo_bandas *b = (trazo_bandas *)ctx;
    uint32_t *fin[TB_BANDAS];
    for (int q = 0; q < b->m; q++) {
        fin[q] = b->lista + b->ini[q];
        for (int j = 0; j < k; j++) fin[q] += b->n[j][q];
    }
    int s0, s1;
    bp_p_banda(0, b->t.path->sub_len, b->trozos, k, &s0, &s1);
    for (int si = s0; si < s1; si++) {
        if (b->toca[si][0] == TB_NINGUNA) continue;
        for (int q = b->toca[si][0]; q <= b->toca[si][1]; q++) *fin[q]++ = (uint32_t)si;
    }
}

static void trazo_bandas_pintar(void *ctx, int q) {
    const trazo_bandas *b = (const trazo_bandas *)ctx;
    stroke_path_task t = b->t;
    bp_p_banda(0, b->t.band_y1, b->m, q, &t.band_y0, &t.band_y1);
    t.lista = b->lista + b->ini[q];
    t.n_lista = (int)(b->ini[q + 1] - b->ini[q]);
    stroke_path_worker(&t);
}

/* Pinta el trazo t (la superficie entera, sin guiones) con nt hilos. false, sin pintar nada, si no compensa: pocos
 * subtrayectos, o tan altos que cada uno está en muchas bandas. */
static bool trazo_bandas_todo(const stroke_path_task *t, int nt) {
    const int h = t->band_y1, n = t->path->sub_len;
    int m = nt * 4 < TB_BANDAS ? nt * 4 : TB_BANDAS;
    if (m > h / TB_FILAS_MIN) m = h / TB_FILAS_MIN;
    if (n < TB_MIN_SUBS || m <= 1 || !(t->half_w < 1e6)) return false;
    trazo_bandas b = {.t = *t, .m = m, .trozos = nt < TB_TROZOS ? nt : TB_TROZOS};
    uint8_t *mem = (uint8_t *)malloc((size_t)h + 2u * (size_t)n);
    if (!mem) return false;
    b.de_fila = mem;
    b.toca = (uint8_t (*)[2])(mem + h);
    for (int q = 0; q < m; q++) {
        int y0, y1;
        bp_p_banda(0, h, m, q, &y0, &y1);
        memset(b.de_fila + y0, q, (size_t)(y1 - y0));
    }
    bp_p_repartir(trazo_bandas_mirar, &b, b.trozos, nt);
    for (int q = 0; q < m; q++) {
        b.ini[q + 1] = b.ini[q];
        for (int k = 0; k < b.trozos; k++) b.ini[q + 1] += b.n[k][q];
    }
    b.lista = b.ini[m] <= 4u * (size_t)n ? (uint32_t *)malloc((b.ini[m] + 1u) * sizeof(uint32_t)) : NULL;
    if (b.lista) {
        bp_p_repartir(trazo_bandas_apuntar, &b, b.trozos, nt);
        bp_p_repartir(trazo_bandas_pintar, &b, m, nt);
    }
    const bool hecho = b.lista != NULL;
    free(b.lista);
    free(mem);
    return hecho;
}

#else
#define trazo_bandas_todo(t, nt) false
#endif
