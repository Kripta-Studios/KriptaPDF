/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los pisos de las series de recortes parecidos (kripta_recortes_pisos.inc, Kripta Studios). Cada caso son
 * cientos de recortes, casi iguales de uno a otro y que encogen por vueltas, con rellenos en medio. Se dibuja de dos maneras:
 *  - tal cual: el motor los agrupa y se salta de una vez los que no cambian una franja;
 *  - con el primer vértice repetido en los recortes impares: el dibujo es el mismo, arista por arista, pero dos recortes
 *    seguidos nunca tienen los mismos vértices, así que no hay grupos y cada uno se mira en cada franja.
 * Tienen que dar los mismos bytes, con 1 y con 8 hilos. Los casos buscan que un grupo parezca seguro sin serlo: uno distinto
 * en medio, contornos que rozan lo vivo, huecos y puntas estrechas, el contorno al revés o empezado en otro vértice, lados
 * casi horizontales, vértices en la altura de las subfilas o fuera de la página, cruces a los que solo separa el redondeo,
 * coordenadas enormes, reglas que cambian y rellenos que no cubren la página. */
#include <math.h>

#include "prueba.h"

enum { LADO = 240, PASOS = 1024, VUELTA = 256 };

static uint32_t semilla;
static double azar(double a, double b) {
    semilla = semilla * 1664525u + 1013904223u;
    return a + (b - a) * (double)(semilla >> 8) / 16777216.0;
}

typedef struct caso {
    const char *que;
    int puntas;       /* de la estrella; negativo: polígono regular de -puntas lados */
    double punta;     /* radio de las puntas entre el de los valles */
    int salto;        /* > 1: el polígono une los vértices de salto en salto y se cruza */
    double r0, r1;    /* radio de los valles al principio y al final (página de 100) */
    double giro;      /* de toda la serie, en radianes */
    double temblor;   /* cada vértice se mueve al azar hasta esto */
    int distinto;     /* uno de cada tantos es otro recorte (0: ninguno) */
    int trampa;
    int relleno;      /* 0: la página; 1: ninguno salvo a veces; 2: a veces un rectángulo; 3: con alfa; 4: la página, con ruta */
    const char *regla[2]; /* cambia cada 300 recortes */
} caso;

enum { NADA, AL_REVES, OTRO_INICIO, ENORME, REJILLA, CASI_LLANO, IZQUIERDA, UN_VERTICE, DOS_VUELTAS, DOS_IGUALES, LLANO_SUBFILA, RENDIJA,
       MARGEN };

static int vertices(const caso *c, int i, double (*p)[2]) {
    const double pi = 3.14159265358979323846, v = (double)i / PASOS;
    /* En cada vuelta el radio baja desde algo más de lo que ya hay vivo: al principio los grupos pasan y al final cortan. */
    const double r = (c->r0 + (c->r1 - c->r0) * v) * (1.25 - 0.25 * (i % VUELTA) / VUELTA), giro = 0.1 + c->giro * v;
    const bool poligono = c->puntas < 0;
    if (c->trampa == RENDIJA) {
        /* Primero, la página con una rendija ancha; después, solo lo que hay a su izquierda, con el borde dentro de ella. */
        const double d = 2.0 * sin(0.01 * i);
        const double u[2][8][2] = {
            {{-5, -5}, {105, -5}, {105, 105}, {60 + d, 105}, {60 + d, 10}, {40 + d, 10}, {40 + d, 105}, {-5, 105}},
            {{-5, -5}, {50 + d, -5}, {50 + d, 50}, {50 + d, 105}, {-5, 105}, {-5, 50}, {-5, 20}, {-5, 10}}};
        memcpy(p, u[i >= PASOS / 2], sizeof u[0]);
        return 8;
    }
    if (c->trampa == MARGEN) {
        /* Dos lados casi horizontales, que cruzan una subfila dentro de la página: r0 px de medio ancho y r1 de medio alto. Los
         * dos primeros recortes dejan lo vivo a punta px del cruce; los demás se acercan a él. Lo que separa es el redondeo. */
        const double px = 100.0 / LADO, ya = 52.375, yb = 196.625, ancho = c->r0, alto = c->r1, hueco = c->punta;
        const double x = 131.7 - (i > 300 ? hueco * (1 + (double)i / PASOS) : 0.0);
        const double d = i == 0 ? hueco : 0.0; /* el primero, corrido: abajo a un lado y arriba al otro */
        const double u[4][2] = {
            {x + d - ancho, ya - alto}, {x + d + ancho, ya + alto}, {x - d + ancho, yb + alto}, {x - d - ancho, yb - alto}};
        for (int j = 0; j < 4; j++) {
            p[j][0] = px * u[j][0];
            p[j][1] = px * (u[j][1] + azar(-c->temblor, c->temblor));
        }
        return 4;
    }
    const int k = abs(c->puntas), n = c->salto > 1 || poligono ? k : 2 * k;
    const int vueltas = c->trampa == DOS_VUELTAS || c->trampa == DOS_IGUALES ? 2 : 1;
    const double cx = c->trampa == IZQUIERDA ? 4.0 : 50.0, cy = 50.0;
    for (int j = 0; j < n * vueltas; j++) {
        const double a = giro + (c->salto > 1 ? 2.0 * pi * j * c->salto / k : 2.0 * pi * j / n);
        double q = c->salto > 1 || poligono || j % 2 ? r : r * c->punta;
        if (j >= n && c->trampa == DOS_VUELTAS) q *= 0.6; /* la segunda va por dentro: con W* solo queda el anillo */
        if (c->trampa == ENORME && j % 4 == 0) q = i % 64 == 4 ? 2e8 : 1e5;
        p[j][0] = cx + q * cos(a) + azar(-c->temblor, c->temblor);
        p[j][1] = cy + q * sin(a) + azar(-c->temblor, c->temblor);
        if (c->trampa == REJILLA) { /* 240 px para 100: la altura de una subfila */
            p[j][0] = floor(p[j][0] * 9.6) / 9.6;
            p[j][1] = (floor(p[j][1] * 9.6) + 0.5) / 9.6;
        }
        if (c->trampa == LLANO_SUBFILA) { /* cada lado de los pares cruza una subfila con muy poca pendiente */
            const double s = (floor(p[j - j % 2][1] * 9.6) + 0.5) / 9.6;
            p[j][1] = j % 2 ? s + 1e-5 : s - 1e-5 * (i % 3);
        }
        if (c->trampa == CASI_LLANO && j % 2) p[j][1] = p[j - 1][1] + 1e-5 * (i % 7 - 3);
    }
    if (c->trampa == UN_VERTICE && i % 50 == 37) { /* un solo vértice que entra hasta el centro */
        p[3][0] = cx;
        p[3][1] = cy;
    }
    return n * vueltas;
}

static void contenido(texto *t, const caso *c, bool repetir) {
    static double p[256][2];
    semilla = 11u;
    for (int i = 0; i < PASOS; i++) {
        const int n = vertices(c, i, p);
        if (c->distinto && i % c->distinto == c->distinto / 2) {
            const double r = c->r0 + (c->r1 - c->r0) * i / PASOS;
            poner(t, "%.4f %.4f m %.4f %.4f l %.4f %.4f l h W n\n", 50.0 - 2.5 * r, 50.0 - 1.1 * r, 50.0 + 2.5 * r, 50.0 - 1.1 * r, 50.0,
                  50.0 + 2.5 * r);
        } else {
            const bool reves = c->trampa == AL_REVES && i % 11 == 5;
            const int ini = c->trampa == OTRO_INICIO ? i / 100 : 0;
            for (int j = 0; j < n; j++) {
                const double *q = p[(ini + (reves ? n - j : j)) % n];
                poner(t, "%.7f %.7f %s ", q[0], q[1], j ? "l" : "m");
                if (j == 0 && repetir && i % 2) poner(t, "%.7f %.7f l ", q[0], q[1]);
            }
            poner(t, "h %s n\n", c->regla[i / 300 % 2]);
        }
        poner(t, "%.3f %.3f %.3f rg ", azar(0.0, 1.0), azar(0.0, 1.0), azar(0.0, 1.0));
        const double x = azar(0.0, 80.0), y = azar(0.0, 80.0);
        if (c->relleno == 2 && i % 40 == 7) poner(t, "%.2f %.2f 37.3 21.7 re f\n", x, y);
        else if (c->relleno == 3 && i % 40 == 7) poner(t, "/T gs 0 0 100 100 re f /U gs\n");
        else if (c->relleno == 4) poner(t, "-1 -1 m 101 -1 l 101 101 l -1 101 l h f\n");
        else if (c->relleno != 1 || i % 90 == 17) poner(t, "0 0 100 100 re f\n");
    }
}

static uint8_t px[3][LADO * LADO * 4];

static void probar(const caso *c) {
    for (int repetir = 0; repetir < 2; repetir++) {
        texto t = {0};
        contenido(&t, c, repetir);
        pdf p = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R "
                       "/Resources << /ExtGState << /T << /ca 0.4 >> /U << /ca 1 >> >> >> >>");
        pdf_contenido(&p, t.b);
        pdf_acabar(&p);
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, LADO, LADO, 8, px[2 * repetir]);
        if (!repetir) dibujar(d, 0, LADO, LADO, 1, px[1]);
        bp_close(d);
        pdf_liberar(&p);
        free(t.b);
    }
    int blancos = 0, malos = 0;
    for (size_t i = 0; i < LADO * LADO; i++) {
        blancos += px[0][4 * i] == 255 && px[0][4 * i + 1] == 255 && px[0][4 * i + 2] == 255;
        malos += memcmp(&px[0][4 * i], &px[2][4 * i], 4) != 0;
    }
    COMPROBAR(malos == 0, "%s: %d píxeles distintos sin grupos", c->que, malos);
    COMPROBAR(memcmp(px[0], px[1], sizeof px[0]) == 0, "%s: distinto con 1 y con 8 hilos", c->que);
    COMPROBAR(blancos < LADO * LADO, "%s: en blanco", c->que);
}

int main(void) {
#define W2 {"W", "W"}
#define E2 {"W*", "W*"}
    static const caso casos[] = {
        {"estrella", 8, 1.4, 1, 60, 5, 0.8, 0, 0, NADA, 0, W2},
        {"estrella, W*", 8, 1.4, 1, 60, 5, 0.8, 0, 0, NADA, 0, E2},
        {"estrella que gira mucho", 7, 1.5, 1, 50, 8, 9.0, 0, 0, NADA, 0, W2},
        {"estrella que apenas encoge", 8, 1.4, 1, 40, 39, 0.02, 0, 0, NADA, 0, W2},
        {"puntas estrechas", 5, 5.0, 1, 30, 4, 0.5, 0, 0, NADA, 0, W2},
        {"muchas puntas", 30, 1.3, 1, 45, 10, 0.3, 0, 0, NADA, 0, W2},
        {"más vértices de los que se agrupan", 40, 1.3, 1, 45, 10, 0.3, 0, 0, NADA, 0, W2},
        {"polígono convexo", -9, 1, 1, 60, 5, 1.5, 0, 0, NADA, 0, W2},
        {"triángulo", -3, 1, 1, 90, 10, 1.0, 0, 0, NADA, 0, E2},
        {"rozan lo vivo", 8, 1.4, 1, 40, 36, 0.0, 0.06, 0, NADA, 0, W2},
        {"rozan lo vivo, menos", 6, 1.8, 1, 40, 38, 0.0, 0.005, 0, NADA, 0, E2},
        {"rozan lo vivo, convexo", -7, 1, 1, 45, 41, 0.0, 0.05, 0, NADA, 0, W2},
        {"uno distinto de cada 64", 8, 1.4, 1, 50, 15, 0.3, 0, 64, NADA, 0, W2},
        {"uno distinto de cada 150", 8, 1.4, 1, 50, 15, 0.3, 0, 150, NADA, 0, W2},
        {"un vértice que entra", 8, 1.4, 1, 50, 30, 0.1, 0, 0, UN_VERTICE, 0, W2},
        {"un vértice que entra, convexo", -9, 1, 1, 60, 40, 0.1, 0, 0, UN_VERTICE, 0, E2},
        {"al revés", 8, 1.4, 1, 50, 20, 0.2, 0, 0, AL_REVES, 0, W2},
        {"otro primer vértice", 8, 1.4, 1, 50, 20, 0.2, 0, 0, OTRO_INICIO, 0, W2},
        {"que se cruza, W", 7, 1, 3, 70, 20, 0.4, 0, 0, NADA, 0, W2},
        {"que se cruza, W*", 7, 1, 3, 70, 20, 0.4, 0, 0, NADA, 0, E2},
        {"que se cruza, las dos", 7, 1, 2, 70, 20, 0.4, 0, 0, NADA, 0, {"W", "W*"}},
        {"estrella, las dos reglas", 8, 1.4, 1, 60, 5, 0.8, 0, 0, NADA, 0, {"W", "W*"}},
        {"dos vueltas, las dos reglas", 6, 1.5, 1, 50, 20, 0.2, 0, 0, DOS_VUELTAS, 0, {"W", "W*"}},
        {"dos vueltas iguales, al cambiar a W* no queda nada", 6, 1.5, 1, 50, 20, 0.2, 0, 0, DOS_IGUALES, 0, {"W", "W*"}},
        {"dos vueltas, W", 6, 1.5, 1, 50, 20, 0.2, 0.02, 0, DOS_VUELTAS, 0, W2},
        {"dos vueltas, W*", 6, 1.5, 1, 50, 20, 0.2, 0.02, 0, DOS_VUELTAS, 0, E2},
        {"coordenadas enormes", 8, 1.4, 1, 40, 10, 0.0, 0, 0, ENORME, 0, W2},
        {"vértices en las subfilas", 8, 1.4, 1, 50, 20, 0.3, 0, 0, REJILLA, 0, W2},
        {"vértices en las subfilas, W*", 6, 2.2, 1, 40, 10, 0.3, 0, 0, REJILLA, 0, E2},
        {"lados casi horizontales", 8, 1.4, 1, 50, 20, 0.2, 0, 0, CASI_LLANO, 0, W2},
        {"lados casi horizontales en las subfilas", 8, 1.4, 1, 50, 20, 0.2, 0, 0, LLANO_SUBFILA, 0, W2},
        {"rendija, W", 4, 1, 1, 50, 50, 0, 0, 0, RENDIJA, 0, W2},
        {"rendija, W*", 4, 1, 1, 50, 50, 0, 0, 0, RENDIJA, 0, E2},
        {"a la izquierda de la página", 8, 1.6, 1, 60, 20, 0.3, 0, 0, IZQUIERDA, 0, W2},
        {"a la izquierda, en las subfilas", 5, 1.6, 1, 60, 40, 0.1, 0.01, 0, IZQUIERDA, 0, E2},
        {"casi sin rellenos", 8, 1.4, 1, 60, 10, 0.5, 0, 0, NADA, 1, W2},
        {"rellenos parciales", 8, 1.4, 1, 60, 10, 0.5, 0, 0, NADA, 2, W2},
        {"rellenos con alfa", 8, 1.4, 1, 60, 10, 0.5, 0, 0, NADA, 3, W2},
        {"rellenos con ruta", 8, 1.4, 1, 60, 10, 0.5, 0, 0, NADA, 4, E2},
        {"margen, 114 px", 4, 0.0538, 1, 114.2, 0.1177, 0, 1e-5, 0, MARGEN, 0, W2},
        {"margen, 24 px", 4, 7.83, 1, 23.6, 0.04925, 0, 1e-6, 0, MARGEN, 0, W2},
        {"margen, 1010 px", 4, 0.9613, 1, 1009.9, 2.317, 0, 1e-6, 0, MARGEN, 0, W2},
        {"margen, 121 px", 4, 0.01857, 1, 120.6, 0.0997, 0, 0, 0, MARGEN, 0, W2},
        {"margen, 1627 px", 4, 0.2303, 1, 1626.9, 0.4795, 0, 1e-6, 0, MARGEN, 0, W2},
        {"margen, 505 px", 4, 0.4293, 1, 505.2, 1.934, 0, 1e-5, 0, MARGEN, 0, W2},
        {"margen, 56 px", 4, 2.434, 1, 56.4, 0.02261, 0, 0, 0, MARGEN, 0, W2},
        {"margen, 183 px", 4, 0.0769, 1, 183.4, 0.0274, 0, 1e-6, 0, MARGEN, 0, W2},
        {"margen, 21875 px", 4, 0.00682, 1, 21874.8, 5.7656, 0, 1e-5, 0, MARGEN, 0, W2},
    };
    for (size_t i = 0; i < sizeof casos / sizeof casos[0]; i++) probar(&casos[i]);
    return resultado("recortes_pisos");
}
