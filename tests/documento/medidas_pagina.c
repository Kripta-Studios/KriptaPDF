/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de la escala de la página (Kripta Studios): una página de 200 × 281,3 puntos, con los cuatro giros, en una
 * imagen con el lado menor redondeado a píxeles enteros. Lo dibujado lejos del origen está en su sitio con la misma
 * escala en los dos ejes y el fondo acaba a una fracción de píxel del borde; el mismo dibujo en un formulario del
 * tamaño de la página sale igual; y a otra proporción, la página se estira a la imagen entera. Sale con 0 si todo va
 * bien. */
#include <math.h>

#include "prueba.h"

#define PW 200.0
#define PH 281.3
#define REJILLA 0.0625 /* los lados de un rectángulo se redondean a 1/16 px */
#define SUBFILA 0.125  /* y la cobertura de una fila va de cuarto en cuarto */
enum { LARGO = 600, CORTO = 427, GIROS = 4, FONDO = 128 }; /* 600 · 200 / 281,3 = 426,59 */

/* Un cuadro de 20 × 20 puntos con centro en (180, 20) sobre un fondo gris de toda la página. */
static const char cuadro[] = "0.50196 g 0 0 200 281.3 re f 0 g 170 10 20 20 re f\n";
static const char formulario[] = "/F Do\n";

static pdf pdf_de_prueba(void) {
    pdf p = {0};
    texto hijas = {0};
    for (int i = 0; i < 2 * GIROS; i++) poner(&hijas, "%d 0 R ", 6 + i);
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Count %d /MediaBox [0 0 200 281.3] /Resources << /XObject << /F 5 0 R >> >>"
                   " /Kids [%s] >>", 2 * GIROS, hijas.b);
    free(hijas.b);
    pdf_contenido(&p, cuadro);
    pdf_contenido(&p, formulario);
    pdf_flujo(&p, cuadro, strlen(cuadro), "/Type /XObject /Subtype /Form /BBox [0 0 200 281.3] /Resources << >>");
    for (int i = 0; i < 2 * GIROS; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /Rotate %d /Contents %d 0 R >>", 90 * (i / 2), 3 + i % 2);
    }
    pdf_acabar(&p);
    return p;
}

/* El centro de lo que es más oscuro que el fondo en una imagen de w × h, en píxeles. */
static void centro(const uint8_t *px, int w, int h, double *cx, double *cy) {
    double t = 0.0, x = 0.0, y = 0.0;
    for (int j = 0; j < h; j++) {
        for (int i = 0; i < w; i++) {
            double v = fmax(0.0, FONDO - px[((size_t)j * (size_t)w + (size_t)i) * 4]);
            t += v;
            x += v * (i + 0.5);
            y += v * (j + 0.5);
        }
    }
    *cx = t > 0.0 ? x / t : -1.0;
    *cy = t > 0.0 ? y / t : -1.0;
}

int main(void) {
    pdf p = pdf_de_prueba();
    bp_doc *d = pdf_abrir(&p);
    static uint8_t px[LARGO * LARGO * 4], pf[LARGO * LARGO * 4];
    /* el centro del cuadro en la página girada, en puntos desde la esquina de arriba a la izquierda */
    const double sitio[GIROS][2] = {{180, PH - 20}, {20, 180}, {PW - 180, 20}, {PH - 20, PW - 180}};
    const double k = LARGO / PH;
    for (int g = 0; g < GIROS; g++) {
        int w = g % 2 ? LARGO : CORTO, h = g % 2 ? CORTO : LARGO;
        double cx, cy;
        dibujar(d, 2 * g, w, h, 0, px);
        centro(px, w, h, &cx, &cy);
        COMPROBAR(fabs(cx - sitio[g][0] * k) <= REJILLA && fabs(cy - sitio[g][1] * k) <= REJILLA,
                  "giro %d: el cuadro está en (%.3f, %.3f) y no en (%.3f, %.3f)", 90 * g, cx, cy, sitio[g][0] * k,
                  sitio[g][1] * k);
        /* el fondo de la página tapa solo una parte de la última columna (tumbada, de la última fila) */
        double borde = 255 - (255 - FONDO) * (PW * k - (CORTO - 1));
        int v = px[((size_t)(g % 2 ? h - 1 : h / 2) * (size_t)w + (size_t)(g % 2 ? w / 2 : w - 1)) * 4];
        COMPROBAR(fabs(v - borde) <= FONDO * (g % 2 ? SUBFILA : REJILLA), "giro %d: el borde es %d y no %.1f", 90 * g, v, borde);
        dibujar(d, 2 * g + 1, w, h, 0, pf);
        int peor = 0;
        for (size_t i = 0; i < (size_t)w * (size_t)h * 4; i++) {
            int e = abs(px[i] - pf[i]);
            if (e > peor) peor = e;
        }
        /* tumbado, las filas de la textura son columnas de la página */
        COMPROBAR(peor <= (g % 2 ? 255 * SUBFILA + 1 : 1), "giro %d: el formulario del tamaño de la página difiere en %d niveles", 90 * g, peor);
        /* otra proporción: cada eje con su escala */
        double sx = LARGO / (g % 2 ? PH : PW), sy = LARGO / (g % 2 ? PW : PH);
        dibujar(d, 2 * g, LARGO, LARGO, 0, px);
        centro(px, LARGO, LARGO, &cx, &cy);
        COMPROBAR(fabs(cx - sitio[g][0] * sx) <= REJILLA && fabs(cy - sitio[g][1] * sy) <= REJILLA,
                  "giro %d, estirada: el cuadro está en (%.3f, %.3f) y no en (%.3f, %.3f)", 90 * g, cx, cy,
                  sitio[g][0] * sx, sitio[g][1] * sy);
    }
    bp_close(d);
    pdf_liberar(&p);
    return resultado("medidas_pagina");
}
