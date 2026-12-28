/* SPDX-License-Identifier: AGPL-3.0-only */
/* Lo que cuesta un PDF hostil (Kripta Studios): la CPU de abrirlo y dibujarlo y la memoria del proceso, sin que el dibujo dependa de
 * los hilos ni de haberlo dibujado antes. */
#ifndef KRIPTA_COSTE_H
#define KRIPTA_COSTE_H

#include <sys/resource.h>

#include "prueba.h"

/* Con un analizador no se comparan ni el tiempo ni la memoria. */
#define ANALIZADOR SEGUN_SANEADOR(0, 1, 1)

enum { COSTE_MB = 256 };

static inline double memoria_mb(void) {
    struct rusage r;
    getrusage(RUSAGE_SELF, &r);
#if defined(__APPLE__)
    return (double)r.ru_maxrss / 1048576.0;
#else
    return (double)r.ru_maxrss / 1024.0;
#endif
}

/* Segundos de procesador del proceso, con todos sus hilos. No clock(): en Windows cuenta el tiempo de reloj. */
static inline double cpu_s(void) {
    struct rusage r;
    getrusage(RUSAGE_SELF, &r);
    return (double)(r.ru_utime.tv_sec + r.ru_stime.tv_sec) + 1e-6 * (double)(r.ru_utime.tv_usec + r.ru_stime.tv_usec);
}

/* Abre p, ya acabado, y dibuja su primera página a lado x lado: con 1 hilo, otra vez, y recién abierto con 8. Cada vez, en menos de
 * tope segundos de CPU, y con el mismo dibujo. Si color no es NULL, ese es el del centro. */
static inline void ver_coste(const char *caso, const pdf *p, int lado, const uint8_t *color, double tope) {
    const size_t bytes = (size_t)lado * (size_t)lado * 4u;
    uint8_t *px = (uint8_t *)malloc(bytes), *otra = (uint8_t *)malloc(bytes);
    if (!px || !otra) exit(2);
    bp_doc *d = NULL;
    for (int vez = 0; vez < 3; vez++) {
        const double t0 = cpu_s();
        if (vez != 1) d = pdf_abrir(p);
        dibujar(d, 0, lado, lado, vez == 2 ? 8 : 1, vez == 0 ? px : otra);
        const double t = cpu_s() - t0;
        COMPROBAR(ANALIZADOR || t <= tope, "%s, vez %d: %.2f s de CPU", caso, vez + 1, t);
        COMPROBAR(vez == 0 || memcmp(px, otra, bytes) == 0, "%s: distinta %s", caso, vez == 1 ? "al repetirla" : "con 8 hilos");
        if (vez != 0) bp_close(d);
    }
    const uint8_t *c = px + ((size_t)(lado / 2) * (size_t)lado + (size_t)(lado / 2)) * 4u;
    COMPROBAR(!color || memcmp(c, color, 3) == 0, "%s: el centro es %d,%d,%d", caso, c[0], c[1], c[2]);
    COMPROBAR(ANALIZADOR || memoria_mb() < COSTE_MB, "%s: %.0f MB", caso, memoria_mb());
    free(px);
    free(otra);
}

#endif /* KRIPTA_COSTE_H */
