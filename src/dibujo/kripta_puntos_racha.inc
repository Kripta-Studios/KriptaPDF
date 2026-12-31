/* SPDX-License-Identifier: AGPL-3.0-only */
/* Puntos (Kripta Studios, 2026-12-21): rachas de puntos opacos compuestas como su unión. Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). src/contenido/bp_render.c lo incluye antes de los intérpretes; el plano de máscaras y la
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
 * banda compone la racha en sus filas (a70_puntos_destino, kripta_pagina_franjas.inc). Con alfa menor que 1 o con otro
 * modo de mezcla no hay unión: cada punto va a K0, que lo compone solo (raster_punto).
 * Memoria: la racha se cierra (se compone) y sigue cuando llega a BP_PUNTOS_MAX_TESELAS teselas distintas; las
 * teselas se cuentan sobre toda la superficie, igual en todas las rutas (con menos teselas que el tope en toda la
 * superficie no hace falta contarlas).
 * Sin KRIPTA_PUNTOS no hay rachas y todo trazo va a K0.
 *
 * Piezas (2026-12-23). En la racha entran también las piezas subpíxel (kripta_trazo_piezas.inc): un trayecto que es solo
 * un segmento corto y fino, trazado con `S` y cualquier remate, o solo un polígono convexo de menos de un píxel, relleno
 * con f, F o f*, con las mismas condiciones de pintura. Lo que las distingue de un punto es que K0 sabe pintar una suelta
 * (atenúa los trazos finos y da a un píxel todo lo diminuto) y falla con muchas juntas: compone cada una con las de antes
 * como si taparan partes independientes del píxel, y una llamada por pieza cuesta microsegundos. Por eso las
 * BP_PIEZAS_ESPERA primeras de una serie de la misma pintura van a K0 y la racha empieza con la siguiente; si ya hay una
 * abierta con esa pintura, entran desde la primera. La serie empieza cuando dos posibles piezas seguidas son del mismo
 * color, y se corta donde se cerraría una racha.
 * Lo que haya construido se mira solo al pintarlo (bp_pieza_construida, en bp_render.c). */

typedef struct bp_puntos_lote bp_puntos_lote;

/* La racha del intérprete que se ejecuta en este hilo (cada intérprete fija la suya y repone la anterior). */
static _Thread_local bp_puntos_lote *bp_puntos_tls;

#if defined(KRIPTA_PUNTOS)
#define BP_PUNTOS_MAX_TESELAS 2048 /* 2048 teselas de 32 x 32 px: 16 MiB de máscaras por racha */
#define BP_PUNTOS_BUFER 256        /* centros que se juntan antes de pasar al plano */
#define BP_PIEZAS_ESPERA 16        /* piezas seguidas de la misma pintura que pinta K0 antes de abrir una racha */
#define BP_PIEZAS_COLA 4096        /* tramos que se juntan antes de encolarlos para las bandas */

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
    int espera;            /* piezas de la serie que ha pintado K0 (sin racha abierta); su pintura, en clip, r, g y b */
    float pz_rgb[3];       /* el color de la última que puso o pudo empezar una serie */
    bool propia;           /* lo que pinta K0 es una de ellas: no corta la serie */
    bp_pieza_clave pz_clave;
    bool pz_vista, pz_apta;
    bp_pieza_forma pz_forma; /* la de los n_pz centros de pz_buf */
    size_t n_pz, n_cola;
    bp_punto_tramo *cola;  /* con a70: tramos de piezas que aún no se han encolado */
    size_t n_buf;          /* sin a70: centros de forma `forma` que aún no están en el plano */
    float buf[2 * BP_PUNTOS_BUFER];
    float pz_buf[2 * BP_PUNTOS_BUFER];
};

static void bp_puntos_iniciar(bp_puntos_lote *l, bp_surface *surf) {
    memset(l, 0, offsetof(bp_puntos_lote, buf));
    l->surf = surf;
    l->pz_rgb[0] = -1.0f; /* ninguno */
    l->tw = (surf->w - 1) / BP_PUNTOS_TESELA + 1;
    l->th = (surf->h - 1) / BP_PUNTOS_TESELA + 1;
    l->contar = (size_t)l->tw * (size_t)l->th > BP_PUNTOS_MAX_TESELAS;
    bp_puntos_plano_iniciar(&l->plano, surf->w, 0, surf->h);
}

static void bp_puntos_volcar(bp_puntos_lote *l) {
    if (l->n_buf > 0) bp_puntos_plano_poner(&l->plano, &l->forma, l->buf, l->n_buf);
    l->n_buf = 0;
}

/* n tramos de piezas, al plano o a las bandas. */
static void bp_piezas_encolar(bp_puntos_lote *l, const bp_punto_tramo *v, size_t n) {
    if (!l->a70) {
        bp_puntos_plano_sumar(&l->plano, v, n);
        return;
    }
    if (!l->cola) l->cola = (bp_punto_tramo *)malloc(BP_PIEZAS_COLA * sizeof(bp_punto_tramo));
    if (l->n_cola + n > BP_PIEZAS_COLA) {
        l->a70_sumar(l->a70, l, l->cola, (uint32_t)l->n_cola);
        l->n_cola = 0;
    }
    if (!l->cola || n > BP_PIEZAS_COLA) {
        if (n > 0) l->a70_sumar(l->a70, l, v, (uint32_t)n);
        return;
    }
    memcpy(l->cola + l->n_cola, v, n * sizeof(*v));
    l->n_cola += n;
}

/* Las n piezas de forma f y centros c. */
static void bp_piezas_reducir_en(bp_puntos_lote *l, const bp_pieza_forma *f, const float *c, size_t n) {
    bp_punto_tramo t[BP_PIEZAS_TRAMOS];
    for (size_t i = 0, k; i < n; i += k) {
        bp_piezas_encolar(l, t, bp_piezas_reducir(f, c + 2 * i, n - i, l->surf->w, l->surf->h, t, &k));
    }
}

static void bp_piezas_volcar(bp_puntos_lote *l) {
    if (l->n_pz > 0) bp_piezas_reducir_en(l, &l->pz_forma, l->pz_buf, l->n_pz);
    l->n_pz = 0;
}

/* Compone la racha abierta (o cierra la encolada). */
static void bp_puntos_cerrar(bp_puntos_lote *l) {
    l->vigila = false;
    if (!l->propia) l->espera = 0;
    if (!l->abierta) return;
    bp_piezas_volcar(l);
    if (l->n_cola > 0) l->a70_sumar(l->a70, l, l->cola, (uint32_t)l->n_cola);
    l->n_cola = 0;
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
    free(l->cola);
    l->marca = NULL;
    l->tocadas = NULL;
    l->cola = NULL;
}

/* ¿Hay algo que un operador pueda cerrar: una racha o una serie de piezas? */
static inline bool bp_puntos_pendiente(const bp_puntos_lote *l) {
    return l->abierta || l->espera > 0;
}

/* Lo que sigue no es una pieza: cierra la racha y corta la serie. */
static void bp_puntos_cortar(bp_puntos_lote *l) {
    l->propia = false;
    bp_puntos_cerrar(l);
}

/* Antes de ejecutar op, con rb el lote de rectángulos, sin_trayecto si no hay nada construido y gs el estado actual, en
 * el nivel gs_top. Los operadores que pintan son los de trayectos, sombreado, imagen en línea, XObject y mostrar texto
 * (tabla 51 de ISO 32000-1); los trazos los decide bp_puntos_ante_trazo, salvo el `S` del lote de rectángulos, que los
 * pinta en su sitio si no hay ninguno degenerado. */
static inline void bp_puntos_antes_op(bp_puntos_lote *l, uint32_t op, const struct bp_rect_batch *rb,
                                      bool sin_trayecto, const bp_gstate *gs, int gs_top) {
    if (!bp_puntos_pendiente(l)) return;
    bool cierra;
    switch (op) {
    case BP_OP1('f'): case BP_OP1('F'): case BP_OP2('f', '*'):
        cierra = !sin_trayecto && (gs->fill_alpha > 1e-7f || gs->fill_cs == BP_CS_PATTERN);
        break;
    case BP_OP1('B'): case BP_OP2('B', '*'): case BP_OP1('b'): case BP_OP2('b', '*'):
        l->propia = false;
        cierra = !sin_trayecto;
        break;
    case BP_OP1('S'):
        cierra = bp_rect_batch_sin_puntos(rb) > 0 && gs->stroke_alpha > 1e-7f;
        break;
    case BP_OP2('s', 'h'): case BP_OP2('B', 'I'): case BP_OP2('D', 'o'):
    case BP_OP2('T', 'j'): case BP_OP2('T', 'J'): case BP_OP1('\''): case BP_OP1('"'):
        l->propia = false;
        cierra = true;
        break;
    case BP_OP1('Q'):
        cierra = gs_top > 0 && bp_gs_recorte_suyo(gs) && bp_gs_recorte(gs) == l->clip;
        if (cierra) l->propia = false;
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
    if (bp_gs_recorte_suyo(gs) && bp_gs_recorte(gs) == l->clip) bp_puntos_cortar(l);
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
    return surf == l->surf && gs->line_cap == 1 && gs->stroke_cs != BP_CS_PATTERN && gs->dash_len <= 0 && !gs->smask_dict && gs->bm == BP_BM_NORMAL &&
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

/* ¿No pinta nada el trazo de path con gs? */
static inline bool bp_trazo_nada(bp_puntos_lote *l, const bp_gstate *gs, const bp_path *path, const bp_surface *surf) {
    bp_punto_forma f;
    return bp_puntos_clase(l, gs, path, surf, &f) == BP_TRAZO_NADA;
}

/* ¿Son puntos de la racha que lleva el intérprete? */
static inline bool bp_trazo_racha(const bp_gstate *gs, const bp_path *path, const bp_surface *surf) {
    bp_punto_forma f;
    return bp_puntos_tls && bp_puntos_clase(bp_puntos_tls, gs, path, surf, &f) == BP_TRAZO_RACHA;
}

/* Las teselas (de toda la superficie) que toca la caja de centro (fx, fy) y medio ancho y alto ex y ey; false si cae
 * fuera. */
static bool bp_puntos_teselas(const bp_puntos_lote *l, float fx, float fy, double ex, double ey, int *tx0, int *ty0,
                             int *tx1, int *ty1) {
    double x0 = floor((double)fx - ex), x1 = floor((double)fx + ex);
    double y0 = floor((double)fy - ey), y1 = floor((double)fy + ey);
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

/* Cuenta en la racha las teselas que toca el punto o la pieza de esa caja; si pasaría del tope, antes compone lo que hay y
 * la racha sigue. */
__attribute__((noinline))
static void bp_puntos_contar(bp_puntos_lote *l, float fx, float fy, double ex, double ey) {
    int tx0, ty0, tx1, ty1;
    if (!bp_puntos_teselas(l, fx, fy, ex, ey, &tx0, &ty0, &tx1, &ty1)) return;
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
            bp_puntos_contar(l, c[0], c[1], l->forma.ex, l->forma.ey);
            bp_puntos_encolar(l, c, 1);
        }
    } else {
        bp_puntos_encolar(l, c, n);
    }
}

/* ¿Es la pintura de lo pendiente la del recorte de gs y el color rgb? */
static inline bool bp_puntos_misma(const bp_puntos_lote *l, const bp_gstate *gs, const float *rgb) {
    return l->clip == bp_gs_recorte(gs) && l->r == rgb[0] && l->g == rgb[1] && l->b == rgb[2];
}

static void bp_puntos_pintura_de(bp_puntos_lote *l, const bp_gstate *gs, const float *rgb) {
    l->clip = bp_gs_recorte(gs);
    l->r = rgb[0];
    l->g = rgb[1];
    l->b = rgb[2];
}

/* Deja abierta la racha de la pintura de gs, con puntos de forma f: si la abierta es de otra pintura, la cierra. */
static void bp_puntos_seguir(bp_puntos_lote *l, const bp_gstate *gs, bp_surface *surf, const bp_punto_forma *f) {
    if (l->abierta && !bp_puntos_misma(l, gs, gs->stroke_rgb)) bp_puntos_cerrar(l);
    if (!l->abierta || memcmp(&l->forma, f, sizeof(*f)) != 0) {
        bp_puntos_volcar(l);
        l->forma = *f;
        l->forma_id++;
    }
    if (!l->abierta) {
        l->abierta = true;
        l->espera = 0;
        bp_puntos_pintura_de(l, gs, gs->stroke_rgb);
        bp_puntos_plano_abrir(&l->plano, surf, l->clip, l->r, l->g, l->b);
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

/* ---- Piezas ---- */

static inline const float *bp_pieza_color(const bp_pieza *pz, const bp_gstate *gs) {
    return pz->trazo ? gs->stroke_rgb : gs->fill_rgb;
}

/* ¿Pinta gs en surf como la racha, trazando o rellenando (sin contar la pieza)? */
static inline bool bp_piezas_pintura(const bp_puntos_lote *l, const bp_gstate *gs, bool trazo, const bp_surface *surf) {
    if (surf != l->surf || surf->w > BP_PIEZA_SUP_MAX || surf->h > BP_PIEZA_SUP_MAX || gs->smask_dict ||
        gs->bm != BP_BM_NORMAL) {
        return false;
    }
    return trazo ? gs->stroke_alpha >= 1.0f && gs->dash_len <= 0 && gs->line_cap >= 0 && gs->line_cap <= 2
                 : gs->fill_alpha >= 1.0f && gs->fill_cs != BP_CS_PATTERN;
}

/* Lo que se va a pintar con gs y el color rgb puede ser una pieza. false si es de la pintura de lo pendiente; si no, lo
 * pinta K0, y empieza una serie si la anterior era del mismo color. No hace falta saber si es subpíxel: con un color
 * distinto en cada una, mirarlo, o seguir la serie de una sola, sería casi todo el trabajo. */
static inline bool bp_pieza_primera(bp_puntos_lote *l, const bp_gstate *gs, const float *rgb) {
    if (bp_puntos_pendiente(l)) {
        if (bp_puntos_misma(l, gs, rgb)) return false;
        bp_puntos_cerrar(l);
    }
    if (memcmp(l->pz_rgb, rgb, sizeof(l->pz_rgb)) == 0) {
        bp_puntos_pintura_de(l, gs, rgb);
        l->espera = 2;
        l->propia = true;
    }
    memcpy(l->pz_rgb, rgb, sizeof(l->pz_rgb));
    return true;
}

/* La forma de clave k, en l->pz_forma; si había piezas de otra por reducir, antes las reduce. false si no es subpíxel o
 * no es una pieza. */
static bool bp_pieza_medir(bp_puntos_lote *l, const bp_pieza_clave *k) {
    if (!l->pz_vista || memcmp(k, &l->pz_clave, sizeof(*k)) != 0) {
        bp_piezas_volcar(l);
        l->pz_clave = *k;
        l->pz_vista = true;
        l->pz_apta = bp_pieza_forma_de(k, &l->pz_forma);
    }
    return l->pz_apta;
}

/* ¿Le toca a la pieza pz con gs, de la pintura de lo pendiente, ir a la racha (bp_piezas_seguir)? Si no, la pinta K0; si es
 * subpíxel, cuenta en la serie. */
static bool bp_pieza_toca(bp_puntos_lote *l, const bp_gstate *gs, const bp_pieza *pz) {
    bp_pieza_clave k;
    if (!bp_pieza_clave_de(pz, gs->ctm, gs->line_width, gs->line_cap, &k)) return false;
    /* Un segmento casi de longitud cero con remate redondo es un punto (bp_sub_casi_punto). */
    if (pz->trazo && gs->line_cap == 1 && bp_punto_casi_igual(gs->ctm, pz->dx[1], pz->dy[1])) return false;
    if (l->abierta || l->espera >= BP_PIEZAS_ESPERA) return bp_pieza_medir(l, &k);
    l->espera++;
    l->propia = true;
    return false;
}

/* Abre la racha de la pintura de pz con gs, si no lo está ya. Antes, el que llama ha pintado lo que tuviera aplazado. */
static void bp_piezas_seguir(bp_puntos_lote *l, const bp_gstate *gs, const bp_pieza *pz, bp_surface *surf) {
    if (!l->abierta) {
        l->abierta = true;
        l->espera = 0;
        bp_puntos_pintura_de(l, gs, bp_pieza_color(pz, gs));
        bp_puntos_plano_abrir(&l->plano, surf, l->clip, l->r, l->g, l->b);
    }
    l->vigila = true;
}

/* A la racha abierta, n piezas de la forma de l->pz_forma con el centro en c. */
static void bp_piezas_poner(bp_puntos_lote *l, const float *c, size_t n) {
    for (size_t k = 0; k < n; k++, c += 2) {
        if (l->contar) bp_puntos_contar(l, c[0], c[1], l->pz_forma.ex, l->pz_forma.ey);
        if (l->n_pz == BP_PUNTOS_BUFER) bp_piezas_volcar(l);
        l->pz_buf[2 * l->n_pz] = c[0];
        l->pz_buf[2 * l->n_pz++ + 1] = c[1];
    }
}

/* Los centros de n piezas de forma f cuyos primeros vértices son los puntos de v (bp_puntos_centros). */
static uint32_t bp_piezas_centros(const bp_mat *ctm, const bp_pieza_forma *f, const double *v, uint32_t n,
                                  const bp_surface *surf, float *c) {
    bp_mat m = *ctm;
    m.e += f->cx;
    m.f += f->cy;
    return bp_puntos_centros(&m, v, n, surf, c);
}

/* La pieza pz, a la que le toca, a la racha. */
static void bp_pieza_meter(bp_puntos_lote *l, const bp_gstate *gs, const bp_pieza *pz, bp_surface *surf) {
    const double v[2] = {pz->x, pz->y};
    float c[2];
    bp_piezas_seguir(l, gs, pz, surf);
    bp_piezas_poner(l, c, bp_piezas_centros(&gs->ctm, &l->pz_forma, v, 1, surf, c));
}

#else /* KRIPTA_PUNTOS */
struct bp_puntos_lote {
    bool abierta, propia; /* siempre false */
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
static inline bool bp_puntos_pendiente(const bp_puntos_lote *l) { return l->abierta; }
static inline bool bp_trazo_nada(bp_puntos_lote *l, const bp_gstate *gs, const bp_path *path, const bp_surface *surf) {
    (void)l, (void)gs, (void)path, (void)surf;
    return false;
}
static inline void bp_puntos_cortar(bp_puntos_lote *l) { (void)l; }
static inline bool bp_piezas_pintura(const bp_puntos_lote *l, const bp_gstate *gs, bool trazo, const bp_surface *surf) {
    (void)l, (void)gs, (void)trazo, (void)surf;
    return false;
}
static inline bool bp_pieza_primera(bp_puntos_lote *l, const bp_gstate *gs, const float *rgb) {
    (void)l, (void)gs, (void)rgb;
    return false;
}
static inline bool bp_pieza_toca(bp_puntos_lote *l, const bp_gstate *gs, const bp_pieza *pz) {
    (void)l, (void)gs, (void)pz;
    return false;
}
static inline void bp_pieza_meter(bp_puntos_lote *l, const bp_gstate *gs, const bp_pieza *pz, const bp_surface *surf) {
    (void)l, (void)gs, (void)pz, (void)surf;
}
#endif /* KRIPTA_PUNTOS */
