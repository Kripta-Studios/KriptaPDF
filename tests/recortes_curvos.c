/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los recortes convexos anidados (C1, Kripta Studios). Cada página de 100 x 100 se dibuja a 200 px: dos
 * recortes seguidos (uno que contiene al otro) y un relleno negro de la página, así que cada píxel es la parte suya
 * que queda dentro del segundo. La respuesta sale de la curva: en cada una de las cuatro subfilas del píxel, el tramo
 * entre los dos cortes con una poligonal de 800 tramos por curva.
 *  1. Círculos de ocho, cuatro y tres arcos, en los dos sentidos, empezando por cualquier unión, con W y con W*, y con
 *     la página pintada con re y con m l l l h: la curva se sigue a 0,005 px.
 *  2. Lo que casi es un círculo (una elipse, un control movido, un óvalo de dos arcos, un círculo de tres arcos grande,
 *     cuya Bézier se aparta de él) sigue su propia curva, a la tolerancia de aplanado (BP_APLANADO_PX).
 *  3. Dos vueltas al mismo círculo (número de vueltas 2): con W recorta como una; con W*, no deja nada.
 *  4. La página pintada con cuatro vértices, uno más allá de cada esquina, empezando por cualquiera, en los dos sentidos
 *     y con los lados torcidos; con las esquinas en aspa no la cubre, y los huecos quedan blancos.
 *  5. El círculo pequeño como primer recorte de la página, y dentro de un q con otro recorte fuera: el primero de cada
 *     estado gráfico toma una máscara de su caja (kripta_mascaras.inc), que sale de los vértices de la ruta.
 * Cada página, igual con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kret_pdf_engine.h"

enum { LADO = 200, MAX_CURVAS = 20, TRAMOS = 800 };

typedef struct { double x, y; } pt;
typedef struct {
    const char *que;
    int n;                     /* curvas */
    pt p[3 * MAX_CURVAS + 1];
    int par_impar;             /* W* */
    const char *relleno;       /* lo que pinta la página */
    double tol;                /* px que puede apartarse el borde */
    int vueltas;               /* a la figura: con 2, W* no deja nada */
    const char *antes;         /* contenido que la precede */
} caso;

static int fallos = 0;
#define COMPROBAR(c, ...) do { if (!(c)) { fprintf(stderr, "FALLO: " __VA_ARGS__); fputc('\n', stderr); fallos++; } } while (0)

/* Arco de n curvas (n_total de ellas dan `vueltas` vueltas) de semiejes a, b desde la unión ini. */
static caso arcos(const char *que, int n, int n_total, double cx, double cy, double a, double b, int ini, int sentido) {
    const double pi = 3.14159265358979323846;
    double paso = 2.0 * pi / n * sentido, k = 4.0 / 3.0 * tan(paso / 4.0);
    caso c = {que, n_total, {{0.0, 0.0}}, 0, "0 0 100 100 re f", 0.005, n_total / n, "-10 -10 120 120 re W n"};
    for (int i = 0; i <= n_total; i++) {
        double t = (ini + (i % n) * sentido) * (2.0 * pi / n), co = cos(t), se = sin(t);
        pt q = {cx + a * co, cy + b * se}, d = {-a * se * k, b * co * k};
        c.p[3 * i] = q;
        if (i < n_total) c.p[3 * i + 1] = (pt){q.x + d.x, q.y + d.y};
        if (i > 0) c.p[3 * i - 1] = (pt){q.x - d.x, q.y - d.y};
    }
    return c;
}

/* Tramo [l, r) de la figura (en píxeles) en la altura y del dispositivo; vacío si no la corta. */
static void tramo(const caso *c, double y, double *l, double *r) {
    const double e = LADO / 100.0;
    double a = 1e9, b = -1e9;
    for (int k = 0; k < c->n; k++) {
        const pt *p = &c->p[3 * k];
        double x0 = 0.0, y0 = 0.0;
        for (int i = 0; i <= TRAMOS; i++) {
            double t = (double)i / TRAMOS, u = 1.0 - t;
            double w0 = u * u * u, w1 = 3.0 * u * u * t, w2 = 3.0 * u * t * t, w3 = t * t * t;
            double x = e * (w0 * p[0].x + w1 * p[1].x + w2 * p[2].x + w3 * p[3].x);
            double z = LADO - e * (w0 * p[0].y + w1 * p[1].y + w2 * p[2].y + w3 * p[3].y);
            if (i > 0 && (y0 <= y) != (z <= y)) {
                double xc = x0 + (y - y0) / (z - y0) * (x - x0);
                a = fmin(a, xc);
                b = fmax(b, xc);
            }
            x0 = x;
            y0 = z;
        }
    }
    *l = a;
    *r = b;
}

static size_t pdf_de(const caso *c, char *b, size_t cap) {
    char cont[8192];
    int m = snprintf(cont, sizeof cont, "%s %.9f %.9f m\n", c->antes, c->p[0].x, c->p[0].y);
    for (int k = 0; k < c->n; k++) {
        const pt *p = &c->p[3 * k + 1];
        m += snprintf(cont + m, sizeof cont - (size_t)m, "%.9f %.9f %.9f %.9f %.9f %.9f c\n", p[0].x, p[0].y, p[1].x,
                      p[1].y, p[2].x, p[2].y);
    }
    m += snprintf(cont + m, sizeof cont - (size_t)m, "%s n 0 g %s\n", c->par_impar ? "W*" : "W",
                  c->relleno);
    size_t off[4], n = (size_t)snprintf(b, cap, "%%PDF-1.4\n");
    off[0] = n;
    n += (size_t)snprintf(b + n, cap - n, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    off[1] = n;
    n += (size_t)snprintf(b + n, cap - n, "2 0 obj\n<< /Type /Pages /Count 1 /Kids [3 0 R] >>\nendobj\n");
    off[2] = n;
    n += (size_t)snprintf(b + n, cap - n,
                          "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R >>\nendobj\n");
    off[3] = n;
    n += (size_t)snprintf(b + n, cap - n, "4 0 obj\n<< /Length %d >>\nstream\n%s\nendstream\nendobj\n", m, cont);
    size_t xref = n;
    n += (size_t)snprintf(b + n, cap - n, "xref\n0 5\n0000000000 65535 f \n");
    for (int i = 0; i < 4; i++) n += (size_t)snprintf(b + n, cap - n, "%010zu 00000 n \n", off[i]);
    n += (size_t)snprintf(b + n, cap - n, "trailer\n<< /Size 5 /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", xref);
    return n;
}

static uint8_t px[2][LADO * LADO * 4]; /* con 1 y con 8 hilos */

static void dibujar(const caso *c) {
    static char pdf[16384];
    char err[256] = "";
    size_t n = pdf_de(c, pdf, sizeof pdf);
    bp_doc *d = bp_open_memory((const uint8_t *)pdf, n, err, sizeof err);
    COMPROBAR(d, "%s: bp_open_memory: %s", c->que, err);
    if (!d) return;
    for (int h = 0; h < 2; h++) {
        bp_render_opts o;
        memset(&o, 0, sizeof o);
        o.num_threads = h ? 8 : 1;
        COMPROBAR(bp_render_page(d, 0, LADO, LADO, &o, px[h]) == 0, "%s: bp_render_page", c->que);
    }
    bp_close(d);
    COMPROBAR(memcmp(px[0], px[1], sizeof px[0]) == 0, "%s: distinto con 1 y con 8 hilos", c->que);
}

static void probar(const caso *c) {
    dibujar(c);
    int nada = c->par_impar && c->vueltas == 2, malos = 0;
    double peor = 0.0;
    for (int y = 0; y < LADO; y++) {
        /* Lo que puede cambiar la cobertura de cada subfila si el borde se mueve tol: el tramo en y ± tol, ± tol. */
        double l[4][3], r[4][3];
        for (int s = 0; s < 4; s++) {
            for (int k = 0; k < 3; k++) tramo(c, y + 0.125 + 0.25 * s + (k - 1) * c->tol, &l[s][k], &r[s][k]);
        }
        for (int x = 0; x < LADO; x++) {
            double lo = 0.0, hi = 0.0;
            for (int s = 0; s < 4 && !nada; s++) {
                double a = 1.0, b = 0.0;
                for (int k = 0; k < 3; k++) {
                    double m = fmin(r[s][k], x + 1.0) - fmax(l[s][k], x);
                    a = fmin(a, fmin(1.0, fmax(0.0, m - 2.0 * c->tol)));
                    b = fmax(b, fmin(1.0, fmax(0.0, m + 2.0 * c->tol)));
                }
                lo += 0.25 * a;
                hi += 0.25 * b;
            }
            double cov = 1.0 - px[0][4 * (y * LADO + x)] / 255.0, f = fmax(lo - cov, cov - hi);
            if (f > 1.0 / 255.0) malos++;
            peor = fmax(peor, f);
        }
    }
    COMPROBAR(malos == 0, "%s: %d píxeles fuera de tolerancia (el peor, %.4f)", c->que, malos, peor);
}

int main(void) {
    const double aplanado = 0.07;
    for (int ini = 0; ini < 8; ini += 3) {
        for (int s = -1; s <= 1; s += 2) {
            caso c = arcos("círculo de ocho arcos", 8, 8, 50.3, 49.6, 41.7, 41.7, ini, s);
            c.par_impar = s < 0;
            if (ini == 3) c.relleno = "0 0 m 100 0 l 100 100 l 0 100 l h f";
            probar(&c);
        }
    }
    static const char *const paginas[] = {
        "0 100 m 100 100 l 100 0 l 0 0 l f", "100 0 m 0 0 l 0 100 l 100 100 l 100 0 l h f*",
        "-5 -3 m 104 -7 l 108 103 l -2 110 l f", "100 100 m 100 0 l 0 0 l 0 100 l h f", "-0.8 -0.8 101.6 101.6 re f",
    };
    for (int i = 0; i < 5; i++) {
        caso c = arcos("página pintada con cuatro vértices", 8, 8, 50.3, 49.6, 41.7, 41.7, 0, 1);
        c.relleno = paginas[i];
        probar(&c);
    }
    caso c = arcos("cuatro vértices en aspa", 8, 8, 50.0, 50.0, 41.0, 41.0, 0, 1);
    c.relleno = "0 0 m 100 100 l 100 0 l 0 100 l h f";
    dibujar(&c);
    COMPROBAR(px[0][4 * (40 * LADO + 100)] == 255 && px[0][4 * (160 * LADO + 100)] == 255 &&
              px[0][4 * (100 * LADO + 40)] == 0 && px[0][4 * (100 * LADO + 160)] == 0, "%s: huecos o lados mal", c.que);
    c = arcos("círculo que se sale de la página", 8, 8, 20.0, 85.0, 47.0, 47.0, 1, 1);
    probar(&c);
    c = arcos("círculo pequeño de cuatro arcos", 4, 4, 50.0, 50.0, 8.0, 8.0, 0, 1);
    probar(&c);
    c = arcos("círculo diminuto de tres arcos", 3, 3, 50.0, 50.0, 0.9, 0.9, 0, 1);
    probar(&c);
    c = arcos("elipse", 8, 8, 50.0, 50.0, 41.0, 40.5, 0, 1);
    c.tol = aplanado;
    probar(&c);
    c = arcos("círculo con un control movido", 8, 8, 50.0, 50.0, 41.0, 41.0, 0, 1);
    c.p[4].x += 1.0;
    c.tol = aplanado;
    probar(&c);
    c = arcos("círculo grande de tres arcos", 3, 3, 50.0, 50.0, 45.0, 45.0, 0, 1);
    c.tol = aplanado;
    probar(&c);
    c = arcos("óvalo de dos arcos", 2, 2, 50.0, 50.0, 40.0, 40.0, 0, 1);
    c.tol = aplanado;
    probar(&c);
    c = arcos("dos vueltas, W", 8, 16, 50.0, 50.0, 41.0, 41.0, 0, 1);
    c.tol = 0.6; /* más de un tramo por subfila: la máscara es binaria (kripta_c1_rast.inc) */
    probar(&c);
    c.que = "dos vueltas, W*";
    c.par_impar = 1;
    probar(&c);
    c = arcos("círculo pequeño, primer recorte", 8, 8, 50.0, 50.0, 20.0, 20.0, 0, 1);
    c.antes = "";
    c.tol = aplanado;
    probar(&c);
    c.que = "círculo pequeño dentro de un q";
    c.antes = "-10 -10 120 120 re W n q";
    probar(&c);
    if (fallos == 0) printf("recortes_curvos: todo bien\n");
    return fallos ? 1 : 0;
}
