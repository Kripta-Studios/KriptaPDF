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
    int nt;
} bp_c1_ctx;

static _Thread_local bp_c1_ctx *bp_c1_tls;

static inline bool bp_c1_es_de(const bp_c1_ctx *cx, const bp_gstate *gs) {
    uintptr_t p = (uintptr_t)gs, b = (uintptr_t)cx->base;
    return p >= b && p < b + (uintptr_t)BP_MAX_GSTATE * sizeof(bp_gstate);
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

/* Antes de un operador: si no es diferible, se vacía el lote. Q solo lo vacía si quita el estado dueño de la
 * máscara del lote (la libera); si el lote es de un estado de debajo, sigue. */
static inline void bp_c1_antes_op(bp_c1_ctx *cx, uint32_t op, const bp_gstate *gs, int stag_n,
                                  const double *stag_x, const double *stag_y, int pt_len, int rb_len,
                                  int pending_clip) {
    if (!cx || !cx->lote || !bp_c1_abierto(cx->lote, NULL, NULL)) return;
    bool sigue = op == BP_OP1('Q') ? !bp_c1_abierto(cx->lote, gs, gs->clip_mask)
                                   : bp_c1_op_diferible(op, gs, stag_n, stag_x, stag_y, pt_len, rb_len, pending_clip);
    if (!sigue) bp_c1_vaciar(cx->lote);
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
