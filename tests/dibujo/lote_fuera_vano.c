/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de un relleno que sale por los lados de lo que deja vivo su recorte, en un lote guardado en el lienzo diferido (Kripta Studios;
 * src/dibujo/kripta_recortes_lote_franjas.inc, c1_fila_ruta). La máscara de esas filas solo se escribe en la caja del recorte: el relleno no puede
 * mirarla fuera. Lo que se leía allí no cambiaba el dibujo, así que con eso solo falla con MSan; sin él, comprueba que sale igual con
 * cualquier número de hilos y que fuera del recorte queda el fondo. */
#include "prueba.h"

enum { LADO = 600, PAGINAS = 3 };

int main(void) {
    /* un fondo, un recorte recto, y dentro rellenos más anchos que él con un trazo en medio */
    static const char *const pagina[PAGINAS] = {
        ".5 g 0 0 600 600 re f* 130.2 110.3 308.5 206.7 re W n 1 g 0 0 m 600 0 l 600 600 l 0 600 l h f* 201.3 235.8 m 524.9 21.8 l S"
        " .25 .5 .75 rg -40 216 800 228 re f",
        ".5 g 0 0 600 600 re f q 130.2 110.3 308.5 306.7 re W n .2 .4 .9 rg 40 250 m 590 200 l 580 330 l 50 390 l h f Q",
        ".5 g 0 0 600 600 re f 130.2 110.3 308.5 306.7 re W n 160.7 90.1 200.4 350.2 re W n .5 0 .6 rg"
        " 300 30 m 590 60 580 560 300 580 c 20 560 10 50 300 30 c h f 201.3 235.8 m 524.9 21.8 l S .8 .5 0 rg -40 216 800 100 re f",
    };
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, 2);
    for (int i = 0; i < PAGINAS; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << >> >>",
                   LADO, LADO, 4 + 2 * i);
        pdf_contenido(&p, pagina[i]);
    }
    pdf_acabar(&p);
    static uint8_t px[LADO * LADO * 4], otra[LADO * LADO * 4];
    static const uint8_t fondo[3] = {128, 128, 128};
    for (int i = 0; i < PAGINAS; i++) {
        for (int hilos = 1; hilos <= 8; hilos *= 2) { /* abierto cada vez: con la memoria de los hilos por estrenar */
            bp_doc *d = pdf_abrir(&p);
            memset(hilos == 1 ? px : otra, hilos, sizeof(px)); /* lo que no se escriba, que se vea */
            dibujar(d, i, LADO, LADO, hilos, hilos == 1 ? px : otra);
            bp_close(d);
            COMPROBAR(hilos == 1 || memcmp(px, otra, sizeof(px)) == 0, "página %d distinta con 1 hilo y con %d", i + 1, hilos);
        }
        comprobar_punto(px, LADO, i, 100, 290, fondo, 1);
        comprobar_punto(px, LADO, i, 500, 290, fondo, 1);
    }
    pdf_liberar(&p);
    return resultado("lote_fuera_vano");
}
