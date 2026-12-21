/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los contornos del relleno por acumulación (Kripta Studios): el mismo dibujo escrito de dos formas
 * equivalentes según ISO 32000 (8.5.3.3, regla no nula) tiene que dar los mismos píxeles.
 *  - separado: un subpath por aguja (A B C h);
 *  - unido: las agujas en grupos dentro de un subpath, de la A de una a la A de la siguiente y, al final, de
 *    vuelta por las mismas A (tramos de ida y vuelta, que no cambian el número de vueltas), con algunos lados
 *    escritos como Bézier rectas (c, v e y con los controles en los extremos);
 *  - girado: un subpath por aguja, pero cada una desde otro de sus vértices y en el otro sentido (todas, y el
 *    triángulo grande también: con la regla no nula pintan lo mismo).
 * Son NAGUJAS triángulos finos que cruzan la página: con LADO px de alto, la media de aristas activas por fila
 * pasa del umbral del relleno por acumulación. Los dos empiezan con un triángulo grande fuera de la página, del
 * mismo sentido, para que el de un subpath por aguja tampoco vaya por la ruta de rellenos finos.
 * Comprueba que las tres páginas salen idénticas byte a byte, con 1 y con 8 hilos, y que pintan algo.
 * Sale con 0 si todo va bien. */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kret_pdf_engine.h"

enum { LADO = 64, NAGUJAS = 12000, GRUPO = 700 };

typedef struct texto { char *b; size_t n, cap; } texto;

static void anadir(texto *t, const char *s, size_t k) {
    if (t->n + k + 1 > t->cap) {
        size_t nc = (t->cap + k + 1) * 2;
        char *nb = (char *)realloc(t->b, nc);
        if (!nb) { fprintf(stderr, "FALLO: sin memoria\n"); exit(1); }
        t->b = nb;
        t->cap = nc;
    }
    memcpy(t->b + t->n, s, k);
    t->n += k;
    t->b[t->n] = '\0';
}

static void poner(texto *t, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char tmp[256];
    int k = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (k > 0) anadir(t, tmp, (size_t)k < sizeof(tmp) ? (size_t)k : sizeof(tmp) - 1);
}

/* Vértices de la aguja i: base A y C junto al ángulo t del círculo, punta B en el ángulo 7t. */
static void aguja(int i, double v[3][2]) {
    const double t = (i + 0.5) * 2.0 * 3.141592653589793 / NAGUJAS, R = 48.0, C = 50.0, ancho = 0.004;
    double ax = R * cos(t), ay = R * sin(t), bx = R * cos(7.0 * t), by = R * sin(7.0 * t);
    double dx = bx - ax, dy = by - ay, l = hypot(dx, dy);
    if (l < 1e-9) l = 1e-9;
    double nx = -dy / l * ancho, ny = dx / l * ancho;
    v[0][0] = C + ax - nx; v[0][1] = C + ay - ny;
    v[1][0] = C + bx;      v[1][1] = C + by;
    v[2][0] = C + ax + nx; v[2][1] = C + ay + ny;
}

/* El lado de p a q: casi siempre l; uno de cada diez, una Bézier recta. */
static void lado(texto *t, const double p[2], const double q[2], unsigned *azar) {
    *azar = *azar * 1103515245u + 12345u;
    switch ((*azar >> 16) % 30u) {
    case 0: poner(t, "%.4f %.4f %.4f %.4f %.4f %.4f c\n", p[0], p[1], q[0], q[1], q[0], q[1]); break;
    case 1: poner(t, "%.4f %.4f %.4f %.4f v\n", q[0], q[1], q[0], q[1]); break;
    case 2: poner(t, "%.4f %.4f %.4f %.4f y\n", p[0], p[1], q[0], q[1]); break;
    default: poner(t, "%.4f %.4f l\n", q[0], q[1]); break;
    }
}

enum { SEPARADO, UNIDO, GIRADO };

static void contenido(texto *t, int forma) {
    double v[3][2];
    aguja(0, v);
    double area = (v[1][0] - v[0][0]) * (v[2][1] - v[0][1]) - (v[2][0] - v[0][0]) * (v[1][1] - v[0][1]);
    if (forma == GIRADO) area = -area;
    poner(t, "0.1 0.1 0.35 rg\n");
    if (area > 0) poner(t, "10 200 m 90 200 l 50 300 l h\n");
    else poner(t, "50 300 m 90 200 l 10 200 l h\n");
    unsigned azar = 7u;
    for (int g = 0; g < NAGUJAS; g += GRUPO) {
        int fin = g + GRUPO < NAGUJAS ? g + GRUPO : NAGUJAS;
        for (int i = g; i < fin; i++) {
            aguja(i, v);
            if (forma == SEPARADO) {
                poner(t, "%.4f %.4f m %.4f %.4f l %.4f %.4f l h\n", v[0][0], v[0][1], v[1][0], v[1][1], v[2][0], v[2][1]);
                continue;
            }
            if (forma == GIRADO) {
                const int k = i % 3;
                poner(t, "%.4f %.4f m %.4f %.4f l %.4f %.4f l h\n", v[k][0], v[k][1], v[(k + 2) % 3][0],
                      v[(k + 2) % 3][1], v[(k + 1) % 3][0], v[(k + 1) % 3][1]);
                continue;
            }
            poner(t, "%.4f %.4f %s\n", v[0][0], v[0][1], i == g ? "m" : "l");
            for (int q = 0; q < 3; q++) lado(t, v[q], v[(q + 1) % 3], &azar);
        }
        if (forma == UNIDO) {
            for (int i = fin - 2; i >= g; i--) {
                aguja(i, v);
                poner(t, "%.4f %.4f l\n", v[0][0], v[0][1]);
            }
            poner(t, "h\n");
        }
    }
    poner(t, "f\n");
}

static texto pdf(int forma) {
    texto c = {0}, t = {0};
    contenido(&c, forma);
    size_t off[4];
    poner(&t, "%%PDF-1.4\n");
    off[0] = t.n; poner(&t, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    off[1] = t.n; poner(&t, "2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n");
    off[2] = t.n; poner(&t, "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R >>\nendobj\n");
    off[3] = t.n; poner(&t, "4 0 obj\n<< /Length %zu >>\nstream\n", c.n);
    anadir(&t, c.b, c.n);
    poner(&t, "\nendstream\nendobj\n");
    size_t xref = t.n;
    poner(&t, "xref\n0 5\n0000000000 65535 f \n");
    for (int i = 0; i < 4; i++) poner(&t, "%010zu 00000 n \n", off[i]);
    poner(&t, "trailer\n<< /Size 5 /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", xref);
    free(c.b);
    return t;
}

static int fallos = 0;
#define COMPROBAR(c, ...) do { if (!(c)) { fprintf(stderr, "FALLO: " __VA_ARGS__); fputc('\n', stderr); fallos++; } } while (0)

static void dibujar(const texto *t, int hilos, uint8_t *px) {
    char err[256] = "";
    bp_doc *d = bp_open_memory((const uint8_t *)t->b, t->n, err, sizeof(err));
    COMPROBAR(d != NULL, "bp_open_memory: %s", err);
    if (!d) return;
    bp_render_opts o;
    memset(&o, 0, sizeof(o));
    o.num_threads = hilos;
    COMPROBAR(bp_render_page(d, 0, LADO, LADO, &o, px) == 0, "bp_render_page (%d hilos)", hilos);
    bp_close(d);
}

int main(void) {
    texto sep = pdf(SEPARADO), uni = pdf(UNIDO), gir = pdf(GIRADO);
    static uint8_t a[LADO * LADO * 4], b[LADO * LADO * 4], c[LADO * LADO * 4], d[LADO * LADO * 4];
    dibujar(&sep, 8, a);
    dibujar(&uni, 8, b);
    dibujar(&uni, 1, c);
    dibujar(&gir, 8, d);
    COMPROBAR(memcmp(a, b, sizeof(a)) == 0, "las agujas unidas por tramos de ida y vuelta no dan lo mismo que separadas");
    COMPROBAR(memcmp(b, c, sizeof(b)) == 0, "las agujas unidas dan otra imagen con 1 y con 8 hilos");
    COMPROBAR(memcmp(a, d, sizeof(a)) == 0, "las agujas desde otro vértice y en el otro sentido no dan lo mismo");
    int pintados = 0;
    for (size_t i = 0; i < sizeof(a); i += 4) pintados += a[i] < 250;
    COMPROBAR(pintados > LADO * LADO / 8, "casi nada pintado (%d píxeles)", pintados);
    free(sep.b);
    free(uni.b);
    free(gir.b);
    printf("contornos: %s\n", fallos ? "FALLA" : "ok");
    return fallos ? 1 : 0;
}
