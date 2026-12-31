/* SPDX-License-Identifier: AGPL-3.0-only */
/* BG1 (Kripta Studios, 2026-12-18; lista de dibujo LD1, 2026-12-20). Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). Declaraciones comunes del lienzo diferido, que solo existe con alguna
 * de sus dos macros (src/bp_internal.h incluye esta cabecera al final, solo si alguna está definida):
 *   KRIPTA_B1  (Babel): el relleno con patrón de mosaico de la página se prepara al llegar al `f`
 *              y se pinta después, por franjas de filas, en el lienzo diferido.
 *   KRIPTA_GU1 (Guiones): los trazos que V4G aceptaría van al lienzo diferido; cada franja pinta
 *              los suyos con las sumas por fila de K0 precalculadas (sin repetirlas por franja).
 * Lienzo diferido: en la página (profundidad 0), el fondo no se escribe al empezar. Las operaciones que
 * se saben pintar por filas igual que K0 (las dos de arriba, rellenos sólidos, lotes de rectángulos,
 * texto, formularios: kripta_lienzo.inc) se guardan en orden en una lista de dibujo; la primera
 * que no, o el final del contenido, las pinta franja a franja (fondo, operaciones en su orden y, si es el
 * final del contenido, conversión a RGBA8 de esa franja), en el grupo persistente de V4P y con reparto
 * dinámico de franjas. Cada píxel recibe los mismos valores, las mismas composiciones en el mismo orden
 * y la misma conversión que en K0; las franjas solo reparten filas. Cada una tiene KRIPTA_BG1_FILAS filas:
 * con 16, y 1000 px de ancho, son 256 KiB en float RGBA. */
#ifndef KRIPTA_BG1_H
#define KRIPTA_BG1_H

/* Geometría de un trazo de V4G para pintarlo por franjas (bp_rast.c). tipo 0: K0 no pinta nada;
 * 1: recta horizontal o vertical (raster_solid_rect); 2: oblicua sin suavizar; 3: por área exacta (recta_area_pintar), que
 * de aquí solo usa opaca y las filas by0 y by1. Para el tipo 2, snap
 * guarda (xt, xn) tal como K0 los tiene al empezar cada franja que toca el trazo: la primera es la
 * fila by0 y las demás, la primera fila de cada franja (múltiplos de filas). */
typedef struct bp_bg1_geo {
    int tipo;
    int bx0, bx1, by0, by1;
    bool opaca; /* el fondo es opaco y solo se han compuesto trazos normales encima */
    double min_cx, max_cx;
    double xt0, xn0, dxt, dxn, xt_w, xn_w;
    double *snap;
} bp_bg1_geo;

/* Rellena g con las mismas expresiones que raster_aa_segment (banda 0..h) y devuelve cuántos
 * pares (xt, xn) necesita snap (0 si no es oblicua). No toca la superficie. */
int bp_rast_bg1_geo(const bp_surface *surf, const bp_v4_trazo *t, int filas, bp_bg1_geo *g);
/* Las sumas por fila de K0 desde by0, guardando el par al empezar cada franja. */
void bp_rast_bg1_snap(bp_bg1_geo *g, int filas);
/* El trazo, restringido a las filas [Y0, Y1) de la franja que empieza en Y0 (múltiplo de filas). */
void bp_rast_bg1_franja(bp_surface *surf, const bp_v4_trazo *t, const bp_bg1_geo *g, int filas,
                        int Y0, int Y1);

/* Relleno con patrón de mosaico preparado (bp_mesh_pat.c). */
typedef struct bp_bg1_patron bp_bg1_patron;
/* Hace lo mismo que bp_render_tiling_pattern_fill hasta el reparto de filas, sin tocar la
 * superficie. Devuelve 1 y *out si hay que pintar (las filas de la página a las que llega van en
 * y0 e y1), 0 si K0 no pintaría nada (devuelve antes de repartir), -1 sin memoria (el llamador sigue la ruta de K0) o -2 si el
 * patrón no va por el árbol de celdas (bp_patron_general). */
int bp_bg1_patron_preparar(bp_doc *doc, bp_arena *arena, const bp_val *pat_stm, const float color[3],
                           bp_mat page_ctm, bp_mat fill_ctm,
                           double rx0, double ry0, double rx1, double ry1,
                           const uint8_t *clip_mask, float alpha, bp_blend_mode bm,
                           bp_surface *surf, int num_threads, bp_bg1_patron **out, int *y0, int *y1);
/* Las filas [Y0, Y1) del relleno, con el trabajador de K0, sobre surf (la superficie de la página
 * o una vista de su teselo con las mismas coordenadas y medidas). */
void bp_bg1_patron_franja(bp_bg1_patron *pj, bp_surface *surf, int Y0, int Y1);
/* Lo que ocupan las tablas del relleno (kripta_patron_media_area.inc) hasta que se libera. */
size_t bp_bg1_patron_bytes(const bp_bg1_patron *pj);
void bp_bg1_patron_liberar(bp_bg1_patron *pj);
void bp_bg1_patron_recorte(bp_bg1_patron *pj, const uint8_t *clip_mask);
/* B2: prepara el periodo del relleno, si lo tiene; sus trozos se calculan al pintar las franjas. conv8 es la
 * conversión a RGBA8 de la página. */
void bp_b2_patron_periodo(bp_bg1_patron *pj, void (*conv8)(const float *, uint8_t *, size_t));
/* El periodo en RGBA8 (P x Q, con fase px0, py0) si el relleno tapa con él todos los píxeles de las filas [Y0, Y1),
 * sea lo que sea lo de debajo; si no, NULL. */
const uint8_t *bp_b2_patron_opaco(bp_bg1_patron *pj, const bp_surface *surf, int Y0, int Y1,
                                  int *px0, int *py0, int *P, int *Q);

#endif /* KRIPTA_BG1_H */
