/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las series de rectas paralelas que se tocan (Kripta Studios; ISO 32000-1, 11.3): varias rectas a tope de la misma
 * tinta que juntas forman otra figura dan lo mismo que la figura, sin que asome el papel en las juntas, también con los
 * extremos dentro de la página, translúcidas, dentro de un recorte, y por el lienzo diferido o por el lote. */
#include "pares.h"

/* W vacía el lienzo diferido, y lo que sigue va por el lote. */
#define LOTE "q 10 10 50 50 re W n Q "
/* La página con un hueco curvo y otro recto. */
#define HUECOS(x) "q 0 0 100 100 re 40.3 30.2 m 40 45 55 48 52.7 33 c h 20 60 m 40 58 l 28.4 71.7 l h W* n " x " Q"
/* En un sistema girado, para que las juntas no caigan en la rejilla. */
#define GIRO(x) "q .8 .6 -.6 .8 30.3 -10.2 cm " x " Q"
#define LEVE(x) "q .99995 .01 -.01 .99995 .3 .2 cm " x " Q"

#define CINCO "3.3 w 20 30 m 70 30 l S 20 33.3 m 70 33.3 l S 70 36.6 m 20 36.6 l S 20 39.9 m 70 39.9 l S 20 43.2 m 70 43.2 l S"
#define CINCO_UNA "16.5 w 20 36.6 m 70 36.6 l S"
/* Cinco hileras de ladrillos: cada una, cortada en un sitio. */
#define LADRILLOS "3.3 w 20 30 m 41.17 30 l S 41.17 30 m 70 30 l S 20 33.3 m 55.4 33.3 l S 55.4 33.3 m 70 33.3 l S " \
    "33.3 36.6 m 20 36.6 l S 33.3 36.6 m 70 36.6 l S 20 39.9 m 41.6 39.9 l S 41.6 39.9 m 70 39.9 l S 20 43.2 m 70 43.2 l S"
#define FINAS ".7 w 20 30 m 70 30 l S 20 30.7 m 70 30.7 l S 20 31.4 m 70 31.4 l S 20 32.1 m 70 32.1 l S"
#define FINAS_UNA "2.8 w 20 31.05 m 70 31.05 l S"
/* Cada una pisa media de la siguiente: dos capas al 60 % dejan el 16 % de lo de debajo. */
#define PISADAS "/A6 gs 6 w 20 30 m 70 30 l S 20 33 m 70 33 l S 20 36 m 70 36 l S"
#define PISADAS_SUELTAS "3 w /A6 gs 20 28.5 m 70 28.5 l S 20 37.5 m 70 37.5 l S 6 w /A84 gs 20 33 m 70 33 l S"
#define DE_LADO "20 w -900 30 m 900 30 l S -900 50 m 900 50 l S -900 70 m 900 70 l S"
#define DE_LADO_UNA "60 w -900 50 m 900 50 l S"

int main(void) {
    static const char recursos[] = "/ExtGState << /A6 << /CA .6 >> /A84 << /CA .84 >> >>";
    static const par pares[] = {
        {"en el eje", CINCO, CINCO_UNA, 137, 1},
        {"giradas", GIRO(CINCO), GIRO(CINCO_UNA), 200, 1},
        {"giradas, por el lote", LOTE GIRO(CINCO), GIRO(CINCO_UNA), 200, 1},
        {"giradas y translúcidas", "/A6 gs " GIRO(CINCO), "/A6 gs " GIRO(CINCO_UNA), 200, 1},
        {"casi en el eje", LEVE(CINCO), LEVE(CINCO_UNA), 200, 1},
        {"verticales", "q 0 1 -1 0 90.3 5.2 cm " CINCO " Q", "q 0 1 -1 0 90.3 5.2 cm " CINCO_UNA " Q", 137, 1},
        {"ladrillos", LADRILLOS, CINCO_UNA, 137, 1},
        {"ladrillos girados", GIRO(LADRILLOS), GIRO(CINCO_UNA), 200, 1},
        {"ladrillos girados y translúcidos, por el lote", LOTE "/A6 gs " GIRO(LADRILLOS), "/A6 gs " GIRO(CINCO_UNA), 200, 1},
        {"de más de un píxel", GIRO(FINAS), GIRO(FINAS_UNA), 200, 1},
        {"de más de un píxel, por el lote", LOTE GIRO(FINAS), GIRO(FINAS_UNA), 200, 1},
        {"se pisan", PISADAS, PISADAS_SUELTAS, 100, 1},
        {"de lado a lado", GIRO(DE_LADO), GIRO(DE_LADO_UNA), 200, 1},
        {"de lado a lado, translúcidas y por el lote", LOTE "/A6 gs " GIRO(DE_LADO), "/A6 gs " GIRO(DE_LADO_UNA), 200, 1},
        {"giradas, en un recorte", HUECOS(GIRO(CINCO)), HUECOS(GIRO(CINCO_UNA)), 200, 1},
        {"giradas y translúcidas, en un recorte", HUECOS("/A6 gs " GIRO(CINCO)), HUECOS("/A6 gs " GIRO(CINCO_UNA)), 200, 1},
        {"ladrillos girados, en un recorte", HUECOS(GIRO(LADRILLOS)), HUECOS(GIRO(CINCO_UNA)), 200, 1},
        {"de más de un píxel, en un recorte", HUECOS(GIRO(FINAS)), HUECOS(GIRO(FINAS_UNA)), 200, 1},
        {"de lado a lado, en un recorte", HUECOS(GIRO(DE_LADO)), HUECOS(GIRO(DE_LADO_UNA)), 200, 1},
        {"en un recorte que no quita nada", "q 0 0 100 100 re W n " GIRO(CINCO) " Q", GIRO(CINCO), 200, 0},
        {"dos veces la misma", "/A6 gs " GIRO("9 w 20 40 m 70 40 l S 70 40 m 20 40 l S"), "/A84 gs " GIRO("9 w 20 40 m 70 40 l S"),
         200, 1},
    };
    pares_correr("tramas", recursos, NULL, 0, pares, (int)(sizeof(pares) / sizeof(pares[0])));
    return fallos != 0;
}
