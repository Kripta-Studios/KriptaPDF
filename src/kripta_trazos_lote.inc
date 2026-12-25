/* SPDX-License-Identifier: AGPL-3.0-only */
/* V4G (Kripta Studios, 2026-12-18): lote de trazos diferidos del intérprete
 * general (bp_exec_content_stream_impl). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie).
 * src/bp_render.c lo incluye solo con KRIPTA_V4G, antes de bp_exec_content_stream_impl.
 *
 * Contrato. Un `S` cuyo trazo acepta bp_rast_v4_preparar (recta sin suavizar, sin máscara
 * suave, sin recorte pendiente) no se pinta: se guarda en el lote con los
 * valores que K0 habría usado. Antes de cualquier operador que no esté en bp_op_inocuo, y al
 * final del contenido, el lote se pinta entero (bp_rast_v4_pintar) en su orden. Los operadores
 * inocuos no leen ni escriben la superficie: construyen caminos o cambian el estado gráfico, y los
 * trazos del lote ya llevan sus valores copiados. La máscara de recorte es la misma para todo el lote y no se copia: antes de
 * que cambie o se suelte, el lote se pinta (bp_v4_lote_recorte). Si falta
 * memoria para el lote, se vacía y se pinta como K0. Así cada píxel ve las mismas composiciones,
 * en el mismo orden, que en K0. */

/* Operadores que no leen ni escriben la superficie: con ellos puede seguir pendiente el lote. `S` lo decide su
 * propio caso. Los demás cortan también la serie de rectas que se pintan juntas (kripta_trazo_trama.inc), aunque no lleguen a
 * pintar nada: así las series son las mismas en el lote, en el lienzo diferido (bp_bg1_lienzo.corta) y en el contenido por
 * trozos. n solo puede recortar detrás de W, que ya corta; ET y Q, bp_v4_lote_recorte. */
static inline bool bp_op_inocuo(uint32_t op) {
    switch (op) {
    case BP_OP1('m'): case BP_OP1('l'): case BP_OP1('c'): case BP_OP1('v'): case BP_OP1('y'):
    case BP_OP1('h'): case BP_OP2('r', 'e'):
    case BP_OP1('S'): case BP_OP1('n'):
    case BP_OP1('q'): case BP_OP1('Q'): case BP_OP2('c', 'm'):
    case BP_OP1('w'): case BP_OP1('J'): case BP_OP1('j'): case BP_OP1('M'): case BP_OP1('d'):
    case BP_OP1('i'): case BP_OP2('r', 'i'): case BP_OP2('g', 's'):
    case BP_OP1('g'): case BP_OP1('G'): case BP_OP2('r', 'g'): case BP_OP2('R', 'G'):
    case BP_OP1('k'): case BP_OP1('K'): case BP_OP2('c', 's'): case BP_OP2('C', 'S'):
    case BP_OP2('s', 'c'): case BP_OP2('S', 'C'): case BP_OP3('s', 'c', 'n'): case BP_OP3('S', 'C', 'N'):
    case BP_OP3('B', 'M', 'C'): case BP_OP3('B', 'D', 'C'): case BP_OP3('E', 'M', 'C'):
    case BP_OP2('M', 'P'): case BP_OP2('D', 'P'): case BP_OP2('B', 'X'): case BP_OP2('E', 'X'):
    case BP_OP2('B', 'T'): case BP_OP2('E', 'T'): case BP_OP2('T', 'f'): case BP_OP2('T', 'd'):
    case BP_OP2('T', 'D'): case BP_OP2('T', 'm'): case BP_OP2('T', '*'): case BP_OP2('T', 'c'):
    case BP_OP2('T', 'w'): case BP_OP2('T', 'z'): case BP_OP2('T', 'L'): case BP_OP2('T', 's'):
    case BP_OP2('T', 'r'):
        return true;
    default:
        return false;
    }
}

/* ¿Corta la serie el operador op, con rects rectángulos no degenerados en el lote de K42 (que `S` pinta en su caso)? */
static inline bool bp_op_corta(uint32_t op, int rects) {
    return !bp_op_inocuo(op) || (op == BP_OP1('S') && rects > 0);
}

struct a70_reg;
typedef struct bp_v4_lote {
    bp_v4_trazo *t;
    int n, cap;
    const uint8_t *clip_mask; /* de todos, o NULL */
    /* Contenido por trozos con a70: el lote va a la cola de los trabajadores de banda. */
    struct a70_reg *a70;
    void (*a70_pintar)(struct a70_reg *r, const uint8_t *clip_mask, const bp_v4_trazo *t, int n, int num_threads);
} bp_v4_lote;

/* ¿Puede el operador op cambiar o soltar la máscara de recorte de lo que hay en el lote? EMC, si cierra una capa oculta. */
static inline bool bp_v4_lote_recorte(const bp_v4_lote *l, const bp_gstate *gs, uint32_t op) {
    return l->clip_mask && ((op == BP_OP1('Q') && gs->clip_owned) || op == BP_OP2('E', 'T') ||
                            (op == BP_OP3('E', 'M', 'C') && bp_mc.oc_mc != 0));
}

static inline void bp_v4_lote_init(bp_v4_lote *l) { *l = (bp_v4_lote){0}; }

static void bp_v4_lote_vaciar(bp_v4_lote *l, bp_surface *surf, int num_threads) {
    if (l->n > 0 && l->a70) l->a70_pintar(l->a70, l->clip_mask, l->t, l->n, num_threads);
    else if (l->n > 0) bp_rast_v4_pintar(surf, l->clip_mask, l->t, l->n, num_threads);
    l->n = 0;
}

/* true si el trazo ha quedado en el lote (no hay que pintarlo ahora). */
static bool bp_v4_lote_meter(bp_v4_lote *l, const bp_gstate *gs, const bp_path *path,
                             const bp_surface *surf) {
    bp_v4_trazo t;
    if (gs->line_cap != 0 || path->sub_len != 1) return false; /* lo más frecuente, sin más cuentas */
    bp_rs_ante(gs); /* si activa el recorte, pinta antes el lote y cambia la máscara */
    if (l->n > 0 && l->clip_mask != gs->clip_mask) return false;
    if (!bp_rast_v4_preparar(path, gs->ctm, gs->line_width, gs->line_cap,
                             gs->dash_arr, gs->dash_len,
                             gs->stroke_rgb[0], gs->stroke_rgb[1], gs->stroke_rgb[2], gs->stroke_alpha,
                             gs->bm, gs->clip_mask, surf, &t)) {
        return false;
    }
    if (l->n == l->cap) {
        int nc = l->cap ? l->cap * 2 : 1024;
        bp_v4_trazo *nt = (nc > l->cap) ? (bp_v4_trazo *)realloc(l->t, (size_t)nc * sizeof(*nt)) : NULL;
        if (!nt) return false;
        l->t = nt;
        l->cap = nc;
    }
    l->clip_mask = gs->clip_mask;
    l->t[l->n++] = t;
    return true;
}

static void bp_v4_lote_liberar(bp_v4_lote *l) {
    free(l->t);
    bp_v4_lote_init(l);
}

/* Contenido por trozos: el lote guarda una sola serie, y lo que no la sigue la pinta antes. true si el trazo ha quedado en
 * el lote. */
static bool bp_v4_lote_serie(bp_v4_lote *l, const bp_gstate *gs, const bp_path *path, bp_surface *surf, int num_threads) {
    bp_rs_ante(gs);
    const int n = l->n;
    if (!bp_v4_lote_meter(l, gs, path, surf)) return false;
    if (!l->t[n].area && !l->t[n].fina) { /* de coordenadas enormes: K0 */
        l->n = n;
        return false;
    }
    if (n > 0 && !bp_trama_sigue(l->t, n, &l->t[n])) {
        const bp_v4_trazo t = l->t[n];
        l->n = n;
        bp_v4_lote_vaciar(l, surf, num_threads);
        l->t[l->n++] = t;
    }
    return true;
}
