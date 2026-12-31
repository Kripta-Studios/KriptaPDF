/* SPDX-License-Identifier: AGPL-3.0-only */
/* V4 (Kripta Studios, 2026-12-18). Obra derivada de Kret-PDF-Engine v0.1.0
 * (no0bie). Declaraciones comunes de las dos piezas de V4, que solo existen con su macro:
 *   KRIPTA_V4P: grupo de hilos persistente (src/sistema/kripta_hilos_grupo.inc, unidad bp_rast.c). Sustituye
 *               el pthread_create/join por llamada de los repartos por filas de K0 sin cambiar
 *               las tareas ni su partición.
 *   KRIPTA_V4G: trazos de una sola recta sin suavizar (Guiones) acumulados en el intérprete y
 *               pintados por franjas de filas en paralelo (src/dibujo/kripta_trazo_guiones_franjas.inc en bp_rast.c,
 *               src/dibujo/kripta_trazos_lote.inc en bp_render.c), con la aritmética de K0 bit a bit.
 * src/bp_internal.h incluye esta cabecera al final, solo si alguna de las dos está definida. */
#ifndef KRIPTA_V4_H
#define KRIPTA_V4_H

/* Ejecuta fn(base + i*tam) para i en [0, n) y vuelve cuando han terminado todas. Con tam == 0
 * todas reciben el mismo puntero (reparto con cola compartida: bp_p_repartir). Si el
 * grupo está ocupado (otra llamada en curso, anidada o de otro hilo) o no se pudo crear, hace
 * exactamente lo de K0: un pthread por tarea 1..n-1 (en línea si falla) y la tarea 0 en el
 * llamador. Las tareas no pueden esperarse entre sí (ninguna de las de K0 lo hace). */
void bp_v4_lanzar(void *(*fn)(void *), void *base, size_t tam, int n);
/* Relleno del lienzo float de página con el color de fondo, por tramos en el grupo. */
void bp_v4_rellenar_fondo(float *rgba, size_t npx, const float bg[4], int num_threads);

/* Un trazo diferido: lo que K0 pasaría a raster_aa_segment(..., 0, surf->h, ...) en la ruta
 * rápida de bp_rast_stroke_path (un subcamino abierto de dos puntos, sin guiones efectivos). */
typedef struct bp_v4_trazo {
    bp_pt p0, p1;
    double half_w;
    int line_cap;
    bool area; /* por área exacta (recta_area_pintar); si no, sin suavizar */
    bool fina; /* de 1 a 2 px: suelta, por raster_aa_segment */
    bool corta; /* desde el anterior ha habido un operador que corta la serie (bp_op_inocuo) */
    float r, g, b, a;
    bp_blend_mode bm;
} bp_v4_trazo;

/* Una serie seguida de rectas paralelas de la misma tinta que se tocan (kripta_trazo_trama.inc): los trazos [desde, hasta),
 * que se pintan juntos y llegan a las filas [y0, y1). */
typedef struct bp_trama {
    int desde, hasta, y0, y1;
    struct bp_trama *sig;
    struct bp_trama_datos *datos;
} bp_trama;
/* El trazo i de una lista; NULL si no es un trazo. */
typedef const bp_v4_trazo *(*bp_trama_leer)(const void *, int);
/* Las series de los n trazos de items, preparadas con hasta hilos hilos. */
bp_trama *bp_tramas_preparar(const bp_surface *s, const void *items, int n, bp_trama_leer leer, int hilos);
void bp_tramas_liberar(bp_trama *g);
/* Cada trozo de memoria de la lista, a soltar(con, trozo, bytes). */
void bp_tramas_soltar(bp_trama *g, void (*soltar)(void *, void *, size_t), void *con);
/* ¿Es t, detrás de n trazos seguidos de una serie que empieza en primero, el siguiente de ella? */
bool bp_trama_sigue(const bp_v4_trazo *primero, int n, const bp_v4_trazo *t);
void bp_trama_pintar(const bp_trama *g, bp_surface *s, int y0, int y1, bool opaca);

/* true si K0 dibujaría este trazo con una única llamada raster_aa_segment(surf, NULL, ...,
 * 0, surf->h, ...) por una rama cuya aritmética V4 reproduce por franjas (recta sin suavizar,
 * remate 0, semiancho >= 1; con máscara de recorte, solo las que van por área). Rellena *t con los mismos valores que
 * calcularía K0. No toca la superficie. */
bool bp_rast_v4_preparar(const bp_path *path, bp_mat ctm, double line_width, int line_cap,
                         const double *dash_arr, int dash_len,
                         float r, float g, float b, float a, bp_blend_mode bm,
                         const uint8_t *clip_mask, const bp_surface *surf, bp_v4_trazo *t);
/* Pinta los n trazos en su orden. Cada píxel recibe las mismas composiciones, en el mismo
 * orden y con los mismos operandos que en K0; las franjas solo reparten filas. */
void bp_rast_v4_pintar(bp_surface *surf, const uint8_t *clip_mask, const bp_v4_trazo *t, int n, int num_threads);
/* Lo mismo, por partes: las series de los n trazos, y sus filas [y0, y1). */
bp_trama *bp_rast_v4_tramas(const bp_surface *surf, const bp_v4_trazo *t, int n, int hilos);
void bp_rast_v4_filas(bp_surface *surf, const uint8_t *clip_mask, const bp_trama *tramas, const bp_v4_trazo *t, int n, int y0,
                      int y1);

/* Las filas [y0, y1) de una serie dentro de un recorte; devuelve la fila en la que se queda: y1, o menos si falta memoria. */
int bp_rast_v4_trama_recortada(bp_surface *surf, const uint8_t *clip_mask, const bp_trama *tr, int y0, int y1);

#endif /* KRIPTA_V4_H */
