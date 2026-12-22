/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de la escala de la página (Kripta Studios): una página de 200 × 281,4 puntos, con los cuatro giros, en una
 * imagen con el lado menor redondeado a píxeles enteros. Lo dibujado lejos del origen está en su sitio con la misma
 * escala en los dos ejes; el mismo dibujo en un formulario del tamaño de la página sale igual; y a otra proporción, la
 * página se estira a la imagen entera. Sale con 0 si todo va bien. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kret_pdf_engine.h"

#define PW 200.0
#define PH 281.4
#define SUBFILA 0.125 /* el relleno muestrea 4 subfilas por píxel: un borde horizontal se corre hasta media subfila */
enum { LARGO = 600, CORTO = 426, GIROS = 4 }; /* 600 · 200 / 281,4 = 426,44 */

/* Un cuadro de 20 × 20 puntos con centro en (180, 20) sobre fondo blanco. */
static const char cuadro[] = "1 g 0 0 200 281.4 re f 0 g 170 10 20 20 re f\n";
static const char formulario[] = "/F Do\n";

static size_t pdf_de_prueba(char *b, size_t cap) {
    enum { N = 5 + 2 * GIROS };
    size_t off[N], n = (size_t)snprintf(b, cap, "%%PDF-1.4\n");
    int k = 0;
    off[k++] = n;
    n += (size_t)snprintf(b + n, cap - n, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    off[k++] = n;
    n += (size_t)snprintf(b + n, cap - n, "2 0 obj\n<< /Type /Pages /Count %d /MediaBox [0 0 200 281.4]"
                          " /Resources << /XObject << /F 5 0 R >> >> /Kids [", 2 * GIROS);
    for (int i = 0; i < 2 * GIROS; i++) n += (size_t)snprintf(b + n, cap - n, "%d 0 R ", 6 + i);
    n += (size_t)snprintf(b + n, cap - n, "] >>\nendobj\n");
    off[k++] = n;
    n += (size_t)snprintf(b + n, cap - n, "3 0 obj\n<< /Length %zu >>\nstream\n%sendstream\nendobj\n",
                          strlen(cuadro), cuadro);
    off[k++] = n;
    n += (size_t)snprintf(b + n, cap - n, "4 0 obj\n<< /Length %zu >>\nstream\n%sendstream\nendobj\n",
                          strlen(formulario), formulario);
    off[k++] = n;
    n += (size_t)snprintf(b + n, cap - n, "5 0 obj\n<< /Type /XObject /Subtype /Form /BBox [0 0 200 281.4]"
                          " /Resources << >> /Length %zu >>\nstream\n%sendstream\nendobj\n", strlen(cuadro), cuadro);
    for (int i = 0; i < 2 * GIROS; i++) {
        off[k++] = n;
        n += (size_t)snprintf(b + n, cap - n, "%d 0 obj\n<< /Type /Page /Parent 2 0 R /Rotate %d /Contents %d 0 R >>\n"
                              "endobj\n", 6 + i, 90 * (i / 2), 3 + i % 2);
    }
    size_t xref = n;
    n += (size_t)snprintf(b + n, cap - n, "xref\n0 %d\n0000000000 65535 f \n", N + 1);
    for (int i = 0; i < N; i++) n += (size_t)snprintf(b + n, cap - n, "%010zu 00000 n \n", off[i]);
    n += (size_t)snprintf(b + n, cap - n, "trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", N + 1, xref);
    return n;
}

static int fallos = 0;
#define COMPROBAR(c, ...) do { if (!(c)) { fprintf(stderr, "FALLO: " __VA_ARGS__); fputc('\n', stderr); fallos++; } } while (0)

static void dibujar(bp_doc *d, int pagina, int w, int h, uint8_t *px) {
    bp_render_opts o;
    memset(&o, 0, sizeof(o));
    COMPROBAR(bp_render_page(d, pagina, w, h, &o, px) == 0, "bp_render_page(página %d)", pagina + 1);
}

/* El centro de la tinta de una imagen de w × h, en píxeles. */
static void centro(const uint8_t *px, int w, int h, double *cx, double *cy) {
    double t = 0.0, x = 0.0, y = 0.0;
    for (int j = 0; j < h; j++) {
        for (int i = 0; i < w; i++) {
            double v = 255 - px[((size_t)j * (size_t)w + (size_t)i) * 4];
            t += v;
            x += v * (i + 0.5);
            y += v * (j + 0.5);
        }
    }
    *cx = t > 0.0 ? x / t : -1.0;
    *cy = t > 0.0 ? y / t : -1.0;
}

int main(void) {
    static char pdf[8192];
    char err[256] = "";
    size_t n = pdf_de_prueba(pdf, sizeof(pdf));
    bp_doc *d = bp_open_memory((const uint8_t *)pdf, n, err, sizeof(err));
    if (!d) {
        fprintf(stderr, "FALLO: bp_open_memory: %s\n", err);
        return 1;
    }
    static uint8_t px[LARGO * LARGO * 4], pf[LARGO * LARGO * 4];
    /* el centro del cuadro en la página girada, en puntos desde la esquina de arriba a la izquierda */
    const double sitio[GIROS][2] = {{180, PH - 20}, {20, 180}, {PW - 180, 20}, {PH - 20, PW - 180}};
    const double k = LARGO / PH;
    for (int g = 0; g < GIROS; g++) {
        int w = g % 2 ? LARGO : CORTO, h = g % 2 ? CORTO : LARGO;
        double cx, cy;
        dibujar(d, 2 * g, w, h, px);
        centro(px, w, h, &cx, &cy);
        COMPROBAR(fabs(cx - sitio[g][0] * k) <= SUBFILA && fabs(cy - sitio[g][1] * k) <= SUBFILA,
                  "giro %d: el cuadro está en (%.3f, %.3f) y no en (%.3f, %.3f)", 90 * g, cx, cy, sitio[g][0] * k,
                  sitio[g][1] * k);
        dibujar(d, 2 * g + 1, w, h, pf);
        int peor = 0;
        for (size_t i = 0; i < (size_t)w * (size_t)h * 4; i++) {
            int e = abs(px[i] - pf[i]);
            if (e > peor) peor = e;
        }
        /* tumbado, las subfilas de la textura son columnas de la página: hasta media subfila en los bordes */
        COMPROBAR(peor <= (g % 2 ? 32 : 1), "giro %d: el formulario del tamaño de la página difiere en %d niveles", 90 * g, peor);
        /* otra proporción: cada eje con su escala */
        double sx = LARGO / (g % 2 ? PH : PW), sy = LARGO / (g % 2 ? PW : PH);
        dibujar(d, 2 * g, LARGO, LARGO, px);
        centro(px, LARGO, LARGO, &cx, &cy);
        COMPROBAR(fabs(cx - sitio[g][0] * sx) <= SUBFILA && fabs(cy - sitio[g][1] * sy) <= SUBFILA,
                  "giro %d, estirada: el cuadro está en (%.3f, %.3f) y no en (%.3f, %.3f)", 90 * g, cx, cy,
                  sitio[g][0] * sx, sitio[g][1] * sy);
    }
    bp_close(d);
    printf("medidas_pagina: %s\n", fallos ? "FALLA" : "ok");
    return fallos != 0;
}
