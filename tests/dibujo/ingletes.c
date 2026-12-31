/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los ingletes de los trazos translúcidos (Kripta Studios): uves muy agudas con un límite de inglete
 * grande, hacia los cuatro lados y junto a los bordes, en dos páginas que solo cambian en el CA del trazo (0,5 en
 * la 1, que une la cobertura en un búfer por trazo; 1 en la 2, que pinta directamente). Las dos deben pintar los
 * mismos píxeles: la punta entera de cada inglete y nada fuera de ella. Cada página sale idéntica byte a byte con 1
 * y con 8 hilos. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 200 };

static const char contenido[] =
    "/T gs 1000 M 3 w\n"
    "46 30 m 50 42 l 54 30 l S 46 70 m 50 58 l 54 70 l S\n"
    "30 46 m 42 50 l 30 54 l S 70 46 m 58 50 l 70 54 l S\n"
    "4.6 60 m 5 72 l 5.4 60 l S 94.6 40 m 95 28 l 95.4 40 l S\n"
    "40 4.6 m 28 5 l 40 5.4 l S 60 94.6 m 72 95 l 60 95.4 l h S\n"
    "1 J 2 w 20 80 m 32 80.3 l 20 80.6 l S\n"
    "0.0001 0 0 0.0001 0 0 cm 20000 w 178346 8306 m 179141 8044 l 178346 8044 l h S\n";

static pdf pdf_de_prueba(void) {
    static const char pagina[] = "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R"
                                 " /Resources << /ExtGState << /T << /CA %s >> >> >> >>";
    pdf p = {0};
    pdf_arbol(&p, 2, 3, 2);
    pdf_objeto(&p, pagina, "0.5");
    pdf_contenido(&p, contenido);
    pdf_objeto(&p, pagina, "1");
    pdf_acabar(&p);
    return p;
}

/* Cuánto oscurece el píxel i respecto del blanco (el máximo de los tres canales). */
static int tinta(const uint8_t *px, size_t i) {
    int t = 0;
    for (int c = 0; c < 3; c++) {
        int v = 255 - px[i * 4 + (size_t)c];
        if (v > t) t = v;
    }
    return t;
}

int main(void) {
    pdf p = pdf_de_prueba();
    bp_doc *d = pdf_abrir(&p);
    static uint8_t tr[LADO * LADO * 4], op[LADO * LADO * 4];
    dibujar_igual(d, 0, LADO, tr);
    dibujar_igual(d, 1, LADO, op);
    /* Lo que el opaco oscurece de verdad lo cubre también el translúcido, y este no pinta donde el opaco no. */
    int falta = 0, sobra = 0;
    for (size_t i = 0; i < (size_t)LADO * LADO; i++) {
        falta += tinta(op, i) > 2 && tinta(tr, i) == 0;
        sobra += tinta(tr, i) > 0 && tinta(op, i) == 0;
    }
    COMPROBAR(falta == 0 && sobra == 0, "el trazo translúcido deja sin pintar %d píxeles del opaco y pinta %d fuera", falta, sobra);
    bp_close(d);
    pdf_liberar(&p);
    return resultado("ingletes");
}
