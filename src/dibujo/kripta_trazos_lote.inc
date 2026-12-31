/* SPDX-License-Identifier: AGPL-3.0-only */
/* V4G (Kripta Studios, 2026-12-18): lote de trazos diferidos del intérprete
 * general (bp_exec_content_stream_impl). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie).
 * src/contenido/bp_render.c lo incluye solo con KRIPTA_V4G, antes de bp_exec_content_stream_impl.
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
