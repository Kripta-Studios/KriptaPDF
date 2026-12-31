/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del fondo de las franjas del lienzo diferido (Kripta Studios; src/dibujo/kripta_lienzo_franjas.inc, bp_ld_tramo_fondo). Solo se pone en las
 * columnas con algo y en las 3 de cada lado, que comp4_px mira sin pintarlas. Lo que se leía sin escribir solo cambiaba el dibujo donde sus
 * dos cuentas no dan los mismos bits, así que con eso solo falla con MSan; sin él, comprueba que la página y las ventanas de 1 a 8 píxeles
 * de ancho salen igual con cualquier número de hilos. */
#include "prueba.h"

enum { LADO = 600, PAGINAS = 3 };

static void ventana(bp_doc *d, int pagina, int x0, int w, int hilos, uint8_t *px) {
    bp_render_opts o;
    memset(&o, 0, sizeof(o));
    o.num_threads = hilos;
    o.use_viewport = 1;
    o.vx0 = (double)x0 / LADO;
    o.vx1 = (double)(x0 + w) / LADO;
    o.vy0 = 0.0;
    o.vy1 = 1.0;
    memset(px, hilos, (size_t)w * LADO * 4u); /* lo que no se escriba, que se vea */
    COMPROBAR(bp_render_page(d, pagina, w, LADO, &o, px) == 0, "página %d, ventana de %d", pagina + 1, w);
}

int main(void) {
    static const char *const pagina[PAGINAS] = {
        /* con alfa, en columnas sueltas y junto a los dos bordes */
        "/A gs .2 .4 .9 rg 0 40 m 7 300 l 0 560 l h f 600 40 m 592 300 l 600 560 l h f 40.3 50 m 51.7 300 l 41 540 l h f"
        " 54.2 50 m 66 280 l 55 540 l h f 1 0 0 rg 300 90 m 420 310 l 330 520 l h f .8 .5 0 RG 3 w 200 60 m 231 540 l S",
        /* rellenos con alfa que se salen de su recorte */
        ".5 g 0 0 600 600 re f q 130.2 110.3 308.5 306.7 re W n /A gs 1 0 0 rg 20 60 m 590 200 l 30 580 l h f 201.3 235.8 m 524.9 21.8 l S"
        " 0 .6 .2 rg 320 20 m 590 330 l 310 590 l 15 300 l h f Q",
        /* una figura suelta, que la franja pinta directa (bp_ld_franja_directa), y otras con alfa en el borde derecho */
        "0 0 1 rg 60 200 m 200 210 l 130 380 l h f /A gs 1 0 0 rg 597 200 m 602 300 l 596 380 l h f 0 .6 .2 rg 590 220 m 610 300 l 592 390 l h f",
    };
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, 2);
    for (int i = 0; i < PAGINAS; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /ExtGState << /A << /ca .5 >> >> >> >>",
                   LADO, LADO, 4 + 2 * i);
        pdf_contenido(&p, pagina[i]);
    }
    pdf_acabar(&p);
    static uint8_t px[LADO * LADO * 4], otra[LADO * LADO * 4];
    static const int de[] = {0, 39, 45, 52, 210, 317, LADO};
    for (int i = 0; i < PAGINAS; i++) {
        for (int hilos = 1; hilos <= 8; hilos *= 2) { /* abierto cada vez: con la memoria de los hilos por estrenar */
            bp_doc *d = pdf_abrir(&p);
            memset(hilos == 1 ? px : otra, hilos, sizeof(px));
            dibujar(d, i, LADO, LADO, hilos, hilos == 1 ? px : otra);
            bp_close(d);
            COMPROBAR(hilos == 1 || memcmp(px, otra, sizeof(px)) == 0, "página %d distinta con 1 hilo y con %d", i + 1, hilos);
        }
        bp_doc *d = pdf_abrir(&p);
        for (int w = 1; w <= 8; w++) {
            for (size_t k = 0; k < sizeof(de) / sizeof(de[0]); k++) {
                const int x0 = de[k] + w <= LADO ? de[k] : LADO - w;
                ventana(d, i, x0, w, 1, px);
                ventana(d, i, x0, w, 4, otra);
                COMPROBAR(memcmp(px, otra, (size_t)w * LADO * 4u) == 0, "página %d, ventana en %d de %d, distinta con 1 hilo y con 4", i + 1, x0, w);
            }
        }
        bp_close(d);
    }
    pdf_liberar(&p);
    return resultado("fondo_tramos");
}
