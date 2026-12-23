/* SPDX-License-Identifier: AGPL-3.0-only */
/* Curvas de una celda de patrón grande (Kripta Studios; ISO 32000-1, 8.7.3): un círculo y un aro en una celda del tamaño de
 * la página, de 1000 px, salen como dibujados directamente. Aplanados sin mirar la escala, se ven los lados del polígono. */
#include "prueba.h"

enum { LADO = 1000, NIVELES = 8 }; /* diferencia que ya no es del redondeo de los bordes */

#define CIRCULO "0 0 1 rg 50 5 m 74.8528 5 95 25.1472 95 50 c 95 74.8528 74.8528 95 50 95 c" \
    " 25.1472 95 5 74.8528 5 50 c 5 25.1472 25.1472 5 50 5 c f "
/* un aro, con el círculo de dentro al revés */
#define ARO "1 0 0 rg 50 20 m 66.5685 20 80 33.4315 80 50 c 80 66.5685 66.5685 80 50 80 c" \
    " 33.4315 80 20 66.5685 20 50 c 20 33.4315 33.4315 20 50 20 c h 50 30 m 38.9543 30 30 38.9543 30 50 c" \
    " 30 61.0457 38.9543 70 50 70 c 61.0457 70 70 61.0457 70 50 c 70 38.9543 61.0457 30 50 30 c f"
#define CELDA "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 100 100] /XStep 100 /YStep 100 /Resources << >>"

static uint8_t px[4][LADO * LADO * 4];

int main(void) {
    static const char *const dibujo[2] = {CIRCULO, CIRCULO ARO};
    static const int limite[2] = {1000, 3500}; /* con los polígonos de la lectura, 2472 y 5792 */
    pdf p = {0};
    pdf_arbol(&p, 4, 3, 1);
    for (int i = 0; i < 4; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R"
                       " /Resources << /Pattern << /P %d 0 R >> >> >>", 7 + i, 11 + i / 2);
    }
    for (int i = 0; i < 2; i++) {
        pdf_contenido(&p, "/Pattern cs /P scn 0 0 100 100 re f");
        pdf_contenido(&p, dibujo[i]);
    }
    for (int i = 0; i < 2; i++) pdf_flujo(&p, dibujo[i], strlen(dibujo[i]), CELDA);
    pdf_acabar(&p);

    bp_doc *doc = pdf_abrir(&p);
    for (int i = 0; i < 4; i++) dibujar_igual(doc, i, LADO, px[i]);
    for (int i = 0; i < 2; i++) {
        int distintos = 0, maximo = 0;
        for (size_t k = 0; k < sizeof(px[0]); k += 4) {
            int d = 0;
            for (int e = 0; e < 3; e++) {
                const int q = abs(px[2 * i][k + e] - px[2 * i + 1][k + e]);
                if (q > d) d = q;
            }
            distintos += d > NIVELES;
            if (d > maximo) maximo = d;
        }
        COMPROBAR(distintos <= limite[i], "%s: %d píxeles distintos, hasta %d niveles", i ? "con aro" : "círculo", distintos, maximo);
    }
    bp_close(doc);
    pdf_liberar(&p);
    return resultado("patron_curvas");
}
