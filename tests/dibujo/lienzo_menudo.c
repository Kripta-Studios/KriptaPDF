/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del lienzo diferido que se vuelve a abrir y se llena de figuras menudas (Kripta Studios; src/dibujo/kripta_lienzo.inc,
 * bp_ld_harto): en un plano de miles de trazos cortos, guardarlos cuesta más que pintarlos, y la lista se pinta y no se sigue
 * llenando. Con texto, con figuras grandes o con un recorte por figura sí compensa, y se vacía lo mismo que antes. En todos los
 * casos, los mismos bytes con cualquier número de hilos, y los mismos que sin haber vaciado nunca la lista. */
#include <math.h>
#include "prueba.h"

extern unsigned bp_ld_vaciados; /* kripta_lienzo.inc */

enum { ANCHO = 1200, ALTO = 1000, FIGURAS = 6000 };
typedef struct caso { const char *nombre; bool menudo; } caso;
static const caso casos[] = {
    {"trazos cortos", true},  {"cuadros pequeños", true}, {"píxeles", true},     {"trazos cortos, un recorte cada uno", false},
    {"trazos largos", false}, {"muchos puntos", false},   {"cuñas altas y estrechas", false},
    {"cortos y uno grande de cada cuatro", false}, {"texto", false},
};
enum { CASOS = sizeof(casos) / sizeof(casos[0]) };

static void figuras(texto *t, int caso) {
    poner(t, "q 0 40 %d %d re W n .5 w 1 J 1 j\n", ANCHO, ALTO - 60);
    for (int i = 0; i < FIGURAS; i++) {
        const double x = 10 + 11.7 * (i % 100) + .013 * (i % 7), y = 60 + 14.3 * (i / 100);
        poner(t, "0 .%d .%d %s ", 1 + i % 9, 1 + i % 7, caso == 1 || caso == 2 || caso == 6 || caso == 8 ? "rg" : "RG");
        switch (caso) {
        case 0: poner(t, "%.3f %.3f m %.3f %.3f l %.3f %.3f l S\n", x, y, x + 4, y + 3, x + 7, y); break;
        case 1: poner(t, "%.3f %.3f m %.3f %.3f l %.3f %.3f l h f\n", x, y, x + 6, y + 1, x + 3, y + 7); break;
        case 2: poner(t, "%.3f %.3f m %.3f %.3f l %.3f %.3f l h f\n", floor(x) + .2, floor(y) + .2, floor(x) + .8, floor(y) + .3, floor(x) + .5, floor(y) + .8); break;
        case 3: poner(t, "q %.3f %.3f 5.3 4.7 re W n %.3f %.3f m %.3f %.3f l %.3f %.3f l S Q\n", x, y, x, y, x + 4, y + 3, x + 7, y); break;
        case 4: poner(t, "%.3f %.3f m %.3f %.3f l %.3f %.3f l S\n", x, y, x / 2 + 300, y + 13, 1100 - x / 3, y); break;
        case 5:
            poner(t, "%.3f %.3f m ", x, y);
            for (int k = 1; k < 12; k++) poner(t, "%.3f %.3f l ", x + .8 * k, y + (k % 2 ? 5 : 0));
            poner(t, "S\n");
            break;
        case 6: poner(t, "%.3f 60 m %.3f 60 l %.3f 900 l h f\n", 10 + .19 * i, 13 + .19 * i, 11 + .19 * i); break;
        case 7:
            if (i % 4 == 3) poner(t, "%.3f %.3f m %.3f %.3f l %.3f %.3f l S\n", x, y, x / 2 + 300, y + 60, 1100 - x / 3, y);
            else poner(t, "%.3f %.3f m %.3f %.3f l %.3f %.3f l S\n", x, y, x + 4, y + 3, x + 7, y);
            break;
        default: poner(t, "BT /T 8 Tf %.3f %.3f Td (g%dB) Tj ET\n", x, y, i % 10);
        }
    }
    poner(t, "Q\n");
}

int main(void) {
    /* lo que vacía la lista: un texto que además recorta, lejos de las figuras */
    static const char aparte[] = "q BT /T 9 Tf 4 Tr 10 6 Td (aparte) Tj ET Q\n";
    pdf p = {0};
    pdf_arbol(&p, 2 * CASOS, 3, 2);
    for (int k = 0; k < 2 * CASOS; k++) {
        texto t = {0};
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /Font << /T %d 0 R >> >>", ANCHO, ALTO, 4 + 2 * k, 3 + 4 * CASOS);
        if (k % 2 == 0) poner(&t, "%s", aparte);
        figuras(&t, k / 2);
        if (k % 2 == 1) poner(&t, "%s", aparte);
        pdf_contenido(&p, t.b);
        free(t.b);
    }
    pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    pdf_acabar(&p);
    const size_t n = (size_t)ANCHO * ALTO * 4;
    uint8_t *una = malloc(n), *otra = malloc(n);
    COMPROBAR(una && otra, "sin memoria");
    bp_doc *d = pdf_abrir(&p);
    for (int k = 0; k < CASOS && una && otra; k++) {
        static const int hilos[] = {1, 2, 4, 8};
        unsigned v[4];
        for (int h = 0; h < 4; h++) {
            for (int q = 0; q < 2; q++) { /* con ese texto delante y detrás */
                const unsigned antes = bp_ld_vaciados;
                dibujar(d, 2 * k + q, ANCHO, ALTO, hilos[h], h || q ? otra : una);
                if (!q) v[h] = bp_ld_vaciados - antes;
                COMPROBAR(memcmp(una, h || q ? otra : una, n) == 0, "%s, %d hilos, el texto aparte %s: distinta", casos[k].nombre, hilos[h], q ? "detrás" : "delante");
            }
        }
        COMPROBAR(v[1] == v[2] && v[2] == v[3], "%s: la lista se vacía %u, %u y %u veces con 2, 4 y 8 hilos", casos[k].nombre, v[1], v[2], v[3]);
        COMPROBAR(casos[k].menudo == (v[2] > 1), "%s: la lista se vacía %u veces", casos[k].nombre, v[2]);
        if (getenv("KRIPTA_VER")) printf("%s: %u %u %u %u\n", casos[k].nombre, v[0], v[1], v[2], v[3]);
    }
    bp_close(d);
    free(una);
    free(otra);
    pdf_liberar(&p);
    return resultado("lienzo_menudo");
}
