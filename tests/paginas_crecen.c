/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un documento cuyas páginas crecen de 100 a 8.000 puntos (Kripta Studios): dibujadas una tras otra, a un píxel cada ocho puntos, cada
 * una sale entera y como si fuera la única, la memoria no se va sumando y volver a las pequeñas no cambia nada.
 * Sale con 0 si todo va bien. */
#include "coste.h"

enum { PAGINAS = 40, HASTA = 8000, REDUCE = 8 };

static int lado_de(int i) { return 100 + (HASTA - 100) * i / (PAGINAS - 1); }

int main(void) {
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, 2);
    for (int i = 0; i < PAGINAS; i++) {
        const int l = lado_de(i);
        char c[256];
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R >>", l, l, p.n + 2);
        snprintf(c, sizeof(c), "0 1 0 rg 0 0 %d %d re f 1 0 0 RG %d w 0 0 m %d %d l S", l / 2, l, l / 20, l, l);
        pdf_contenido(&p, c);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    const size_t mayor = (size_t)(HASTA / REDUCE) * (HASTA / REDUCE) * 4u;
    uint8_t *px = (uint8_t *)malloc(mayor), *sola = (uint8_t *)malloc(mayor);
    if (!px || !sola) return 2;
    const clock_t t0 = clock();
    for (int k = 0; k < 2 * PAGINAS; k++) { /* de menor a mayor y vuelta */
        const int i = k < PAGINAS ? k : 2 * PAGINAS - 1 - k, w = lado_de(i) / REDUCE > 0 ? lado_de(i) / REDUCE : 1;
        dibujar(d, i, w, w, k % 2 ? 8 : 1, px);
        if (k % 5) continue;
        bp_doc *e = pdf_abrir(&p);
        dibujar(e, i, w, w, 1, sola);
        COMPROBAR(memcmp(px, sola, (size_t)w * (size_t)w * 4u) == 0, "la página %d no sale como ella sola", i + 1);
        const uint8_t *q = px + ((size_t)(w / 4) * (size_t)w + (size_t)(w / 4) / 2u) * 4u;
        COMPROBAR(w < 40 || (q[0] == 0 && q[1] == 255 && q[2] == 0), "página %d: %d,%d,%d", i + 1, q[0], q[1], q[2]);
        bp_close(e);
    }
    const double t = (double)(clock() - t0) / CLOCKS_PER_SEC;
    COMPROBAR(ANALIZADOR || t < 3.0, "%.2f s de CPU", t);
    COMPROBAR(ANALIZADOR || memoria_mb() < COSTE_MB, "%.0f MB", memoria_mb());
    bp_close(d);
    free(px);
    free(sola);
    pdf_liberar(&p);
    return resultado("paginas_crecen");
}
