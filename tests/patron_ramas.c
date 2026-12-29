/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un cuadro opaco sobre fondo transparente, repetido en el mismo sitio, sigue siendo un cuadro
 * (ISO 32000-1, 8.7.3). El coste de ver el fondo por el hueco no debe crecer con el número de
 * caminos hasta el cuadro. Una cadena sin ramificación también ha de conservar el dibujo. */
#include <time.h>

#include "prueba.h"

enum { LADO = 640 }; /* ocho píxeles por punto: el coste es por muestra */
#define CPU_MAX SEGUN_SANEADOR(2.0, 10.0, 15.0)

static void probar(int niveles, int copias) {
    pdf p = {0};
    pdf_arbol(&p, 2, 3, 1);
    for (int i = 0; i < 2; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 80 80] /Contents %d 0 R"
                       " /Resources << /Pattern << /P 7 0 R >> >> >>", 5 + i);
    }
    const char cuadro[] = "1 0 0 rg 17 51 1 1 re f";
    pdf_contenido(&p, "/Pattern cs /P scn 0 0 80 80 re f");
    pdf_contenido(&p, cuadro);
    for (int k = 0; k < niveles; k++) {
        texto c = {0}, r = {0};
        if (k + 1 == niveles) poner(&c, "%s", cuadro);
        else {
            poner(&r, "/Pattern << /H %d 0 R >>", 8 + k);
            poner(&c, "/Pattern cs /H scn");
            for (int j = 0; j < copias; j++) poner(&c, " 0 0 80 80 re f");
        }
        pdf_flujo(&p, c.b, c.n, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 80 80]"
                  " /XStep 80 /YStep 80 /Resources << %s >>", r.b ? r.b : "");
        free(c.b);
        free(r.b);
    }
    pdf_acabar(&p);

    bp_doc *d = pdf_abrir(&p);
    static uint8_t ref[LADO * LADO * 4], px[LADO * LADO * 4];
    dibujar(d, 1, LADO, LADO, 1, ref);
    for (int h = 1; h <= 8; h *= 2) {
        const clock_t t = clock();
        dibujar(d, 0, LADO, LADO, h, px);
        const double cpu = (double)(clock() - t) / CLOCKS_PER_SEC;
        COMPROBAR(memcmp(ref, px, sizeof(px)) == 0, "niveles %d, copias %d, hilos %d: cambió el cuadro", niveles, copias, h);
        COMPROBAR(cpu < CPU_MAX, "niveles %d, copias %d, hilos %d: %.2f s de CPU", niveles, copias, h, cpu);
        if (cpu >= CPU_MAX) break;
    }
    bp_close(d);
    pdf_liberar(&p);
}

int main(void) {
    probar(21, 1);
    probar(5, 11);
    if (!fallos) probar(16, 2);
    return resultado("patron_ramas");
}
