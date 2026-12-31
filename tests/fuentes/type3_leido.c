/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los CharProcs que se guardan ya leídos (Kripta Studios; src/fuentes/kripta_fuente_type3.inc). Dos fuentes con las mismas letras: las de
 * una se pueden guardar, y las de la otra llevan detrás un BX EX, que no dibuja nada y obliga a leerlas cada vez. Las páginas de las dos
 * tienen que salir iguales, también en el orden contrario, con más fuentes de las que se preparan a la vez y sin /Widths, cuando el avance
 * es el que dice la letra. Y las dos, iguales que otra que pide las mismas letras a solo dos fuentes, la 0 y la LETRAS, que tienen las matrices de
 * todas: así se ve si se toma una fuente por otra. Sale con 0 si todo va bien. */
#include "bp_internal.h"
#include "prueba.h"

enum { LADO = 240, FUENTES = 20, PAGINAS = 3, CLASES = 2, MODOS = CLASES + 1 };
/* Cada una, tras su d0 o d1. */
static const char *const letra[] = {
    "700 0 0 0 1000 1000 d1 0 0 m 600 0 l 300 800 l h f",
    "650 0 0 0 1000 1000 d1 50 0 m 50 500 100 700 300 700 c 500 700 550 500 550 0 c h 150 0 m 450 0 l 300 400 l h f*",
    "600 0 d0 0 0 500 700 re f",
    "720 0 0 0 1000 1000 d1 0 100 m 200 600 600 600 v 600 100 0 100 y f",
    "500 0 d0 60 w 1 J 1 j 50 50 m 400 650 l 400 50 l S",
    "680 0 0 0 1000 1000 d1 q .5 0 0 1 100 0 cm 0 0 800 300 re f Q 0 400 500 200 re B",
    "610 0 0 0 1000 1000 d1 q 0 0 m 600 0 l 300 700 l h W n 0 0 600 350 re f Q 500 500 99 99 re f",
    "590 0 0 0 1000 1000 d1 +10 -.5 m 500.25 0 l 0500 700. l 10 1e2 l 3 4 5 6 100 l f 7 8",
    "640 0 d0 0 0 m 300 0 l 300 0 300 0 300 600 c 0 600 l h f 400 0 100 600 re b*",
    "660 0 d0 .9 .1 .2 rg 0 0 400 700 re f 0 .6 0 RG 60 w 500 100 m 600 700 l S",
    "630 0 d0 q 500 0 0 600 50 50 cm BI /W 2 /H 2 /BPC 1 /IM true ID @0 EI Q 600 0 60 300 re f",
};
enum { LETRAS = (int)(sizeof(letra) / sizeof(letra[0])) };

int main(void) {
    enum { PAG = 3, CONT = PAG + PAGINAS * MODOS, FU = CONT + PAGINAS * MODOS, LE = FU + FUENTES * CLASES };
    pdf p = {0};
    texto c = {0};
    pdf_arbol(&p, PAGINAS * MODOS, PAG, 1);
    for (int i = 0; i < PAGINAS * MODOS; i++) {
        c.n = 0;
        for (int k = 0; k < FUENTES; k++) poner(&c, "/F%d %d 0 R ", k, FU + k + FUENTES * (i % MODOS == 1));
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 240 240] /Contents %d 0 R /Resources << /Font << %s >> >> >>", CONT + i, c.b);
    }
    for (int i = 0; i < PAGINAS * MODOS; i++) { /* cada letra, muchas veces, de una en una y en cadenas */
        const int q = i / MODOS;
        c.n = 0;
        poner(&c, ".1 .3 .8 rg .8 .2 .1 RG BT ");
        for (int k = 0; k < 90; k++) {
            const int f = (k * (q + 1)) % FUENTES, dos = i % MODOS == 2, giro = dos ? f : 0; /* el código A + n de la fuente f es la letra n + f */
            poner(&c, "/F%d %d Tf 1 0 %s 1 %d.%d %d Tm (%c%c) Tj ", dos ? f % 2 * LETRAS : f, 9 + k % 11, k % 3 ? "0" : ".2", 4 + k % 9 * 26, k % 10,
                  6 + k / 9 * 23, 'A' + (k + giro) % LETRAS, 'A' + (k + q + giro) % LETRAS);
            if (k % 2 == 0) poner(&c, "(%c%c) Tj ", 'A' + giro % LETRAS, 'A' + (1 + giro) % LETRAS);
        }
        poner(&c, "ET");
        pdf_contenido(&p, c.b);
    }
    for (int i = 0; i < FUENTES * CLASES; i++) {
        c.n = 0;
        poner(&c, "<< /Type /Font /Subtype /Type3 /FontBBox [0 0 0 0] /FontMatrix [0.00%d 0 0 0.001 0 0] /Encoding << /Differences [65", 1 + i % FUENTES % 2);
        for (int k = 0; k < LETRAS; k++) poner(&c, " /l%d", (k + i % FUENTES) % LETRAS);
        poner(&c, "] >> /CharProcs <<");
        for (int k = 0; k < LETRAS; k++) poner(&c, " /l%d %d 0 R", k, LE + k + LETRAS * (i / FUENTES));
        pdf_objeto(&p, "%s >> >>", c.b);
    }
    for (int i = 0; i < LETRAS * CLASES; i++) {
        c.n = 0;
        poner(&c, "%s%s", letra[i % LETRAS], i < LETRAS ? "" : " BX EX");
        pdf_contenido(&p, c.b);
    }
    pdf_acabar(&p);
    static uint8_t a[LADO * LADO * 4], b[LADO * LADO * 4], blanca[LADO * LADO * 4];
    memset(blanca, 255, sizeof(blanca));
    for (int vez = 0; vez < 2; vez++) {
        bp_doc *d = pdf_abrir(&p);
        for (int k = 0; k < 2 * PAGINAS; k++) {
            const int q = vez ? PAGINAS - 1 - k % PAGINAS : k % PAGINAS;
            dibujar(d, MODOS * q, LADO, LADO, 1 + 3 * vez, a);
            COMPROBAR(memcmp(a, blanca, sizeof(a)) != 0, "la página %d sale en blanco", q);
            for (int m = 1; m < MODOS; m++) {
                dibujar(d, MODOS * q + m, LADO, LADO, 1 + 3 * vez, b);
                COMPROBAR(memcmp(a, b, sizeof(a)) == 0, "la página %d sale distinta en el modo %d (vez %d)", q, m, vez);
            }
        }
        bp_close(d);
    }
    free(c.b);
    pdf_liberar(&p);
    return resultado("type3_leido");
}
