/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los recortes de varios tramos por horizontal (kripta_recortes_varios.inc, Kripta Studios). Cada caso son
 * PASOS recortes seguidos y anidados, con rellenos en medio, que se dibujan de dos maneras:
 *  - seguidos: se guardan todos y se ejecutan por franjas, fila a fila;
 *  - con BT ET detrás de cada relleno, que no pinta nada pero no se puede diferir: el lote se cierra ahí, así que cada
 *    recorte es el primero del suyo y va por el camino general, sobre la máscara de la página.
 * Tienen que dar lo mismo (a lo sumo un nivel, por el redondeo de los colores al mezclar) y, los seguidos, igual con 1 y
 * con 8 hilos. Los casos: estrellas con pocas y con muchas puntas, con W, con W* y alternando; con un agujero; polígonos que
 * se cruzan; lados paralelos a los ejes en mitades de píxel; recortes que se salen de la página; vértices al azar;
 * alternados con círculos y convexos; y rellenos con alfa, parciales o ninguno. Todos llevan un cuadrado aparte: con más de
 * un trayecto, un recorte nunca es de un solo tramo, que guarda la parte viva con fracciones y no como el camino general.
 * Por eso los alternados con círculos o convexos solo se comparan entre hilos. */
#include <math.h>

#include "prueba.h"

enum { LADO = 200, PASOS = 60 };

typedef enum { ESTRELLA, AGUJERO, CRUZADO, EJES, FUERA, AZAR, FORMAS } forma;

static uint32_t semilla;
static double azar(double a, double b) {
    semilla = semilla * 1664525u + 1013904223u;
    return a + (b - a) * (double)(semilla >> 8) / 16777216.0;
}

/* Estrella de k puntas (2 k lados) con los valles a r y las puntas a r * punta; con salto > 1, el polígono de k vértices que
 * los une de salto en salto. */
static void estrella(texto *t, double cx, double cy, double r, double punta, int k, int salto, double giro, int sentido) {
    const double pi = 3.14159265358979323846;
    const int n = salto > 1 ? k : 2 * k;
    for (int i = 0; i < n; i++) {
        double a = giro + sentido * (salto > 1 ? 2.0 * pi * i * salto / k : pi * i / k);
        double q = salto > 1 || i % 2 ? r : r * punta;
        poner(t, "%.3f %.3f %s ", cx + q * cos(a), cy + q * sin(a), i ? "l" : "m");
    }
    poner(t, "h ");
}

static void trayecto(texto *t, forma f, int puntas, int i) {
    double v = (double)i / PASOS, cx = 50.0 + 2.0 * cos(9.0 * v), cy = 50.0 + 2.0 * sin(9.0 * v), r = 44.0 - 25.0 * v;
    switch (f) {
    case ESTRELLA: estrella(t, cx, cy, r, 1.3, puntas, 1, 0.5 * v, 1); break;
    case AGUJERO:
        estrella(t, cx, cy, r, 1.2, puntas, 1, 0.5 * v, 1);
        estrella(t, 50.0, 50.0, 2.0 + 8.0 * v, 1.6, 5, 1, -v, -1);
        break;
    case CRUZADO: estrella(t, cx, cy, r + 5.0, 1.0, puntas, 3, 0.2 * v, 1); break;
    case EJES: {
        double d = 0.125 * i;
        poner(t, "%.3f 5 30 90 re %.3f %.3f 40.25 %.3f re ", 5.0 + d, 50.25 + d, 10.0 + d, 80.0 - d);
        break;
    }
    case FUERA: estrella(t, 5.0 + v, 96.0 - v, 120.0 - 50.0 * v, 1.5, puntas, 1, v, 1); break;
    default:
        for (int k = 0; k < puntas; k++) poner(t, "%.2f %.2f %s ", azar(-60.0, 160.0), azar(-60.0, 160.0), k ? "l" : "m");
        poner(t, "h ");
    }
}

typedef struct caso {
    const char *que;
    forma f;
    int puntas;
    const char *regla[2]; /* los pasos pares y los impares */
    int otros;            /* 1: los impares, un círculo; 2: un hexágono */
    int relleno;          /* 0: la página; 1: con alfa; 2: a veces un rectángulo; 3: casi nunca */
} caso;

static void contenido(texto *t, const caso *c, int partir) {
    semilla = 7u;
    for (int i = 0; i < PASOS; i++) {
        double r = 47.0 - 25.0 * i / PASOS, h = 0.5522847498 * r;
        if (c->f == AZAR && i % 3 == 0) poner(t, "%sq ", i ? "Q " : "");
        if (c->otros == 1 && i % 2) {
            poner(t, "%.3f 50 m %.3f %.3f %.3f %.3f 50 %.3f c %.3f %.3f %.3f %.3f %.3f 50 c ", 50 + r, 50 + r, 50 + h, 50 + h,
                  50 + r, 50 + r, 50 - h, 50 + r, 50 - r, 50 + h, 50 - r);
            poner(t, "%.3f %.3f %.3f %.3f 50 %.3f c %.3f %.3f %.3f %.3f %.3f 50 c W n ", 50 - r, 50 - h, 50 - h, 50 - r, 50 - r,
                  50 + h, 50 - r, 50 + r, 50 - h, 50 + r);
        } else if (c->otros == 2 && i % 2) {
            estrella(t, 50.0, 50.0, r, 1.0, 3, 1, 0.01 * i, 1);
            poner(t, "W n ");
        } else {
            trayecto(t, c->f, c->puntas, i);
            poner(t, "48 48 3.7 3.3 re %s n ", c->regla[i % 2]);
        }
        poner(t, "%.3f %.3f %.3f rg ", azar(0.0, 1.0), azar(0.0, 1.0), azar(0.0, 1.0));
        double x = azar(0.0, 80.0), y = azar(0.0, 80.0);
        if (c->relleno == 2 && i % 3) poner(t, "%.2f %.2f 37.3 21.7 re f\n", x, y);
        else if (c->relleno != 3 || i % 10 == 9) poner(t, "%s0 0 100 100 re f\n", c->relleno == 1 ? "/T gs " : "");
        if (partir) poner(t, "BT ET\n");
    }
    if (c->f == AZAR) poner(t, "Q");
}

static uint8_t px[3][LADO * LADO * 4];

static void probar(const caso *c) {
    for (int partir = 0; partir < 2; partir++) {
        texto t = {0};
        contenido(&t, c, partir);
        pdf p = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R "
                       "/Resources << /ExtGState << /T << /ca 0.4 >> >> >> >>");
        pdf_contenido(&p, t.b);
        pdf_acabar(&p);
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, LADO, LADO, 8, px[2 * partir]);
        if (!partir) dibujar(d, 0, LADO, LADO, 1, px[1]);
        bp_close(d);
        pdf_liberar(&p);
        free(t.b);
    }
    COMPROBAR(memcmp(px[0], px[1], sizeof px[0]) == 0, "%s: distinto con 1 y con 8 hilos", c->que);
    if (c->otros) return;
    int malos = 0;
    for (size_t i = 0; i < sizeof px[0]; i++) malos += abs((int)px[0][i] - (int)px[2][i]) > 1;
    COMPROBAR(malos == 0, "%s: %d canales distintos de los del camino general", c->que, malos);
}

int main(void) {
    static const caso casos[] = {
        {"estrella de 8 puntas, W", ESTRELLA, 8, {"W", "W"}, 0, 0},
        {"estrella de 3 puntas, W*", ESTRELLA, 3, {"W*", "W*"}, 0, 0},
        {"estrella de 70 puntas", ESTRELLA, 70, {"W", "W*"}, 0, 0},
        {"estrella con agujero, W", AGUJERO, 8, {"W", "W"}, 0, 0},
        {"estrella con agujero, W*", AGUJERO, 7, {"W*", "W*"}, 0, 0},
        {"polígono que se cruza, W", CRUZADO, 7, {"W", "W"}, 0, 0},
        {"polígono que se cruza, W*", CRUZADO, 7, {"W*", "W*"}, 0, 0},
        {"polígono que se cruza, las dos", CRUZADO, 8, {"W", "W*"}, 0, 0},
        {"dos rectángulos", EJES, 0, {"W", "W*"}, 0, 0},
        {"estrella que se sale de la página", FUERA, 7, {"W", "W*"}, 0, 0},
        {"vértices al azar", AZAR, 9, {"W", "W*"}, 0, 0},
        {"muchos vértices al azar", AZAR, 40, {"W*", "W"}, 0, 0},
        {"alternada con círculos", ESTRELLA, 8, {"W", "W"}, 1, 0},
        {"alternada con hexágonos", ESTRELLA, 8, {"W", "W"}, 2, 0},
        {"alternada con círculos, rellenos parciales", ESTRELLA, 8, {"W", "W"}, 1, 2},
        {"alternada con hexágonos, casi sin rellenos", ESTRELLA, 8, {"W", "W"}, 2, 3},
        {"rellenos con alfa", ESTRELLA, 8, {"W", "W*"}, 0, 1},
        {"rellenos parciales", AGUJERO, 6, {"W", "W*"}, 0, 2},
        {"casi sin rellenos", ESTRELLA, 8, {"W", "W"}, 0, 3},
    };
    for (size_t i = 0; i < sizeof casos / sizeof casos[0]; i++) probar(&casos[i]);
    return resultado("recortes_varios");
}
