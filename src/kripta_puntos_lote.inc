/* SPDX-License-Identifier: AGPL-3.0-only */
/* Puntos (Kripta Studios, 2026-12-21): rachas de puntos opacos compuestas como su unión. Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). src/bp_render.c lo incluye antes de los intérpretes; el plano de máscaras y la
 * máscara de cada punto están en kripta_puntos.inc (bp_rast.c).
 *
 * Una racha es una serie de trazos `S` hechos solo de puntos (subcaminos degenerados con remate redondo, 8.5.3.2)
 * de menos de un píxel, sin guiones ni máscara suave, opacos (alfa 1, modo Normal), con la misma pintura (color de
 * trazo, forma del punto en el dispositivo y recorte) y sin ninguna otra pintura en medio. Pintar dos puntos del
 * mismo color opaco uno tras otro es pintar su unión, así que la racha se acumula en un plano de máscaras y se
 * compone una vez al cerrarse. Se cierra ante todo operador que no esté en bp_op_inocuo (o un `S` con el lote de
 * rectángulos, que pinta en su sitio), ante un trazo que pinta algo y no sigue la racha (un `S` sin camino o
 * transparente no pinta nada y no la toca: bp_puntos_ante_trazo), ante un `Q` que libera un recorte, al
 * aplicar un recorte pendiente y al acabar el contenido; el mismo criterio en el intérprete general y en la
 * repetición pbin, para que las rachas, y con ellas los píxeles, sean las mismas por todas las rutas. Con el
 * registro A70 activo los centros se encolan y cada trabajador de banda compone la racha en sus filas
 * (a70_puntos_destino, kripta_a70.inc). Con alfa menor que 1 o otro modo de mezcla no hay unión: cada punto va a
 * K0, que lo compone solo (raster_punto).
 * Memoria: la racha se cierra (se compone) y sigue cuando llega a BP_PUNTOS_MAX_TESELAS teselas distintas; las
 * teselas se cuentan sobre toda la superficie, igual en todas las rutas (con menos teselas que el tope en toda la
 * superficie no hace falta contarlas). */

#define BP_PUNTOS_MAX_TESELAS 2048 /* 2048 teselas de 32 x 32 px: 16 MiB de máscaras por racha */

/* Operadores que no leen ni escriben la superficie ni las máscaras de recorte: con ellos puede seguir pendiente lo
 * diferido (la racha de puntos, el lote de trazos de V4G). `S` lo decide su propio caso; `Q` libera un recorte
 * (bp_puntos_antes_op). */
static inline bool bp_op_inocuo(uint32_t op) {
    switch (op) {
    case BP_OP1('m'): case BP_OP1('l'): case BP_OP1('c'): case BP_OP1('v'): case BP_OP1('y'):
    case BP_OP1('h'): case BP_OP2('r', 'e'):
    case BP_OP1('S'):
    case BP_OP1('q'): case BP_OP1('Q'): case BP_OP2('c', 'm'):
    case BP_OP1('w'): case BP_OP1('J'): case BP_OP1('j'): case BP_OP1('M'): case BP_OP1('d'):
    case BP_OP1('i'): case BP_OP2('r', 'i'): case BP_OP2('g', 's'):
    case BP_OP1('g'): case BP_OP1('G'): case BP_OP2('r', 'g'): case BP_OP2('R', 'G'):
    case BP_OP1('k'): case BP_OP1('K'): case BP_OP2('c', 's'): case BP_OP2('C', 'S'):
    case BP_OP2('s', 'c'): case BP_OP2('S', 'C'): case BP_OP3('s', 'c', 'n'): case BP_OP3('S', 'C', 'N'):
        return true;
    default:
        return false;
    }
}

struct a70_reg;
typedef struct bp_puntos_lote bp_puntos_lote;
struct bp_puntos_lote {
    bp_surface *surf;
    bool abierta;
    const uint8_t *clip;   /* pintura de la racha */
    float r, g, b;
    bp_punto_forma forma;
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
    void (*a70_poner)(struct a70_reg *r, bp_puntos_lote *l, float fx, float fy);
    void (*a70_cerrar)(struct a70_reg *r);
};

/* La racha del intérprete que se ejecuta en este hilo (cada intérprete fija la suya y repone la anterior). */
static _Thread_local bp_puntos_lote *bp_puntos_tls;

static void bp_puntos_iniciar(bp_puntos_lote *l, bp_surface *surf) {
    memset(l, 0, sizeof(*l));
    l->surf = surf;
    l->tw = (surf->w - 1) / BP_PUNTOS_TESELA + 1;
    l->th = (surf->h - 1) / BP_PUNTOS_TESELA + 1;
    l->contar = (size_t)l->tw * (size_t)l->th > BP_PUNTOS_MAX_TESELAS;
    bp_puntos_plano_iniciar(&l->plano, surf->w, 0, surf->h);
}

/* Compone la racha abierta (o cierra la encolada). */
static void bp_puntos_cerrar(bp_puntos_lote *l) {
    if (!l->abierta) return;
    if (l->a70) l->a70_cerrar(l->a70);
    else bp_puntos_plano_componer(&l->plano);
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

/* Antes de ejecutar op (con rb_len rectángulos en el lote y gs el estado actual, en el nivel gs_top). Un `S` con
 * rectángulos en el lote los pinta en su sitio si pinta algo (bp_puntos_ante_trazo). */
static inline void bp_puntos_antes_op(bp_puntos_lote *l, uint32_t op, int rb_len, const bp_gstate *gs, int gs_top) {
    if (!l->abierta) return;
    if (!bp_op_inocuo(op) || (op == BP_OP1('S') && rb_len > 0 && gs->stroke_alpha > 1e-7f) ||
        (op == BP_OP1('Q') && gs_top > 0 && gs->clip_owned && gs->clip_mask)) {
        bp_puntos_cerrar(l);
    }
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
           gs->stroke_alpha >= 1.0f;
}

/* ¿Es el trazo de path una pintura de la racha? En f, la forma de sus puntos. */
static bool bp_puntos_apto(bp_puntos_lote *l, const bp_gstate *gs, const bp_path *path,
                           const bp_surface *surf, bp_punto_forma *f) {
    if (!bp_puntos_pintura(l, gs, surf)) return false;
    bool alguno = false;
    for (int si = 0; si < path->sub_len; si++) {
        const bp_subpath *sub = &path->subs[si];
        if (bp_sub_degenerado(path, sub)) {
            alguno = true;
        } else if (BP_SUB_COUNT(sub) > 1 || BP_SUB_CLOSED(sub)) {
            return false; /* un subcamino con longitud: el trazo va entero a K0 */
        }
    }
    return alguno && bp_puntos_forma(l, gs, f);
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

/* Cuenta las teselas del punto en la racha; si pasaría del tope, antes compone lo que hay y la racha sigue. */
static void bp_puntos_contar(bp_puntos_lote *l, int tx0, int ty0, int tx1, int ty1) {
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
        l->abierta = true;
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

/* Un punto de centro (cx, cy) en el dispositivo, en la racha abierta. */
static void bp_puntos_poner(bp_puntos_lote *l, double cx, double cy) {
    const int w = l->surf->w, h = l->surf->h;
    if (!(cx > -2.0 && cx < (double)w + 2.0 && cy > -2.0 && cy < (double)h + 2.0)) return; /* también NaN */
    const float fx = (float)cx, fy = (float)cy;
    int tx0, ty0, tx1, ty1;
    if (!bp_puntos_teselas(l, fx, fy, &tx0, &ty0, &tx1, &ty1)) return;
    if (l->contar) bp_puntos_contar(l, tx0, ty0, tx1, ty1); /* si no, la racha no puede llegar al tope */
    if (l->a70) l->a70_poner(l->a70, l, fx, fy);
    else bp_puntos_plano_poner(&l->plano, &l->forma, (const float[2]){fx, fy}, 1);
}

/* Un punto (x, y) del espacio de usuario, en la racha abierta. */
static inline void bp_puntos_punto(bp_puntos_lote *l, bp_mat ctm, double x, double y) {
    double cx, cy;
    bp_mat_apply(ctm, x, y, &cx, &cy);
    bp_puntos_poner(l, cx, cy);
}

/* Deja abierta la racha de la pintura de gs con puntos de forma f: si la abierta es de otra, la cierra antes. */
static inline void bp_puntos_seguir(bp_puntos_lote *l, const bp_gstate *gs, bp_surface *surf,
                                    const bp_punto_forma *f) {
    const float r = gs->stroke_rgb[0], g = gs->stroke_rgb[1], b = gs->stroke_rgb[2];
    if (l->abierta && (l->clip != gs->clip_mask || l->r != r || l->g != g || l->b != b ||
                       memcmp(&l->forma, f, sizeof(*f)) != 0)) {
        bp_puntos_cerrar(l);
    }
    if (!l->abierta) {
        l->abierta = true;
        l->clip = gs->clip_mask;
        l->r = r;
        l->g = g;
        l->b = b;
        l->forma = *f;
        bp_puntos_plano_abrir(&l->plano, surf, gs->clip_mask, r, g, b);
    }
}

/* El criterio de cierre de la racha ante un trazo, el mismo en todos los intérpretes: un trazo que pinta algo (con
 * camino y alfa de trazo > 1e-7, lo que los intérpretes exigen para pintarlo) y no es de la racha la cierra antes
 * de pintarse; uno que no pinta nada no la toca. true si es de la racha; en f, la forma de sus puntos. */
static bool bp_puntos_ante_trazo(bp_puntos_lote *l, const bp_gstate *gs, const bp_path *path,
                                 const bp_surface *surf, bp_punto_forma *f) {
    if (gs->stroke_alpha <= 1e-7f || path->pt_len <= 0) return false;
    if (bp_puntos_apto(l, gs, path, surf, f)) return true;
    bp_puntos_cerrar(l);
    return false;
}

/* bp_paint_stroke: true si el trazo ha quedado en la racha. */
__attribute__((noinline))
static bool bp_puntos_tomar(bp_puntos_lote *l, const bp_gstate *gs, const bp_path *path, bp_surface *surf) {
    bp_punto_forma f;
    if (!bp_puntos_ante_trazo(l, gs, path, surf, &f)) return false;
    bp_puntos_seguir(l, gs, surf, &f);
    for (int si = 0; si < path->sub_len; si++) {
        const bp_subpath *sub = &path->subs[si];
        if (bp_sub_degenerado(path, sub)) {
            bp_puntos_punto(l, gs->ctm, path->pts[sub->start].x, path->pts[sub->start].y);
        }
    }
    return true;
}
