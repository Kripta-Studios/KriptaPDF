/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del contenido grande de un plano (Kripta Studios): lo que el lector por trozos funde y repite de golpe se dibuja
 * igual que con un hilo, que va operador a operador por el intérprete. Con la matriz sin girar, girada y deformada:
 *  - rejillas de cajas en un solo trayecto, con sus vértices en los dos sentidos y a veces uno o dos de más en un lado,
 *    trazadas, a rayas (el discontinuo empieza en el primer vértice y da la vuelta entera) o rellenas;
 *  - polígonos de 3 a 12 vértices, cada uno de un color translúcido, con h y sin h (el relleno los cierra: ISO 32000-1,
 *    8.5.3.3), de menos de un píxel y de varios, que se pisan: el orden se ve;
 *  - números con signo, con ceros de más, sin parte entera o sin decimales y con más de 8 cifras.
 * Además, un polígono relleno pinta lo mismo escrito con h y sin h, y las cajas finas en negro, también lo mismo con cualquier
 * número de hilos. Sale con 0 si todo va bien. */
#include "prueba.h"

#include <math.h>

enum { LADO = 240, TAMANO = 9 << 19 }; /* 4,5 MiB: por encima del umbral del lector por trozos */

typedef enum cierre { SEGUN_TOCA, CON_H, SIN_H } cierre;

static uint32_t azar;
static uint32_t siguiente(uint32_t n) {
    azar = azar * 1103515245u + 12345u;
    return (azar >> 8) % n;
}

/* v, de tres decimales, escrito de una de varias formas. */
static void numero(texto *d, double v) {
    const char *sg = v < 0.0 ? "-" : siguiente(9) == 0 ? "+" : "";
    const unsigned m = (unsigned)lround(fabs(v) * 1000.0), e = m / 1000u, f = m % 1000u;
    switch (siguiente(8)) {
    case 0: poner(d, "%s%u.%03u00", sg, e, f); break;
    case 1: poner(d, "%s%07u.%03u ", sg, e, f); break;
    case 2: poner(d, "%s%u.%03u000000", sg, e, f); break;
    case 3: poner(d, "%s00000000%u.%03u", sg, e, f); break;
    case 4:
        if (e == 0 && f != 0) poner(d, "%s.%03u", sg, f);
        else if (f == 0) poner(d, "%s%u%s", sg, e, siguiente(2) ? "." : "");
        else poner(d, "%s%u.%03u", sg, e, f);
        break;
    default: poner(d, "%s%u.%03u", sg, e, f); break;
    }
    poner(d, siguiente(12) == 0 ? "\n" : " ");
}

static void vertice(texto *d, double x, double y, char op) {
    numero(d, x);
    numero(d, y);
    poner(d, "%c%s", op, siguiente(3) ? " " : "\n");
}

static void caja(texto *d, double x, double y, double l) {
    double v[6][2];
    const double e[4][2] = {{x, y}, {x + l, y}, {x + l, y + l}, {x, y + l}};
    const uint32_t partido = siguiente(3) ? 4 : siguiente(4), primero = siguiente(4), reves = siguiente(2);
    int n = 0;
    for (uint32_t k = 0; k < 4; k++) {
        const uint32_t a = (reves ? 8 - k + primero : k + primero) % 4, b = (reves ? a + 3 : a + 1) % 4;
        v[n][0] = e[a][0];
        v[n++][1] = e[a][1];
        if (k == partido) {
            v[n][0] = 0.5 * (e[a][0] + e[b][0]);
            v[n++][1] = 0.5 * (e[a][1] + e[b][1]);
        }
    }
    for (int k = 0; k < n; k++) vertice(d, v[k][0], v[k][1], k == 0 ? 'm' : 'l');
    poner(d, "h\n");
}

static void rejilla(texto *d, int k) {
    static const char *const pinta[] = {"S", "[3 1.5] 0.5 d S [] 0 d", "f", "[2 1] 0 d S [] 0 d"};
    const double l = 0.5 * (double)(2 + siguiente(9)), x0 = 20 + siguiente(120), y0 = 20 + siguiente(120);
    poner(d, "0.%u 0.%u 0.%u RG 0.3 0.%u 0.6 rg 0.%u w\n", siguiente(10), siguiente(10), siguiente(10), siguiente(10),
          1 + siguiente(9));
    if (k % 3 != 0) poner(d, "%g %g m %g %g l %g %g l h\n", x0, y0, x0 + 3, y0, x0, y0 + 3); /* la ruta ya empezada */
    for (int j = 0; j < 9; j++) {
        for (int i = 0; i < 9; i++) caja(d, x0 + 1.5 * l * i, y0 + 1.5 * l * j, l);
    }
    poner(d, "%s\n", pinta[k % 4]);
}

static void poligono(texto *d, cierre c) {
    const int n = 3 + (int)siguiente(10);
    const double r = siguiente(3) ? 0.45 : 0.4 * (double)(3 + siguiente(20));
    const double x = 25 + siguiente(1800) / 10.0, y = 25 + siguiente(1800) / 10.0;
    const unsigned a = siguiente(1000), b = siguiente(1000), e = siguiente(1000);
    if (siguiente(2)) poner(d, "0.%03u 0.%03u 0.%03u rg ", a, b, e);
    else poner(d, "/DeviceRGB cs 0.%03u 0.%03u 0.%03u %s ", a, b, e, siguiente(2) ? "scn" : "sc");
    for (int k = 0; k < n; k++) {
        const double t = 6.283185307 * k / n + 0.3, q = r * (0.6 + siguiente(40) / 100.0);
        vertice(d, x + q * cos(t), y + q * sin(t), k == 0 ? 'm' : 'l');
    }
    const uint32_t h = siguiente(2); /* siempre se tira: el resto del contenido no depende de c */
    poner(d, c == CON_H || (c == SEGUN_TOCA && h) ? "h f\n" : "  f\n"); /* lo mismo de largo: los mismos polígonos */
}

/* Una página con el contenido d, que se libera. */
static pdf pagina(texto *d) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Resources << /ExtGState << /G << /ca 0.6 /CA 0.7"
                   " >> >> >> /Contents 4 0 R >>", LADO, LADO);
    texto z = zlib_sin_comprimir(d->b, d->n);
    pdf_flujo(&p, z.b, z.n, "/Filter /FlateDecode");
    pdf_acabar(&p);
    free(d->b);
    free(z.b);
    return p;
}

static pdf plano(const char *cm, cierre c, size_t tamano) {
    texto d = {0};
    azar = 2026u;
    poner(&d, "/G gs %s cm\n", cm);
    for (int k = 0; d.n < tamano; k++) {
        if (c == SEGUN_TOCA && k % 40 == 0) rejilla(&d, k / 40);
        poligono(&d, c);
    }
    return pagina(&d);
}

/* Cajas trazadas y rellenas en negro sobre blanco, con los lados en décimas de píxel. Una cobertura de un número impar de
 * décimas cae en medio de dos de las 65535 partes en que se cuenta y también de dos niveles de 8 bits: si cada camino
 * redondea a su manera, se ve. Cada vuelta empieza en blanco, y se ve la última. */
static pdf cajas_finas(size_t tamano) {
    texto d = {0};
    azar = 7u;
    while (d.n < tamano) {
        poner(&d, "1 g 0 0 %d %d re f 0 g\n", LADO, LADO);
        for (int j = 0; j < 38; j++) {
            const int traza = siguiente(3) != 0;
            poner(&d, "0.%u w\n", siguiente(2) ? 6 : 8); /* los bordes, también en décimas */
            for (int i = 0; i < 38; i++) {
                poner(&d, "%d.%u %d.%u %u.%u %u.%u re\n", 5 + 6 * i, siguiente(10), 5 + 6 * j, siguiente(10), 1 + siguiente(3),
                      siguiente(10), 1 + siguiente(3), siguiente(10));
            }
            poner(&d, traza ? "S\n" : "f\n");
        }
    }
    return pagina(&d);
}

static void pintar(const pdf *p, int hilos, uint8_t *px) {
    bp_doc *d = pdf_abrir(p);
    dibujar(d, 0, LADO, LADO, hilos, px);
    bp_close(d);
}

static int distintos(const uint8_t *a, const uint8_t *b) {
    int n = 0;
    for (size_t i = 0; i < LADO * LADO; i++) n += memcmp(a + i * 4, b + i * 4, 4) != 0;
    return n;
}

int main(void) {
    static uint8_t uno[LADO * LADO * 4], varios[LADO * LADO * 4];
    static const char *const cm[] = {"1 0 0 1 0 0", "0.9511 0.3090 -0.3090 0.9511 45 -28", "0.8 0.1 0.25 -0.7 5 190"};
    static const int hilos[] = {2, 4, 8};
    for (size_t k = 0; k < sizeof(cm) / sizeof(cm[0]); k++) {
        pdf p = plano(cm[k], SEGUN_TOCA, TAMANO);
        pintar(&p, 1, uno);
        int pintados = 0;
        for (size_t i = 0; i < LADO * LADO; i++) pintados += uno[i * 4] != 255 || uno[i * 4 + 1] != 255;
        COMPROBAR(pintados > LADO * LADO / 4, "matriz %s: solo %d píxeles pintados", cm[k], pintados);
        for (size_t h = 0; h < sizeof(hilos) / sizeof(hilos[0]); h++) {
            pintar(&p, hilos[h], varios);
            const int n = distintos(uno, varios);
            COMPROBAR(n == 0, "matriz %s: %d píxeles distintos con 1 y con %d hilos", cm[k], n, hilos[h]);
        }
        pdf_liberar(&p);
        pdf con = plano(cm[k], CON_H, TAMANO), sin = plano(cm[k], SIN_H, TAMANO);
        pintar(&con, 8, uno);
        pintar(&sin, 8, varios);
        const int n = distintos(uno, varios);
        COMPROBAR(n == 0, "matriz %s: %d píxeles distintos con h y sin h", cm[k], n);
        pdf_liberar(&con);
        pdf_liberar(&sin);
    }
    pdf p = cajas_finas(TAMANO);
    pintar(&p, 1, uno);
    for (size_t h = 0; h < sizeof(hilos) / sizeof(hilos[0]); h++) {
        pintar(&p, hilos[h], varios);
        const int n = distintos(uno, varios);
        COMPROBAR(n == 0, "cajas finas: %d píxeles distintos con 1 y con %d hilos", n, hilos[h]);
    }
    pdf_liberar(&p);
    return resultado("plano");
}
