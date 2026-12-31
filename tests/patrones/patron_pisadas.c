/* SPDX-License-Identifier: AGPL-3.0-only */
/* Patrones encadenados cuyas celdas se pisan (Kripta Studios; ISO 32000-1, 8.7.3). Cada celda ocupa ocho pasos por eje y
 * se llena con el patrón siguiente, corrido medio paso de rejilla; la última lleva dos cuadros. Con uno, dos y tres
 * niveles sale lo mismo que dibujando los cuadros, y el trabajo no se multiplica en cada nivel. */
#include <time.h>

#include "prueba.h"

enum { LADO = 400, NIVELES = 3 };
#define CPU_MAX SEGUN_SANEADOR(2.0, 6.0, 8.0) /* segundos por página; sin acotar, más de 8 con dos niveles y mucho más con tres */

static uint8_t mosaico[LADO * LADO * 4], directo[LADO * LADO * 4];

/* Los cuadros de una celda y los de sus vecinas, corridos medio punto por cada patrón de fuera. */
static texto cuadros(int niveles) {
    texto t = {0};
    poner(&t, "1 0 0 rg");
    for (int j = -1; j <= 10; j++) {
        for (int i = -1; i <= 10; i++) {
            const double x = 10 * i + .5 * (niveles - 1), y = 10 * j;
            poner(&t, " %g %g .5 .5 re %g %g .5 .5 re", x, y, x + 8.5, y + 8.5);
        }
    }
    poner(&t, " f");
    return t;
}

static bool probar(int niveles) {
    pdf p = {0};
    pdf_arbol(&p, 2, 3, 1);
    for (int i = 0; i < 2; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R"
                       " /Resources << /Pattern << /P 7 0 R >> >> >>", 5 + i);
    }
    pdf_contenido(&p, "/Pattern cs /P scn 0 0 100 100 re f");
    texto t = cuadros(niveles);
    pdf_contenido(&p, t.b);
    free(t.b);
    for (int n = 0; n < niveles; n++) {
        const bool ultimo = n == niveles - 1;
        const char *c = ultimo ? "1 0 0 rg 0 0 .5 .5 re f 78.5 78.5 .5 .5 re f" : "/Pattern cs /P scn 0 0 80 80 re f";
        pdf_flujo(&p, c, strlen(c), "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 80 80] /XStep 10"
                  " /YStep 10 /Matrix [1 0 0 1 %g 0] /Resources << /Pattern << /P %d 0 R >> >>", n ? .5 : 0., 8 + (ultimo ? -1 : n));
    }
    pdf_acabar(&p);

    bp_doc *doc = pdf_abrir(&p);
    const clock_t antes = clock();
    dibujar_igual(doc, 0, LADO, mosaico);
    const double cpu = (double)(clock() - antes) / CLOCKS_PER_SEC;
    dibujar_igual(doc, 1, LADO, directo);
    int distintos = 0;
    for (size_t i = 0; i < sizeof(mosaico); i++) distintos += abs(mosaico[i] - directo[i]) > 1;
    COMPROBAR(distintos == 0, "%d niveles: %d bytes distintos de los cuadros dibujados", niveles, distintos);
    COMPROBAR(cpu <= CPU_MAX, "%d niveles: %.1f s de CPU", niveles, cpu);
    bp_close(doc);
    pdf_liberar(&p);
    return cpu <= CPU_MAX;
}

int main(void) {
    for (int n = 1; n <= NIVELES && probar(n); n++) {} /* si con unos ya es lento, no se prueba con más */
    return resultado("patron_pisadas");
}
