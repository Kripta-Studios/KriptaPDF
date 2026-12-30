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
bool bp_c1_abrir(bp_c1_lote *l, const void *dueno, uint8_t *mask, const int caja[4], const double pagina[4],
                 const double entera[4], bp_surface *surf, int num_threads);
/* Abierto y de este dueño y máscara; sin dueño, abierto sobre esa máscara (mask NULL: sobre cualquiera). */
bool bp_c1_abierto(const bp_c1_lote *l, const void *dueno, const uint8_t *mask);
/* La máscara con la que se ha abierto l solo tiene vivas, en la superficie entera, las columnas [de[0], de[1]) (vacío: no se sabe).
 * Siempre true. */
bool bp_c1_mascara_de(bp_c1_lote *l, const int de[2]);
/* Antes de meter un relleno: en la superficie entera, los recortes que lleva dejan vivas las columnas [x0, x1) de cada fila. Uno que
 * no llegue hasta ahí no la tapa allí, y aquí tampoco, aunque tape todo lo que se ve. Sin esto, o sin saber la máscara, se decide con
 * lo que se ve. */
void bp_c1_vivo(bp_c1_lote *l, double x0, double x1);
/* Guardan la operación; false: no se puede diferir (quien llama vacía el lote y sigue con K0). */
bool bp_c1_meter_recorte(bp_c1_lote *l, bp_path *path, bp_mat ctm, bool even_odd);
/* ¿Entra el relleno de path en un lote de w x h? 1, sí; 0, no pinta nada y el lote sigue; -1, no: lo pinta K0 y el lote se cierra. */
int bp_c1_admite(const bp_path *path, bp_mat ctm, int w, int h, const double entera[4], int nt);
bool bp_c1_meter_ruta(bp_c1_lote *l, const bp_path *path, bp_mat ctm, bool even_odd,
                      float r, float g, float b, float a, bp_blend_mode bm);
float *bp_c1_rects_reservar(bp_c1_lote *l, int n);
bool bp_c1_meter_rects(bp_c1_lote *l, int n, float r, float g, float b, float a);
/* ¿Ha recibido ya algún recorte desde que se abrió? */
bool bp_c1_recortado(const bp_c1_lote *l);
uint32_t bp_c1_numero(const bp_c1_lote *l); /* distinto en cada apertura; nunca 0 */
/* Cuántos recortes hay guardados si no se ha ejecutado nada desde que se abrió y solo hay, detrás de todos, unos pocos rellenos; si
 * no, 0. */
int bp_c1_sueltos(const bp_c1_lote *l);
/* A l le faltan n rellenos que no se ven o ya están pintados: cuentan para bp_c1_sueltos, con lo que ocuparían (bp_c1_arena_de, de un
 * trayecto o de unos rectángulos). */
void bp_c1_faltan(bp_c1_lote *l, int n, size_t arena);
size_t bp_c1_arena_de(const bp_path *path, int cajas);
bool bp_c1_fuera(const double entera[4], const double c[4]);
bool bp_c1_misma_regla(const bp_path *path, bp_mat ctm);
void bp_c1_otro_recorte(bp_c1_lote *l);
bool bp_c1_con_rellenos(const bp_c1_lote *l);
/* Cierra un lote así sin ejecutarlo: la máscara se queda como al abrirlo. */
void bp_c1_soltar(bp_c1_lote *l);
/* La máscara con la que se ha abierto l es una entera a 255 a la que solo le falta el recorte que se acaba de meter o, si está HECHA,
 * ya lo lleva: entonces no se repite, y si llega un relleno, que necesita su cobertura, se deshace. Deja dicho en e cómo queda. */
void bp_c1_sobre_fija(bp_c1_lote *l, bp_c1_fija *e);
/* Pinta con K0, dentro de mask, los rellenos del lote que se acaba de soltar. */
void bp_c1_rellenar(bp_c1_lote *l, const uint8_t *mask, bp_surface *surf);
/* ¿Llevan los rellenos la cobertura de un recorte con path? primero: abre el lote. Si no, va por píxeles enteros. */
bool bp_c1_lleva_cobertura(const bp_path *path, bp_mat ctm, bool primero);
/* Ejecuta todo lo guardado, materializa los rellenos pendientes y cierra el lote. */
void bp_c1_vaciar(bp_c1_lote *l);

/* Un lote guardado, que no pinta nada por su cuenta (kripta_recortes_lote_guardado.inc): se llena con bp_c1_meter_*, sin máscara ni
 * superficie, y se pinta más tarde por franjas de KRIPTA_C1_FILAS filas, o sus rellenos pasan a otro lote. */
bp_c1_lote *bp_c1_guardar(int w, int h, int num_threads);
size_t bp_c1_guardado_bytes(int puntos, int trayectos, int cajas); /* lo que ocupa a lo sumo una operación más */
void bp_c1_guardado_liberar(bp_c1_lote *l);
/* Antes de pintar: preparar (da cuántas operaciones tiene) y las aristas de cada una, en cualquier orden e hilo. */
int bp_c1_guardado_preparar(bp_c1_lote *l);
void bp_c1_guardado_aristas(bp_c1_lote *l, int k);
int bp_c1_guardado_ancho(const bp_c1_lote *l); /* después de las aristas: lo que pide a la memoria de un hilo */
bool bp_c1_guardado_blanco(const bp_c1_lote *l);
typedef struct bp_c1_hilo bp_c1_hilo;
bp_c1_hilo *bp_c1_hilo_crear(int ancho, int w);
void bp_c1_hilo_liberar(bp_c1_hilo *m);
/* Las filas [Y0, Y1), una franja, sobre rgba y desde la máscara clip (NULL: todo vivo), los dos con las coordenadas de la página;
 * nada vivo queda fuera de caja después de los recortes. */
void bp_c1_guardado_filas(const bp_c1_lote *g, bp_c1_hilo *m, const uint8_t *clip, float *rgba, const int caja[4], int Y0, int Y1);
/* Cuántas operaciones lleva, y dejarlo en las n primeras, sin preparar. */
int bp_c1_guardado_n(const bp_c1_lote *l);
void bp_c1_guardado_dejar(bp_c1_lote *l, int n);
/* Los rellenos de g, sin preparar, al lote l; si no está abierto o no caben, a surf con la máscara mask. */
void bp_c1_guardado_pasar(const bp_c1_lote *g, bp_c1_lote *l, const uint8_t *mask, bp_surface *surf, int num_threads);

#endif /* KRIPTA_C1_H */
