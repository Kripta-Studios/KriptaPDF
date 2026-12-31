/* SPDX-License-Identifier: AGPL-3.0-only */
/* Rellenos que van directos a la salida de 8 bits (Kripta Studios, 2026-12-26). src/dibujo/bp_rast.c lo incluye antes de
 * kripta_relleno_letras.inc, cuyo alt_componer8 los compone; quien los pide es bp_ld_franja_directa (kripta_lienzo_franjas.inc).
 *
 * Donde un relleno es lo único que cae sobre un fondo liso, cada píxel se compone una sola vez: no hace falta la superficie en float,
 * que son 16 bytes por píxel que rellenar, leer y convertir. La salida tiene ya el fondo; aquí se escribe lo de dentro, que es siempre
 * el mismo color, y en los bordes se hacen las cuentas de siempre sobre el fondo, y la conversión de bp_conv_worker, con los mismos bits. */
#include "imagen/kripta_conversion_8bits.inc"

typedef struct relleno_directo {
    uint8_t *salida;   /* donde va el primer píxel de la superficie del relleno, que puede ser la de un formulario dentro de la página */
    size_t paso;       /* píxeles por fila de la salida */
    float fondo[16];   /* cuatro píxeles */
    uint8_t tinta[16]; /* cuatro píxeles cubiertos del todo */
    int x0, x1;        /* las columnas a las que llega el relleno */
} relleno_directo;

static inline __attribute__((always_inline)) void directo_px(uint8_t *d, const float *px, size_t n) {
    for (size_t i = 4u * bp_conv_bloques(px, d, n); i < 4u * n; i++) d[i] = bp_canal8(px[i]);
}

/* Las filas [y0, y1) de t en su superficie, con el fondo, para lo que se pinta por otro camino; y de ahí a la salida. */
static void directo_fondo(const scanline_fill_task *t, int y0, int y1) {
    const relleno_directo *v = t->directo;
    for (int y = y0; y < y1; y++) {
        float *px = t->surf->rgba + ((size_t)y * (size_t)t->w + (size_t)v->x0) * 4u;
        for (int x = v->x0; x < v->x1; x++, px += 4) memcpy(px, v->fondo, 4 * sizeof(*px));
    }
}
static void directo_salida(const scanline_fill_task *t, int y0, int y1) {
    const relleno_directo *v = t->directo;
    for (int y = y0; y < y1; y++) {
        directo_px(v->salida + ((size_t)y * v->paso + (size_t)v->x0) * 4u, t->surf->rgba + ((size_t)y * (size_t)t->w + (size_t)v->x0) * 4u,
                   (size_t)(v->x1 - v->x0));
    }
}
