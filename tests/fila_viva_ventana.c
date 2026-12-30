/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un relleno que tapa la parte viva de una fila recortada (Kripta Studios; bp_c1_vivo). El lote de recortes olvida entonces lo de debajo, y en
 * los píxeles que el recorte cubre a medias se nota. Una ventana solo ve un trozo de la fila: tiene que decidir como la página entera, donde ese
 * relleno puede no llegar de lado a lado. */
#include "prueba.h"

enum { LADO = 400, VENTANA = 100 };
static uint8_t px[LADO * LADO * 4], v[LADO * LADO * 4];

/* Las ventanas de an x al: cuántos píxeles difieren de los de la página. */
static int distintos(bp_doc *d, int an, int al, int hilos) {
    int n = 0;
    for (int y0 = 0; y0 + al <= LADO; y0 += al) for (int x0 = 0; x0 + an <= LADO; x0 += an) {
        bp_render_opts o = {0};
        o.num_threads = hilos;
        o.use_viewport = 1;
        o.vx0 = (double)x0 / LADO;
        o.vx1 = (double)(x0 + an) / LADO;
        o.vy0 = (double)y0 / LADO;
        o.vy1 = (double)(y0 + al) / LADO;
        COMPROBAR(bp_render_page(d, 0, an, al, &o, v) == 0, "no dibuja la ventana (%d, %d)", x0, y0);
        for (int y = 0; y < al; y++) for (int x = 0; x < an; x++)
            n += memcmp(v + 4 * (y * an + x), px + 4 * ((y0 + y) * LADO + x0 + x), 4) != 0;
    }
    return n;
}

int main(void) {
    /* una caja y, encima, otra que la tapa a lo ancho en una ventana, pero no en la página, donde el recorte va de 80 a 201 */
    static const char *const casos[] = {
        "80.3 90.7 120 200 re W n 70 80 60 30 re f 60 90 160 1 re f",
        "80.3 90.7 120 200 re W n 70 80 60 30 re f* 60 89 160 3 re f",
        "80.3 90.7 120 200 re W n 70 80 60 30 re f* 60 89 160 3 re f*",
        "80.3 90.7 120 200 re W n 1 0 0 rg 70 80 60 30 re f 0 0 1 rg 60 80 75 30 re f",
        "80.3 90.7 120 200 re W n 1 0 0 rg 70 80 60 30 re f 0 0 1 rg 90 80 125 30 re f",
        "80.3 90.7 120 200 re W n 1 0 0 rg 70 80 60 30 re f* 0 0 1 rg 60 80 75 30 re f*",
        "80.3 90.7 120 200 re W n 1 0 0 rg 70 80 60 30 re f* 0 0 1 rg 60 80 m 135 80 l 135 110 l 60 110 l h f",
        "80.3 90.7 120 200 re W n 1 0 0 rg 70 80 60 30 re f 0 0 1 rg 60 80 75 30 re 135 80 80 30 re f",
        "q 80.3 90.7 120 200 re W n Q 80.3 90.7 120 200 re W n 85 60 90 200 re W n 1 0 0 rg 70 80 60 30 re f 0 0 1 rg 60 80 160 30 re f",
        "300 300 m 310 320 l S 80.3 90.7 120 200 re W n 1 0 0 rg 70 80 60 30 re f 0 0 1 rg 60 90 75 1 re f 0 1 0 rg 60 89 160 3 re f",
        /* de varias cajas: solo la fina llega al otro lado del recorte, y en sus filas; la ventana puede no verla */
        "98.286 147.002 36.804 123.578 re W n 78.169 147.002 29.818 74.537 re 98.286 144.077 36.804 1 re f* 0 0 1 rg 79.254 201.666 36.804 2.3 re "
        "98.286 145.949 76.804 135.578 re f",
        "116.024 28.602 112.875 278.021 re W* n 91.325 28.602 111.55 .48 re 116.024 235.42 m 268.9 235.42 l 268.9 525.442 l 116.024 525.442 l h f* "
        "1 0 0 rg 86.838 287.035 152.875 290.021 re f",
        "73.368 124.872 179.653 113.075 re W n 34.807 94.916 69.434 123.018 re 61.257 95.036 222.359 2.3 re f* 0 1 0 rg 61.257 102.639 222.359 76.094 re f"};
    static const int hilos[] = {1, 2, 4, 8};
    for (int k = 0; k < (int)(sizeof(casos) / sizeof(casos[0])); k++) {
        pdf p = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << >> >>", LADO, LADO);
        pdf_contenido(&p, casos[k]);
        pdf_acabar(&p);
        bp_doc *d = pdf_abrir(&p);
        dibujar_igual(d, 0, LADO, px);
        for (int h = 0; h < 4; h++) {
            const int c = distintos(d, VENTANA, LADO, hilos[h]), f = distintos(d, LADO, VENTANA, hilos[h]), t = distintos(d, VENTANA, VENTANA, hilos[h]);
            COMPROBAR(c == 0 && f == 0 && t == 0, "caso %d, %d hilos: %d píxeles distintos por columnas, %d por filas y %d por teselas", k, hilos[h], c, f, t);
        }
        bp_close(d);
        pdf_liberar(&p);
    }
    return resultado("fila_viva_ventana");
}
