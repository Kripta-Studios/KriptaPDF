/* SPDX-License-Identifier: AGPL-3.0-only */
/* BG1 (Kripta Studios, 2026-12-18; babel_guiones_bg1/RESULTADO.md): lienzo diferido de la página.
 * Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). src/bp_render.c lo incluye solo con KRIPTA_B1 o
 * KRIPTA_GU1, antes de bp_paint_fill; la tubería por franjas está en kripta_bg1_tub.inc (después
 * de bp_conv_worker, que usa tal cual).
 *
 * Contrato (ver kripta_bg1.h). bp_render_page abre el lienzo en lugar de escribir el fondo, y solo
 * para el intérprete de la página (profundidad 0, sobre esa superficie). Mientras el lienzo está
 * pendiente, la superficie no tiene ningún valor válido y solo se admiten:
 *   - los operadores que no leen ni escriben la superficie (la lista de V4G, sin `S`);
 *   - con GU1, `S` sin lote de rectángulos pendiente: si V4G aceptaría el trazo, se guarda con sus
 *     valores; si no, se vacía el lienzo y sigue la ruta de V4G;
 *   - con B1, `f`/`F` en espacio de color de patrón: si el patrón es de mosaico se prepara y se
 *     guarda (con su máscara de recorte); si no, se vacía el lienzo y sigue la ruta de K0.
 * Cualquier otro operador vacía antes el lienzo (bp_bg1_vaciar(ld, false)): fondo y operaciones
 * guardadas por franjas, y desde ahí todo sigue como sin BG1. El final del contenido lo vacía con
 * conversión (bp_bg1_vaciar(ld, true)): cada franja, además, pasa a RGBA8 con bp_conv_worker, y
 * bp_render_page no vuelve a convertir. Entre el final del contenido y la conversión de K0 nadie
 * toca la superficie. */
#ifndef BP_BG1_INC
#define BP_BG1_INC

typedef struct bp_bg1_item {
    int tipo; /* 1 trazo (GU1), 2 patrón (B1) */
#if defined(KRIPTA_GU1)
    bp_v4_trazo t;
    bp_bg1_geo g;
#endif
#if defined(KRIPTA_B1)
    bp_bg1_patron *pj;
    uint8_t *clip; /* máscara del relleno, propiedad del lienzo */
#endif
    int y0, y1;    /* filas a las que puede llegar */
} bp_bg1_item;

typedef struct bp_bg1_lienzo {
    bp_surface *surf;
    float bg[4];
    uint8_t *rgba_out;
    int num_threads;
    bool pendiente;  /* el fondo aún no está escrito */
    bool convertido; /* rgba_out ya tiene la página */
    bp_bg1_item *it;
    int n, cap;
    size_t clip_bytes; /* máscaras de patrón guardadas (una por relleno, de w x h bytes) */
} bp_bg1_lienzo;

/* Tope de las máscaras guardadas: K0 libera cada una al acabar su relleno; el lienzo las guarda
 * hasta vaciarse. Pasado el tope, el relleno vacía el lienzo y sigue la ruta de K0. */
#define BP_BG1_CLIP_MAX ((size_t)64u * 1024u * 1024u)

/* El lienzo de la página que se está interpretando en este hilo (lo fija bp_render_page). */
static _Thread_local bp_bg1_lienzo *bp_bg1_ld;

/* El lienzo pendiente de esta superficie, si el intérprete está en la página. */
static inline bp_bg1_lienzo *bp_bg1_activo(const bp_surface *surf, int depth) {
    bp_bg1_lienzo *ld = bp_bg1_ld;
    return (depth == 0 && ld && ld->pendiente && ld->surf == surf) ? ld : NULL;
}

/* Operadores que no leen ni escriben la superficie (la lista de V4G sin `S`). */
static inline bool bp_bg1_op_inocuo(uint32_t op) {
    switch (op) {
    case BP_OP1('m'): case BP_OP1('l'): case BP_OP1('c'): case BP_OP1('v'): case BP_OP1('y'):
    case BP_OP1('h'): case BP_OP2('r', 'e'):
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

static void bp_bg1_vaciar(bp_bg1_lienzo *ld, bool final);

static bool bp_bg1_hueco(bp_bg1_lienzo *ld) {
    if (ld->n < ld->cap) return true;
    int nc = ld->cap ? ld->cap * 2 : 1024;
    bp_bg1_item *ni = (bp_bg1_item *)realloc(ld->it, (size_t)nc * sizeof(*ni));
    if (!ni) return false;
    ld->it = ni;
    ld->cap = nc;
    return true;
}

#if defined(KRIPTA_GU1)
/* true si el trazo ha quedado guardado (V4G lo aceptaría); no toca la superficie. */
static bool bp_bg1_meter_trazo(bp_bg1_lienzo *ld, const bp_gstate *gs, const bp_path *path,
                               const bp_surface *surf) {
    bp_v4_trazo t;
    if (!bp_rast_v4_preparar(path, gs->ctm, gs->line_width, gs->line_cap,
                             gs->dash_arr, gs->dash_len,
                             gs->stroke_rgb[0], gs->stroke_rgb[1], gs->stroke_rgb[2], gs->stroke_alpha,
                             gs->bm, gs->clip_mask, surf, &t)) {
        return false;
    }
    if (!bp_bg1_hueco(ld)) return false;
    bp_bg1_item *it = &ld->it[ld->n];
    memset(it, 0, sizeof(*it));
    it->tipo = 1;
    it->t = t;
    it->y0 = 0;
    it->y1 = surf->h;
    ld->n++;
    return true;
}
#endif

#if defined(KRIPTA_B2) && defined(KRIPTA_B1)
/* B2: bp_conv_worker sobre npx píxeles (kripta_bg1_tub.inc, después de bp_conv_worker). */
static void bp_b2_conv8(const float *src, uint8_t *dst, size_t npx);
#endif

#if defined(KRIPTA_B1)
/* 1: guardado (el lienzo se queda clip); 0: K0 no pintaría nada (clip sigue siendo del llamador);
 * -1: no se ha podido guardar (el llamador vacía el lienzo y sigue la ruta de K0). */
static int bp_bg1_meter_patron(bp_bg1_lienzo *ld, bp_doc *doc, bp_arena *arena, const bp_val *pat_stm,
                               bp_mat page_ctm, bp_mat fill_ctm,
                               double rx0, double ry0, double rx1, double ry1,
                               uint8_t *clip, float alpha, bp_blend_mode bm, bp_surface *surf) {
    size_t npx = (size_t)surf->w * (size_t)surf->h;
    if (ld->clip_bytes + npx > BP_BG1_CLIP_MAX) return -1;
    if (!bp_bg1_hueco(ld)) return -1;
    bp_bg1_patron *pj = NULL;
    int y0 = 0, y1 = 0;
    int r = bp_bg1_patron_preparar(doc, arena, pat_stm, page_ctm, fill_ctm, rx0, ry0, rx1, ry1,
                                   clip, alpha, bm, surf, &pj, &y0, &y1);
    if (r <= 0) return r;
#if defined(KRIPTA_B2)
    bp_b2_patron_periodo(pj, bp_b2_conv8);
#endif
    bp_bg1_item *it = &ld->it[ld->n];
    memset(it, 0, sizeof(*it));
    it->tipo = 2;
    it->pj = pj;
    it->clip = clip;
    it->y0 = y0;
    it->y1 = y1;
    ld->n++;
    ld->clip_bytes += npx;
    return 1;
}
#endif

#endif /* BP_BG1_INC */
