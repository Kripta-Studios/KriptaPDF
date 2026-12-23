/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los trazos en sus límites (Kripta Studios; ISO 32000-1, 8.4.3 y 8.5.3.2):
 *  1. un grosor enorme pinta todo lo que alcanza, sin memoria de más;
 *  2. un trazo sale igual en la página entera y en cada ventana: a lo sumo un nivel, por el redondeo de las aristas.
 * Todo, igual con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include "prueba.h"

#include <math.h>
#ifndef _WIN32
#include <sys/resource.h>
#endif

enum { LADO = 200 };
static uint8_t im[2][LADO * LADO * 4];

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

static void probar_ventanas(void) {
    static const char *const trazos[] = {
        /* los dos extremos, lejos de la otra mitad */
        "12 w 1 j 0 J 30.3 20.4 m 30.3 150.6 l 170.2 150.6 l 170.2 20.4 l S",
        "12 w 1 j 2 J 20.4 30.3 m 150.6 30.3 l 150.6 170.2 l 20.4 170.2 l S",
        "12 w 1 j 2 J 180.4 30.3 m 50.6 40.7 l 40.3 170.2 l 180.4 160.2 l S",
        "7 w 1 j 2 J 20.3 180.1 m 60 20.7 100 20.7 180.4 170.1 c S",
        "/A gs 14 w 1 j 0 J 40.3 10.4 m 40.3 150.6 l 160.2 150.6 l 160.2 20 l S",
        /* de otras rutas */
        "9 w 0 j 0 J 20.3 20.4 m 60 170.5 l 100.1 30 l 180 180.2 l S",
        "5 w 1 j 0 J 40.4 20.3 m 40.4 60 l 40.4 180.3 l S",
        "10 w 1 j 0 J [30 7] 0 d 30.3 20.4 m 30.3 150.6 l 170.2 150.6 l S",
    };
    for (size_t i = 0; i < sizeof(trazos) / sizeof(trazos[0]); i++) {
        pdf p;
        bp_doc *d = abrir(&p, trazos[i]);
        dibujar_igual(d, 0, LADO, im[0]);
        for (int eje = 0; eje < 2; eje++) {
            const int w = eje ? LADO : LADO / 2, h = eje ? LADO / 2 : LADO;
            for (int k = 0; k < 2; k++) {
                bp_render_opts o;
                memset(&o, 0, sizeof(o));
                o.num_threads = 1;
                o.use_viewport = 1;
                o.vx0 = eje ? 0.0 : 0.5 * k;
                o.vx1 = eje ? 1.0 : 0.5 * (k + 1);
                o.vy0 = eje ? 0.5 * k : 0.0;
                o.vy1 = eje ? 0.5 * (k + 1) : 1.0;
                COMPROBAR(bp_render_page(d, 0, w, h, &o, im[1]) == 0, "ventana %d de %s", k, trazos[i]);
                int peor = 0;
                for (int y = 0; y < h; y++) {
                    for (int x = 0; x < w; x++) {
                        const int e = abs(im[0][4 * ((y + (eje ? k * h : 0)) * LADO + x + (eje ? 0 : k * w))] - im[1][4 * (y * w + x)]);
                        if (e > peor) peor = e;
                    }
                }
                COMPROBAR(peor <= 1, "%s: la mitad %d del eje %d se aparta %d niveles de la página", trazos[i], k, eje, peor);
            }
        }
        bp_close(d);
        pdf_liberar(&p);
    }
}

int main(void) {
    probar_grosor();
    probar_ventanas();
    return resultado("trazos_limites");
}
