/* SPDX-License-Identifier: AGPL-3.0-only */
/* C1 (Kripta Studios, 2026-12-19): enganches del lote diferido de recortes
 * y rellenos en bp_render.c, solo con KRIPTA_C1. El lote es del intérprete de la página (profundidad
 * 0); los intérpretes anidados (formularios, patrones, Type 3, máscaras suaves) ven el contexto nulo
 * y siguen con K0. El contexto va en un puntero por hilo que fija el intérprete mientras ejecuta y
 * restaura al salir. */

typedef struct bp_c1_ctx {
    bp_c1_lote *lote;
    bp_surface *surf;
    bp_gstate *base; /* gs_stack del intérprete de la página */
    int niveles;     /* los que tiene */
    int nt;
} bp_c1_ctx;

static _Thread_local bp_c1_ctx *bp_c1_tls;

static inline bool bp_c1_es_de(const bp_c1_ctx *cx, const bp_gstate *gs) {
    uintptr_t p = (uintptr_t)gs, b = (uintptr_t)cx->base;
    return p >= b && p < b + (uintptr_t)cx->niveles * sizeof(bp_gstate);
}

/* Lote abierto sobre la máscara de este estado gráfico (suya o compartida tras q). Si hay uno abierto sobre otra,
 * se vacía. */
static bp_c1_lote *bp_c1_lote_de(const bp_gstate *gs) {
    bp_c1_ctx *cx = bp_c1_tls;
    if (!cx || !cx->lote || !bp_c1_abierto(cx->lote, NULL, NULL)) return NULL;
    if (gs->clip_mask && bp_c1_abierto(cx->lote, NULL, gs->clip_mask)) return cx->lote;
    bp_c1_vaciar(cx->lote);
    return NULL;
}

/* El relleno de gs que se va a meter en el lote l: hasta dónde llega a lo ancho, en la superficie entera, lo que dejan vivo sus recortes,
 * si son todos rectangulares. Una ventana solo ve un trozo de cada fila (bp_c1_vivo). */
static void bp_c1_vivo_de(bp_c1_lote *l, const bp_gstate *gs) {
    const double *e = bp_c1_entera, *r = gs->clip_ruta;
    if (!(e[0] < e[2]) || gs->clip_otro || gs->clip_ajeno) bp_c1_vivo(l, 0.0, 0.0);
    else bp_c1_vivo(l, fmax(e[0], floor((double)(float)r[0])), fmin(e[2], ceil((double)(float)r[2])));
}

/* C1: con el lote abierto, el relleno sólido sin máscara suave se guarda; si no, se vacía. Va antes que A70: con el lote abierto A70 no
 * tiene nada encolado (se vació al abrirlo) y la máscara aún no está escrita. */
static bool bp_c1_relleno(const bp_gstate *gs, const bp_path *path, bool even_odd) {
    bp_c1_lote *c1 = bp_c1_lote_de(gs);
    if (!c1) return false;
    bp_c1_vivo_de(c1, gs);
    if (!(gs->fill_cs == BP_CS_PATTERN && gs->fill_pat_name[0]) && gs->smask_dict == NULL &&
        bp_c1_meter_ruta(c1, path, gs->ctm, even_odd, gs->fill_rgb[0], gs->fill_rgb[1], gs->fill_rgb[2], gs->fill_alpha, gs->bm)) return true;
    bp_c1_vaciar(c1);
    return false;
}

static bool bp_c1_rects(const struct bp_rect_batch *rb, const bp_gstate *gs);

/* Cierra el lote de este estado gráfico, si lo tiene abierto. */
static void bp_c1_cerrar(const bp_gstate *gs) {
    bp_c1_lote *l = bp_c1_lote_de(gs);
    if (l) bp_c1_vaciar(l);
}

/* ¿Polígono pequeño (o casi)? Por encima de esto K0 no toma la ruta de un solo píxel (<= 1,2 px). */
static bool bp_c1_poli_pequeno(bp_mat cm, const double *xs, const double *ys, int paso, int n) {
    double minx = 1e300, miny = 1e300, maxx = -1e300, maxy = -1e300;
    for (int k = 0; k < n; k++) {
        double x = xs[k * paso], y = ys[k * paso];
        double px = BP_AFIN(cm.a, x, cm.c, y, cm.e);
        double py = BP_AFIN(cm.b, x, cm.d, y, cm.f);
        if (px < minx) minx = px;
        if (px > maxx) maxx = px;
        if (py < miny) miny = py;
        if (py > maxy) maxy = py;
    }
    return maxx - minx <= 2.0 && maxy - miny <= 2.0;
}
BP_X86_VERSION(bool, bp_c1_poli_pequeno, (bp_mat cm, const double *xs, const double *ys, int paso, int n),
               (cm, xs, ys, paso, n))

/* Operadores que se ejecutan con el lote abierto: no leen ni escriben la superficie ni la máscara,
 * o pasan por los enganches (n con recorte pendiente, f/F/f* con lote de rectángulos o con ruta).
 * El relleno de un polígono diminuto (composición directa de un píxel en el intérprete) vacía. */
static bool bp_c1_op_diferible(uint32_t op, const bp_gstate *gs, int stag_n, const double *stag_x,
                               const double *stag_y, int pt_len, int rb_len, int pending_clip) {
    switch (op) {
    case BP_OP1('m'): case BP_OP1('l'): case BP_OP1('c'): case BP_OP1('v'): case BP_OP1('y'):
    case BP_OP1('h'): case BP_OP2('r', 'e'):
    case BP_OP1('W'): case BP_OP2('W', '*'): case BP_OP1('n'):
    case BP_OP2('r', 'g'): case BP_OP1('g'): case BP_OP1('k'):
    case BP_OP2('R', 'G'): case BP_OP1('G'): case BP_OP1('K'):
    case BP_OP2('c', 's'): case BP_OP2('C', 'S'):
    case BP_OP2('s', 'c'): case BP_OP3('s', 'c', 'n'): case BP_OP2('S', 'C'): case BP_OP3('S', 'C', 'N'):
    case BP_OP1('w'): case BP_OP1('J'): case BP_OP1('j'): case BP_OP1('M'): case BP_OP1('d'):
    case BP_OP2('r', 'i'): case BP_OP1('i'): case BP_OP2('c', 'm'): case BP_OP2('g', 's'):
    case BP_OP3('B', 'M', 'C'): case BP_OP3('B', 'D', 'C'): case BP_OP3('E', 'M', 'C'):
    case BP_OP2('M', 'P'): case BP_OP2('D', 'P'): case BP_OP2('B', 'X'): case BP_OP2('E', 'X'):
    case BP_OP2('f', '*'): case BP_OP1('q'):
    case BP_OP2('B', 'T'): case BP_OP2('T', 'f'): case BP_OP2('T', 'd'): case BP_OP2('T', 'D'):
    case BP_OP2('T', 'm'): case BP_OP2('T', '*'): case BP_OP2('T', 'c'): case BP_OP2('T', 'w'):
    case BP_OP2('T', 'z'): case BP_OP2('T', 'L'): case BP_OP2('T', 's'): case BP_OP2('T', 'r'):
        return true;
    case BP_OP1('f'):
    case BP_OP1('F'):
        if (stag_n >= 3 && pt_len == 0 && rb_len == 0 && pending_clip == 0 && !gs->smask_dict &&
            gs->fill_cs != BP_CS_PATTERN && gs->fill_alpha > 1e-7f) {
            return !BP_X86_FN(bp_c1_poli_pequeno)(gs->ctm, stag_x, stag_y, 1, stag_n);
        }
        return true;
    default:
        return false;
    }
}

/* ¿Pinta el operador op algo que no va al lote? */
static bool bp_c1_op_pinta(uint32_t op, const bp_gstate *gs) {
    switch (op) {
    case BP_OP1('S'): case BP_OP1('s'): case BP_OP1('B'): case BP_OP2('B', '*'): case BP_OP1('b'): case BP_OP2('b', '*'):
    case BP_OP2('s', 'h'): case BP_OP2('D', 'o'): case BP_OP2('B', 'I'):
        return true;
    case BP_OP2('T', 'j'): case BP_OP2('T', 'J'): case BP_OP1('\''): case BP_OP1('"'):
        return gs->render_mode != 3;
    default:
        return false;
    }
}

/* Antes de un operador: si no es diferible, se vacía el lote. Q solo lo vacía si quita el estado dueño de la
 * máscara del lote (la libera); si el lote es de un estado de debajo, sigue. Si pinta, antes se activa el recorte
 * (kripta_recorte_suave.inc), que quita del lote los que haya sin nada más: no se hacen dos veces. */
static inline void bp_c1_antes_op(bp_c1_ctx *cx, uint32_t op, const bp_gstate *gs, int stag_n,
                                  const double *stag_x, const double *stag_y, int pt_len, int rb_len,
                                  int pending_clip) {
    if (!cx || !cx->lote || !bp_c1_abierto(cx->lote, NULL, NULL)) return;
    bool sigue = op == BP_OP1('Q') ? !bp_c1_abierto(cx->lote, gs, gs->clip_mask)
                                   : bp_c1_op_diferible(op, gs, stag_n, stag_x, stag_y, pt_len, rb_len, pending_clip);
    if (sigue) return;
    /* si es una imagen y comparte un lado con el recorte, cómo va lo decide ella (kripta_imagen_borde.inc) */
    if (op == BP_OP2('D', 'o') || op == BP_OP2('B', 'I')) {
        if (!bp_rs_imagen_comparte(gs)) bp_rs_ante(gs);
    } else if (bp_c1_op_pinta(op, gs)) {
        bp_rs_ante(gs);
    }
    bp_c1_vaciar(cx->lote);
}

static inline void bp_c1_vaciar_ctx(bp_c1_ctx *cx) {
    if (cx && cx->lote) bp_c1_vaciar(cx->lote);
}

static inline void bp_c1_cerrar_ctx(bp_c1_ctx *cx) {
    if (cx && cx->lote) {
        bp_c1_vaciar(cx->lote);
        bp_c1_lote_destruir(cx->lote);
        cx->lote = NULL;
    }
}

/* Lo que sigue es para el recorte con su cobertura (kripta_recorte_suave.inc). */

static inline bool bp_c1_hay(void) { return bp_c1_tls && bp_c1_tls->lote; }

/* ¿Está el lote abierto sobre la máscara de gs y con algún recorte? */
static bool bp_rs_en_c1(const bp_gstate *gs) {
    const bp_c1_lote *l = bp_c1_tls ? bp_c1_tls->lote : NULL;
    return gs->clip_owned && bp_c1_abierto(l, gs, gs->clip_mask) && bp_c1_recortado(l);
}

static bool bp_rs_misma_regla(const bp_path *path, bp_mat ctm) { return bp_c1_misma_regla(path, ctm); }

/* ¿Lleva el lote la cobertura del recorte e? */
static bool bp_rs_c1_vale(bp_rs_entrada *e) {
    if (e->c1 == 0) e->c1 = bp_c1_lleva_cobertura(&e->ruta, e->ctm, e->primero) ? 1 : -1;
    return e->c1 > 0;
}

/* ¿Lleva el lote abierto sobre la máscara de gs, suya o de un estado de debajo, la cobertura de todos los recortes pendientes de m? Uno
 * que no se ve en esta superficie no está pendiente, pero en la página entera puede estarlo: cuenta también. */
static bool bp_rs_c1_lleva(bp_rs_marco *m, const bp_gstate *gs) {
    const bp_c1_lote *l = bp_c1_tls ? bp_c1_tls->lote : NULL;
    if (!gs->clip_mask || !bp_c1_abierto(l, NULL, gs->clip_mask) || !bp_c1_recortado(l)) return false;
    for (int k = 0; k < m->n; k++) {
        bp_rs_entrada *e = &m->e[k];
        if (!e->activo && ((!e->duro && e->lote != bp_c1_numero(l)) || !bp_rs_c1_vale(e))) return false;
    }
    return true;
}

/* gs va a recortar, y eso cierra el lote de un estado de debajo: apunta en sus recortes si lleva rellenos. */
static void bp_rs_c1_ante_otro(bp_rs_marco *m, const bp_gstate *gs) {
    const bp_c1_lote *l = bp_c1_tls ? bp_c1_tls->lote : NULL;
    if (m->pendientes == 0 || !bp_c1_abierto(l, NULL, NULL) || (gs->clip_owned && bp_c1_abierto(l, gs, gs->clip_mask))) return;
    if (!bp_c1_con_rellenos(l)) return;
    for (int k = 0; k < m->n; k++) if (m->e[k].lote == bp_c1_numero(l)) m->e[k].pintado = true;
}

/* gs vuelve a recortar con el trayecto de e, pendiente (oculta: en una capa que no se ve). Lo que siga lo activa y se pinta con su
 * borde una sola vez, salvo que con él lo perdiera un rectángulo, o que el lote abierto ya lleve la cobertura de todos. Si e está en el
 * lote abierto y éste no la lleva, los rellenos que ya tiene se quedan como están: no se rehacen con la máscara (bp_rs_activar_en_c1). */
static void bp_rs_c1_repite(bp_rs_marco *m, const bp_gstate *gs, bp_rs_entrada *e, bool oculta) {
    bool duros = m->omitidos > 0, valen = true; /* los omitidos son rectángulos: duros */
    for (int k = 0; k < m->n; k++) {
        duros = duros || m->e[k].duro;
        valen = valen && (m->e[k].activo || bp_rs_c1_vale(&m->e[k]));
    }
    bp_c1_lote *l = bp_c1_tls ? bp_c1_tls->lote : NULL;
    const bool dentro = gs->clip_mask && bp_c1_abierto(l, NULL, gs->clip_mask) && e->lote == bp_c1_numero(l);
    if (!oculta && dentro && (duros || !valen)) bp_c1_otro_recorte(l);
    else if (oculta || (!duros && !(dentro && bp_rs_en_c1(gs)))) e->c1 = -1;
}

/* El último recorte apuntado, el de gs, se ha metido en el lote l. */
static void bp_rs_en_lote(const bp_gstate *gs, const bp_c1_lote *l) {
    bp_rs_marco *m = bp_rs_tls;
    if (m && m->roto == BP_RS_SANO && m->n > 0 && m->e[m->n - 1].nivel == bp_rs_nivel(m, gs)) m->e[m->n - 1].lote = bp_c1_numero(l);
}

/* Abre el lote sobre la máscara del último recorte, ya activo: los rellenos lisos que siguen van mejor en él. */
static void bp_rs_c1_abrir(const bp_rs_marco *m) {
    const bp_c1_ctx *cx = bp_c1_tls;
    const bp_gstate *g = bp_rs_estado(m, m->e[m->n - 1].nivel);
    if (cx && cx->lote && cx->surf == m->surf && bp_c1_es_de(cx, g) && g->clip_owned && g->clip_caja_de == g->clip_mask &&
        bp_gstate_ensure_clip_owned(bp_rs_estado(m, m->e[m->n - 1].nivel), cx->surf->w, cx->surf->h))
        bp_c1_abrir(cx->lote, g, g->clip_mask, g->clip_caja, bp_c1_pagina, bp_c1_entera, cx->surf, cx->nt);
}

/* Si el lote tiene los recortes desde j, los pendientes, sin empezar, la máscara es la de antes de ellos: se le quitan, se
 * recorta, y los rellenos que llevara detrás se pintan ya dentro. */
static bool bp_rs_activar_en_c1(bp_rs_marco *m, int j) {
    bp_gstate *g = bp_rs_estado(m, m->e[m->n - 1].nivel);
    if (!bp_rs_en_c1(g)) return false;
    bp_c1_lote *l = bp_c1_tls->lote;
    const int sueltos = bp_c1_sueltos(l);
    if (sueltos == 0 || j < m->n - sueltos) return false;
    bp_c1_soltar(l);
    bp_rs_saldar(m);
    int c[4] = {0, 0, m->surf->w, m->surf->h};
    if (g->clip_caja_de == g->clip_mask) memcpy(c, g->clip_caja, sizeof(c));
    for (int k = m->n - sueltos; k < m->n; k++) bp_rs_aplicar(m, k, g->clip_mask, c);
    memcpy(g->clip_caja, c, sizeof(c));
    g->clip_caja_de = g->clip_mask;
    bp_c1_rellenar(l, g->clip_mask, m->surf);
    return true;
}

/* gs va a pintar un relleno liso. Si a su lote le falta algún recorte pendiente es que otro lote se cerró sin que nada se pintara en
 * él, y con ese lote se fue la cobertura del recorte: en la máscara solo ha quedado su borde a escalones. Se activan los que
 * faltan, y los del lote, que llevan ahí la suya (también los rectángulos), se meten en uno nuevo, sobre la máscara rehecha. */
static void bp_rs_c1_ajeno(bp_rs_marco *m, const bp_gstate *gs) {
    bp_c1_lote *l = bp_c1_tls ? bp_c1_tls->lote : NULL;
    if (!gs->clip_mask || !bp_c1_abierto(l, NULL, gs->clip_mask) || !bp_c1_recortado(l)) return;
    int p = m->n;
    while (p > 0 && m->e[p - 1].lote == bp_c1_numero(l)) p--;
    int j = 0;
    while (j < p && (m->e[j].duro || m->e[j].activo)) j++;
    if (j == p) return;
    bool valen = true; /* si el lote no lleva la cobertura de alguno de los suyos, se activan todos */
    for (int k = p; k < m->n; k++) valen = valen && bp_rs_c1_vale(&m->e[k]);
    if (!valen) p = m->n;
    const int nivel = bp_rs_nivel(m, gs);
    bp_c1_vaciar(l);
    if (nivel < 0 || !bp_rs_activar(m, nivel, p)) return;
    bp_rs_c1_abrir(m);
    if (p == m->n) return;
    bp_gstate *g = bp_rs_estado(m, m->e[p].nivel);
    int c[4];
    memcpy(c, g->clip_caja, sizeof(c)); /* bp_rs_activar la deja puesta */
    for (int k = p; k < m->n; k++) {
        bp_rs_entrada *e = &m->e[k];
        e->lote = 0;
        bp_gstate_clip_cambia(g);
        if (bp_c1_abierto(l, g, g->clip_mask) && bp_c1_meter_recorte(l, &e->ruta, e->ctm, e->even_odd)) {
            e->lote = bp_c1_numero(l);
            continue;
        }
        bp_c1_vaciar(l);
        bp_rs_recorte_duro(m, e, g->clip_mask, c);
        memcpy(g->clip_caja, c, sizeof(c));
    }
}

/* gs va a pintar otra vez parte de lo que hay (kripta_relleno_junta.inc). El lote mezcla cada relleno con la cobertura del recorte, y en
 * su borde contaría varias veces: antes se activa, y lo que llevara el lote se pinta ya dentro. false si ya no se puede. */
static bool bp_rs_ante_junta(const bp_gstate *gs) {
    bp_rs_marco *m = bp_rs_tls;
    if (!m || !bp_rs_en_c1(gs)) return true;
    if (m->roto != BP_RS_SANO || bp_rs_nivel(m, gs) < 0) return false;
    int j = m->n; /* el primero que falta por activar */
    for (int k = m->n - 1; k >= 0 && !m->e[k].activo; k--) if (!m->e[k].duro || m->e[k].recto) j = k;
    if (j == m->n) return true;
    const int sueltos = bp_c1_sueltos(bp_c1_tls->lote);
    if (sueltos == 0 || j < m->n - sueltos) return false;
    bp_rs_ante_sombreado(gs);
    bp_rs_c1_abrir(m);
    return true;
}
