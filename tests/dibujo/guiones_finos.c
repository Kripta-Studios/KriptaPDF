/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los guiones que no llenan un píxel (Kripta Studios; ISO 32000-1, 8.4.3.6): cada píxel lleva la parte de él que
 * cubren todos los guiones que lo tocan. Mirando solo el centro del píxel, o cada guion por su cuenta, un patrón de menos de
 * un píxel sale macizo, a rayas o no sale. Aquí se mide en rectas horizontales y verticales píxel a píxel, y en oblicuas por
 * trozos, con el patrón empezado en cualquier parte. Y la tinta de los puntos y los guiones cortos con remate redondo, y un
 * píxel en el que se cruzan los bordes de dos guiones. Sale con 0 si todo va bien. */
#include "prueba.h"

#include <math.h>

#define LADO 200
#define PI 3.14159265358979323846

typedef struct caso {
    double w, d[4];
    int n;           /* de d */
    double fase, x0; /* donde empieza la recta */
    int modo;        /* 0: horizontal; 1: vertical; 2: oblicua; 3: horizontal en dos tramos, con un vértice sobre ella */
} caso;

static const caso casos[] = {
    {4, {.5, .5}, 2, 0, 20, 0},         {4, {.5, .5}, 2, 0, 20.13, 0},       {4, {.5, .5}, 2, .2, 20, 1},
    {4, {.3, .7}, 2, 0, 20.5, 0},       {4, {.7, .3}, 2, 0, 20.5, 1},        {3, {.9, .9}, 2, 0, 20.13, 0},
    {6, {.4, 1.7}, 2, 0, 20.31, 0},     {6, {1.7, .4}, 2, .9, 20.31, 1},     {3, {.8}, 1, 0, 20.2, 0},
    {5, {.6, .2, 2.5, .8}, 4, 0, 20, 0}, {4, {2, 2}, 2, 0, 20.5, 0},         {4, {1, 1}, 2, 0, 20.5, 0},
    {4, {1, 1}, 2, 0, 20.5, 1},         {4, {1, 3}, 2, .5, 20, 0},           {3, {1.5, 1.5}, 2, 0, 20.25, 1},
    {1.4, {.5, .5}, 2, 0, 20.13, 0},    {1, {.3, .7}, 2, 0, 20.5, 1},        {.5, {.6, .6}, 2, 0, 20.13, 0},
    {4, {.5, .5}, 2, 0, 20, 2},         {3, {.3, .9}, 2, 0, 20, 2},          {1.2, {.7, .4}, 2, 0, 20, 2},
    {.6, {.5, .8}, 2, 0, 20, 2},        {4, {.5, .5}, 2, 0, 20.13, 3},       {3, {.3, .9}, 2, 0, 20.3, 3},
};
#define CASOS ((int)(sizeof(casos) / sizeof(casos[0])))

/* Remate redondo: el grosor y el largo del guion, cada 10 píxeles. */
static const double redondos[][2] = {{1.2, 0}, {1.6, 0}, {2, 0}, {2.4, 0}, {3, 0}, {5, 0}, {2, .5}, {3, .5}, {3, 2}, {5, 1}, {2, 3}};
#define REDONDOS ((int)(sizeof(redondos) / sizeof(redondos[0])))

/* Un trazo cerrado: su último guion mide 1,66 y acaba en la esquina (10, 40), donde empieza el primero. Del píxel (9, 41) solo
 * cubre el último, con su corte, que está a 5,7° de la horizontal: 0,723. Dentro de esa fila cruza el lado del primero. */
static const char cruce[] = "6 w [14 2 .4 3.6] 0 d 10 40 m 120 40 l 190 180 l 20 140 l s";

/* Lo que cubren los guiones de c de [a, b], medido desde el principio de la recta, que mide `largo`. */
static double cubre(const caso *c, double a, double b, double largo) {
    a = fmax(a, 0);
    b = fmin(b, largo);
    double p = -c->fase, suma = 0;
    for (int i = 0; p < b; i++) {
        const double q = p + c->d[i % c->n];
        if (i % 2 == 0) suma += fmax(fmin(q, b) - fmax(p, a), 0);
        p = q;
    }
    return suma;
}

int main(void) {
    pdf o = {0};
    const int paginas = CASOS + REDONDOS + 1;
    pdf_arbol(&o, paginas, 3, 2);
    for (int i = 0; i < paginas; i++) {
        texto t = {0};
        if (i < CASOS) {
            const caso *c = &casos[i];
            poner(&t, "%g w [", c->w);
            for (int k = 0; k < c->n; k++) poner(&t, "%g ", c->d[k]);
            poner(&t, "] %g d ", c->fase);
            if (c->modo == 0) poner(&t, "%g 100 m 180 100 l S", c->x0);
            if (c->modo == 1) poner(&t, "100 %g m 100 180 l S", c->x0);
            if (c->modo == 2) poner(&t, "%g 30 m 180 150 l S", c->x0);
            if (c->modo == 3) poner(&t, "%g 100 m 90.4 100 l 180 100 l S", c->x0);
        } else if (i == paginas - 1) {
            poner(&t, "%s", cruce);
        } else {
            poner(&t, "%g w 1 J [%g %g] 0 d 20.3 100 m 170 100 l S", redondos[i - CASOS][0], redondos[i - CASOS][1], 10 - redondos[i - CASOS][1]);
        }
        pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R >>", LADO, LADO, 4 + 2 * i);
        pdf_contenido(&o, t.b);
        free(t.b);
    }
    pdf_acabar(&o);
    bp_doc *d = pdf_abrir(&o);
    static uint8_t im[LADO * LADO * 4];
#define TINTA(x, y) ((255 - im[4 * ((LADO - 1 - (y)) * LADO + (x))]) / 255.0) /* y hacia arriba, como en la página */
    for (int i = 0; i < CASOS; i++) {
        const caso *c = &casos[i];
        dibujar_igual(d, i, LADO, im);
        double peor = 0, debe = 0, hay = 0;
        if (c->modo != 2) {
            for (int y = 90; y < 110; y++) {
                const double alto = fmax(fmin(y + 1, 100 + c->w / 2) - fmax(y, 100 - c->w / 2), 0);
                for (int x = 0; x < LADO; x++) {
                    /* Una línea de menos de un píxel se reparte en uno entero (8.4.3.2): se mira su suma. */
                    const double v = c->modo == 1 ? TINTA(y, x) : TINTA(x, y), r = alto * cubre(c, x - c->x0, x + 1 - c->x0, 180 - c->x0);
                    debe += r;
                    hay += v;
                    if (c->w >= 1 && fabs(v - r) > fabs(peor)) peor = v - r;
                }
            }
            COMPROBAR(fabs(peor) <= 0.035, "caso %d: un píxel se desvía %.3f", i, peor);
        } else { /* por trozos de 16 píxeles de ancho, que son varias vueltas */
            const double dx = 180 - c->x0, dy = 120, largo = hypot(dx, dy), k = largo / dx;
            for (int x = 40; x < 152; x += 16) {
                double s = 0;
                for (int y = 0; y < LADO; y++) {
                    for (int l = 0; l < 16; l++) s += TINTA(x + l, y);
                }
                const double r = c->w * cubre(c, (x - c->x0) * k, (x + 16 - c->x0) * k, largo);
                debe += r;
                hay += s;
                if (fabs(s / r - 1) > fabs(peor)) peor = s / r - 1;
            }
            COMPROBAR(fabs(peor) <= 0.08, "caso %d: un trozo se desvía %.3f", i, peor);
        }
        COMPROBAR(fabs(hay / debe - 1) <= 0.02, "caso %d: hay %.2f de tinta y son %.2f", i, hay, debe);
    }
    for (int i = 0; i < REDONDOS; i++) {
        const double w = redondos[i][0], r = w / 2, debe = 15 * (PI * r * r + w * redondos[i][1]);
        dibujar_igual(d, CASOS + i, LADO, im);
        double hay = 0;
        for (int y = 0; y < LADO; y++) {
            for (int x = 0; x < LADO; x++) hay += TINTA(x, y);
        }
        COMPROBAR(fabs(hay / debe - 1) <= 0.05, "redondo de %g con guion de %g: hay %.2f de tinta y son %.2f", w, redondos[i][1], hay, debe);
    }
    dibujar_igual(d, paginas - 1, LADO, im);
    COMPROBAR(fabs(TINTA(9, 41) - 0.723) <= 0.02, "dos bordes que se cruzan en una fila: %.3f y son 0.723", TINTA(9, 41));
    bp_close(d);
    pdf_liberar(&o);
    return resultado("guiones finos");
}
