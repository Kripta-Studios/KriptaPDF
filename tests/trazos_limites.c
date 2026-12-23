/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los trazos en sus límites (Kripta Studios; ISO 32000-1, 8.4.3 y 8.5.3.2):
 *  1. un grosor enorme pinta todo lo que alcanza, sin memoria de más.
 * Todo, igual con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include "prueba.h"

#include <math.h>
#ifndef _WIN32
#include <sys/resource.h>
#endif

enum { LADO = 200 };
static uint8_t im[1][LADO * LADO * 4];

/* Lo más que ha ocupado el proceso, en MiB; 0 donde no se sabe. */
static double memoria(void) {
#ifdef _WIN32
    return 0.0;
#else
    struct rusage u;
    getrusage(RUSAGE_SELF, &u);
#ifdef __APPLE__
    return (double)u.ru_maxrss / 1048576.0;
#else
    return (double)u.ru_maxrss / 1024.0;
#endif
#endif
}

static bp_doc *abrir(pdf *p, const char *contenido) {
    *p = (pdf){0};
    pdf_arbol(p, 1, 3, 1);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /ExtGState << "
               "/A << /CA .5 >> >> >> >>", LADO, LADO);
    pdf_contenido(p, contenido);
    pdf_acabar(p);
    return pdf_abrir(p);
}

/* La página en im[0]. */
static void pagina(const char *contenido) {
    pdf p;
    bp_doc *d = abrir(&p, contenido);
    dibujar_igual(d, 0, LADO, im[0]);
    bp_close(d);
    pdf_liberar(&p);
}

/* Los píxeles de im[0] que se apartan más de un nivel del gris v. */
static int distintos(int v) {
    int n = 0;
    for (int i = 0; i < LADO * LADO; i++) n += abs(im[0][4 * i] - v) > 1;
    return n;
}

static void probar_grosor(void) {
    /* El pico queda entre las dos franjas, y las dos cubren la página. */
    const int ceros[] = {4, 9, 12, 18, 30};
    for (int i = 0; i < 5; i++) {
        for (int union_ = 0; union_ < 3; union_++) {
            texto t = {0};
            poner(&t, "1%0*d w %d j 20 20 m 100 180 l 180 20 l S", ceros[i], 0, union_);
            const double antes = memoria();
            pagina(t.b);
            free(t.b);
            COMPROBAR(distintos(0) == 0, "grosor 1e%d, unión %d: %d píxeles sin pintar", ceros[i], union_, distintos(0));
            COMPROBAR(memoria() - antes < 64.0, "grosor 1e%d, unión %d: %.0f MiB", ceros[i], union_, memoria() - antes);
            if (fallos) return; /* con más ceros pediría toda la memoria */
        }
    }
    texto t = {0};
    poner(&t, "100000000 w 1 j 1 J 20 20 m ");
    for (int i = 0; i < 400; i++) poner(&t, "%d %d l ", 20 + 40 * (i % 5), 30 + 90 * (i % 2));
    poner(&t, "S");
    const double antes = memoria();
    pagina(t.b);
    free(t.b);
    COMPROBAR(distintos(0) == 0, "400 uniones de 1e8: %d píxeles sin pintar", distintos(0));
    COMPROBAR(memoria() - antes < 64.0, "400 uniones de 1e8: %.0f MiB", memoria() - antes);
}

int main(void) {
    probar_grosor();
    return resultado("trazos_limites");
}
