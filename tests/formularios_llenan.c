/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un formulario con muchos rellenos usado muchas veces (Kripta Studios; bp_ld_cabe, bp_ld_mano_empezar): cuando la lista de la página se llena, se
 * vacía una vez y sigue; no se repasa entera con cada uso. La página es la misma con 1 hilo, que no lleva lista, y con más. */
#include "prueba.h"
#include <time.h>

enum { LADO = 500, RELLENOS = 4000, USOS = 160 };
extern size_t bp_ld_copias_max;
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
                       "/ExtGState << /A << /ca .9 >> /M << /BM %s >> >> >> >>", LADO, LADO, c ? "/Multiply" : "/Normal");
        for (int i = 0; i < USOS; i++) poner(&t, "q %s gs 1 0 0 1 %d %d cm /F Do Q\n", i % 9 ? "/A" : "/M", i % 13, i % 7);
        pdf_contenido(&p, t.b);
        t.n = 0;
        for (int i = 0; i < RELLENOS; i++) poner(&t, ".%d .%d .5 rg %d %d 3.5 2.5 re f\n", i % 10, i / 10 % 10, i * 7 % 480, i * 11 % 470);
        pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 %d %d] /Group << /S /Transparency >> /Resources << >>", LADO, LADO);
        free(t.b);
        pdf_acabar(&p);
        bp_doc *d = pdf_abrir(&p);
        bp_ld_copias_max = (size_t)64u << 20;
        dibujar(d, 0, LADO, LADO, 1, uno);
        double t0 = cpu();
        dibujar(d, 0, LADO, LADO, 1, uno);
        const double con_uno = cpu() - t0;
        for (int hilos = 2; hilos <= 8; hilos *= 2) {
            double menor = 1e30;
            for (int i = 0; i < 3; i++) {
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
