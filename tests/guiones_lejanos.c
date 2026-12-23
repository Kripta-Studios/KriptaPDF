/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los guiones de rutas que se salen mucho de la página (Kripta Studios; ISO 32000-1, 8.4.3.6): lo que se ve es lo
 * mismo que con la ruta cortada cerca de la página en un múltiplo del periodo, y el tiempo no crece con lo que no se ve. */
#include <time.h>

#include "pares.h"

int main(void) {
    static const par pares[] = {
        {"acaba lejos", "3 w [3 2] 0 d 10 50 m 200 50 l S", "3 w [3 2] 0 d 10 50 m 1000000000 50 l S", 200, 1},
        {"empieza lejos", "3 w [3 2] 0 d -100 50 m 90 50 l S", "3 w [3 2] 0 d -1000000000 50 m 90 50 l S", 200, 1},
        {"cruza la página", "3 w [3 2] 4 d 50 -100 m 50 200 l S", "3 w [3 2] 4 d 50 -1000000000 m 50 1000000000 l S", 200, 1},
        {"impar y con fase negativa", "3 w [7 3 4] -5 d 50 -28 m 50 200 l S", "3 w [7 3 4] -5 d 50 -280000000 m 50 200 l S", 200, 1},
        {"en diagonal", "3 w [3 2] 0 d -30 -40 m 120 160 l S", "3 w [3 2] 0 d -300000000 -400000000 m 120 160 l S", 200, 1},
        {"puntos", "6 w 1 J [0 9] 0 d -90 50 m 95 50 l S", "6 w 1 J [0 9] 0 d -900000000 50 m 95 50 l S", 200, 1},
        {"cuadrados", "6 w 2 J [0 9] 0 d -90 50 m 95 50 l S", "6 w 2 J [0 9] 0 d -900000000 50 m 95 50 l S", 200, 1},
        {"vuelve a entrar", "3 w [3 2] 0 d 10 20 m 200 20 l 200 80 m 10 80 l S",
         "3 w [3 2] 0 d 10 20 m 1000000000 20 l 1000000000 80 l 10 80 l S", 200, 1},
        {"cerrada", "3 w [3 2] 0 d 10 20 m 200 20 l 200 80 m 10 80 l 10 20 l S",
         "3 w [3 2] 0 d 10 20 m 1000000000 20 l 1000000000 80 l 10 80 l s", 200, 1},
    };
    pares_correr("guiones_lejanos", "", NULL, 0, pares, (int)(sizeof(pares) / sizeof(pares[0])));

    /* 2.000 líneas: guion a guion serían 800.000 millones. */
    texto c = {0};
    for (int i = 0; i < 2000; i++) poner(&c, "[3 2] %d d -1000000000 %g m 1000000000 %g l S\n", i % 5, i * 0.05, i * 0.05);
    const par p = {"hostil", c.b, c.b, 200, 0};
    const clock_t t0 = clock();
    pares_correr("guiones_lejanos, hostil", "", NULL, 0, &p, 1);
    const double t = (double)(clock() - t0) / CLOCKS_PER_SEC;
    COMPROBAR(t < 60.0, "%.1f s de CPU en cuatro dibujos", t);
    free(c.b);
    return fallos != 0;
}
