/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los topes de lo que pide la norma (Kripta Studios): páginas pequeñas que, sin ellos, no acaban o se salen de su
 * memoria. Cada una tiene que dibujarse, igual con uno y con varios hilos, sin pasar de unos segundos de CPU.
 *  1 y 2. Un patrón con un modo de fusión y la /BBox a 10^17 del origen: a esa distancia, los números de sus celdas no son
 *         exactos, y la caja de una puede medir más que la de otra.
 *  3. 2000 anotaciones PolyLine sin apariencia con los mismos 65.536 números.
 *  4. 20 Squiggly con los mismos 8192 cuadriláteros.
 *  5. 3000 rectas con huecos de menos de un píxel en un solo trayecto, con la matriz deformada.
 * Sale con 0 si todo va bien. */
#include "prueba.h"

#include <time.h>

enum { LADO = 300, NPAG = 5, POLI = 2000, ONDAS = 20 };

static unsigned azar = 7;
static int al_azar(int n) { return (int)((azar = azar * 1103515245u + 12345u) >> 16) % n; }

int main(void) {
    static const char *const caja[2] = {"0 493800073613137472 100 493800073613137512", "225828398615298432 0 225828398615298532 20"};
    static const char *const celda[2] = {"/G gs 1 0 0 rg 0 493800073613137472 100 40 re f", "/G gs 1 0 0 rg 225828398615298432 0 100 20 re f"};
    pdf p = {0};
    /* páginas en 3, 5, 7, 9 y 11, cada una con su contenido; patrones 13 y 14; puntos 15 y 16; anotaciones 17 y 18 */
    pdf_arbol(&p, NPAG, 3, 2);
    for (int i = 0; i < NPAG; i++) {
        texto t = {0}, a = {0};
        if (i == 2 || i == 3) {
            poner(&a, "/Annots [");
            for (int k = 0; k < (i == 2 ? POLI : ONDAS); k++) poner(&a, " %d 0 R", 15 + i);
            poner(&a, " ]");
        }
        if (i < 2) {
            poner(&t, "0.8 1 0.8 rg 0 0 600 600 re f /Pattern cs /P scn 0 0 600 600 re f");
        } else if (i == 4) {
            poner(&t, "1 0 0 0.6 0 0 cm 2 w [3 0.8] 0 d ");
            for (int k = 0; k < 3000; k++) poner(&t, "%d %d m %d %d l ", al_azar(600), al_azar(600), al_azar(600), al_azar(600));
            poner(&t, "S");
        } else {
            poner(&t, "0 0 m");
        }
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 600] /Contents %d 0 R /Resources << /Pattern << /P %d 0 R >> >> %s >>",
                   4 + 2 * i, i == 1 ? 14 : 13, a.b ? a.b : "");
        pdf_contenido(&p, t.b);
        free(t.b);
        free(a.b);
    }
    for (int i = 0; i < 2; i++) {
        pdf_flujo(&p, celda[i], strlen(celda[i]), "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [%s] /XStep 90 /YStep %d"
                  " /Matrix [1.3 0 0 1.3 7 7] /Resources << /ExtGState << /G << /BM /Multiply >> >> >>", caja[i], i ? 10 : 36);
    }
    texto v = {0}, q = {0};
    for (int k = 0; k < 65536; k++) poner(&v, "%d ", al_azar(600));
    for (int k = 0; k < 8192; k++) poner(&q, "0 1 600 1 0 0 600 0 ");
    pdf_objeto(&p, "[%s]", v.b);
    pdf_objeto(&p, "[%s]", q.b);
    free(v.b);
    free(q.b);
    pdf_objeto(&p, "<< /Type /Annot /Subtype /PolyLine /Rect [0 0 600 600] /C [1 0 0] /Vertices 15 0 R >>");
    pdf_objeto(&p, "<< /Type /Annot /Subtype /Squiggly /Rect [0 0 600 600] /C [1 0 0] /QuadPoints 16 0 R >>");
    pdf_acabar(&p);

    static uint8_t px[LADO * LADO * 4];
    bp_doc *d = pdf_abrir(&p);
    for (int i = 0; i < NPAG; i++) {
        const clock_t t0 = clock();
        dibujar_igual(d, i, LADO, px);
        const double s = (double)(clock() - t0) / CLOCKS_PER_SEC;
        COMPROBAR(s < (i == 2 ? SEGUN_SANEADOR(60.0, 60.0, 200.0) : 60.0), "página %d: %.1f s de CPU", i + 1, s);
        printf("página %d: %.2f s\n", i + 1, s);
    }
    bp_close(d);
    pdf_liberar(&p);
    return resultado("topes_norma");
}
