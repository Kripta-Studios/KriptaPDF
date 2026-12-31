/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un relleno de muchos puntos que tapa lo que se ve del recorte: la ventana mira si también lo tapa en la página (bp_c1_vivo, c1_ruta_llega).
 * Con cientos de ellos, uno encima de otro, esa pregunta no puede costar decenas de veces la página entera, que no la hace. */
#include "prueba.h"
#include <time.h>

enum { LADO = 1000, ANCHO = LADO / 2, PUNTOS = 250, RELLENOS = 600, VECES = 3 };

/* Lo menos que cuesta de VECES, en segundos de CPU y con un hilo, la mitad izquierda de la página, o la página si !media. */
static double coste(const pdf *p, bool media, uint8_t *px) {
    double menos = 1e9;
    for (int i = 0; i < VECES; i++) {
        bp_doc *d = pdf_abrir(p);
        bp_render_opts o = {0};
        o.num_threads = 1;
        if (media) {
            o.use_viewport = 1;
            o.vx1 = 0.5;
            o.vy1 = 1.0;
        }
        const clock_t t = clock();
        COMPROBAR(bp_render_page(d, 0, media ? ANCHO : LADO, LADO, &o, px) == 0, "no se dibuja");
        const double e = (double)(clock() - t) / CLOCKS_PER_SEC;
        if (e < menos) menos = e;
        bp_close(d);
    }
    return menos;
}

int main(void) {
    char *c = (char *)malloc((size_t)RELLENOS * (PUNTOS + 8) * 24u);
    if (!c) return 1;
    size_t n = (size_t)sprintf(c, "20.3 20.7 350.3 350.6 re W n ");
    /* el recorte y el borde izquierdo del relleno se ven en la ventana; el dentado de la derecha, no */
    for (int k = 0; k < RELLENOS; k++) {
        n += (size_t)sprintf(c + n, ".%d g -20 -20 m ", k % 9 + 1);
        for (int i = 0; i < PUNTOS - 2; i++) n += (size_t)sprintf(c + n, "%d %.2f l ", 420 + i % 2 * 5, -20 + 440.0 * i / (PUNTOS - 3));
        n += (size_t)sprintf(c + n, "-20 420 l h f ");
    }
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] /Contents 4 0 R /Resources << >> >>");
    pdf_contenido(&p, c);
    pdf_acabar(&p);
    uint8_t *px = (uint8_t *)malloc((size_t)LADO * LADO * 4u), *v = (uint8_t *)malloc((size_t)ANCHO * LADO * 4u);
    const double toda = coste(&p, false, px), una = coste(&p, true, v);
    int distintas = 0;
    for (int y = 0; y < LADO; y++) distintas += memcmp(v + (size_t)y * ANCHO * 4u, px + (size_t)y * LADO * 4u, ANCHO * 4u) != 0;
    COMPROBAR(distintas == 0, "%d filas de la ventana no son las de la página", distintas);
    COMPROBAR(una < 14.0 * toda, "media página, %.1f ms, y la página entera, %.1f", una * 1e3, toda * 1e3);
    free(px);
    free(v);
    free(c);
    pdf_liberar(&p);
    return resultado("lote_coste");
}
