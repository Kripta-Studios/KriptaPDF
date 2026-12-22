/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los patrones de guiones de más de 16 longitudes (Kripta Studios; ISO 32000-1, 8.4.3.6): lo mismo que el
 * patrón corto equivalente o que los guiones escritos uno a uno, con `d` y con /D, y sin que el tiempo de un trazo crezca
 * con lo largo que sea el patrón. */
#include <time.h>

#include "pares.h"

/* Con la cola, que cae más allá de los trazos, el patrón no se reduce al corto que repite. */
#define DIEZ(x) x x x x x x x x x x
#define LARGO(x) DIEZ(x) DIEZ(x) DIEZ(x) DIEZ(x) "1 2"
#define CURVA "5 20 m 60 20 l 95 90 l 10 70 l s"
#define RECTA "0 50 m 100 50 l S"
#define VARIADO "10 2 3 4 5 6 7 2 1 4 6 2 3 5 4 2 7 9"

/* n longitudes de l en un `d`, y `trazos` líneas con él. */
static char *muchos(int n, const char *l, const char *antes, int trazos) {
    pares_buf o = {0};
    pares_poner(&o, "%s [", antes);
    for (int i = 0; i < n; i++) pares_poner(&o, "%s ", l);
    if (n > 16) pares_poner(&o, "0.5 0.7");
    pares_poner(&o, "] 0 d\n");
    for (int i = 0; i < trazos; i++) pares_poner(&o, "0 %g m 100 %g l S\n", 100.0 * i / trazos, 100.0 * (i + 0.5) / trazos);
    return o.b;
}

int main(void) {
    static const char recursos[] = "/XObject << /L 4 0 R >> /ExtGState << /D << /D 3 0 R >> /C << /D [[7 3 2 3] 2] >> /G << /D [[" LARGO("7 3 ") "] 2] >> >>";
    static const par_objeto objetos[] = {
        {"/Nada 0", NULL},
        {"/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << >>", CURVA},
    };
    char *fino_a = muchos(20000, "0.01", "0 0 9 9 re f 8 w", 12), *fino_b = muchos(2, "0.01", "0 0 9 9 re f 8 w", 12);
    char *mudo_a = muchos(20000, "0.01 0.03", "0 0 9 9 re f 8 w", 12), *mudo_b = muchos(1, "0.01 0.03", "0 0 9 9 re f 8 w", 12);
    char *curvo_a = muchos(20000, "0.05", "0 0 9 9 re f 3 w", 0), *curvo_b = muchos(1, "0.05", "0 0 9 9 re f 3 w", 0);
    pares_buf ca = {0}, cb = {0};
    pares_poner(&ca, "%s 95 5 m 100 60 60 40 20 95 c S", curvo_a);
    pares_poner(&cb, "%s 95 5 m 100 60 60 40 20 95 c S", curvo_b);
    const par pares[] = {
        {"uno corto repetido", "3 w [7 3] 2 d " CURVA, "3 w [" DIEZ("7 3 ") "] 2 d " CURVA, 200, 0},
        {"uno corto impar repetido", "3 w [7 3 4] 2 d " CURVA, "3 w [" DIEZ("7 3 4 ") "7 3 4] 2 d " CURVA, 200, 0},
        {"diecisiete iguales", "0 0 9 9 re f 3 w [0.05] 4 d " CURVA, "0 0 9 9 re f 3 w [" DIEZ("0.05 ") "0.05 0.05 0.05 0.05 0.05 0.05 0.05] 4 d " CURVA, 200, 0},
        {"de dos en dos", "3 w [7 3] 2 d " CURVA, "3 w [" LARGO("7 3 ") "] 2 d " CURVA, 200, 1},
        {"número impar", "3 w [7] 4 d " CURVA, "3 w [" DIEZ("7 7 7 7 ") "1] 4 d " CURVA, 200, 1},
        {"remates redondos", "3 w 1 J [7 6] 9 d " CURVA, "3 w 1 J [" LARGO("7 6 ") "] 9 d " CURVA, 200, 1},
        {"puntos", "5 w 1 J [0 9] 0 d " CURVA, "5 w 1 J [" LARGO("0 9 ") "] 0 d " CURVA, 200, 1},
        {"cuadrados", "5 w 2 J [0 9] 3 d " CURVA, "5 w 2 J [" LARGO("0 9 ") "] 3 d " CURVA, 200, 1},
        {"vértice justo antes de un punto", "6 w 1 J [0 9] 0 d 5 50 m 13.9 50 l 13.9 90 l S", "6 w 1 J [" LARGO("0 9 ") "] 0 d 5 50 m 13.9 50 l 13.9 90 l S", 200, 1},
        {"guiones de longitud 0 sin remate", "3 w [7 3] 0 d " CURVA, "3 w [" LARGO("7 1 0 2 ") "] 0 d " CURVA, 200, 1},
        {"fase negativa y mayor que el periodo", "3 w [7 3] 8 d " CURVA, "3 w [" LARGO("7 3 ") "] -1201 d " CURVA, 200, 1},
        {"variado", "8 w 0 50 m 10 50 l 12 50 m 15 50 l 19 50 m 24 50 l 30 50 m 37 50 l 39 50 m 40 50 l 44 50 m 50 50 l"
         " 52 50 m 55 50 l 60 50 m 64 50 l 66 50 m 73 50 l 82 50 m 92 50 l 94 50 m 97 50 l S", "8 w [" VARIADO "] 0 d " RECTA, 200, 1},
        {"/D", "3 w [7 3 2 3] 2 d " CURVA, "3 w /C gs " CURVA, 200, 1},
        {"/D largo", "3 w [7 3] 2 d " CURVA, "3 w /G gs " CURVA, 200, 1},
        {"d repetido", "3 w [7 3] 2 d " CURVA " 9 w 0 80 m 90 80 l S",
         "3 w [" LARGO("7 3 ") "] 2 d " CURVA " [] 0 d [" LARGO("7 3 ") "] 2 d 9 w 0 80 m 90 80 l S", 200, 1},
        {"heredado por un formulario", "3 w [7 3] 2 d " CURVA, "3 w [" LARGO("7 3 ") "] 2 d /L Do", 200, 1},
        {"de vuelta a uno corto", "3 w [7 3] 2 d " CURVA, "3 w [" LARGO("7 3 ") "] 5 d [7 3] 2 d " CURVA, 200, 1},
        {"tono de guiones diminutos", fino_a, fino_b, 200, 6},
        {"tono de guiones diminutos en una curva", ca.b, cb.b, 200, 20},
        {"tono de un cuarto", mudo_a, mudo_b, 200, 8},
    };
    int fallos = pares_correr("guiones_largos", recursos, objetos, 2, pares, (int)(sizeof(pares) / sizeof(pares[0])));
    free(fino_a); free(fino_b); free(mudo_a); free(mudo_b); free(curvo_a); free(curvo_b); free(ca.b); free(cb.b);

    /* 3.000 trazos con 200.000 longitudes: recorrer el patrón en cada uno serían 600 millones de tramos. */
    char *c = muchos(200000, "0.0001", "1 J 2 w", 3000);
    const par p = {"hostil", c, c, 200, 0};
    const clock_t t0 = clock();
    fallos += pares_correr("guiones_largos, hostil", recursos, objetos, 2, &p, 1);
    const double t = (double)(clock() - t0) / CLOCKS_PER_SEC;
    fprintf(stderr, "hostil: %.2f s de CPU en cuatro dibujos\n", t);
    free(c);
    return fallos ? 1 : 0;
}
