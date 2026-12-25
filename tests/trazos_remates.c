/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del borde de los trazos con cualquier remate y unión (Kripta Studios; ISO 32000-1, 8.4.3.3, 8.4.3.4 y 8.4.3.6): cada
 * píxel lleva la parte de su área que cubre el trazo, sea una quebrada, una recta suelta o los guiones de una y otra. La
 * referencia se calcula aquí, con muestras y sin el motor. Sale con 0 si todo va bien. */
#include "prueba.h"

#include <math.h>

#define LADO 100
#define MUESTRAS 32 /* por lado de píxel */
#define TOL 9       /* las muestras y la flecha de los arcos */

typedef struct punto {
    double x, y;
} punto;

typedef struct figura {
    punto p[8];
    int n;
    double w;
    int cap, join;
} figura;

static double cruz(punto a, punto b, punto c) { return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x); }

static bool en_triangulo(punto q, punto a, punto b, punto c) {
    const double u = cruz(a, b, q), v = cruz(b, c, q), w = cruz(c, a, q);
    return (u >= 0 && v >= 0 && w >= 0) || (u <= 0 && v <= 0 && w <= 0);
}

/* ¿Está q en el trazo de la quebrada abierta f? */
static bool dentro(const figura *f, punto q) {
    const double h = f->w / 2;
    for (int i = 0; i + 1 < f->n; i++) {
        const punto a = f->p[i], b = f->p[i + 1];
        const double l = hypot(b.x - a.x, b.y - a.y), ux = (b.x - a.x) / l, uy = (b.y - a.y) / l;
        const double t = (q.x - a.x) * ux + (q.y - a.y) * uy, d = fabs((q.y - a.y) * ux - (q.x - a.x) * uy);
        const double t0 = i == 0 && f->cap == 2 ? -h : 0, t1 = l + (i + 2 == f->n && f->cap == 2 ? h : 0);
        if (d <= h && t >= t0 && t <= t1) return true;
        if (f->cap == 1 && ((i == 0 && hypot(q.x - a.x, q.y - a.y) <= h) || (i + 2 == f->n && hypot(q.x - b.x, q.y - b.y) <= h))) return true;
        if (i + 2 >= f->n) continue;
        const punto c = f->p[i + 2];
        if (f->join == 1) {
            if (hypot(q.x - b.x, q.y - b.y) <= h) return true;
            continue;
        }
        const double m = hypot(c.x - b.x, c.y - b.y), vx = (c.x - b.x) / m, vy = (c.y - b.y) / m;
        const double s = ux * vy - uy * vx > 0 ? -h : h, co = ux * vx + uy * vy; /* el lado de fuera */
        const punto e = {b.x - uy * s, b.y + ux * s}, g = {b.x - vy * s, b.y + vx * s};
        if (en_triangulo(q, b, e, g)) return true;
        const punto pico = {b.x - (uy + vy) * s / (1 + co), b.y + (ux + vx) * s / (1 + co)};
        if (f->join == 0 && 2 / (1 + co) <= 100 && en_triangulo(q, e, g, pico)) return true;
    }
    return false;
}

typedef struct caso {
    const char *nombre;
    punto p[4];
    int n;
    double w;
    double guion, hueco; /* 0: sin guiones */
} caso;

static const caso casos[] = {
    {"quebrada", {{12.3, 25.2}, {40.1, 80.7}, {62.9, 22.3}, {88.2, 70.6}}, 4, 9.7, 0, 0},
    {"quebrada de esquinas rectas", {{20.3, 20.4}, {20.3, 75.6}, {80.7, 75.6}, {80.7, 30.2}}, 4, 8, 0, 0},
    {"recta oblicua", {{20.3, 20.2}, {78.7, 45.1}}, 2, 9, 0, 0},
    {"recta horizontal", {{20.3, 40.4}, {78.7, 40.4}}, 2, 7, 0, 0},
    {"guiones rectos", {{10.3, 20.2}, {90.7, 45.1}}, 2, 7, 13, 17},
    {"guiones que doblan", {{12.3, 25.2}, {40.1, 80.7}, {62.9, 22.3}, {88.2, 70.6}}, 4, 7, 21, 19},
};
#define CASOS ((int)(sizeof(casos) / sizeof(casos[0])))
#define PAGINAS (CASOS * 9)

/* Las partes de la quebrada de c que son tinta. */
static int partir(const caso *c, int cap, int join, figura *o) {
    figura f = {.n = 0, .w = c->w, .cap = cap, .join = join};
    if (c->guion <= 0) {
        for (int i = 0; i < c->n; i++) f.p[f.n++] = c->p[i];
        o[0] = f;
        return 1;
    }
    int k = 0;
    bool tinta = true;
    double queda = c->guion;
    f.p[f.n++] = c->p[0];
    for (int i = 0; i + 1 < c->n; i++) {
        const punto a = c->p[i], b = c->p[i + 1];
        const double l = hypot(b.x - a.x, b.y - a.y);
        double t = 0;
        while (l - t > queda) {
            t += queda;
            const punto q = {a.x + (b.x - a.x) * t / l, a.y + (b.y - a.y) * t / l};
            if (tinta) {
                f.p[f.n++] = q;
                o[k++] = f;
            }
            tinta = !tinta;
            queda = tinta ? c->guion : c->hueco;
            f.n = 0;
            if (tinta) f.p[f.n++] = q;
        }
        queda -= l - t;
        if (tinta) f.p[f.n++] = b;
    }
    if (tinta) o[k++] = f;
    return k;
}

int main(void) {
    pdf o = {0};
    texto hijas = {0};
    for (int i = 0; i < PAGINAS; i++) poner(&hijas, " %d 0 R", 3 + 2 * i);
    pdf_objeto(&o, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&o, "<< /Type /Pages /Count %d /MediaBox [0 0 100 100] /Kids [%s ] /Resources << >> >>", PAGINAS, hijas.b);
    free(hijas.b);
    for (int i = 0; i < PAGINAS; i++) {
        const caso *c = &casos[i / 9];
        texto t = {0};
        poner(&t, "%d J %d j %g w ", i % 9 / 3, i % 3, c->w);
        if (c->guion > 0) poner(&t, "[%g %g] 0 d ", c->guion, c->hueco);
        for (int k = 0; k < c->n; k++) poner(&t, "%g %g %c ", c->p[k].x, c->p[k].y, k ? 'l' : 'm');
        poner(&t, "S");
        pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /Contents %d 0 R >>", 4 + 2 * i);
        pdf_contenido(&o, t.b);
        free(t.b);
    }
    pdf_acabar(&o);
    bp_doc *d = pdf_abrir(&o);
    static uint8_t im[LADO * LADO * 4], im8[LADO * LADO * 4];
    for (int i = 0; i < PAGINAS; i++) {
        const caso *c = &casos[i / 9];
        figura f[16];
        const int partes = partir(c, i % 9 / 3, i % 3, f);
        dibujar(d, i, LADO, LADO, 1, im);
        dibujar(d, i, LADO, LADO, 8, im8);
        COMPROBAR(memcmp(im, im8, sizeof(im)) == 0, "%s, %d J %d j: distinta con 1 y con 8 hilos", c->nombre, i % 9 / 3, i % 3);
        int peor = 0, px = 0, py = 0;
        for (int y = 0; y < LADO; y++) {
            for (int x = 0; x < LADO; x++) {
                int s = 0;
                for (int m = 0; m < MUESTRAS * MUESTRAS; m++) {
                    const punto q = {x + (m % MUESTRAS + .5) / MUESTRAS, LADO - 1 - y + (m / MUESTRAS + .5) / MUESTRAS};
                    for (int k = 0; k < partes; k++) {
                        if (dentro(&f[k], q)) {
                            s++;
                            break;
                        }
                    }
                }
                const int e = abs(im[(y * LADO + x) * 4] - (int)lround(255.0 * (1.0 - s / (double)(MUESTRAS * MUESTRAS))));
                if (e > peor) peor = e, px = x, py = y;
            }
        }
        COMPROBAR(peor <= TOL, "%s, %d J %d j: %d niveles de diferencia en (%d, %d); se admiten %d", c->nombre, i % 9 / 3, i % 3,
                  peor, px, py, TOL);
    }
    bp_close(d);
    pdf_liberar(&o);
    return resultado("trazos con remates");
}
