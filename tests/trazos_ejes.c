/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los trazos de varios tramos paralelos a los ejes (Kripta Studios; ISO 32000-1, 8.5.3.2): el marco de un re y las
 * quebradas de una tabla llevan en cada píxel la parte de él que cubren, no todo o nada según su centro. Con los bordes en la
 * rejilla, ningún píxel queda a medias. Sale con 0 si todo va bien. */
#include "prueba.h"

#include <math.h>

#define LADO 60

/* Marcos: x, y, ancho, alto y grosor. */
static const double marcos[][5] = {
    {10, 10, 40, 30, 2}, {10.5, 10.5, 40, 30, 3}, {10.3, 10.6, 40, 30, 2}, {10.25, 12.4, 33.3, 27.1, 2.6}, {12, 11, 30, 35, 4.5},
    {10, 10, 40, 30, 3}, {48.7, 45.2, -35.1, -30.4, 5},
};
#define MARCOS ((int)(sizeof(marcos) / sizeof(marcos[0])))

/* Lo que mide lo común a [a, b] y [c, d]. */
static double comun(double a, double b, double c, double d) { return fmax(fmin(b, d) - fmax(a, c), 0); }

int main(void) {
    pdf o = {0};
    pdf_arbol(&o, 2 * MARCOS, 3, 2);
    for (int i = 0; i < 2 * MARCOS; i++) {
        const double *m = marcos[i / 2];
        texto t = {0};
        if (i % 2 == 0) poner(&t, "%g w %g %g %g %g re S", m[4], m[0], m[1], m[2], m[3]);
        else poner(&t, "%g w %g %g m %g %g l %g %g l S", m[4], m[0], m[1], m[0] + m[2], m[1], m[0] + m[2], m[1] + m[3]); /* una escuadra */
        pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R >>", LADO, LADO, 4 + 2 * i);
        pdf_contenido(&o, t.b);
        free(t.b);
    }
    pdf_acabar(&o);
    bp_doc *d = pdf_abrir(&o);
    static uint8_t im[LADO * LADO * 4];
    for (int i = 0; i < 2 * MARCOS; i++) {
        const double *m = marcos[i / 2], h = m[4] / 2;
        const double x0 = fmin(m[0], m[0] + m[2]), x1 = fmax(m[0], m[0] + m[2]), y0 = fmin(m[1], m[1] + m[3]), y1 = fmax(m[1], m[1] + m[3]);
        dibujar_igual(d, i, LADO, im);
        double peor = 0;
        for (int y = 0; y < LADO; y++) {
            for (int x = 0; x < LADO; x++) {
                double debe;
                if (i % 2 == 0) { /* lo de fuera menos el hueco, si queda */
                    debe = comun(x, x + 1, x0 - h, x1 + h) * comun(y, y + 1, y0 - h, y1 + h);
                    if (x1 - x0 > 2 * h && y1 - y0 > 2 * h) debe -= comun(x, x + 1, x0 + h, x1 - h) * comun(y, y + 1, y0 + h, y1 - h);
                } else { /* los dos tramos y el pico del inglete, sin contar dos veces su cruce */
                    const double sx = m[2] < 0 ? -1 : 1, sy = m[3] < 0 ? -1 : 1, c = m[0] + m[2];
                    const double ha = fmin(m[0], c + sx * h), hb = fmax(m[0], c + sx * h), va = fmin(m[1] - sy * h, m[1] + m[3]);
                    const double vb = fmax(m[1] - sy * h, m[1] + m[3]);
                    const double ex = comun(x, x + 1, ha, hb), ey = comun(y, y + 1, m[1] - h, m[1] + h);
                    const double fx = comun(x, x + 1, c - h, c + h), fy = comun(y, y + 1, va, vb);
                    debe = ex * ey + fx * fy - comun(x, x + 1, fmax(ha, c - h), fmin(hb, c + h)) * comun(y, y + 1, fmax(va, m[1] - h), fmin(vb, m[1] + h));
                }
                const double hay = (255 - im[4 * ((LADO - 1 - y) * LADO + x)]) / 255.0;
                if (fabs(hay - debe) > fabs(peor)) peor = hay - debe;
            }
        }
        COMPROBAR(fabs(peor) <= (i / 2 < 2 ? 0.004 : 0.035), "%s %d: un píxel se desvía %.3f", i % 2 ? "escuadra" : "marco", i / 2, peor);
    }
    bp_close(d);
    pdf_liberar(&o);
    return resultado("trazos en los ejes");
}
