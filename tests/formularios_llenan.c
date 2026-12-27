/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un formulario con miles de trazos usado muchas veces (Kripta Studios; bp_ld_cabe, bp_ld_mano_empezar): cuando la lista de la página se llena, se
 * vacía una vez y sigue; no se repasa entera con cada uso. La página es la misma con 1 hilo, que no lleva lista, y con más. */
#include "prueba.h"
#include <time.h>

enum { LADO = 1000, TRAZOS = 5000, USOS = 250 };
static uint8_t uno[LADO * LADO * 4], otra[LADO * LADO * 4];

static double cpu(void) {
    struct timespec t;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

int main(void) {
    for (int c = 0; c < 2; c++) { /* sin fusión y con ella */
        pdf p = {0};
        texto t = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /F 5 0 R >> "
                       "/ExtGState << /A << /ca .5 /CA .5 >> /M << /BM %s >> >> >> >>", LADO, LADO, c ? "/Multiply" : "/Normal");
        for (int i = 0; i < USOS; i++) poner(&t, "q %s gs 1.2 0 0 1 -50 %d.%d cm /F Do Q\n", i % 2 ? "/M" : "/A", i * 39 / 10, i * 39 % 10);
        pdf_contenido(&p, t.b);
        t.n = 0;
        poner(&t, ".4 w\n");
        for (int i = 0; i < TRAZOS; i++) poner(&t, "%d .%d m %d .%d l S\n", i * 7 % 990, 3 + i % 2 * 5, i * 7 % 990 + 7, 3 + i % 2 * 5);
        pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 %d 2] /Group << /S /Transparency >> /Resources << >>", LADO);
        free(t.b);
        pdf_acabar(&p);
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, LADO, LADO, 1, uno);
        double t0 = cpu();
        dibujar(d, 0, LADO, LADO, 1, uno);
        const double con_uno = cpu() - t0;
        for (int hilos = 2; hilos <= 8; hilos *= 2) {
            double menor = 1e30;
            for (int i = 0; i < 3 && menor >= 3.0 * con_uno + 20.0; i++) {
                t0 = cpu();
                dibujar(d, 0, LADO, LADO, hilos, otra);
                if (cpu() - t0 < menor) menor = cpu() - t0;
            }
            printf("%s, %d hilos: %.0f ms de CPU; con uno, %.0f\n", c ? "con fusión" : "sin fusión", hilos, menor, con_uno);
            COMPROBAR(memcmp(uno, otra, sizeof(uno)) == 0, "distinta con %d hilos", hilos);
            COMPROBAR(menor < 3.0 * con_uno + 20.0, "%d hilos: %.0f ms de CPU, y con uno %.0f", hilos, menor, con_uno);
        }
        bp_close(d);
        pdf_liberar(&p);
    }
    return resultado("formularios_llenan");
}
