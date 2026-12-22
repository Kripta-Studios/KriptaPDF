/* SPDX-License-Identifier: AGPL-3.0-only */
/* Puntos (Kripta Studios, 2026-12-21): rachas de puntos opacos compuestas como su unión. Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). src/bp_render.c lo incluye antes de los intérpretes; el plano de máscaras y la
 * máscara de cada punto están en kripta_trazo_puntos.inc (bp_rast.c).
 *
 * Una racha es una serie de trazos (`S` o `s`) hechos solo de puntos (subcaminos degenerados con remate redondo,
 * 8.5.3.2, o casi: bp_sub_casi_punto) de menos de un píxel, sin guiones ni máscara suave, opacos (alfa 1, modo
 * Normal), del mismo color y con la misma máscara de recorte, sin ninguna otra pintura en medio. Pintar dos puntos del
 * mismo color opaco uno tras otro es pintar su unión, así que la racha se acumula en un plano de máscaras y se compone
 * una vez al cerrarse. La forma de los puntos (grosor, CTM) puede cambiar dentro de la racha: la unión es la misma.
 *
 * Cuándo se cierra: justo antes de lo que podría verla o cambiar lo que pinta. Solo hay dos cosas así:
 *   - una pintura que no es de la racha. Los operadores que pintan son los de la norma (bp_puntos_antes_op) y ningún
 *     otro: los de estado, de construcción de trayectos, de texto sin mostrarlo, de contenido marcado o desconocidos no
 *     tocan la superficie y la racha sigue. Tampoco la tocan los que pintan sin nada que pintar: un trazo de alfa 0,
 *     sin camino, de subcaminos que no pintan (un `m` suelto; un punto con remate plano o cuadrado), o un relleno sin
 *     camino o de alfa 0;
 *   - escribir o liberar su máscara de recorte: `W n` o el recorte de un texto sobre ella (bp_puntos_ante_recorte), el
 *     `Q` que la libera o el EMC de una capa oculta (bp_oc_marca). Un recorte en un nivel `q` interior trabaja en una
 *     copia, y al volver con `Q` los puntos siguen en la racha.
 * El criterio es el mismo en el intérprete general y en la repetición pbin, para que las rachas, y con ellas los
 * píxeles, sean las mismas por todas las rutas. Con el registro A70 activo los centros se encolan y cada trabajador de
 * banda compone la racha en sus filas (a70_puntos_destino, kripta_pagina_franjas.inc). Con alfa menor que 1 o con otro modo de
 * mezcla no hay unión: cada punto va a K0, que lo compone solo (raster_punto).
 * Memoria: la racha se cierra (se compone) y sigue cuando llega a BP_PUNTOS_MAX_TESELAS teselas distintas; las
 * teselas se cuentan sobre toda la superficie, igual en todas las rutas (con menos teselas que el tope en toda la
 * superficie no hace falta contarlas).
 * Sin KRIPTA_PUNTOS no hay rachas y todo trazo va a K0. */

typedef struct bp_puntos_lote bp_puntos_lote;

/* La racha del intérprete que se ejecuta en este hilo (cada intérprete fija la suya y repone la anterior). */
static _Thread_local bp_puntos_lote *bp_puntos_tls;

#if defined(KRIPTA_PUNTOS)
#define BP_PUNTOS_MAX_TESELAS 2048 /* 2048 teselas de 32 x 32 px: 16 MiB de máscaras por racha */
#define BP_PUNTOS_BUFER 256        /* centros que se juntan antes de pasar al plano */

struct a70_reg;
struct bp_puntos_lote {
    bp_surface *surf;
    bool abierta;
    bool vigila;           /* el último trazo era de la racha o de puntos que no pintan: puede venir otro igual en un q ... Q */
    const uint8_t *clip;   /* pintura de la racha */
    float r, g, b;
    bp_punto_forma forma;  /* la de los puntos que se ponen; forma_id cambia con ella */
    uint32_t forma_id;
    /* La forma de la última CTM lineal y grosor vistos (comparados bit a bit) y si sus puntos son de racha. */
    double forma_clave[5];
    bool forma_vista, forma_apta;
    bp_punto_forma forma_vista_f;
    int tw, th;            /* teselas de toda la superficie que toca la racha */
    bool contar;           /* la superficie tiene más teselas que el tope de la racha */
    uint8_t *marca;
    int *tocadas, n_tocadas;
    bp_puntos_plano plano;
    /* Con a70, los puntos y el cierre de la racha van a la cola de los trabajadores de banda en vez de al plano. */
    struct a70_reg *a70;
    void (*a70_poner)(struct a70_reg *r, bp_puntos_lote *l, const float *c, uint32_t n);
    void (*a70_sumar)(struct a70_reg *r, bp_puntos_lote *l, const bp_punto_tramo *v, uint32_t n);
    void (*a70_cerrar)(struct a70_reg *r);
    size_t n_buf;          /* sin a70: centros de forma `forma` que aún no están en el plano */
    float buf[2 * BP_PUNTOS_BUFER];
};

static void bp_puntos_iniciar(bp_puntos_lote *l, bp_surface *surf) {
    memset(l, 0, offsetof(bp_puntos_lote, buf));
    l->surf = surf;
    l->tw = (surf->w - 1) / BP_PUNTOS_TESELA + 1;
    l->th = (surf->h - 1) / BP_PUNTOS_TESELA + 1;
    l->contar = (size_t)l->tw * (size_t)l->th > BP_PUNTOS_MAX_TESELAS;
    bp_puntos_plano_iniciar(&l->plano, surf->w, 0, surf->h);
}

static void bp_puntos_volcar(bp_puntos_lote *l) {
    if (l->n_buf > 0) bp_puntos_plano_poner(&l->plano, &l->forma, l->buf, l->n_buf);
    l->n_buf = 0;
}

/* Compone la racha abierta (o cierra la encolada). */
static void bp_puntos_cerrar(bp_puntos_lote *l) {
    l->vigila = false;
    if (!l->abierta) return;
    if (l->a70) {
        l->a70_cerrar(l->a70);
    } else {
        bp_puntos_volcar(l);
        bp_puntos_plano_componer(&l->plano);
    }
    for (int k = 0; k < l->n_tocadas; k++) l->marca[l->tocadas[k]] = 0;
    l->n_tocadas = 0;
    l->abierta = false;
}

static void bp_puntos_liberar(bp_puntos_lote *l) {
    bp_puntos_cerrar(l);
    bp_puntos_plano_liberar(&l->plano);
    free(l->marca);
    free(l->tocadas);
    l->marca = NULL;
    l->tocadas = NULL;
}

/* Antes de ejecutar op, con rb el lote de rectángulos, sin_trayecto si no hay nada construido y gs el estado actual, en
 * el nivel gs_top. Los operadores que pintan son los de trayectos, sombreado, imagen en línea, XObject y mostrar texto
 * (tabla 51 de ISO 32000-1); los trazos los decide bp_puntos_ante_trazo, salvo el `S` del lote de rectángulos, que los
 * pinta en su sitio si no hay ninguno degenerado. */
static inline void bp_puntos_antes_op(bp_puntos_lote *l, uint32_t op, const struct bp_rect_batch *rb,
                                      bool sin_trayecto, const bp_gstate *gs, int gs_top) {
    if (!l->abierta) return;
    bool cierra;
    switch (op) {
    case BP_OP1('f'): case BP_OP1('F'): case BP_OP2('f', '*'):
        cierra = !sin_trayecto && (gs->fill_alpha > 1e-7f || gs->fill_cs == BP_CS_PATTERN);
        break;
    case BP_OP1('B'): case BP_OP2('B', '*'): case BP_OP1('b'): case BP_OP2('b', '*'):
        cierra = !sin_trayecto;
        break;
    case BP_OP1('S'):
        cierra = bp_rect_batch_sin_puntos(rb) > 0 && gs->stroke_alpha > 1e-7f;
        break;
    case BP_OP2('s', 'h'): case BP_OP2('B', 'I'): case BP_OP2('D', 'o'):
    case BP_OP2('T', 'j'): case BP_OP2('T', 'J'): case BP_OP1('\''): case BP_OP1('"'):
        cierra = true;
        break;
    case BP_OP1('Q'):
        cierra = gs_top > 0 && gs->clip_owned && gs->clip_mask && gs->clip_mask == l->clip;
        break;
    default:
        cierra = false;
        break;
    }
    if (cierra) bp_puntos_cerrar(l);
}

/* Antes de recortar con el estado gs: si se va a escribir en la máscara de la racha, la cierra. Si gs no es dueño de su
 * máscara, el recorte va a una copia. */
static inline void bp_puntos_ante_recorte(bp_puntos_lote *l, const bp_gstate *gs) {
    if (gs->clip_owned && gs->clip_mask && gs->clip_mask == l->clip) bp_puntos_cerrar(l);
}

/* ¿Son de racha los puntos de grosor y CTM los de gs? En f, su forma. La CTM lineal y el grosor cambian poco: la
 * forma se recalcula solo cuando cambian. */
static bool bp_puntos_forma(bp_puntos_lote *l, const bp_gstate *gs, bp_punto_forma *f) {
    const double clave[5] = {gs->ctm.a, gs->ctm.b, gs->ctm.c, gs->ctm.d, gs->line_width};
    if (!l->forma_vista || memcmp(clave, l->forma_clave, sizeof(clave)) != 0) {
        memcpy(l->forma_clave, clave, sizeof(clave));
        l->forma_vista = true;
        /* Con alfa 1, el umbral de K0 (alfa por grosor en píxeles <= 1e-6, bp_rast_stroke_path): por debajo el
         * punto no pinta nada, y va a K0 como cualquier trazo que no es de la racha. */
        const double lw_px = gs->line_width * bp_mat_scale(gs->ctm);
        l->forma_apta = gs->line_width > 0.0 && lw_px < 1.0 && (float)lw_px > 1e-6f &&
                        bp_punto_forma_de(gs->ctm, gs->line_width, &l->forma_vista_f);
    }
    *f = l->forma_vista_f;
    return l->forma_apta;
}

/* ¿Pinta gs en surf como la racha (sin contar el camino ni la forma)? */
static inline bool bp_puntos_pintura(const bp_puntos_lote *l, const bp_gstate *gs, const bp_surface *surf) {
    return surf == l->surf && gs->line_cap == 1 && gs->dash_len <= 0 && !gs->smask_dict && gs->bm == BP_BM_NORMAL &&
           gs->stroke_alpha >= 1.0f && surf->w <= BP_PUNTOS_LADO_MAX && surf->h <= BP_PUNTOS_LADO_MAX;
}

/* Qué es el trazo de path con gs: nada (no pinta), puntos de la racha (en f, su forma) u otro trazo. */
typedef enum { BP_TRAZO_NADA, BP_TRAZO_RACHA, BP_TRAZO_OTRO } bp_trazo_clase;

static bp_trazo_clase bp_puntos_clase(bp_puntos_lote *l, const bp_gstate *gs, const bp_path *path,
                                      const bp_surface *surf, bp_punto_forma *f) {
    if (gs->stroke_alpha <= 1e-7f) return BP_TRAZO_NADA;
    const bool racha = bp_puntos_pintura(l, gs, surf) && bp_puntos_forma(l, gs, f);
    bool alguno = false;
    for (int si = 0; si < path->sub_len; si++) {
        const bp_subpath *sub = &path->subs[si];
        if (BP_SUB_COUNT(sub) <= 1 && !BP_SUB_CLOSED(sub)) continue; /* un m suelto */
        if (!bp_sub_degenerado(path, sub) && !(racha && bp_sub_casi_punto(path, sub, gs->ctm, gs->line_join))) {
            return BP_TRAZO_OTRO; /* un subcamino con longitud: el trazo va entero a K0 */
        }
        alguno = true;
    }
    if (!alguno || gs->line_cap != 1) return BP_TRAZO_NADA;
    return racha ? BP_TRAZO_RACHA : BP_TRAZO_OTRO;
}

/* Las teselas (de toda la superficie) que toca la caja del punto de centro (fx, fy); false si cae fuera. */
static bool bp_puntos_teselas(const bp_puntos_lote *l, float fx, float fy, int *tx0, int *ty0, int *tx1, int *ty1) {
    double x0 = floor((double)fx - l->forma.ex), x1 = floor((double)fx + l->forma.ex);
    double y0 = floor((double)fy - l->forma.ey), y1 = floor((double)fy + l->forma.ey);
    if (x0 < 0.0) x0 = 0.0;
    if (y0 < 0.0) y0 = 0.0;
    if (x1 > (double)(l->surf->w - 1)) x1 = (double)(l->surf->w - 1);
    if (y1 > (double)(l->surf->h - 1)) y1 = (double)(l->surf->h - 1);
    if (x0 > x1 || y0 > y1) return false;
    *tx0 = (int)x0 / BP_PUNTOS_TESELA;
    *ty0 = (int)y0 / BP_PUNTOS_TESELA;
    *tx1 = (int)x1 / BP_PUNTOS_TESELA;
    *ty1 = (int)y1 / BP_PUNTOS_TESELA;
    return true;
}

/* Cuenta en la racha las teselas que toca el punto de centro (fx, fy); si pasaría del tope, antes compone lo que hay y
 * la racha sigue. */
__attribute__((noinline))
static void bp_puntos_contar(bp_puntos_lote *l, float fx, float fy) {
    int tx0, ty0, tx1, ty1;
    if (!bp_puntos_teselas(l, fx, fy, &tx0, &ty0, &tx1, &ty1)) return;
    if (!l->marca) {
        size_t n = (size_t)l->tw * (size_t)l->th;
        l->marca = (uint8_t *)calloc(n, 1);
        l->tocadas = (int *)malloc(n * sizeof(int));
        if (!l->marca || !l->tocadas) { /* sin memoria para contar: el plano no pasa de la superficie */
            free(l->marca);
            free(l->tocadas);
            l->marca = NULL;
            l->tocadas = NULL;
            return;
        }
    }
    int nuevas = 0;
    for (int ty = ty0; ty <= ty1; ty++) {
        for (int tx = tx0; tx <= tx1; tx++) nuevas += !l->marca[ty * l->tw + tx];
    }
    if (l->n_tocadas + nuevas > BP_PUNTOS_MAX_TESELAS) {
        bp_puntos_cerrar(l);
        l->abierta = l->vigila = true;
    }
    for (int ty = ty0; ty <= ty1; ty++) {
        for (int tx = tx0; tx <= tx1; tx++) {
            int ti = ty * l->tw + tx;
            if (!l->marca[ti]) {
                l->marca[ti] = 1;
                l->tocadas[l->n_tocadas++] = ti;
            }
        }
    }
}

/* Los centros en el dispositivo de los n puntos de v (pares x, y del espacio de usuario) con la matriz ctm: en c, en
 * orden y sin los que caen lejos de surf. Devuelve cuántos. Fuera de línea: el mismo código, y así los mismos centros,
 * en todas las rutas y en los hilos que los adelantan (kripta_puntos_paralelo.inc). */
__attribute__((noinline))
static uint32_t bp_puntos_centros(const bp_mat *ctm, const double *v, uint32_t n, const bp_surface *surf, float *c) {
    const bp_mat m = *ctm;
    const int w = surf->w, h = surf->h;
    uint32_t nc = 0;
    for (uint32_t k = 0; k < n; k++) {
        double cx, cy;
        bp_mat_apply(m, v[2 * k], v[2 * k + 1], &cx, &cy);
        if (!bp_punto_cerca(cx, cy, w, 0, h)) continue;
        c[2 * nc] = (float)cx;
        c[2 * nc + 1] = (float)cy;
        nc++;
    }
    return nc;
}

/* n centros a las bandas o al plano; si son pocos, por el búfer. */
static void bp_puntos_encolar(bp_puntos_lote *l, const float *c, uint32_t n) {
    if (l->a70) {
        l->a70_poner(l->a70, l, c, n);
        return;
    }
    if (l->n_buf + n > BP_PUNTOS_BUFER) bp_puntos_volcar(l);
    if (n > BP_PUNTOS_BUFER) {
        bp_puntos_plano_poner(&l->plano, &l->forma, c, n);
        return;
    }
    for (uint32_t k = 0; k < 2 * n; k++) l->buf[2 * l->n_buf + k] = c[k];
    l->n_buf += n;
}

/* Los puntos de los n centros c (bp_puntos_centros), en la racha abierta. */
static void bp_puntos_poner(bp_puntos_lote *l, const float *c, uint32_t n) {
    if (l->contar) { /* si no, la racha no puede llegar al tope; si sí, puede cerrarse entre dos puntos */
        for (uint32_t k = 0; k < n; k++, c += 2) {
            bp_puntos_contar(l, c[0], c[1]);
            bp_puntos_encolar(l, c, 1);
        }
    } else {
        bp_puntos_encolar(l, c, n);
    }
}

/* Deja abierta la racha de la pintura de gs, con puntos de forma f: si la abierta es de otra pintura, la cierra. */
static void bp_puntos_seguir(bp_puntos_lote *l, const bp_gstate *gs, bp_surface *surf, const bp_punto_forma *f) {
    const float r = gs->stroke_rgb[0], g = gs->stroke_rgb[1], b = gs->stroke_rgb[2];
    if (l->abierta && (l->clip != gs->clip_mask || l->r != r || l->g != g || l->b != b)) bp_puntos_cerrar(l);
    if (!l->abierta || memcmp(&l->forma, f, sizeof(*f)) != 0) {
        bp_puntos_volcar(l);
        l->forma = *f;
        l->forma_id++;
    }
    if (!l->abierta) {
        l->abierta = true;
        l->clip = gs->clip_mask;
        l->r = r;
        l->g = g;
        l->b = b;
        bp_puntos_plano_abrir(&l->plano, surf, gs->clip_mask, r, g, b);
    }
    l->vigila = true;
}

/* Ante un trazo, el mismo criterio en todos los intérpretes: si pinta algo y no es de la racha, la cierra. */
static bp_trazo_clase bp_puntos_ante_trazo(bp_puntos_lote *l, const bp_gstate *gs, const bp_path *path,
                                           const bp_surface *surf, bp_punto_forma *f) {
    const bp_trazo_clase c = bp_puntos_clase(l, gs, path, surf, f);
    if (c == BP_TRAZO_OTRO) bp_puntos_cerrar(l);
    return c;
}

/* bp_paint_stroke: true si el trazo ha quedado en la racha o no pinta nada. */
__attribute__((noinline))
static bool bp_puntos_tomar(bp_puntos_lote *l, const bp_gstate *gs, const bp_path *path, bp_surface *surf) {
    bp_punto_forma f;
    const bp_trazo_clase c = bp_puntos_ante_trazo(l, gs, path, surf, &f);
    if (c == BP_TRAZO_OTRO) return false;
    if (c == BP_TRAZO_NADA) {
        l->vigila = true;
        return true;
    }
    bp_puntos_seguir(l, gs, surf, &f);
    for (int si = 0; si < path->sub_len; si++) {
        const bp_subpath *sub = &path->subs[si];
        if (BP_SUB_COUNT(sub) > 1 || BP_SUB_CLOSED(sub)) {
            const double v[2] = {path->pts[sub->start].x, path->pts[sub->start].y};
            float c[2];
            bp_puntos_poner(l, c, bp_puntos_centros(&gs->ctm, v, 1, surf, c));
        }
    }
    return true;
}

#else /* KRIPTA_PUNTOS */
struct bp_puntos_lote {
    bool abierta; /* siempre false */
};

static inline void bp_puntos_iniciar(bp_puntos_lote *l, const bp_surface *surf) {
    (void)surf;
    l->abierta = false;
}
static inline void bp_puntos_cerrar(bp_puntos_lote *l) { (void)l; }
static inline void bp_puntos_liberar(bp_puntos_lote *l) { (void)l; }
static inline void bp_puntos_antes_op(bp_puntos_lote *l, uint32_t op, const struct bp_rect_batch *rb,
                                      bool sin_trayecto, const bp_gstate *gs, int gs_top) {
    (void)l, (void)op, (void)rb, (void)sin_trayecto, (void)gs, (void)gs_top;
}
static inline void bp_puntos_ante_recorte(bp_puntos_lote *l, const bp_gstate *gs) { (void)l, (void)gs; }
static inline void bp_puntos_ante_trazo(bp_puntos_lote *l, const bp_gstate *gs, const bp_path *path,
                                        const bp_surface *surf, bp_punto_forma *f) {
    (void)l, (void)gs, (void)path, (void)surf, (void)f;
}
static inline bool bp_puntos_tomar(bp_puntos_lote *l, const bp_gstate *gs, const bp_path *path, bp_surface *surf) {
    (void)l, (void)gs, (void)path, (void)surf;
    return false;
}
#endif /* KRIPTA_PUNTOS */
