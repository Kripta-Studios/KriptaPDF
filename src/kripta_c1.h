/* SPDX-License-Identifier: AGPL-3.0-only */
/* C1 (Kripta Studios, 2026-12-19; cebolla_c1/RESULTADO.md): lote diferido de recortes y rellenos
 * sólidos sobre la máscara de recorte de la página, solo con -DKRIPTA_C1 (lo fija kripta_profile.h).
 *
 * Mientras el lote está abierto, los recortes (W n, W* n) y los rellenos sólidos (re f, f, F, f*) de
 * la página se guardan en orden y se ejecutan por franjas de filas: cada fila repite, en el mismo
 * orden y con la aritmética de K0, el barrido de 4 subfilas del recorte y del relleno, pero el
 * recorte solo toca los tramos que cambian (vanos por fila, no la página entera) y el último relleno
 * opaco que cubre toda la parte viva de una fila queda pendiente hasta que un recorte mata píxeles o
 * se cierra el lote (K0 sobrescribiría el mismo valor). Cualquier otro operador cierra el lote antes
 * de ejecutarse. Definición en kripta_c1_rast.inc (bp_rast.c); enganches en bp_render.c. */
#ifndef KRIPTA_C1_H
#define KRIPTA_C1_H

typedef struct bp_c1_lote bp_c1_lote;

bp_c1_lote *bp_c1_lote_crear(void);
void bp_c1_lote_destruir(bp_c1_lote *l);
/* Abre el lote sobre la máscara (ya propia y ya recortada por K0) del estado gráfico `dueno`. */
bool bp_c1_abrir(bp_c1_lote *l, const void *dueno, uint8_t *mask, bp_surface *surf, int num_threads);
/* Abierto y de este dueño (dueno NULL: abierto, de cualquiera). */
bool bp_c1_abierto(const bp_c1_lote *l, const void *dueno, const uint8_t *mask);
/* Guardan la operación; false: no se puede diferir (quien llama vacía el lote y sigue con K0). */
bool bp_c1_meter_recorte(bp_c1_lote *l, const bp_path *path, bp_mat ctm, bool even_odd);
bool bp_c1_meter_ruta(bp_c1_lote *l, const bp_path *path, bp_mat ctm, bool even_odd,
                      float r, float g, float b, float a, bp_blend_mode bm);
float *bp_c1_rects_reservar(bp_c1_lote *l, int n);
bool bp_c1_meter_rects(bp_c1_lote *l, int n, float r, float g, float b, float a);
/* Ejecuta todo lo guardado, materializa los rellenos pendientes y cierra el lote. */
void bp_c1_vaciar(bp_c1_lote *l);

#endif /* KRIPTA_C1_H */
