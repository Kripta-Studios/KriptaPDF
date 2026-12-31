/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los remates a tope y cuadrados con la unión redonda (Kripta Studios): el círculo de la unión no sobresale del
 * extremo de un trazo abierto (ISO 32000-1, 8.4.3.3 y 8.4.3.4). Cada par es el contorno relleno y el trazo. Sale con 0 si
 * todo va bien. */
#include "pares.h"

#define K "0.5522847498"
/* el círculo de la unión en (55, 25), de radio 5 */
#define UNION "q 5 0 0 5 55 25 cm 1 0 m 1 " K " " K " 1 0 1 c -" K " 1 -1 " K " -1 0 c -1 -" K " -" K " -1 0 -1 c " K \
    " -1 1 -" K " 1 0 c f Q "
#define ANGULO "10 25 m 55 25 l 55 80 l S "
/* los dos brazos y el cuarto de círculo de fuera, en un solo relleno */
#define UNIDO "10 20 m 55 20 l 57.761424 20 60 22.238576 60 25 c 60 80 l 50 80 l 50 30 l 10 30 l f "

static const par pares[] = {
    {"a tope", "10 20 45 10 re 50 25 10 55 re f " UNION, "10 w 0 J 1 j " ANGULO, 200, 12},
    {"cuadrado", "5 20 50 10 re 50 25 10 60 re f " UNION, "10 w 2 J 1 j " ANGULO, 200, 12},
    {"a tope, con alfa", "/A gs " UNIDO, "/A gs 10 w 0 J 1 j " ANGULO, 200, 12},
    {"primer tramo más corto que el grosor", "30 40 50 20 re f", "20 w 0 J 1 j 30 50 m 31 50 l 80 50 l S", 200, 0},
    {"último tramo más corto que el grosor", "30 40 50 20 re f", "20 w 0 J 1 j 30 50 m 78 50 l 80 50 l S", 200, 0},
    {"extremos inclinados", "q .8 .6 -.6 .8 40 -10 cm 20 30 60 10 re f Q",
     "q .8 .6 -.6 .8 40 -10 cm 10 w 0 J 1 j 20 35 m 40 35 l 80 35 l S Q", 200, 1},
    {"uno abierto y otro cerrado en el mismo trazo", "q 0 70 100 30 re W n 15 75 20 10 re f Q",
     "q 0 70 100 30 re W n 10 w 0 J 1 j 15 80 m 20 80 l 35 80 l 35 30 30 20 re S Q", 200, 0},
};

int main(void) {
    pares_correr("remates", "/ExtGState << /A << /CA .6 /ca .6 >> >>", NULL, 0, pares, sizeof(pares) / sizeof(pares[0]));
    return fallos != 0;
}
