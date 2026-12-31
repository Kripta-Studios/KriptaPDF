/* SPDX-License-Identifier: AGPL-3.0-only */
/* Buscar celdas de patrón con las mismas figuras no cuesta más que partirlas (Kripta Studios). Muchos patrones, cada uno con
 * un contorno casi todo del mismo punto y distinto del de los demás solo al final: compararlos empezando en cada vértice
 * es cuadrático. Se acota el tiempo de CPU, y cada patrón pinta lo suyo. */
#include <time.h>

#include "prueba.h"

enum { LADO = 120, PATRONES = 144, PUNTOS = 4000 };
#define CPU_MAX SEGUN_SANEADOR(2.0, 12.0, 15.0) /* segundos; sale en 0,2, y sin acotar la búsqueda en más de 4 */

int main(void) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R"
                   " /Resources << /Pattern << /P 5 0 R >> >> >>", LADO, LADO);
    pdf_contenido(&p, "/Pattern cs /P scn 0 0 120 120 re f");
    /* una celda con todos: cada uno, en su cuadro de 10 x 10 */
    texto t = {0}, r = {0};
    poner(&t, "1 g 0 0 120 120 re f /Pattern cs");
    for (int i = 0; i < PATRONES; i++) {
        poner(&t, " /H%d scn %d %d 10 10 re f", i, 10 * (i % 12), 10 * (i / 12));
        poner(&r, " /H%d %d 0 R", i, 6 + i);
    }
    pdf_flujo(&p, t.b, t.n, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 120 120] /XStep 120"
              " /YStep 120 /Resources << /Pattern <<%s >> >>", r.b);
    free(r.b);
    for (int i = 0; i < PATRONES; i++) {
        /* un triángulo que cubre el centro de la celda; sus otros vértices, en un sitio distinto del contorno */
        t.n = 0;
        poner(&t, "1 0 0 rg 0 0 m");
        for (int k = 1; k < PUNTOS; k++) {
            if (k == PUNTOS / 2 + 3 * i) poner(&t, " 10 0 l");
            else if (k == PUNTOS / 2 + 3 * i + 1) poner(&t, " 5 10 l");
            else poner(&t, " 0 0 l");
        }
        poner(&t, " h f");
        pdf_flujo(&p, t.b, t.n, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 10 10] /XStep 10 /YStep 10"
                  " /Resources << >>");
    }
    free(t.b);
    pdf_acabar(&p);

    bp_doc *doc = pdf_abrir(&p);
    static uint8_t px[LADO * LADO * 4];
    const clock_t antes = clock();
    dibujar_igual(doc, 0, LADO, px);
    const double cpu = (double)(clock() - antes) / CLOCKS_PER_SEC;
    COMPROBAR(cpu <= CPU_MAX, "%.1f s de CPU", cpu);
    const uint8_t rojo[3] = {255, 0, 0}, blanco[3] = {255, 255, 255};
    for (int i = 0; i < PATRONES; i++) {
        const int x = 10 * (i % 12), y = 10 * (i / 12);
        comprobar_punto(px, LADO, 0, x + 5, y + 4, rojo, 0);
        comprobar_punto(px, LADO, 0, x, y + 9, blanco, 0);
    }
    bp_close(doc);
    pdf_liberar(&p);
    return resultado("patron_moldes_coste");
}
