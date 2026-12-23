/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los guiones en las esquinas (Kripta Studios). El patrón arranca en el primer punto del subtrayecto y sigue el
 * orden en que está escrito (ISO 32000-1, 8.4.3.6), también en un rectángulo de `re`, que es m l l l h desde (x, y)
 * (8.5.2.1), y un guion que dobla un vértice lleva en él la unión de /LJ. Cada par es el guion relleno y el contorno
 * con guiones. Sale con 0 si todo va bien. */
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
/* un guion más largo que el trazo, que dobla sus vértices, y los contornos que tiene que dar */
#define UNO "[900 7] 0 d "
#define ANGULO "10 25 m 55 25 l 55 80 l S "
#define DOBLA_F "10 20 50 10 re 50 20 10 60 re f"
#define BISEL(x, y) x " 20 m 55 20 l 60 25 l 60 " y " l 50 " y " l 50 30 l " x " 30 l f "
/* el primer guion dobla en (80, 30) y el segundo, recto, lo cruza en (45, 30) */
#define CRUZA "[100 75 60 500] 0 d 10 30 m 80 30 l 80 90 l 45 90 l 45 5 l S"
#define CRUZA_F "10 25 75 10 re 75 25 10 35 re 40 20 10 60 re f"
#define CRUZ "[60 500] 0 d 10 50 m 90 50 l 50 10 m 50 90 l S"
#define CRUZ_F "10 45 60 10 re 45 10 10 60 re f"
#define FONDO "q .8 .9 .3 rg 0 0 100 100 re f Q "
#define K "0.5522847498"
#define REDONDO(x, y) "q 5 0 0 5 " x " " y " cm 1 0 m 1 " K " " K " 1 0 1 c -" K " 1 -1 " K " -1 0 c " \
    "-1 -" K " -" K " -1 0 -1 c " K " -1 1 -" K " 1 0 c f Q "
#define AGUDO "20 20 m 60 30 l 20 40 l S "
#define AGUDO_F(punta) "20.97014 16.11943 m " punta \
    "20.97014 43.88057 l 19.02986 36.11943 l 43.50758 30 l 19.02986 23.88057 l f"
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
    {"empieza en mitad de un lado", "40 10 15 10 re f",
     "10 w [15 500] 0 d 40 15 m 65 15 l 65 65 l 15 65 l 15 15 l h S", 200, 0},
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
    {"dobla en inglete", DOBLA_F, "10 w " UNO ANGULO, 200, 0},
    {"dobla en bisel", BISEL("10", "80"), "10 w 2 j " UNO ANGULO, 200, 1},
    {"dobla con unión redonda", BISEL("10", "80") REDONDO("55", "25"), "10 w 1 j " UNO ANGULO, 200, 12},
    {"dobla con remate redondo", DOBLA_F " " REDONDO("10", "25") REDONDO("55", "80"), "10 w 1 J " UNO ANGULO, 200, 12},
    {"dobla con remate cuadrado, en bisel", BISEL("5", "85"), "10 w 2 J 2 j " UNO ANGULO, 200, 1},
    {"inglete que cabe en el límite", AGUDO_F("76.49242 30 l "), "8 w " UNO AGUDO, 200, 1},
    {"inglete que no cabe", AGUDO_F("60.97014 26.11943 l 60.97014 33.88057 l "), "8 w 2 M " UNO AGUDO, 200, 1},
    {"dobla, con alfa", "/A gs " DOBLA_F, "/A gs 10 w " UNO ANGULO, 200, 1},
    {"guion recto que cruza a otro que dobla, con alfa", "/A gs " CRUZA_F, "/A gs 10 w " CRUZA, 200, 1},
    {"lo mismo, con otro modo de fusión", FONDO "q .5 1 .5 rg /M gs " CRUZA_F " Q",
     FONDO "q .5 1 .5 RG /M gs 10 w " CRUZA " Q", 200, 1},
    {"guiones rectos que se cruzan, con alfa", "/A gs " CRUZ_F, "/A gs 10 w " CRUZ, 200, 1},
    {"lo mismo, con otro modo de fusión", FONDO "q .5 1 .5 rg /M gs " CRUZ_F " Q",
     FONDO "q .5 1 .5 RG /M gs 10 w " CRUZ " Q", 200, 1},
    {"lo mismo, finos", "/A gs 10 49.5 60 1 re 49.5 10 1 60 re f", "/A gs 1 w " CRUZ, 200, 1},
    {"patrón largo, guiones rectos que se cruzan, con alfa", "/A gs " CRUZ_F,
     "/A gs 10 w [60 500 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18] 0 d 10 50 m 90 50 l 50 10 m 50 90 l S", 200, 1},
    {"remates que se pisan, con alfa", "/A gs 5 45 85 10 re f", "/A gs 10 w 2 J [15 5] 0 d 10 50 m 85 50 l S", 200, 1},
    {"dobla tres esquinas y no cierra", "15 10 55 10 re 60 10 10 60 re 10 60 60 10 re 10 15 10 55 re f",
     "10 w " UNO "15 15 50 50 re S", 200, 0},
    {"dos guiones, uno dobla", "10 20 15 10 re 35 20 25 10 re 50 20 10 30 re 50 60 10 15 re f",
     "10 w [15 10 45 10] 0 d " ANGULO, 200, 0},
    {"patrón largo", DOBLA_F, "10 w [900 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18] 0 d " ANGULO, 200, 0},
    {"acaba en el vértice", "10 20 45 10 re 50 45 10 35 re f", "10 w [45 20] 0 d " ANGULO, 200, 0},
    {"dos subtrayectos que se tocan", "10 20 45 10 re 50 25 10 55 re f",
     "10 w " UNO "10 25 m 55 25 l 55 25 m 55 80 l S", 200, 0},
    {"recorte pendiente", AI_D, G "15 15 50 50 re W S", 200, 0},
};

int main(void) {
    pares_correr("guiones_esquinas", "/ExtGState << /A << /CA .6 /ca .6 >> /M << /BM /Multiply >> >>", NULL, 0, pares,
                 sizeof(pares) / sizeof(pares[0]));
    char *a = pares_largo("q 0 g Q ", AD_I RD_A), *b = pares_largo("q 0 g Q ",
        "q" G "65 15 -50 50 re S " V(RD, AD, AI, RI) "Q ");
    char *e = pares_largo("q 0 g Q ", "/A gs .9 w 10 50 m 70 50 l 50 10 m 50 70 l S");
    char *g = pares_largo("q 0 g Q ", "/A gs .9 w " CRUZ);
    const par largo[] = {
        {"contenido por trozos", a, b, 200, 0},
        {"por trozos, guiones finos que se cruzan, con alfa", e, g, 200, 20},
    };
    pares_correr("guiones_esquinas, por trozos", "/ExtGState << /A << /CA .6 >> >>", NULL, 0, largo, 2);
    free(e);
    free(g);
    free(a);
    free(b);
    return fallos != 0;
}
