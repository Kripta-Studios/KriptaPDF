/* SPDX-License-Identifier: AGPL-3.0-only */
/* BG1 (Kripta Studios, 2026-12-18; lista de dibujo LD1, 2026-12-20): tubería por franjas del lienzo
 * diferido. Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). src/contenido/bp_render.c lo incluye solo con
 * KRIPTA_B1 o KRIPTA_GU1, después de bp_conv_worker.
 *
 * Antes de repartir: las aristas de los rellenos guardados (una vez, en paralelo por rellenos), y la geometría
 * y las sumas por fila de los trazos de GU1. Cada tarea reserva al empezar toda su memoria de trabajo (tesela,
 * planos de cobertura de los lotes de rectángulos y teselas de los grupos): una tarea sin memoria no toma
 * franjas, así que ninguna operación se queda pintada a medias.
 *
 * Cada franja de KRIPTA_BG1_FILAS filas: (1) el fondo, con el mismo valor en cada píxel que el bucle de
 * bp_render_page; (2) las operaciones guardadas, en su orden, restringidas a sus filas, con las funciones de
 * fila de K0; (3) si es el final del contenido, bp_conv_worker sobre sus píxeles. Las franjas son disjuntas y
 * las toma el primer hilo libre del grupo de V4P (contador atómico), así que la franja cabe en la caché
 * mientras se pinta y los núcleos lentos no retrasan a los rápidos. Ningún paso lee filas de otra franja.
 *
 * Tres atajos exactos, que solo dejan de hacer lo que no cambia ningún píxel:
 *   - cubierta: si un rectángulo opaco tapa enteras las filas de la franja, lo anterior (fondo incluido) no
 *     influye: la franja empieza con su color y sigue desde la operación siguiente;
 *   - tramos: un grupo solo pone a cero y compone las columnas a las que llegan sus operaciones (fuera de
 *     ellas su superficie es transparente y la composición no haría nada);
 *   - liso: al final del contenido, las columnas de la franja a las que no llega ninguna operación posterior
 *     al fondo (o a la cubierta) terminan en bp_conv_worker de ese color: se escribe ese RGBA8 directamente. */
typedef struct bp_bg1_tub {
    bp_bg1_lienzo *ld;
    int filas, nb;
    bool fondo, final;
    bool parte; /* bp_bg1_vaciar_filas: el lienzo sigue pendiente */
    int sig;   /* siguiente franja (atómico) */
    int sig_t; /* siguiente trazo de las sumas previas (atómico) */
    const struct bp_ld_medidas *md; /* tamaños de la memoria de trabajo de cada tarea */
} bp_bg1_tub;

/* Memoria de trabajo de una tarea de franjas, por nivel de anidamiento de lienzos (0: el que se vacía). */
typedef struct bp_ld_memoria {
    float *tesela;                       /* final: filas x w x 4 */
    uint16_t *cobertura[BP_LD_NIVELES];  /* plano de los lotes de rectángulos del nivel, filas x anchura, a cero */
    float *grupo[BP_LD_NIVELES];         /* tesela del lienzo hijo del nivel, filas x anchura x 4 */
    float *formulario[BP_LD_NIVELES];    /* composiciones de los formularios del nivel (bp_fj_rec_floats) */
    /* Las máscaras del nivel, filas x anchura cada una, en las filas desde mascara_y: una llena y, encima, la de cada uno de los
     * mascara_n recortes de mascara_de, de fuera a dentro, con los de debajo. */
    uint8_t *mascara[BP_LD_NIVELES];
    const bp_ld_recorte *mascara_de[BP_LD_NIVELES][BP_LD_RECORTES_MAX];
    int mascara_n[BP_LD_NIVELES], mascara_y[BP_LD_NIVELES], mascara_y1[BP_LD_NIVELES], mascara_w[BP_LD_NIVELES];
    bp_c1_hilo *lote;                    /* para los lotes de C1 */
    float *imagen;                       /* lo que pide cada imagen (bp_ld_imagen_memoria) */
    const struct bp_ld_tramos *tramos;   /* las únicas columnas en que hay algo, o NULL (bp_ld_franja_lisa) */
    int con_algo[2]; /* con tramos, las filas de la franja con algo; las demás están sin rellenar */
    const bp_bg1_item *const *fuera; /* las operaciones que bp_ld_pintar se salta, las de cada lienzo seguidas y en orden, y NULL; o NULL */
} bp_ld_memoria;

typedef struct bp_ld_medidas {
    size_t cobertura[BP_LD_NIVELES], grupo[BP_LD_NIVELES], formulario[BP_LD_NIVELES], mascara[BP_LD_NIVELES], imagen; /* elementos */
    int lote; /* bp_c1_guardado_ancho; 0: no hay lotes de C1 */
} bp_ld_medidas;

static size_t bp_ld_imagen_memoria(const bp_bg1_item *it, size_t filas, size_t w);
static void bp_ld_imagen_filas(const bp_bg1_item *it, bp_surface *ts, const uint8_t *clip, float *mem, int filas, int Y0, int Y1);

static void bp_ld_medir(const bp_bg1_lienzo *ld, int nivel, size_t filas, bp_ld_medidas *m) {
    for (int k = 0; k < ld->n; k++) {
        const bp_bg1_item *it = &ld->it[k];
        if (it->rec || (it->tipo == BP_LD_RECTS && it->u.rects.llena)) {
            const size_t n = filas * (size_t)ld->surf->w * (it->rec ? (size_t)it->rec->largo + 1u : 1u);
            if (n > m->mascara[nivel]) m->mascara[nivel] = n;
        }
        if (it->tipo == BP_LD_RECTS) {
            size_t n = filas * (size_t)ld->surf->w;
            if (n > m->cobertura[nivel]) m->cobertura[nivel] = n;
        } else if (it->tipo == BP_LD_LOTE) {
            const int n = bp_c1_guardado_ancho(it->u.lote.lote);
            if (n > m->lote) m->lote = n;
        } else if (it->tipo == BP_LD_IMAGEN) {
            size_t n = bp_ld_imagen_memoria(it, filas, (size_t)ld->surf->w);
            if (n > m->imagen) m->imagen = n;
        } else if (it->tipo == BP_LD_FORMULARIO) {
            size_t n = bp_fj_rec_floats(it->u.formulario, ld->surf->w, (int)filas);
            if (n > m->formulario[nivel]) m->formulario[nivel] = n;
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
    free(m->imagen);
    bp_c1_hilo_liberar(m->lote);
    for (int i = 0; i < BP_LD_NIVELES; i++) {
        free(m->cobertura[i]);
        free(m->grupo[i]);
        free(m->formulario[i]);
        free(m->mascara[i]);
    }
}

/* La máscara de K0 con el recorte r (NULL: ninguno, y está llena), y los de fuera, en las filas [Y0, Y1) de una superficie de w
 * columnas, con sus coordenadas. Se guardan las de todos los de fuera: los recortes van en pila (q y Q), así que al volver a uno la suya
 * sigue ahí, y en cada franja ninguna se hace dos veces. Dos lienzos del mismo nivel pueden no tener ninguno y empezar en la misma
 * fila: valen sus filas y su ancho. */
static const uint8_t *bp_ld_mascara(bp_ld_memoria *m, int nivel, const bp_ld_recorte *r, int w, int Y0, int Y1) {
    const size_t paso = (size_t)(Y1 - Y0) * (size_t)w;
    const bp_ld_recorte **de = m->mascara_de[nivel], *v[BP_LD_RECORTES_MAX];
    const int n = r ? r->largo : 0;
    int k = n;
    if (m->mascara_y[nivel] != Y0 || m->mascara_y1[nivel] != Y1 || m->mascara_w[nivel] != w) {
        memset(m->mascara[nivel], 255, paso);
        m->mascara_n[nivel] = 0;
        m->mascara_y[nivel] = Y0;
        m->mascara_y1[nivel] = Y1;
        m->mascara_w[nivel] = w;
    }
    for (; k > 0 && !(k <= m->mascara_n[nivel] && de[k - 1] == r); r = r->fuera) v[--k] = r;
    for (; k < n; k++) {
        uint8_t *px = m->mascara[nivel] + (size_t)k * paso;
        memcpy(px + paso, px, paso);
        bp_ld_borde_filas(v[k]->borde, (uint8_t *)bp_fj_virtual(px + paso, Y0, w, 1u), Y0, Y1);
        de[k] = v[k];
        m->mascara_n[nivel] = k + 1;
    }
    return (uint8_t *)bp_fj_virtual(m->mascara[nivel] + (size_t)n * paso, Y0, w, 1u);
}

static bool bp_ld_memoria_reservar(bp_ld_memoria *m, bp_bg1_tub *tb, const bp_ld_medidas *md) {
    memset(m, 0, sizeof(*m));
    bool ok = true;
    if (tb->final && tb->fondo) {
        m->tesela = (float *)malloc((size_t)tb->filas * (size_t)tb->ld->surf->w * 4u * sizeof(float));
        ok = m->tesela != NULL;
    }
    if (ok && md->lote) {
        m->lote = bp_c1_hilo_crear(md->lote, tb->ld->surf->w);
        ok = m->lote != NULL;
    }
    if (ok && md->imagen) {
        m->imagen = (float *)malloc(md->imagen * sizeof(float));
        ok = m->imagen != NULL;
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
        if (ok && md->formulario[i]) {
            m->formulario[i] = (float *)malloc(md->formulario[i] * sizeof(float));
            ok = m->formulario[i] != NULL;
        }
        if (ok && md->mascara[i]) {
            m->mascara[i] = (uint8_t *)malloc(md->mascara[i]);
            m->mascara_y[i] = -1;
            ok = m->mascara[i] != NULL;
        }
    }
    if (!ok) bp_ld_memoria_liberar(m);
    return ok;
}

/* Los rellenos guardados de ld y de sus lienzos hijos, en v (si cabe) y su número. */
static int bp_ld_rellenos(bp_bg1_lienzo *ld, bp_bg1_item **v, int n) {
    for (int k = 0; k < ld->n; k++) {
        if (ld->it[k].tipo == BP_LD_RELLENO) {
            if (ld->it[k].listo) continue;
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

/* Las filas de un trazo con recorte, solo donde este deja algo. */
static void bp_ld_filas_vivas(bp_bg1_item *it) {
    if (!it->rec) return;
    if (it->y0 < it->rec->vivo[1]) it->y0 = it->rec->vivo[1];
    if (it->y1 > it->rec->vivo[3]) it->y1 = it->rec->vivo[3];
}

/* Con un recorte, además, solo donde este deja algo. */
static void bp_ld_item_aristas(bp_bg1_item *it) {
    if (it->listo) return;
    it->listo = true;
    bp_ld_relleno_aristas(it->u.relleno, &it->y0, &it->y1);
    if (!it->rec) return;
    int c[4] = {it->x0, it->y0, it->x1, it->y1};
    bp_ld_caja_cortar(c, it->rec->vivo);
    it->x0 = c[0]; it->y0 = c[1]; it->x1 = c[2]; it->y1 = c[3];
}

/* Las aristas de los recortes que lleva alguna operación de ld o de sus lienzos hijos. false: sin memoria. */
static bool bp_ld_bordes(bp_bg1_lienzo *ld) {
    for (bp_ld_recorte *r = ld->recortes; r; r = r->otro) {
        if (!r->usado || r->borde) continue;
        r->borde = bp_ld_borde_crear(&r->ruta, r->ctm, r->even_odd, ld->surf->w, ld->surf->h);
        if (!r->borde) return false;
    }
    for (int k = 0; k < ld->n; k++) {
        if (ld->it[k].tipo == BP_LD_GRUPO && !bp_ld_bordes(ld->it[k].u.grupo.hijo)) return false;
    }
    return true;
}

/* Las aristas de cada relleno, una vez, en el primer hilo libre; quedan fijadas sus filas. */
static void *bp_ld_aristas_tarea(void *arg) {
    bp_ld_aristas_rep *rep = (bp_ld_aristas_rep *)arg;
    for (;;) {
        int i = __atomic_fetch_add(&rep->sig, 1, __ATOMIC_RELAXED);
        if (i >= rep->n) break;
        bp_bg1_item *it = rep->v[i];
        bp_ld_item_aristas(it);
    }
    return NULL;
}

static void bp_ld_aristas(bp_bg1_lienzo *ld, int nt) {
    bp_ld_aristas_rep rep = {NULL, bp_ld_rellenos(ld, NULL, 0), 0};
    if (rep.n == 0) return;
    rep.v = (bp_bg1_item **)malloc((size_t)rep.n * sizeof(*rep.v));
    if (!rep.v) { /* en este hilo */
        for (int k = 0; k < ld->n; k++) {
            bp_bg1_item *it = &ld->it[k];
            if (it->tipo == BP_LD_RELLENO) bp_ld_item_aristas(it);
            else if (it->tipo == BP_LD_GRUPO) bp_ld_aristas(it->u.grupo.hijo, 1);
        }
        return;
    }
    bp_ld_rellenos(ld, rep.v, 0);
    int np = rep.n / 2 < nt ? rep.n / 2 : nt;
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

/* B2: franja directa. Si la última operación que toca la franja es un relleno con periodo que escribe todos sus
 * píxeles opacos (bp_b2_patron_opaco), lo anterior (fondo y operaciones) queda tapado y cada píxel termina en
 * bp_conv_worker(r, g, b, 1) de su fase: se copian las filas del periodo ya convertido a la salida, sin pasar por
 * float. Mismos bytes. */
static bool bp_b2_franja_directa(bp_bg1_tub *tb, int Y0, int Y1) {
    bp_bg1_lienzo *ld = tb->ld;
    const bp_surface *surf = ld->surf;
    int k = ld->n - 1;
    while (k >= 0 && (ld->it[k].y1 <= Y0 || ld->it[k].y0 >= Y1)) k--;
    if (k < 0 || ld->it[k].tipo != BP_BG1_PATRON) return false;
    if (ld->hechas && k < ld->hechas[Y0 / tb->filas]) return false; /* ya está en la superficie, quizá con algo pintado a mano encima */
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

/* La última operación de ld que tapa enteras las filas [Y0, Y1) con un color opaco (un lote de un solo
 * rectángulo de relleno con cubre), o -1. */
static int bp_ld_cubierta(const bp_bg1_lienzo *ld, int Y0, int Y1) {
    if (ld->cubiertas == 0) return -1;
    for (int k = ld->n - 1; k >= 0; k--) {
        const bp_bg1_item *it = &ld->it[k];
        if (it->tipo == BP_LD_RECTS && it->u.rects.cubre && it->u.rects.cy0 <= (float)Y0 &&
            it->u.rects.cy1 >= (float)Y1) {
            return k;
        }
    }
    return -1;
}

/* Tramos de columnas [a, b), ordenados y disjuntos, a lo sumo BP_LD_TRAMOS. */
#define BP_LD_TRAMOS 16
typedef struct bp_ld_tramos {
    int n;
    int t[BP_LD_TRAMOS][2];
} bp_ld_tramos;

static void bp_ld_tramo_mas(bp_ld_tramos *s, int a0, int a1) {
    int n = s->n, i = 0;
    while (i < n && s->t[i][1] < a0) i++;
    int j = i;
    while (j < n && s->t[j][0] <= a1) {
        if (s->t[j][0] < a0) a0 = s->t[j][0];
        if (s->t[j][1] > a1) a1 = s->t[j][1];
        j++;
    }
    if (j == i && n == BP_LD_TRAMOS) { /* no caben más: se une al vecino más cercano */
        if (i == n || (i > 0 && a0 - s->t[i - 1][1] < s->t[i][0] - a1)) s->t[i - 1][1] = a1;
        else s->t[i][0] = a0;
        return;
    }
    if (j == i) {
        memmove(&s->t[i + 1], &s->t[i], (size_t)(n - i) * sizeof(s->t[0]));
        n++;
    } else if (j > i + 1) {
        memmove(&s->t[i + 1], &s->t[j], (size_t)(n - j) * sizeof(s->t[0]));
        n -= j - i - 1;
    }
    s->t[i][0] = a0;
    s->t[i][1] = a1;
    s->n = n;
}

/* ¿Hay en la superficie de ld algo ya pintado de sus filas [Y0, Y1)? (bp_bg1_vaciar_filas) */
static bool bp_ld_hay_hechas(const bp_bg1_lienzo *ld, int Y0, int Y1) {
    if (!ld->hechas) return false;
    for (int b = Y0 / KRIPTA_BG1_FILAS; b * KRIPTA_BG1_FILAS < Y1; b++) {
        if (ld->hechas[b] >= 0) return true;
    }
    return false;
}

/* filas crece hasta [y0, y1). */
static void bp_ld_filas_mas(int filas[2], int y0, int y1) {
    if (y0 < filas[0]) filas[0] = y0;
    if (y1 > filas[1]) filas[1] = y1;
}

/* Los píxeles a los que puede llegar un trazo recto: sus extremos y medio grosor (en diagonal, el de un remate cuadrado), con holgura. */
static void bp_ld_trazo_caja(const bp_v4_trazo *t, int w, int h, int c[4]) {
    const double m = t->half_w * 1.41421356237 + 2.0;
    const bool vale = isfinite(t->p0.x + t->p1.x) && isfinite(t->p0.y + t->p1.y) && isfinite(m); /* si no, toda la superficie */
    c[0] = vale ? (int)bp_clampd(fmin(t->p0.x, t->p1.x) - m, 0.0, w) : 0;
    c[1] = vale ? (int)bp_clampd(fmin(t->p0.y, t->p1.y) - m, 0.0, h) : 0;
    c[2] = vale ? (int)bp_clampd(fmax(t->p0.x, t->p1.x) + m + 1.0, 0.0, w) : w;
    c[3] = vale ? (int)bp_clampd(fmax(t->p0.y, t->p1.y) + m + 1.0, 0.0, h) : h;
}

/* Las cajas en que cabe lo que pinta la operación k de ld, que no es un grupo: la suya o, si es una serie corta de trazos rectos, la de cada
 * uno. La de los cuatro lados de un marco sería la página entera, y en casi todas las franjas solo hay dos rayas. tr: la primera serie sin
 * pasar. */
enum { BP_LD_SERIE = 8 };
static int bp_ld_item_cajas(const bp_bg1_lienzo *ld, int k, const bp_trama **tr, int c[BP_LD_SERIE][4]) {
    const bp_bg1_item *it = &ld->it[k];
    while (*tr && (*tr)->hasta <= k) *tr = (*tr)->sig;
    if (*tr && (*tr)->desde == k && (*tr)->hasta - k <= BP_LD_SERIE) {
        for (int j = k; j < (*tr)->hasta; j++) bp_ld_trazo_caja(&ld->it[j].u.trazo.t, ld->surf->w, ld->surf->h, c[j - k]);
        return (*tr)->hasta - k;
    }
    memcpy(c[0], (const int[4]){it->x0, it->y0, it->x1, it->y1}, sizeof(c[0]));
    return 1;
}

/* Las de f (bp_ld_memoria.fuera) que son de ld, o NULL. */
static const bp_bg1_item *const *bp_ld_fuera_de(const bp_bg1_item *const *f, const bp_bg1_lienzo *ld) {
    const uintptr_t de = (uintptr_t)ld->it, largo = (uintptr_t)ld->n * sizeof(*ld->it);
    while (f && *f && (uintptr_t)*f - de >= largo) f++;
    return f && *f ? f : NULL;
}

/* Añade a s las columnas a las que llegan las operaciones de ld desde la k0, menos las de fuera, en sus filas [Y0, Y1), desplazadas xoff y recortadas a
 * [0, wmax), y a filas, sus filas en ld. false: no se sabe (los patrones y los formularios en caché pueden llegar a toda la anchura). */
static bool bp_ld_tramos_de(const bp_bg1_lienzo *ld, int k0, const bp_bg1_item *const *fuera, int Y0, int Y1, int xoff, int wmax,
                            bp_ld_tramos *s, int filas[2]) {
    const bp_trama *tr = ld->tramas;
    for (int k = k0; k < ld->n; k++) {
        const bp_bg1_item *it = &ld->it[k];
        if (it->y1 <= Y0 || it->y0 >= Y1) continue;
        if (fuera && *fuera == it) {
            fuera++;
            continue;
        }
        if (it->tipo == BP_LD_PAPEL) continue; /* donde no hay nada más lo pone bp_ld_franja_lisa */
        if (it->tipo == BP_BG1_PATRON || it->tipo == BP_LD_FORMULARIO) return false;
        if (it->tipo == BP_LD_GRUPO) {
            /* las columnas del grupo son las de sus operaciones, o toda su anchura si tiene cubierta o algo ya pintado */
            const bp_bg1_lienzo *c = it->u.grupo.hijo;
            int cy0 = Y0 - it->u.grupo.dy0, cy1 = Y1 - it->u.grupo.dy0;
            if (cy0 < 0) cy0 = 0;
            if (cy1 > c->surf->h) cy1 = c->surf->h;
            if (cy0 >= cy1) continue;
            int lim = xoff + it->u.grupo.dx0 + c->surf->w;
            if (lim > wmax) lim = wmax;
            int cf[2] = {cy1, cy0};
            if (bp_ld_cubierta(c, cy0, cy1) >= 0 || bp_ld_hay_hechas(c, cy0, cy1)) {
                bp_ld_filas_mas(cf, cy0, cy1);
                int a0 = xoff + it->u.grupo.dx0;
                if (a0 < 0) a0 = 0;
                if (a0 < lim) bp_ld_tramo_mas(s, a0, lim);
            } else if (!bp_ld_tramos_de(c, 0, NULL, cy0, cy1, xoff + it->u.grupo.dx0, lim, s, cf)) {
                return false;
            }
            if (cf[0] < cf[1]) bp_ld_filas_mas(filas, cf[0] + it->u.grupo.dy0, cf[1] + it->u.grupo.dy0);
            continue;
        }
        int c[BP_LD_SERIE][4];
        for (int i = bp_ld_item_cajas(ld, k, &tr, c) - 1; i >= 0; i--) {
            if (c[i][3] <= Y0 || c[i][1] >= Y1) continue;
            bp_ld_filas_mas(filas, c[i][1], c[i][3]);
            int a0 = c[i][0] + xoff, a1 = c[i][2] + xoff;
            if (a0 < 0) a0 = 0;
            if (a1 > wmax) a1 = wmax;
            if (a0 < a1) bp_ld_tramo_mas(s, a0, a1);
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

static void bp_ld_color_cubierta(const bp_bg1_item *it, float c[4]) {
    c[0] = it->r;
    c[1] = it->g;
    c[2] = it->b;
    c[3] = 1.0f;
}

static void bp_ld_pintar(bp_bg1_lienzo *ld, bp_surface *ts, int Y0, int Y1, int filas, bp_ld_memoria *m, int nivel,
                         int k0);

/* El papel, debajo de lo pintado en las filas [Y0, Y1) de ts; con s, solo en sus columnas. */
static void bp_ld_papel_filas(const bp_bg1_lienzo *ld, bp_surface *ts, int Y0, int Y1, const bp_ld_tramos *s) {
    const size_t w = (size_t)ts->w;
    for (int y = Y0; y < Y1; y++) {
        const size_t f0 = (size_t)y * w;
        if (!s) bp_pagina_papel(ts->rgba, ld->papel, f0, f0 + w);
        for (int i = 0; s && i < s->n; i++) bp_pagina_papel(ts->rgba, ld->papel, f0 + (size_t)s->t[i][0], f0 + (size_t)s->t[i][1]);
    }
}

/* ¿Deja r como están todos los píxeles de [x0, x1) x [y0, y1)? */
static bool bp_ld_recorte_dentro(const bp_recorte *r, int x0, int x1, int y0, int y1) {
    for (int i = 0; i < 4; i++) {
        const double x = r->nx[i] < 0.0 ? x1 - 0.5 : x0 + 0.5, y = r->ny[i] < 0.0 ? y1 - 0.5 : y0 + 0.5;
        if (!(r->nx[i] * x + r->ny[i] * y + r->d[i] >= 0.5 + 1e-6)) return false;
    }
    return true;
}

/* El formulario que es lo único de c y que, compuesto en su superficie vacía, la deja como la suya: del mismo tamaño y en el mismo sitio,
 * opaco, Normal y sin máscara. NULL: no lo hay. */
static bp_bg1_lienzo *bp_ld_envuelto(const bp_bg1_lienzo *c, int cy0, int cy1) {
    const bp_bg1_item *it = c->it;
    if (c->n != 1 || it->tipo != BP_LD_GRUPO || it->a != 1.0f || it->bm != BP_BM_NORMAL || it->rec || c->papel || c->surf->premul) return NULL;
    if (it->u.grupo.lum || it->u.grupo.clip || it->u.grupo.dx0 != 0 || it->u.grupo.dy0 != 0) return NULL;
    bp_bg1_lienzo *h = it->u.grupo.hijo;
    return h->surf->w == c->surf->w && h->surf->h == c->surf->h && !h->surf->premul && !bp_ld_hay_hechas(h, cy0, cy1) ? h : NULL;
}

/* Lo que hace al alfa de los píxeles [x0, x1) x [y0, y1) componerlos sobre nada (comp_surf_worker): lo que casi tapa, tapa. */
static void bp_ld_tapar(bp_surface *s, int x0, int x1, int y0, int y1) {
    for (int y = y0; y < y1; y++) {
        float *px = s->rgba + (size_t)y * (size_t)s->w * 4u;
        for (int x = x0; x < x1; x++) {
            if (px[(size_t)x * 4u + 3u] >= 0.9999f) px[(size_t)x * 4u + 3u] = 1.0f;
        }
    }
}

/* Las columnas del tramo t en que se pone el fondo: 3 más por cada lado. comp4_px compone de cuatro en cuatro píxeles y, para elegir la
 * cuenta, mira también los que no pinta. */
static void bp_ld_tramo_fondo(const int t[2], int w, size_t c[2]) {
    c[0] = (size_t)(t[0] > 3 ? t[0] - 3 : 0);
    c[1] = (size_t)(t[1] < w - 3 ? t[1] + 3 : w);
}

/* Un lienzo hijo en sus filas [cy0, cy1), sobre ts: su tesela (a cero, con su cubierta o, si ya tiene hecho operaciones
 * pintadas en su superficie, con esas filas de ella), sus operaciones y la composición de bp_composite_surface_offset, solo
 * en las columnas a las que llegan. La superficie solo se lee: otro vaciado por partes del padre puede volver a pasar. */
static void bp_ld_pintar_grupo_filas(const bp_bg1_item *it, bp_surface *ts, int cy0, int cy1, int hecho, int filas,
                                     bp_ld_memoria *m, int nivel) {
    bp_bg1_lienzo *c = it->u.grupo.hijo;
    const int cw = c->surf->w;
    const bp_recorte *fuera[BP_LD_NIVELES]; /* los recortes de los que solo envuelven a otro: se pinta el de dentro, una vez */
    int nf = 0;
    if (hecho < 0 && it->a == 1.0f && it->bm == BP_BM_NORMAL && !it->u.grupo.lum && !it->u.grupo.clip && !ts->premul) {
        for (bp_bg1_lienzo *h; (h = bp_ld_envuelto(c, cy0, cy1)) != NULL; c = h, nivel++) {
            if (c->recortado) fuera[nf++] = &c->recorte;
        }
    }
    int kc = bp_ld_cubierta(c, cy0, cy1);
    if (kc < hecho) kc = -1;
    bp_ld_tramos s = {0, {{0}}};
    int f[2] = {cy1, cy0}; /* las filas con algo */
    if (kc >= 0 || hecho >= 0 || !bp_ld_tramos_de(c, 0, bp_ld_fuera_de(m->fuera, c), cy0, cy1, 0, cw, &s, f)) {
        f[0] = cy0;
        f[1] = cy1;
        s.n = 1;
        s.t[0][0] = 0;
        s.t[0][1] = cw;
        if (c->recortado) bp_recorte_columnas(&c->recorte, cy0, cy1, &s.t[0][0], &s.t[0][1]);
    }
    if (f[0] < cy0) f[0] = cy0;
    if (f[1] > cy1) f[1] = cy1;
    if (s.n == 0 || f[0] >= f[1]) return;
    bp_surface cs = *c->surf;
    cs.rgba = (float *)bp_fj_virtual(m->grupo[nivel + 1], cy0, cw, 16u);
    if (kc >= 0) {
        float col[4];
        bp_ld_color_cubierta(&c->it[kc], col);
        bp_ld_liso(cs.rgba, (size_t)cy0 * (size_t)cw, (size_t)cy1 * (size_t)cw, col);
    } else if (hecho >= 0) {
        const size_t i0 = (size_t)cy0 * (size_t)cw * 4u;
        memcpy(cs.rgba + i0, c->surf->rgba + i0, (size_t)(cy1 - cy0) * (size_t)cw * 4u * sizeof(float));
    } else {
        for (int y = f[0]; y < f[1]; y++) { /* la superficie a cero de K0, donde se va a leer */
            for (int i = 0; i < s.n; i++) {
                size_t v[2];
                bp_ld_tramo_fondo(s.t[i], cw, v);
                memset(cs.rgba + ((size_t)y * (size_t)cw + v[0]) * 4u, 0, (v[1] - v[0]) * 4u * sizeof(float));
            }
        }
    }
    bp_ld_pintar(c, &cs, cy0, cy1, filas, m, nivel + 1, kc >= 0 ? kc + 1 : hecho > 0 ? hecho : 0);
    for (int i = 0; i < s.n; i++) {
        if (c->recortado) bp_recorte_filas(&cs, &c->recorte, s.t[i][0], s.t[i][1], f[0], f[1]);
        for (int j = nf; j-- > 0;) {
            if (bp_ld_recorte_dentro(fuera[j], s.t[i][0], s.t[i][1], f[0], f[1])) continue;
            bp_ld_tapar(&cs, s.t[i][0], s.t[i][1], f[0], f[1]);
            bp_recorte_filas(&cs, fuera[j], s.t[i][0], s.t[i][1], f[0], f[1]);
        }
        bp_ld_componer_filas(ts, &cs, it->u.grupo.dx0, it->u.grupo.dy0, it->u.grupo.lum, it->u.grupo.clip, it->a, it->bm,
                             f[0] + it->u.grupo.dy0, f[1] + it->u.grupo.dy0, s.t[i][0], s.t[i][1]);
    }
}

/* Un lienzo hijo en las filas [Y0, Y1) de ts. Con parte ya pintada, franja a franja de las suyas: cada una va por donde va. */
static void bp_ld_pintar_grupo(const bp_bg1_item *it, bp_surface *ts, int Y0, int Y1, int filas, bp_ld_memoria *m,
                               int nivel) {
    const bp_bg1_lienzo *c = it->u.grupo.hijo;
    int cy0 = Y0 - it->u.grupo.dy0, cy1 = Y1 - it->u.grupo.dy0;
    if (cy0 < 0) cy0 = 0;
    if (cy1 > c->surf->h) cy1 = c->surf->h;
    const bool junto = !bp_ld_hay_hechas(c, cy0, cy1);
    while (cy0 < cy1) {
        const int b = cy0 / KRIPTA_BG1_FILAS, corte = (b + 1) * KRIPTA_BG1_FILAS, y1 = junto || corte > cy1 ? cy1 : corte;
        bp_ld_pintar_grupo_filas(it, ts, cy0, y1, junto ? -1 : c->hechas[b], filas, m, nivel);
        cy0 = y1;
    }
}

/* Las operaciones de ld desde la k0, en su orden, en las filas [Y0, Y1) de ts (la superficie de ld o una
 * vista de una tesela con sus coordenadas). */
static void bp_ld_pintar(bp_bg1_lienzo *ld, bp_surface *ts, int Y0, int Y1, int filas, bp_ld_memoria *m, int nivel,
                         int k0) {
    const int w = ts->w;
    const bp_trama *tr = ld->tramas;
    const bp_bg1_item *const *fuera = bp_ld_fuera_de(m->fuera, ld);
    for (int k = k0; k < ld->n; k++) {
        bp_bg1_item *it = &ld->it[k];
        if (fuera && *fuera == it) {
            fuera++;
            continue;
        }
        while (tr && tr->hasta <= k) tr = tr->sig;
        if (tr && tr->desde == k) {
            if (!it->rec) {
                bp_trama_pintar(tr, ts, Y0, Y1, it->u.trazo.g.opaca);
            } else if (it->y1 > Y0 && it->y0 < Y1 && it->rec->vivo[3] > Y0 && it->rec->vivo[1] < Y1) { /* como en bp_rast_v4_filas */
                const uint8_t *clip = bp_ld_mascara(m, nivel, it->rec, w, Y0, Y1);
                const int y = bp_rast_v4_trama_recortada(ts, clip, tr, Y0, Y1);
                for (int j = k; y < Y1 && y < tr->y1 && j < tr->hasta; j++) bp_rast_v4_filas(ts, clip, NULL, &ld->it[j].u.trazo.t, 1, y, Y1);
            }
            k = tr->hasta - 1;
            continue;
        }
        if (it->y1 <= Y0 || it->y0 >= Y1) continue;
        if (it->rec && (it->rec->vivo[3] <= Y0 || it->rec->vivo[1] >= Y1)) continue;
        const uint8_t *clip = it->rec ? bp_ld_mascara(m, nivel, it->rec, w, Y0, Y1) : it->clip;
        switch (it->tipo) {
        case BP_BG1_TRAZO:
            if (clip) bp_rast_v4_filas(ts, clip, NULL, &it->u.trazo.t, 1, Y0, Y1);
            else bp_rast_bg1_franja(ts, &it->u.trazo.t, &it->u.trazo.g, filas, Y0, Y1);
            break;
        case BP_BG1_PATRON:
            bp_bg1_patron_franja(it->u.patron.pj, ts, Y0, Y1);
            break;
        case BP_LD_MOSAICO:
            bp_patron_pintar_filas(it->u.mosaico.q, it->u.mosaico.clip, (size_t)(it->x1 - it->x0), it->a, it->bm, ts, Y0, Y1);
            break;
        case BP_LD_RELLENO:
            bp_ld_relleno_filas(it->u.relleno, ts, clip, Y0, Y1);
            break;
        case BP_LD_CONTORNO:
            (void)bp_ld_contorno_filas(it->u.contorno, ts, clip, Y0, Y1, false, NULL);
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
                .rb = &rb, .surf = ts, .clip_mask = clip || !it->u.rects.llena ? clip : bp_ld_mascara(m, nivel, NULL, w, Y0, Y1),
                .cov = cov, .paso = (size_t)w, .fila0 = Y0, .col0 = 0, .col1 = w,
                .r = it->r, .g = it->g, .b = it->b, .alpha = it->a,
                .half_w = it->u.rects.half_w, .stroke = it->u.rects.trazo, .row0 = Y0, .row1 = Y1
            };
            BP_X86_FN(bp_k42_worker)(&job);
            /* el plano vuelve a cero: solo la caja del lote tiene cobertura */
            int f0 = it->y0 > Y0 ? it->y0 : Y0, f1 = it->y1 < Y1 ? it->y1 : Y1;
            for (int y = f0; y < f1; y++) {
                memset(cov + (size_t)(y - Y0) * (size_t)w + (size_t)it->x0, 0,
                       (size_t)(it->x1 - it->x0) * sizeof(uint16_t));
            }
            break;
        }
        case BP_LD_PIXEL:
            if (!clip || clip[it->u.pixel]) bp_composite_pixel(ts, it->u.pixel, it->r, it->g, it->b, it->a, it->bm);
            break;
        case BP_LD_LINEA:
            if (!bp_trazo_plan_filas(it->u.linea, ts, clip, Y0, Y1)) __atomic_store_n(&ld->pagina->sin_memoria, true, __ATOMIC_RELAXED);
            break;
        case BP_LD_LOTE:
            bp_c1_guardado_filas(it->u.lote.lote, m->lote, clip, ts->rgba, it->u.lote.caja, Y0, Y1);
            break;
        case BP_LD_IMAGEN:
            bp_ld_imagen_filas(it, ts, clip, m->imagen, filas, Y0, Y1);
            break;
        case BP_LD_FORMULARIO:
            bp_fj_componer_ops(it->u.formulario, ts, m->formulario[nivel], Y0, Y1);
            break;
        case BP_LD_GRUPO:
            bp_ld_pintar_grupo(it, ts, Y0, Y1, filas, m, nivel);
            break;
        case BP_LD_PAPEL: bp_ld_papel_filas(ld, ts, m->tramos ? m->con_algo[0] : Y0, m->tramos ? m->con_algo[1] : Y1, m->tramos); break;
        case BP_LD_SUPERFICIE: {
            bp_surface src = {it->u.superficie.w, it->u.superficie.h, it->u.superficie.rgba, false, NULL, 0.0f};
            bp_ld_componer_filas(ts, &src, it->u.superficie.dx0, it->u.superficie.dy0, NULL, NULL, it->a, it->bm, Y0, Y1,
                                 0, it->u.superficie.w);
            break;
        }
        }
    }
}

/* Los píxeles [i0, i1) de la salida, del color c8. */
static void bp_ld_liso8(uint8_t *salida, size_t i0, size_t i1, const uint8_t c8[4]) {
    if (c8[0] == c8[1] && c8[0] == c8[2] && c8[0] == c8[3]) { /* el papel blanco */
        if (i0 < i1) memset(salida + i0 * 4u, c8[0], (i1 - i0) * 4u);
        return;
    }
    for (size_t i = i0; i < i1; i++) memcpy(salida + i * 4u, c8, 4);
}

/* Liso, al final del contenido: las filas y las columnas de [Y0, Y1) a las que no llega ninguna operación desde la k0
 * terminan en bp_conv_worker(col): se escriben en la salida sin rellenar ni convertir; el resto, por tramos.
 * false si no se saben las columnas (la franja sigue por el camino general). */
static bool bp_ld_franja_lisa(bp_bg1_tub *tb, bp_ld_memoria *m, bp_surface *ts, int k0, const float col[4],
                              int Y0, int Y1) {
    bp_bg1_lienzo *ld = tb->ld;
    const int w = ts->w;
    bp_ld_tramos s = {0, {{0}}};
    int f[2] = {Y1, Y0}; /* las filas con algo */
    if (!bp_ld_tramos_de(ld, k0, NULL, Y0, Y1, 0, w, &s, f)) return false;
    if (f[0] < Y0) f[0] = Y0;
    if (f[1] > Y1) f[1] = Y1;
    uint8_t c8[4];
    float liso[4]; /* como queda donde no llega nada: el fondo transparente, con el papel debajo */
    memcpy(liso, col, sizeof(liso));
    if (ld->papel) bp_pagina_papel(liso, ld->papel, 0, 1);
    bp_b2_conv8(liso, c8, 1);
    for (int y = f[0]; y < f[1]; y++) {
        size_t f0 = (size_t)y * (size_t)w;
        for (int i = 0; i < s.n; i++) {
            size_t v[2];
            bp_ld_tramo_fondo(s.t[i], w, v);
            bp_ld_liso(ts->rgba, f0 + v[0], f0 + v[1], col);
        }
    }
    m->tramos = &s;
    memcpy(m->con_algo, f, sizeof(m->con_algo));
    bp_ld_pintar(ld, ts, Y0, Y1, tb->filas, m, 0, k0);
    m->tramos = NULL;
    for (int y = Y0; y < Y1; y++) {
        size_t f0 = (size_t)y * (size_t)w;
        const int n = y >= f[0] && y < f[1] ? s.n : 0;
        int x = 0;
        for (int i = 0; i <= n; i++) {
            int fin = i < n ? s.t[i][0] : w;
            if (x < fin) bp_ld_liso8(ld->rgba_out, f0 + (size_t)x, f0 + (size_t)fin, c8);
            x = fin;
            if (i < n) {
                bp_conv_job job = {ts->rgba, ld->rgba_out, f0 + (size_t)s.t[i][0], f0 + (size_t)s.t[i][1]};
                bp_conv_worker(&job);
                x = s.t[i][1];
            }
        }
    }
    return true;
}

/* Una franja de fondo liso, col, en que lo pintado cae en cajas que no se pisan: la salida se llena del fondo, y los rellenos que están
 * solos en la suya van directos a ella (kripta_relleno_directo.inc). Lo demás, en la tesela, solo en su caja. false, sin hacer nada, si no
 * hay ninguno de esos o no se sabe adónde llega algo.
 *
 * También los de un formulario opaco y Normal: sobre su superficie transparente un relleno deja su color y su alfa tal cual, y al
 * componerla en la página salen las mismas cuentas que con el relleno puesto en ella. */
enum { BP_LD_CAJAS = 128 };
typedef struct bp_ld_caja {
    int c[4];
    const bp_bg1_item *solo;  /* el relleno que va directo, o NULL */
    const bp_bg1_item *grupo; /* el formulario en que está, o NULL */
    int orden;                /* de los que van directos: primero los de la página y luego los de cada formulario, en el de sus listas */
} bp_ld_caja;
typedef struct bp_ld_cajas_ya {
    bp_ld_caja *v;
    int n, orden, x0[BP_LD_CAJAS], x1[BP_LD_CAJAS], y0[BP_LD_CAJAS], y1[BP_LD_CAJAS]; /* las de v, por columnas, para mirarlas deprisa */
    int vistas;             /* operaciones que ya han dado su caja */
    bool dentro, sin_solas; /* se ha entrado en algún formulario; se ha dejado porque no compensa */
} bp_ld_cajas_ya;

/* Añade j a s, junto con las que pisa. false: no cabe. */
static bool bp_ld_caja_mas(bp_ld_cajas_ya *s, bp_ld_caja j) {
    if (j.c[0] >= j.c[2] || j.c[1] >= j.c[3]) return true;
    int *const x0 = s->x0, *const x1 = s->x1, *const y0 = s->y0, *const y1 = s->y1;
    for (;;) {
        int pisa = 0;
        for (int i = 0; i < s->n; i++) pisa |= (x0[i] < j.c[2]) & (x1[i] > j.c[0]) & (y0[i] < j.c[3]) & (y1[i] > j.c[1]);
        if (!pisa) break;
        for (int i = 0; i < s->n;) {
            if (x0[i] >= j.c[2] || x1[i] <= j.c[0] || y0[i] >= j.c[3] || y1[i] <= j.c[1]) {
                i++;
                continue;
            }
            if (x0[i] < j.c[0]) j.c[0] = x0[i];
            if (y0[i] < j.c[1]) j.c[1] = y0[i];
            if (x1[i] > j.c[2]) j.c[2] = x1[i];
            if (y1[i] > j.c[3]) j.c[3] = y1[i];
            j.solo = NULL;
            const int u = --s->n;
            s->v[i] = s->v[u];
            x0[i] = x0[u];
            y0[i] = y0[u];
            x1[i] = x1[u];
            y1[i] = y1[u];
        } /* ha crecido: otra vuelta */
    }
    if (s->n == BP_LD_CAJAS) return false;
    const int u = s->n++;
    x0[u] = j.c[0];
    y0[u] = j.c[1];
    x1[u] = j.c[2];
    y1[u] = j.c[3];
    s->v[u] = j;
    return true;
}

/* ¿Se deja de mirar la franja? Cada BP_LD_CAJAS operaciones, si no queda ningún relleno solo en su caja: donde hay tanto encima no suele salir
 * otro, y en un plano de miles de trazos mirarlos todos costaba más que lo que ahorra. */
static bool bp_ld_cajas_deja(bp_ld_cajas_ya *s) {
    if (++s->vistas % BP_LD_CAJAS != 0) return false;
    for (int i = 0; i < s->n; i++) {
        if (s->v[i].solo) return false;
    }
    return s->sin_solas = true;
}

/* Las cajas de las operaciones de ld desde la k0 en las filas [Y0, Y1) de la página, de w columnas. g: el formulario del que es ld, o NULL.
 * abrir: entrar en los de ld que se componen sin cambiar nada. */
static bool bp_ld_cajas_de(bp_ld_cajas_ya *s, const bp_bg1_lienzo *ld, int k0, const bp_bg1_item *g, bool abrir, int w, int Y0, int Y1) {
    const int dx = g ? g->u.grupo.dx0 : 0, dy = g ? g->u.grupo.dy0 : 0;
    const bp_trama *tr = ld->tramas;
    for (int k = k0; k < ld->n; k++) {
        const bp_bg1_item *it = &ld->it[k];
        if (it->y1 <= Y0 - dy || it->y0 >= Y1 - dy) continue;
        if (it->rec && (it->rec->vivo[3] <= Y0 - dy || it->rec->vivo[1] >= Y1 - dy)) continue;
        int c[BP_LD_SERIE][4], nc = 1;
        if (it->tipo == BP_BG1_PATRON || it->tipo == BP_LD_FORMULARIO || it->tipo == BP_LD_PAPEL) {
            if (!g) return false;
            memcpy(c[0], (const int[4]){0, 0, ld->surf->w, ld->surf->h}, sizeof(c[0]));
        } else if (it->tipo == BP_LD_GRUPO) {
            const bp_bg1_lienzo *h = it->u.grupo.hijo;
            const int gx = it->u.grupo.dx0, gy = it->u.grupo.dy0;
            const int cy0 = Y0 > gy ? Y0 - gy : 0, cy1 = Y1 - gy < h->surf->h ? Y1 - gy : h->surf->h;
            if (!g && abrir && it->a == 1.0f && it->bm == BP_BM_NORMAL && !it->u.grupo.lum && !it->u.grupo.clip && !it->rec && gx >= 0 && gy >= 0 &&
                gx + h->surf->w <= w && !h->surf->premul && !h->papel && bp_ld_cubierta(h, cy0, cy1) < 0 && !bp_ld_hay_hechas(h, cy0, cy1)) {
                s->dentro = true;
                if (!bp_ld_cajas_de(s, h, 0, it, false, w, Y0, Y1)) return false;
                continue;
            }
            memcpy(c[0], (const int[4]){gx, it->y0, gx + h->surf->w, it->y1}, sizeof(c[0])); /* su superficie entera */
        } else {
            nc = bp_ld_item_cajas(ld, k, &tr, c);
        }
        for (int q = 0; q < nc; q++) {
            const int x0 = c[q][0] > 0 ? c[q][0] : 0, y0 = c[q][1] > Y0 - dy ? c[q][1] : Y0 - dy;
            const int x1 = c[q][2] < w - dx ? c[q][2] : w - dx, y1 = c[q][3] < Y1 - dy ? c[q][3] : Y1 - dy;
            const bool solo = it->tipo == BP_LD_RELLENO && bp_ld_relleno_directo(it->u.relleno) &&
                              !(g && ld->recortado && !bp_ld_recorte_dentro(&ld->recorte, x0, x1, y0, y1));
            if (!bp_ld_caja_mas(s, (bp_ld_caja){{x0 + dx, y0 + dy, x1 + dx, y1 + dy}, solo ? it : NULL, g, g ? s->orden++ : k})) return false;
        }
        if (bp_ld_cajas_deja(s)) return false;
    }
    return true;
}

static int bp_ld_cajas(const bp_bg1_lienzo *ld, int k0, int w, int Y0, int Y1, bp_ld_caja v[BP_LD_CAJAS]) {
    bp_ld_cajas_ya s;
    s.dentro = s.sin_solas = false;
    for (int abrir = 1; abrir >= 0; abrir--) { /* si no caben las de dentro de los formularios, cada uno en la suya */
        s.vistas = 0;
        s.v = v;
        s.n = 0;
        s.orden = ld->n;
        if (bp_ld_cajas_de(&s, ld, k0, NULL, abrir, w, Y0, Y1)) return s.n;
        if (s.sin_solas || !s.dentro) break;
    }
    return -1;
}

static bool bp_ld_franja_directa(bp_bg1_tub *tb, bp_ld_memoria *m, bp_surface *ts, int k0, const float col[4], int Y0, int Y1) {
    bp_bg1_lienzo *ld = tb->ld;
    const size_t w = (size_t)ts->w;
    bp_ld_caja v[BP_LD_CAJAS];
    if (ld->papel || ts->premul) return false;
    const int n = bp_ld_cajas(ld, k0, ts->w, Y0, Y1, v);
    const bp_bg1_item *solos[BP_LD_CAJAS + 1];
    int suya[BP_LD_CAJAS], ns = 0; /* en el orden de las listas: sus recortes van seguidos */
    for (int i = 0; i < n; i++) {
        if (!v[i].solo) continue;
        int j = ns++;
        for (; j > 0 && v[suya[j - 1]].orden > v[i].orden; j--) suya[j] = suya[j - 1];
        suya[j] = i;
    }
    if (ns == 0) return false;
    for (int i = 0; i < ns; i++) solos[i] = v[suya[i]].solo;
    solos[ns] = NULL;
    uint8_t c8[4];
    bp_b2_conv8(col, c8, 1);
    bp_ld_liso8(ld->rgba_out, (size_t)Y0 * w, (size_t)Y1 * w, c8);
    if (ns < n) {
        for (int i = 0; i < n; i++) {
            const int *c = v[i].c;
            size_t x[2];
            bp_ld_tramo_fondo((const int[2]){c[0], c[2]}, ts->w, x);
            for (int y = c[1]; !v[i].solo && y < c[3]; y++) bp_ld_liso(ts->rgba, (size_t)y * w + x[0], (size_t)y * w + x[1], col);
        }
        m->fuera = solos;
        bp_ld_pintar(ld, ts, Y0, Y1, tb->filas, m, 0, k0);
        m->fuera = NULL;
    }
    for (int i = 0; i < ns; i++) {
        const int *c = v[suya[i]].c;
        const bp_bg1_item *it = solos[i], *g = v[suya[i]].grupo;
        bp_surface s = *ts;
        int dx = 0, dy = 0, y0 = Y0, y1 = Y1;
        uint8_t *salida = ld->rgba_out;
        if (g) { /* con las coordenadas de su superficie y en su tesela, que bp_ld_pintar_grupo_filas ya no usa */
            dy = g->u.grupo.dy0;
            s = *g->u.grupo.hijo->surf;
            dx = g->u.grupo.dx0;
            y0 = Y0 > dy ? Y0 - dy : 0;
            y1 = Y1 - dy < s.h ? Y1 - dy : s.h;
            s.rgba = (float *)bp_fj_virtual(m->grupo[1], y0, s.w, 16u);
            salida += ((size_t)dy * w + (size_t)dx) * 4u;
        }
        bp_ld_relleno_filas8(it->u.relleno, &s, it->rec ? bp_ld_mascara(m, g != NULL, it->rec, s.w, y0, y1) : NULL, salida, w, col, c[0] - dx,
                             c[2] - dx, c[1] - dy, c[3] - dy);
    }
    for (int i = 0; i < n; i++) {
        const int *c = v[i].c;
        for (int y = c[1]; !v[i].solo && y < c[3]; y++) {
            bp_conv_job job = {ts->rgba, ld->rgba_out, (size_t)y * w + (size_t)c[0], (size_t)y * w + (size_t)c[2]};
            bp_conv_worker(&job);
        }
    }
    return true;
}

/* La franja final [Y0, Y1), que parte del color liso col y pinta desde la operación k0: si lo último que la toca es una imagen opaca de la
 * lista (bp_imagen_plan_directa), sus filas van directas a la salida, sin rellenar la tesela, sin mezclar y sin la pasada de conversión.
 * También si lo último es un grupo sin efecto (opacidad 1, modo Normal, sin máscara, sin nada pintado ya, con las muestras de la página
 * y entero dentro de quien lo lleva) cuyo lienzo acaba, a su vez, en esa imagen: un píxel con alfa 1 del grupo llega a la página con su
 * color tal cual (comp_surf_worker), así que sobra también la tesela del grupo. Si el lienzo del grupo lleva el recorte a su /BBox (su
 * superficie tiene un píxel de más por cada lado), la imagen tiene que estar en él, y el recorte no cambiar ninguno de sus píxeles.
 * Si la imagen llena la franja, lo de debajo no se ve y no se pinta; si no la llena, vale solo cuando debajo no hay más que el color liso,
 * que se escribe ya convertido a los lados. El papel de la página, que va debajo de todo, no cuenta: no cambia un píxel con alfa 1
 * (bp_pagina_papel), y a los lados es él sobre el color liso, como en bp_ld_franja_lisa. Mismos bytes: en los píxeles de la imagen la
 * tesela tendría su color con alfa 1, y la conversión es la misma. false sin haber dejado nada que valga: la franja sigue por el camino
 * de siempre, que la escribe entera. */
static bool bp_ld_franja_imagen(bp_bg1_tub *tb, bp_ld_memoria *m, int k0, const float col[4], int Y0, int Y1) {
    const bp_bg1_lienzo *ld = tb->ld, *c = ld;
    const int w = ld->surf->w;
    if (ld->surf->premul || !m->imagen) return false;
    const bp_bg1_item *it = NULL;
    const bp_recorte *rec = NULL;
    int dx = 0, dy = 0, desde = k0;
    bool sola = true; /* en ningún nivel hay nada más debajo: lo que la imagen no tape es el color liso */
    for (int nivel = 0; nivel < BP_LD_NIVELES; nivel++) {
        const int f0 = Y0 - dy, f1 = Y1 - dy; /* la franja, en las filas de c */
        int j = c->n - 1;
        while (j >= desde && (c->it[j].tipo == BP_LD_PAPEL || c->it[j].y1 <= f0 || c->it[j].y0 >= f1)) j--;
        if (j < desde) return false;
        it = &c->it[j];
        if (it->rec || it->a != 1.0f || it->bm != BP_BM_NORMAL) return false;
        for (int i = desde; sola && i < j; i++) sola = c->it[i].tipo == BP_LD_PAPEL || c->it[i].y1 <= f0 || c->it[i].y0 >= f1;
        if (it->tipo != BP_LD_GRUPO) break;
        const bp_bg1_lienzo *h = it->u.grupo.hijo;
        int h0 = f0 - it->u.grupo.dy0, h1 = f1 - it->u.grupo.dy0; /* la franja, en las filas del hijo, como en bp_ld_pintar_grupo */
        if (h0 < 0) h0 = 0;
        if (h1 > h->surf->h) h1 = h->surf->h;
        if (rec || h0 >= h1 || it->u.grupo.lum || it->u.grupo.clip || h->surf->premul ||
            h->surf->muestras != ld->surf->muestras || bp_ld_hay_hechas(h, h0, h1)) return false;
        /* entero dentro de quien lo lleva: si no, bp_ld_componer_filas lo corta, o no lo compone */
        if (it->u.grupo.dx0 < 0 || it->u.grupo.dy0 < 0 || h->surf->w > c->surf->w - it->u.grupo.dx0 ||
            h->surf->h > c->surf->h - it->u.grupo.dy0) return false;
        if (h->recortado) rec = &h->recorte;
        dx += it->u.grupo.dx0;
        dy += it->u.grupo.dy0;
        c = h;
        desde = 0;
    }
    if (it->tipo != BP_LD_IMAGEN || it->u.imagen.aparte) return false;
    uint8_t c8[4];
    const uint8_t *fondo = NULL;
    if (sola) { /* donde no llegue la imagen, el color liso, con el papel debajo */
        float liso[4];
        memcpy(liso, col, sizeof(liso));
        if (ld->papel) bp_pagina_papel(liso, ld->papel, 0, 1);
        bp_b2_conv8(liso, c8, 1);
        fondo = c8;
    }
    return bp_imagen_plan_directa(it->u.imagen.plan, ld->rgba_out, w, Y0, Y1, fondo, m->imagen, m->tesela, bp_b2_conv8, dx, dy, rec);
}

static void *bp_bg1_tub_franjas(void *arg) {
    bp_bg1_tub *tb = (bp_bg1_tub *)arg;
    bp_ld_memoria memoria, *m = &memoria;
    if (!bp_ld_memoria_reservar(m, tb, tb->md)) return NULL; /* sin memoria, esta tarea no toma franjas */
    bp_bg1_lienzo *ld = tb->ld;
    bp_surface *surf = ld->surf;
    const int w = surf->w, h = surf->h;
    /* Al final del contenido nadie más va a leer la superficie de la página: cada tarea pinta sus franjas
     * en su tesela de filas x w píxeles (en la caché), y la superficie de la página no se llega a tocar, ni a
     * fallar sus páginas de memoria. Si el lienzo se volvió a abrir, la superficie tiene lo ya pintado, y se
     * sigue en ella. */
    for (;;) {
        int b = __atomic_fetch_add(&tb->sig, 1, __ATOMIC_RELAXED);
        if (b >= tb->nb) break;
        int Y0 = b * tb->filas;
        int Y1 = Y0 + tb->filas < h ? Y0 + tb->filas : h;
        if (tb->final && bp_b2_franja_directa(tb, Y0, Y1)) continue;
        bp_surface ts = *surf;
        if (tb->final && tb->fondo && !(ld->hechas && ld->hechas[b] >= 0)) ts.rgba = (float *)bp_fj_virtual(m->tesela, Y0, w, 16u);
        const int hecho = ld->hechas ? ld->hechas[b] : -1;
        const bool nueva = tb->fondo && hecho < 0; /* nada suyo hay aún en la superficie */
        if (tb->parte && hecho == ld->n) continue;
        int kc = bp_ld_cubierta(ld, Y0, Y1);
        if (kc < hecho) kc = -1;
        const int k0 = kc >= 0 ? kc + 1 : hecho > 0 ? hecho : 0;
        float col[4];
        if (kc >= 0) bp_ld_color_cubierta(&ld->it[kc], col);
        else memcpy(col, ld->bg, sizeof(col));
        if (tb->final && (kc >= 0 || nueva) && (bp_ld_franja_directa(tb, m, &ts, k0, col, Y0, Y1) ||
                                                bp_ld_franja_imagen(tb, m, k0, col, Y0, Y1) ||
                                                bp_ld_franja_lisa(tb, m, &ts, k0, col, Y0, Y1))) continue;
        if (kc >= 0 || nueva) bp_ld_liso(ts.rgba, (size_t)Y0 * (size_t)w, (size_t)Y1 * (size_t)w, col);
        bp_ld_pintar(ld, &ts, Y0, Y1, tb->filas, m, 0, k0);
        if (tb->parte) ld->hechas[b] = ld->n;
        if (tb->final) {
            bp_conv_job job = {ts.rgba, ld->rgba_out, (size_t)Y0 * (size_t)w, (size_t)Y1 * (size_t)w};
            bp_conv_worker(&job);
        }
    }
    bp_ld_memoria_liberar(m);
    return NULL;
}

static const bp_v4_trazo *bp_ld_leer_trazo(const void *p, int i) {
    const bp_bg1_item *it = (const bp_bg1_item *)p + i;
    return it->tipo == BP_BG1_TRAZO ? &it->u.trazo.t : NULL;
}

/* Las columnas a las que puede llegar un trazo recto. */
static void bp_ld_trazo_columnas(bp_bg1_item *it, int w) {
    int c[4];
    bp_ld_trazo_caja(&it->u.trazo.t, w, 1, c);
    it->x0 = c[0];
    it->x1 = c[2];
}

/* Las series de trazos de ld y la geometría de cada uno, en serie, que es poco; y lo mismo en sus lienzos hijos. opaca: debajo todo es
 * opaco. Lo de un hijo se hace una vez, aunque el padre se pinte por partes. Devuelve los double que piden las sumas por fila de los
 * de ld (los de un hijo las repiten en cada franja, que no empieza donde
 * las de su superficie). */
static size_t bp_ld_trazos_geo(bp_bg1_lienzo *ld, bool opaca, int filas) {
    bp_surface *surf = ld->surf;
    size_t nsnap = 0;
    bp_tramas_liberar(ld->tramas); /* las de un hijo, si ya se ha pintado parte del padre */
    ld->tramas = NULL;
    if (ld->trazos > 1) ld->tramas = bp_tramas_preparar(surf, ld->it, ld->n, bp_ld_leer_trazo, ld->num_threads);
    const bp_trama *tr = ld->tramas;
    for (int k = 0; k < ld->n; k++) {
        bp_bg1_item *it = &ld->it[k];
        if (it->tipo != BP_BG1_TRAZO) {
            opaca = false;
            if (it->tipo == BP_LD_GRUPO && !it->u.grupo.hijo->con_geo) {
                (void)bp_ld_trazos_geo(it->u.grupo.hijo, false, filas);
                it->u.grupo.hijo->con_geo = true;
            }
            continue;
        }
        bp_ld_trazo_columnas(it, surf->w);
        if (tr && tr->desde == k) { /* sus trazos son de modo Normal: opaca no cambia */
            it->u.trazo.g.opaca = opaca;
            it->y0 = tr->y0;
            it->y1 = tr->y1;
            for (k++; k < tr->hasta; k++) {
                ld->it[k].y0 = ld->it[k].y1 = 0;
                bp_ld_trazo_columnas(&ld->it[k], surf->w);
                if (it->x0 > ld->it[k].x0) it->x0 = ld->it[k].x0;
                if (it->x1 < ld->it[k].x1) it->x1 = ld->it[k].x1;
                if (!it->rec) it->rec = ld->it[k].rec; /* todos van dentro del mismo recorte */
            }
            k--;
            bp_ld_filas_vivas(it);
            tr = tr->sig;
            continue;
        }
        int ns = bp_rast_bg1_geo(surf, &it->u.trazo.t, filas, &it->u.trazo.g);
        opaca = opaca && it->u.trazo.t.bm == BP_BM_NORMAL;
        it->u.trazo.g.opaca = opaca;
        if (it->u.trazo.g.tipo >= 2 || it->u.trazo.t.fina) {
            it->y0 = it->u.trazo.g.by0;
            it->y1 = it->u.trazo.g.by1;
        } else if (it->u.trazo.g.tipo == 0) {
            it->y0 = it->y1 = 0;
        }
        bp_ld_filas_vivas(it);
        nsnap += (size_t)ns * 2u;
    }
    return nsnap;
}

/* El lienzo ld ya no está pendiente: los recortes aplazados de la pila de estados del intérprete que lo llenaba, en su orden, como
 * los habría hecho K0. Si K0 habría cerrado el lote de C1 tras alguno, se cierra. sombra: al lote abierto se le pasan los rellenos
 * que se han quitado de la lista, que van tras el último. */
static void bp_ld_hacer_recortes(bp_bg1_lienzo *ld, bool sombra) {
    const bp_ld_marco *mc = bp_ld_marco_tls;
    if (!ld->recortes || !mc || mc->surf != ld->surf || mc->depth != ld->prof) return;
    bp_ld_recorte *v[BP_LD_RECORTES_MAX];
    bp_ld_recorte *r = mc->pila[*mc->tope].aplazado;
    const int n = r ? r->largo : 0;
    for (int i = n - 1; i >= 0; i--, r = r->fuera) v[i] = r;
    bp_puntos_lote *puntos = bp_puntos_tls;
    bp_puntos_tls = NULL; /* la racha ya se cerró al apuntarlos */
    for (int k = 0, i = 0; k <= *mc->tope; k++) {
        bp_gstate *g = &mc->pila[k];
        if (!g->aplazado) continue;
        const uint8_t *era = (const uint8_t *)g->aplazado;
        g->aplazado = NULL;
        g->aplazado_suyo = false;
        if (k > 0) {
            const bp_gstate *f = g - 1;
            g->clip_mask = f->clip_mask;
            memcpy(g->clip_caja, f->clip_caja, sizeof(g->clip_caja));
            g->clip_caja_de = f->clip_caja_de;
        }
        for (; i < n && v[i]->nivel == k; i++) {
            const bp_mat ctm = g->ctm;
            g->ctm = v[i]->ctm;
            memcpy(g->clip_antes, v[i]->antes, sizeof(g->clip_antes));
            bp_aplicar_recorte(g, &v[i]->ruta, v[i]->even_odd ? 2 : 1, ld->surf->w, ld->surf->h, ld->num_threads);
            g->ctm = ctm;
            if (v[i]->cerrado) bp_c1_vaciar_ctx(bp_c1_tls);
            else if (sombra && v[i] == ld->lote_de) {
                bp_c1_lote *l = bp_c1_tls ? bp_c1_tls->lote : NULL;
                bp_c1_faltan(l, ld->sombra_faltan, ld->sombra_falta);
                bp_c1_guardado_pasar(ld->sombra, l, g->clip_mask, ld->surf, ld->num_threads);
            } else if (v[i]->faltan && bp_c1_tls) bp_c1_faltan(bp_c1_tls->lote, v[i]->faltan, v[i]->falta);
        }
        if (puntos && puntos->clip == era) puntos->clip = g->clip_mask;
    }
    bp_puntos_tls = puntos;
}

/* Los píxeles de las cajas de ld desde la operación `desde`, sin contar las que no pasan de `menos`, o BP_LD_PX_REPARTO si llegan. */
static double bp_ld_pixeles(const bp_bg1_lienzo *ld, int desde, double menos) {
    double px = 0.0;
    for (int k = desde; k < ld->n && px < BP_LD_PX_REPARTO; k++) {
        const bp_bg1_item *it = &ld->it[k];
        const double w = it->x1 - it->x0, h = it->y1 - it->y0;
        double suyos;
        switch (it->tipo) {
        case BP_LD_RELLENO: suyos = w * fmin(w, ld->surf->h); break; /* aún no se saben sus filas */
        case BP_LD_CONTORNO: case BP_LD_RECTS: case BP_LD_PIXEL: suyos = w * h; break;
        case BP_BG1_TRAZO: suyos = BP_LD_PX_TRAZO; break;
        default: return BP_LD_PX_REPARTO;
        }
        if (suyos > menos) px += suyos;
    }
    return px;
}

/* Un lienzo vuelto a abrir con tan poco que se pinta antes de que llegue otro hilo. */
static bool bp_ld_ligero(const bp_bg1_lienzo *ld) {
    return !ld->fondo && ld->puntos < BP_LD_PTS_REPARTO && bp_ld_pixeles(ld, 0, 0.0) < BP_LD_PX_REPARTO;
}

/* ¿Se ha ahorrado la máscara de algún recorte grande? Los que siguen puestos la van a tener, y las pequeñas cuestan poco. */
static bool bp_ld_ahorra(const bp_bg1_lienzo *ld) {
    const bp_ld_marco *mc = bp_ld_marco_tls;
    if (!mc || mc->surf != ld->surf || mc->depth != ld->prof || mc->pila[*mc->tope].aplazado) return false;
    for (const bp_ld_recorte *r = ld->recortes; r; r = r->otro) {
        if (r->usado && (double)(r->vivo[2] - r->vivo[0]) * (r->vivo[3] - r->vivo[1]) >= BP_LD_PX_REPARTO) return true;
    }
    return false;
}

static bool bp_ld_lote_abierto(const bp_bg1_lienzo *ld);
static bp_c1_lote *bp_ld_lote_sacar(bp_bg1_lienzo *ld);
static void bp_ld_lote_pasar(bp_bg1_lienzo *ld, bp_c1_lote *l);
static bool bp_ld_sombra_quitar(bp_bg1_lienzo *ld, int n);
static void bp_ld_lotes_aristas(bp_bg1_lienzo *ld);

/* Pintar de blanco opaco y Normal en papel blanco sin tocar no cambia nada: con sa en (0, 1], sa + (1 - sa) da 1 exacto al redondear,
 * así que el alfa y los tres colores quedan como estaban, con cualquier cobertura y cualquier recorte. Muchos programas empiezan la
 * página con ese relleno (los que imprimen desde un navegador, dentro de un recorte). */
static bool bp_ld_item_blanco(const bp_bg1_item *it) {
    switch (it->tipo) {
    case BP_LD_RELLENO: return bp_ld_relleno_blanco(it->u.relleno);
    case BP_LD_LOTE: return bp_c1_guardado_blanco(it->u.lote.lote);
    case BP_LD_PIXEL:
        if (it->bm != BP_BM_NORMAL) return false;
        /* fallthrough */
    case BP_LD_RECTS: return it->r == 1.0f && it->g == 1.0f && it->b == 1.0f && it->a >= 0.0f && it->a <= 1.0f;
    default: return false;
    }
}

/* Deja sin filas las operaciones de ld que pintan de blanco donde aún no ha llegado ninguna otra. caja: lo que cubren las demás. */
static void bp_ld_quitar_blancos(bp_bg1_lienzo *ld) {
    if (!ld->fondo || ld->hechas || ld->hijo || ld->surf->premul) return;
    for (int i = 0; i < 4; i++) if (ld->bg[i] != 1.0f) return;
    const int w = ld->surf->w, h = ld->surf->h;
    int caja[4] = {w, h, 0, 0};
    for (int k = 0; k < ld->n && (caja[0] > 0 || caja[1] > 0 || caja[2] < w || caja[3] < h); k++) {
        bp_bg1_item *it = &ld->it[k];
        if (it->y0 >= it->y1) continue;
        const bool fuera = it->x1 <= caja[0] || it->x0 >= caja[2] || it->y1 <= caja[1] || it->y0 >= caja[3];
        if (fuera && bp_ld_item_blanco(it)) {
            it->y0 = it->y1 = 0;
            if (it->tipo == BP_LD_RELLENO) it->listo = true; /* sin aristas: al hacerlas volvería a tener filas */
            continue;
        }
        const bool suya = it->tipo == BP_LD_RELLENO || it->tipo == BP_LD_LOTE || it->tipo == BP_LD_PIXEL || it->tipo == BP_LD_RECTS;
        const int c[4] = {suya ? it->x0 : 0, suya ? it->y0 : 0, suya ? it->x1 : w, suya ? it->y1 : h}; /* de las demás, sin mirar */
        for (int i = 0; i < 2; i++) {
            if (c[i] < caja[i]) caja[i] = c[i];
            if (c[i + 2] > caja[i + 2]) caja[i + 2] = c[i + 2];
        }
    }
}

/* Pinta lo guardado en ld. Con parte, solo en las filas [parte[0], parte[1]) redondeadas a franjas, y la lista sigue. false: hubo
 * alguna franja que nadie pudo pintar. */
static bool bp_bg1_volcar(bp_bg1_lienzo *ld, bool final, const int parte[2]) {
    bp_surface *surf = ld->surf;
    const int filas = KRIPTA_BG1_FILAS;
    bp_bg1_tub tb;
    memset(&tb, 0, sizeof(tb));
    tb.ld = ld;
    tb.filas = filas;
    tb.nb = (surf->h + filas - 1) / filas;
    tb.fondo = ld->fondo; /* la superficie de un hijo ya está a cero, como en K0 */
    tb.final = final && ld->rgba_out != NULL;
    tb.parte = parte != NULL;
    int nt = !tb.final && !ld->hijo && bp_ld_ligero(ld) ? 1 : ld->num_threads;
    if (nt > 64) nt = 64; /* el tope de bp_v4_lanzar */
    if (nt > tb.nb) nt = tb.nb;
    if (nt < 1) nt = 1;

    if (!parte) bp_ld_quitar_blancos(ld);
    const bool bordes = bp_ld_bordes(ld);
    /* Aristas de los rellenos, repartidas entre a lo sumo 16 tareas (dos rellenos por tarea como mínimo). */
    bp_ld_aristas(ld, nt);
    bp_ld_lotes_aristas(ld);

    double *snaps = NULL; /* las sumas por fila de los trazos, en paralelo por trazos */
    /* Un trazo normal sobre un píxel opaco conserva su alfa. Mientras sea así en todo el lienzo no hay
     * que comprobarlo en cada píxel. Al reabrir el lienzo, o si algo ha pintado en ella, ya no se sabe qué hay en la superficie. */
    const size_t nsnap = bp_ld_trazos_geo(ld, ld->fondo && !surf->premul && ld->bg[3] == 1.0f && !ld->hechas, filas);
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
    tb.md = &md;
    if (parte || (!tb.fondo && !tb.final)) { /* solo las que se piden, o las franjas con alguna operación */
        int f0 = parte ? parte[0] : surf->h, f1 = parte ? parte[1] : 0;
        for (int k = 0; k < ld->n && !parte; k++) {
            if (ld->it[k].y0 >= ld->it[k].y1) continue;
            if (ld->it[k].y0 < f0) f0 = ld->it[k].y0;
            if (ld->it[k].y1 > f1) f1 = ld->it[k].y1;
        }
        if (f0 < 0) f0 = 0; /* un formulario puede salirse por arriba y por abajo */
        if (f1 > surf->h) f1 = surf->h;
        tb.nb = (f1 + filas - 1) / filas;
        tb.sig = f0 / filas < tb.nb ? f0 / filas : tb.nb;
        if (nt > tb.nb - tb.sig) nt = tb.nb - tb.sig;
    }
    if (ld->estreno && !(tb.final && tb.fondo)) bp_lienzo_estrenar(ld->estreno);
    if (bordes) bp_v4_lanzar(bp_bg1_tub_franjas, &tb, 0, nt);
    else tb.sig = 0; /* sin memoria para los recortes: como si ninguna tarea la tuviera */
    /* Si ninguna tarea tuvo memoria de trabajo, ninguna franja se tomó: la página fallará (bp_render_page
     * devuelve -1), y la superficie queda con valores definidos para lo que siga. */
    bool pintada = __atomic_load_n(&tb.sig, __ATOMIC_RELAXED) >= tb.nb;
    if (!pintada) {
        ld->pagina->sin_memoria = true;
        if (tb.fondo) bp_ld_liso(surf->rgba, 0, (size_t)surf->w * (size_t)surf->h, ld->bg);
    }

    free(snaps);
    bp_tramas_liberar(ld->tramas);
    ld->tramas = NULL;
    return pintada;
}

/* bp_bg1_vaciar_filas, cuando ya se sabe que puede ser. */
static void bp_bg1_filas(bp_bg1_lienzo *ld, int f0, int f1) {
    bp_tk_rescatar(ld);
    bp_ld_escribir(ld);
    ld->corta = true;
    if (f0 < 0) f0 = 0;
    if (f1 > ld->surf->h) f1 = ld->surf->h;
    if (f0 >= f1) return;
    ld->partes++;
    if (ld->n > 0) __atomic_add_fetch(&bp_ld_repasos, 1u, __ATOMIC_RELAXED);
    ld->repaso += (size_t)ld->n;
    (void)bp_bg1_volcar(ld, false, (const int[2]){f0, f1});
}

/* Prepara hechas. false: sin memoria. */
static bool bp_ld_por_partes(bp_bg1_lienzo *ld) {
    if (ld->hechas) return true;
    const int nb = (ld->surf->h + KRIPTA_BG1_FILAS - 1) / KRIPTA_BG1_FILAS;
    ld->hechas = (int *)malloc((size_t)nb * sizeof(int));
    for (int b = 0; ld->hechas && b < nb; b++) ld->hechas[b] = -1;
    return ld->hechas != NULL;
}

/* Las n primeras operaciones de ld, en las franjas de las filas [f0, f1), donde aún no se ha pintado ninguna de las otras. false: sin memoria. */
static bool bp_ld_hasta(bp_bg1_lienzo *ld, int n, int f0, int f1) {
    if (n == 0 && !ld->fondo && !ld->hijo) return true;
    if (!bp_ld_por_partes(ld)) return false;
    const int todas = ld->n;
    ld->n = n;
    bp_bg1_filas(ld, f0, f1);
    ld->n = todas;
    return true;
}

/* Lo guardado, en las franjas de las filas [f0, f1): quien llama va a pintar en ellas, y solo en ellas, y lo que venga después sigue
 * yendo a la lista. Cada franja recuerda por dónde va; al vaciar el lienzo sigue desde ahí. false, sin hacer nada, si no puede ser:
 * con el lote de C1 abierto, que pintaría más tarde, y cuando ya van muchas veces y sale más barato vaciarlo. */
enum { BP_LD_PARTES_MAX = 64, BP_LD_REPASO_MAX = 65536 };
static bool bp_bg1_vaciar_filas(bp_bg1_lienzo *ld, int f0, int f1) {
    if (ld->partes >= BP_LD_PARTES_MAX || ld->repaso > BP_LD_REPASO_MAX ||
        bp_ld_lote_abierto(ld) || ld->lote_de || !bp_ld_por_partes(ld)) return false;
    bp_bg1_filas(ld, f0, f1);
    return true;
}

static void bp_bg1_vaciar(bp_bg1_lienzo *ld, bool final) {
    if (!final) bp_tk_rescatar(ld);
    if (!final && ld->pendiente) __atomic_add_fetch(ld->hijo ? &bp_ld_vaciados_hijos : &bp_ld_vaciados, 1u, __ATOMIC_RELAXED);
    bp_ld_escribir(ld);
    if (!ld->fondo && !ld->hijo) bp_ld_compensa(ld, !(bp_ld_menudo(ld) || bp_ld_ligero(ld)) || bp_ld_ahorra(ld));
    if (!ld->hijo) bp_ld_mascara_tls = NULL;
    /* vuelto a abrir, y sin nada que pintar */
    const bool nada = ld->n == 0 && !ld->fondo && !(final && ld->rgba_out) && !ld->hechas && !bp_ld_lote_abierto(ld);
    const int n = ld->n;
    bp_c1_lote *abierto = final ? NULL : bp_ld_lote_sacar(ld);
    const bool sombra = !final && bp_ld_sombra_quitar(ld, n);
    const bool pintada = nada || bp_bg1_volcar(ld, final, NULL);
    ld->trazos = 0;
    for (int k = 0; k < ld->n; k++) bp_bg1_item_liberar(ld, &ld->it[k]);
    ld->n = 0;
    ld->cubiertas = 0;
    ld->puntos = 0;
    ld->menudas = ld->recortados = ld->mirados = 0;
    ld->clip_bytes = 0;
    if (ld->pagina == ld) {
        ld->copias = 0;
        ld->con_grande = ld->llena = false;
    }
    ld->pendiente = ld->fondo = false;
    if (final && ld->rgba_out && pintada) ld->convertido = true;
    if (!final) bp_ld_hacer_recortes(ld, sombra);
    bp_ld_lote_pasar(ld, abierto);
    bp_ld_recortes_liberar(ld);
    ld->trazo_en = NULL;
    free(ld->hechas);
    ld->hechas = NULL;
    ld->partes = 0;
    ld->repaso = 0;
}

