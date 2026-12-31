/* SPDX-License-Identifier: AGPL-3.0-only */
/* Guiones más cortos que el grosor del trazo (Kripta Studios; ISO 32000-1, 8.4.3.3 y 8.4.3.6). Los que sus remates juntan se
 * dibujan como uno solo; los que no, igual que siempre, y un trazo muy ancho no cuesta lo que sus guiones por la página. */
#include <time.h>

#include "pares.h"

int main(void) {
    static const par pares[] = {
        {"cuadrado: hueco menor que el grosor", "20 w 2 J [5 3] 0 d 10 50 m 87 50 l S", "20 w 2 J 10 50 m 87 50 l S", 200, 1},
        {"cuadrado: hueco igual al grosor", "8 w 2 J [5 8] 0 d 10 20 m 80 90 l S", "8 w 2 J 10 20 m 77.8823 87.8823 l S", 200, 2},
        {"cuadrado: oblicuo", "30 w 2 J [5 5] 0 d 20 20 m 59 72 l S", "30 w 2 J 20 20 m 59 72 l S", 200, 1},
        {"cuadrado: hueco mayor que el grosor", "4 w 2 J [5 10] 0 d 10 50 m 90 50 l S",
         "4 w 8 50 m 17 50 l S 23 50 m 32 50 l S 38 50 m 47 50 l S 53 50 m 62 50 l S 68 50 m 77 50 l S 83 50 m 92 50 l S", 200, 1},
        {"redondo: hueco que no se nota", "40 w 1 J [5 .3] 0 d 30 50 m 77 50 l S", "40 w 1 J 30 50 m 77 50 l S", 200, 3},
        {"redondo: puntos que se tocan", "20 w 1 J [0 20] 0 d 10 50 m 91 50 l S",
         "20 w 1 J 10 50 m 10 50 l S 30 50 m 30 50 l S 50 50 m 50 50 l S 70 50 m 70 50 l S 90 50 m 90 50 l S", 200, 1},
        {"a tope: solo los que llegan a la página", "2000 w [3 5] 0 d 50 -8000000 m 50 8000000 l S", "2000 w [3 5] 0 d 50 -80 m 50 160 l S", 200, 1},
        {"a tope: oblicuo", "2000 w [3 7] 0 d -6000000 -8000000 m 6000000 8000000 l S", "2000 w [3 7] 0 d -60 -80 m 120 160 l S", 200, 1},
        {"dobla y no tiene remate en el vértice", "250 w 2 J [1000 9] 0 d 40 40 m 60 60 l 40 40 l S", "250 w 2 J 40 40 m 60 60 l 40 40 l S", 200, 1},
        {"dobla con guiones que se juntan", "12 w 2 J 1 j [9 4] 0 d 20 20 m 76 20 l 76 81 l S", "12 w 2 J 1 j 20 20 m 76 20 l 76 77 l S", 200, 2},
        {"dobla y el de al lado pasa del vértice", "40 w 2 J 2 j [40 3] 25.5 d 60 40 m 44 40 l h S", "40 w 2 J 60 40 m 45.5 40 l S", 200, 1},
        {"tapan la página", "1000000 w 1 J [1 1] 0 d -9000 -7000 m 5000 9000 l S", "0 0 100 100 re f", 200, 0},
        {"deformado", "1 0 0 .4 0 30 cm 20 w 2 J [5 3] 0 d 10 50 m 87 50 l S", "1 0 0 .4 0 30 cm 20 w 2 J 10 50 m 87 50 l S", 200, 1},
        {"patrón largo", "20 w 2 J [1 1 2 2 3 3 1 1 2 2 3 3 1 1 2 2 3 3 1 1 2 2 3 3 1 1 2 2 3 3] 0 d 10 50 m 85 50 l S",
         "20 w 2 J 10 50 m 85 50 l S", 200, 1},
    };
    pares_correr("guiones_anchos", "", NULL, 0, pares, (int)(sizeof(pares) / sizeof(pares[0])));

    /* Unos 2 millones de guiones por trazo, todos en la página si se pintan uno a uno. */
    static const par hostiles[] = {
        {"cuadrado", "1500608399.9 w 2 J [2.24 .01] 0 d -7820 -75 m 2 625123277 l S", "0 0 100 100 re f", 200, 0},
        {"redondo", "33429966 w 1 J [1 .5] 0 d -1 -1 m 4200 -3076784060 l S", "0 0 100 100 re f", 200, 0},
        {"de lado", "10000000 w 2 J [2 1] 0 d -4000000 -4999950 m 4000000 -4999950 l S", "0 0 100 50 re f", 200, 1},
        {"a tope", "10000000 w [2 1] 0 d -4000000 50 m 4000000 50 l S", "10000000 w [2 1] 0 d -40 50 m 140 50 l S", 200, 255},
        {"curva a tope", "1656 w 1 j [2.8 1.7] 2.5 d -128 -335 m -712 58 -146 -836 -125 1163 c -983 701 701 1170 529 -142 c 864 229 l -540 348 227 -744 497 -310 c S",
         "0 0 100 100 re f", 200, 255},
    };
    for (int i = 0; i < (int)(sizeof(hostiles) / sizeof(hostiles[0])); i++) {
        const clock_t t0 = clock();
        pares_correr("guiones_anchos, hostil", "", NULL, 0, &hostiles[i], 1);
        const double t = (double)(clock() - t0) / CLOCKS_PER_SEC;
        COMPROBAR(t < 20.0, "%s: %.1f s de CPU en cuatro dibujos", hostiles[i].nombre, t);
    }
    return fallos != 0;
}
