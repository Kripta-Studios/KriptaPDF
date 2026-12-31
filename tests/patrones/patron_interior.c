/* SPDX-License-Identifier: AGPL-3.0-only */
/* En la parte firme del recorte, el mosaico se puede guardar con su propia máscara.
 * A un hilo se pinta al momento, y con varios el lienzo no tiene que hacer el borde. */
#include "kripta_profile.h"
#define _POSIX_C_SOURCE 200809L
#include "bp_internal.h"
#include "prueba.h"

static int filas;
static void contar_borde(const bp_ld_borde *b, uint8_t *m, int y0, int y1) {
    __atomic_add_fetch(&filas, y1 - y0, __ATOMIC_RELAXED);
    bp_ld_borde_filas(b, m, y0, y1);
}
#define bp_ld_borde_filas contar_borde
#include "contenido/bp_render.c"
#undef bp_ld_borde_filas

int main(void) {
    enum { LADO = 640, ALTO = 80 };
    const char *dibujo[] = {
        "q 13 32 614 580 re W n /P scn 48 59 544 500 re f Q",
        "q 13 32 614 580 re W n 62 70 516 458 re W n /P scn 80 96 461 405 re f Q",
        "q 13 32 614 580 re W n /P scn 4 22 510 500 re f Q",
        "q 13 32 614 580 re W n /P scn 52 49 m 52 499 l 502 49 l h f Q",
        "q 13 32 614 580 re W n /P scn 80 96 461 405 re f 1 .8 0 rg 0 0 51 630 re f Q"
    };
    for (int k = 0; k < (int)(sizeof(dibujo) / sizeof(*dibujo)); k++) {
        pdf p = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R"
                       " /Resources << /Pattern << /P 5 0 R >> >> >>", LADO, LADO);
        texto t = {0};
        poner(&t, "0 .6 .8 rg 0 0 640 640 re f /Pattern cs %s 1 0 0 rg 10 5 22 300 re f", dibujo[k]);
        pdf_flujo(&p, t.b, t.n, "%s", "");
        free(t.b);
        const char celda[] = "/G gs 0 .4 .8 rg 0 0 37 32 re f 1 .2 .3 rg 14 8 19 24 re f";
        pdf_flujo(&p, celda, sizeof(celda) - 1, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1"
                  " /BBox [0 0 37 32] /XStep 37.75 /YStep 32.25 /Resources << /ExtGState << /G << /ca .75 >> >> >>");
        pdf_acabar(&p);
        bp_doc *d = pdf_abrir(&p);
        static uint8_t ref[LADO * LADO * 4], buf[LADO * LADO * 4];
        dibujar(d, 0, LADO, LADO, 1, ref);
        for (int h = 1; h <= 8; h *= 2) {
            filas = 0;
            dibujar(d, 0, LADO, LADO, h, buf);
            COMPROBAR(memcmp(ref, buf, sizeof(buf)) == 0, "caso %d distinto con %d hilos", k, h);
            if (k < 2 && h > 1) COMPROBAR(filas == 0, "caso %d con %d hilos, sobraban %d filas de recorte", k, h, filas);
            for (int y = 0; y < LADO; y += ALTO) {
                bp_render_opts o = {0};
                o.num_threads = h;
                o.use_viewport = 1;
                o.vx1 = 1.0;
                o.vy0 = (double)y / LADO;
                o.vy1 = (double)(y + ALTO) / LADO;
                COMPROBAR(bp_render_page(d, 0, LADO, ALTO, &o, buf) == 0 &&
                              memcmp(buf, ref + y * LADO * 4, ALTO * LADO * 4) == 0,
                          "caso %d con %d hilos, ventana desde %d", k, h, y);
            }
        }
        bp_close(d);
        pdf_liberar(&p);
    }
    return resultado("patron_interior");
}
