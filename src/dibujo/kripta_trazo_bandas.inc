/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un trazo de muchos subtrayectos, repartido por filas (Kripta Studios, 2026-12-23). Obra derivada de Kret-PDF-Engine
 * v0.1.0 (no0bie). src/dibujo/bp_rast.c lo incluye antes de bp_rast_stroke_path.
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
    const double pad = stroke_pad(&b->t), h = (double)b->t.band_y1;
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

static void trazo_bandas_soltar(trazo_bandas *b) {
    free(b->lista);
    free(b->de_fila);
}

/* Con t, m y trozos puestos y lo demás a cero, apunta los subtrayectos de cada banda. false, sin dejar nada reservado, si
 * son tan altos que cada uno está en muchas bandas o si no hay memoria. */
static bool trazo_bandas_preparar(trazo_bandas *b, int nt) {
    const int h = b->t.band_y1, n = b->t.path->sub_len, m = b->m;
    uint8_t *mem = (uint8_t *)malloc((size_t)h + 2u * (size_t)n);
    if (!mem) return false;
    b->de_fila = mem;
    b->toca = (uint8_t (*)[2])(mem + h);
    for (int q = 0; q < m; q++) {
        int y0, y1;
        bp_p_banda(0, h, m, q, &y0, &y1);
        memset(b->de_fila + y0, q, (size_t)(y1 - y0));
    }
    bp_p_repartir(trazo_bandas_mirar, b, b->trozos, nt);
    for (int q = 0; q < m; q++) {
        b->ini[q + 1] = b->ini[q];
        for (int k = 0; k < b->trozos; k++) b->ini[q + 1] += b->n[k][q];
    }
    b->lista = b->ini[m] <= 4u * (size_t)n ? (uint32_t *)malloc((b->ini[m] + 1u) * sizeof(uint32_t)) : NULL;
    if (!b->lista) {
        trazo_bandas_soltar(b);
        return false;
    }
    bp_p_repartir(trazo_bandas_apuntar, b, b->trozos, nt);
    return true;
}

/* Pinta el trazo t (la superficie entera, sin guiones) con nt hilos. false, sin pintar nada, si no compensa: pocos
 * subtrayectos, o tan altos que cada uno está en muchas bandas. */
static bool trazo_bandas_todo(const stroke_path_task *t, int nt) {
    int m = nt * 4 < TB_BANDAS ? nt * 4 : TB_BANDAS;
    if (m > t->band_y1 / TB_FILAS_MIN) m = t->band_y1 / TB_FILAS_MIN;
    if (t->path->sub_len < TB_MIN_SUBS || m <= 1 || !(stroke_pad(t) < 1e6)) return false;
    trazo_bandas b = {.t = *t, .m = m, .trozos = nt < TB_TROZOS ? nt : TB_TROZOS};
    if (!trazo_bandas_preparar(&b, nt)) return false;
    bp_p_repartir(trazo_bandas_pintar, &b, m, nt);
    trazo_bandas_soltar(&b);
    return true;
}

/* Un trazo de muchos subtrayectos que se queda con su ruta, para que lo pinten otros hilos banda a banda mientras quien lo
 * trazó sigue con el contenido (Kripta Studios, 2026-12-25). */
struct bp_trazo_cedido {
    trazo_bandas b;
    bp_path path;
    stroke_puntos pt;
};

/* Solo los trazos que bp_rast_stroke_path daría a trazo_bandas_todo con las mismas cuentas en cualquier banda: continuos,
 * opacos, sin modo de fusión y de menos de dos píxeles, que es donde cada píxel sale de su propia fila (bp_a70_stroke_band).
 * Las bandas son `bandas`, repartidas como bp_p_banda. Si devuelve el trazo, la ruta es suya y path queda vacía, con la misma capacidad; si devuelve
 * NULL (no es de esos, no compensa o falta memoria), path sigue igual y no se ha pintado nada. */
bp_trazo_cedido *bp_trazo_ceder(bp_path *path, bp_mat ctm, double line_width, int line_cap, int line_join, double miter_limit,
                                float r, float g, float b, float a, const uint8_t *clip_mask, bp_surface *surf, int bandas,
                                int hilos) {
    if (path->sub_len < TB_MIN_SUBS || bandas < 2 || bandas > TB_BANDAS || bandas > surf->h / TB_FILAS_MIN || !(a >= 0.999f) ||
        bp_trazo_deformado(ctm, line_width, surf->muestras)) return NULL;
    /* El grosor y la opacidad, como en trazo_pintar. */
    line_width = bp_trazo_ancho(line_width, ctm, surf->muestras);
    double scale = bp_mat_scale(ctm);
    if (scale < 1e-12) scale = 1e-12;
    if (miter_limit <= 0.0) miter_limit = 10.0;
    const double lw_px = line_width <= 0.0 ? 1.0 : line_width * scale;
    const double half_w = 0.5 * (lw_px < 1.0 ? 1.0 : lw_px);
    const float eff_a = lw_px < 1.0 ? a * (float)bp_clampd(lw_px, 0.0, 1.0) : a;
    if (!(half_w < 1.0) || eff_a <= 1e-6f) return NULL;
    bp_trazo_cedido *t = (bp_trazo_cedido *)calloc(1, sizeof(*t));
    if (!t) return NULL;
    stroke_puntos_de(&t->pt, ctm, line_width, lw_px, line_cap, line_join, a);
    t->path = *path;
    t->path.curvas = NULL;
    t->path.resumidas = NULL; /* se las queda path */
    t->path.resumidas_vista = NULL;
    t->path.resumidas_len = t->path.resumidas_cap = 0;
    t->path.sin_ver = NULL; /* se la queda path */
    t->path.sin_ver_len = t->path.sin_ver_cap = 0;
    t->b.t = (stroke_path_task){&t->path, NULL, 0, ctm, half_w, lw_px < 1.0 && surf->muestras > 1.0f, line_cap, line_join, miter_limit,
                                surf, clip_mask, r, g, b, eff_a, BP_BM_NORMAL, 0, surf->h, &t->pt, NULL, 0};
    t->b.m = bandas;
    t->b.trozos = hilos < 1 ? 1 : hilos < TB_TROZOS ? hilos : TB_TROZOS;
    /* A cambio, path recibe sitio para otra ruta igual: lo que venga después no depende de que quede memoria para crecer. */
    bp_pt *pts = (bp_pt *)malloc((size_t)path->pt_cap * sizeof(bp_pt));
    bp_subpath *subs = (bp_subpath *)malloc((size_t)path->sub_cap * sizeof(bp_subpath));
    if (!pts || !subs || !trazo_bandas_preparar(&t->b, hilos)) {
        free(pts);
        free(subs);
        free(t);
        return NULL;
    }
    path->pts = pts;
    path->pts_mmap_bytes = 0;
    path->subs = subs;
    bp_path_reset(path);
    return t;
}

void bp_trazo_cedido_pintar(const bp_trazo_cedido *t, int banda) {
    trazo_bandas_pintar((void *)&t->b, banda);
}

void bp_trazo_cedido_soltar(bp_trazo_cedido *t) {
    trazo_bandas_soltar(&t->b);
    bp_path_free(&t->path);
    free(t);
}

#else
#define trazo_bandas_todo(t, nt) false
#endif
