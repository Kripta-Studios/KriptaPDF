/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los guiones en las esquinas (Kripta Studios). El patrón arranca en el primer punto del subtrayecto y sigue el
 * orden en que está escrito (ISO 32000-1, 8.4.3.6), también en un rectángulo de `re`, que es m l l l h desde (x, y)
 * (8.5.2.1). Cada par es el guion relleno y el contorno con guiones. Sale con 0 si todo va bien. */
#include "pares.h"

/* un guion de 30 en un contorno de 50 de lado y 10 de grosor, en cada extremo de cada lado: por el nombre, desde qué
 * esquina (abajo o arriba, izquierda o derecha) y hacia dónde */
#define G " 10 w [30 500] 0 d "
#define AI_D "15 10 30 10 re f "
#define AI_A "10 15 10 30 re f "
#define AD_I "35 10 30 10 re f "
#define AD_A "60 15 10 30 re f "
#define RI_D "15 60 30 10 re f "
#define RI_A "10 35 10 30 re f "
#define RD_I "35 60 30 10 re f "
#define RD_A "60 35 10 30 re f "
#define V(a, b, c, d) a " m " b " l " c " l " d " l h S "
#define AI "15 15"
#define AD "65 15"
#define RI "15 65"
#define RD "65 65"

static const par pares[] = {
    {"re", AI_D, G "15 15 50 50 re S", 200, 0},
    {"re, anchura negativa", AD_I, G "65 15 -50 50 re S", 200, 0},
    {"re, altura negativa", RI_D, G "15 65 50 -50 re S", 200, 0},
    {"re, las dos negativas", RD_I, G "65 65 -50 -50 re S", 200, 0},
    {"re sin anchura", AI_A, G "15 15 0 50 re S", 200, 0},
    {"re sin altura, hacia la izquierda", AD_I, G "65 15 -50 0 re S", 200, 0},
    {"líneas, abajo a la izquierda", AI_D, G V(AI, AD, RD, RI), 200, 0},
    {"líneas, abajo a la izquierda, horario", AI_A, G V(AI, RI, RD, AD), 200, 0},
    {"líneas, abajo a la derecha", AD_A, G V(AD, RD, RI, AI), 200, 0},
    {"líneas, abajo a la derecha, horario", AD_I, G V(AD, AI, RI, RD), 200, 0},
    {"líneas, arriba a la derecha", RD_I, G V(RD, RI, AI, AD), 200, 0},
    {"líneas, arriba a la derecha, horario", RD_A, G V(RD, AD, AI, RI), 200, 0},
    {"líneas, arriba a la izquierda", RI_A, G V(RI, AI, AD, RD), 200, 0},
    {"líneas, arriba a la izquierda, horario", RI_D, G V(RI, RD, AD, AI), 200, 0},
    {"empieza en mitad de un lado", "40 10 15 10 re f", "10 w [15 500] 0 d 40 15 m 65 15 l 65 65 l 15 65 l 15 15 l h S", 200, 0},
    {"empieza en mitad de un lado vertical", "60 40 10 15 re f",
     "10 w [15 500] 0 d 65 40 m 65 65 l 15 65 l 15 15 l 65 15 l h S", 200, 0},
    {"fase", "25 10 20 10 re f", "10 w [40 500] 20 d 25 15 40 50 re S", 200, 0},
    {"eje y reflejado", RI_D, "q 1 0 0 -1 0 80 cm" G "15 15 50 50 re S Q", 200, 0},
    {"eje x reflejado, líneas", AD_I, "q -1 0 0 1 80 0 cm" G V(AI, AD, RD, RI) "Q", 200, 0},
    {"girado 90 grados", AD_A, "q 0 1 -1 0 80 0 cm" G "15 15 50 50 re S Q", 200, 0},
    {"girado 180 grados, a la mitad", RD_I, "q -.5 0 0 -.5 80 80 cm 20 w [60 1000] 0 d 30 30 100 100 re S Q", 200, 0},
    {"dos rectángulos", AI_D "80 10 10 30 re f", G "15 15 50 50 re 85 10 m 85 90 l 95 90 l 95 10 l h S", 200, 0},
    {"tras otro subtrayecto", "10 85 30 10 re f " AI_D, G "10 90 m 90 90 l 15 15 50 50 re S", 200, 0},
    {"con recorte", "q 20 0 80 100 re W n " AD_I "Q", "q 20 0 80 100 re W n" G "65 15 -50 50 re S Q", 200, 0},
    {"recorte pendiente", AI_D, G "15 15 50 50 re W S", 200, 0},
};

int main(void) {
    pares_correr("guiones_esquinas", "", NULL, 0, pares, sizeof(pares) / sizeof(pares[0]));
    char *a = pares_largo("q 0 g Q ", AD_I RD_A), *b = pares_largo("q 0 g Q ", "q" G "65 15 -50 50 re S " V(RD, AD, AI, RI) "Q ");
    const par largo[] = {{"contenido por trozos", a, b, 200, 0}};
    pares_correr("guiones_esquinas, por trozos", "", NULL, 0, largo, 1);
    free(a);
    free(b);
    return fallos != 0;
}
