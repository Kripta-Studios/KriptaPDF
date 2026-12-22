/* SPDX-License-Identifier: AGPL-3.0-only */
/* V4G (Kripta Studios, 2026-12-18): lote de trazos diferidos del intérprete
 * general (bp_exec_content_stream_impl). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie).
 * src/bp_render.c lo incluye solo con KRIPTA_V4G, antes de bp_exec_content_stream_impl.
 *
 * Contrato. Un `S` cuyo trazo acepta bp_rast_v4_preparar (recta sin suavizar, sin máscara de
 * recorte, sin máscara suave, sin recorte pendiente) no se pinta: se guarda en el lote con los
 * valores que K0 habría usado. Antes de cualquier operador que no esté en bp_op_inocuo, y al
 * final del contenido, el lote se pinta entero (bp_rast_v4_pintar) en su orden. Los operadores
 * inocuos no leen ni escriben la superficie: construyen caminos o cambian el estado gráfico, y los
 * trazos del lote ya llevan sus valores copiados (ni punteros a gs ni a máscaras). Si falta
 * memoria para el lote, se vacía y se pinta como K0. Así cada píxel ve las mismas composiciones,
 * en el mismo orden, que en K0. */
#ifndef BP_V4L_INC
#define BP_V4L_INC

/* Operadores que no leen ni escriben la superficie: con ellos puede seguir pendiente el lote. `S` lo decide su
 * propio caso. */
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

typedef struct bp_v4_lote {
    bp_v4_trazo *t;
    int n, cap;
} bp_v4_lote;

static inline void bp_v4_lote_init(bp_v4_lote *l) {
    l->t = NULL;
    l->n = 0;
    l->cap = 0;
}

static void bp_v4_lote_vaciar(bp_v4_lote *l, bp_surface *surf, int num_threads) {
    if (l->n > 0) bp_rast_v4_pintar(surf, l->t, l->n, num_threads);
    l->n = 0;
}

/* true si el trazo ha quedado en el lote (no hay que pintarlo ahora). */
static bool bp_v4_lote_meter(bp_v4_lote *l, const bp_gstate *gs, const bp_path *path,
                             const bp_surface *surf) {
    bp_v4_trazo t;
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
    l->t[l->n++] = t;
    return true;
}

static void bp_v4_lote_liberar(bp_v4_lote *l) {
    free(l->t);
    bp_v4_lote_init(l);
}

#endif /* BP_V4L_INC */
