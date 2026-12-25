/* SPDX-License-Identifier: AGPL-3.0-only */
/* C1 (Kripta Studios, 2026-12-19): lote diferido de recortes y rellenos
 * sólidos sobre la máscara de recorte de la página, solo con KRIPTA_C1 (kripta_profile.h).
 *
 * El lote se abre con el primer recorte (W n, W* n) de la página. Mientras está abierto, los recortes y
 * los rellenos sólidos (re f, f, F, f*) de la página se guardan en orden y se ejecutan por franjas de
 * filas con el barrido de 4 subfilas de K0. El recorte que corta cada horizontal en un solo tramo (los
 * convexos, por ejemplo) deja en cada subfila un tramo vivo con extremos fraccionarios: un píxel a medio
 * cubrir recibe cada relleno en proporción a su área viva, y el último relleno opaco que cubre toda la
 * parte viva de una fila queda pendiente hasta que un recorte quita área (que recibe ese color) o se
 * cierra el lote. También se conserva esa cobertura en otros contornos si la intersección sigue teniendo un solo
 * tramo por subfila. Con varios tramos visibles o varias subrutas la fila pasa a píxeles enteros
 * (kripta_recortes_varios.inc).
 * q no cierra el lote (el estado nuevo comparte la máscara: sus rellenos siguen en él) y Q
 * solo si quita el estado dueño de la máscara. Cualquier otro operador cierra el lote antes de
 * ejecutarse; al cerrarlo la máscara queda binaria (viva con área >= 0,5, como la de K0). Definición en
 * kripta_recortes_lote_franjas.inc (bp_rast.c); enganches en bp_render.c. */
#ifndef KRIPTA_C1_H
#define KRIPTA_C1_H

typedef struct bp_c1_lote bp_c1_lote;

bp_c1_lote *bp_c1_lote_crear(void);
void bp_c1_lote_destruir(bp_c1_lote *l);
/* Abre el lote sobre la máscara (ya propia y ya recortada por K0) del estado gráfico `dueno`. caja [x0, y0, x1, y1):
 * fuera de ella la máscara es 0 (NULL: no se sabe). pagina: la caja de la página, que en una tesela se sale de surf (vacía:
 * no se sabe). */
bool bp_c1_abrir(bp_c1_lote *l, const void *dueno, uint8_t *mask, const int caja[4], const double pagina[4], bp_surface *surf,
                 int num_threads);
/* Abierto y de este dueño y máscara; sin dueño, abierto sobre esa máscara (mask NULL: sobre cualquiera). */
bool bp_c1_abierto(const bp_c1_lote *l, const void *dueno, const uint8_t *mask);
/* Guardan la operación; false: no se puede diferir (quien llama vacía el lote y sigue con K0). */
bool bp_c1_meter_recorte(bp_c1_lote *l, bp_path *path, bp_mat ctm, bool even_odd);
bool bp_c1_meter_ruta(bp_c1_lote *l, const bp_path *path, bp_mat ctm, bool even_odd,
                      float r, float g, float b, float a, bp_blend_mode bm);
float *bp_c1_rects_reservar(bp_c1_lote *l, int n);
bool bp_c1_meter_rects(bp_c1_lote *l, int n, float r, float g, float b, float a);
/* ¿Ha recibido ya algún recorte desde que se abrió? */
bool bp_c1_recortado(const bp_c1_lote *l);
/* Cuántos recortes hay guardados si no se ha ejecutado nada desde que se abrió y solo hay, detrás de todos, unos pocos rellenos; si
 * no, 0. */
int bp_c1_sueltos(const bp_c1_lote *l);
/* Cierra un lote así sin ejecutarlo: la máscara se queda como al abrirlo. */
void bp_c1_soltar(bp_c1_lote *l);
/* Pinta con K0, dentro de mask, los rellenos del lote que se acaba de soltar. */
void bp_c1_rellenar(bp_c1_lote *l, const uint8_t *mask, bp_surface *surf);
/* ¿Llevan los rellenos la cobertura de un recorte con path? primero: abre el lote. Si no, va por píxeles enteros. */
bool bp_c1_lleva_cobertura(const bp_path *path, bp_mat ctm, bool primero);
/* Ejecuta todo lo guardado, materializa los rellenos pendientes y cierra el lote. */
void bp_c1_vaciar(bp_c1_lote *l);

#endif /* KRIPTA_C1_H */
