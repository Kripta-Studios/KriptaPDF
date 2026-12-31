/* SPDX-License-Identifier: AGPL-3.0-only */
/* Formularios que solo llevan otro de su tamaño (Kripta Studios; bp_ld_envuelto, en kripta_lienzo_franjas.inc). Con varios hilos el lienzo
 * diferido pinta el de más adentro y lo compone una vez, no una por nivel: tiene que salir lo mismo que con 1 hilo, byte a byte. Cajas que
 * cambian unas décimas de un nivel a otro (el de fuera corta donde el de dentro no), derechas y giradas; capas al 99,5 %, que juntas casi
 * tapan; y algo que lo impide: transparencia (al 95 %), un modo de fusión, otra figura, el formulario corrido o usado dos veces, o una parte
 * del de más adentro ya pintada. */
#include "bp_internal.h"
#include "prueba.h"
#include <math.h>

enum { LADO = 500, GRANDE = 1500, PDFS = 72, NIVELES = 4, PRIMERO = 5 };
static uint32_t semilla = 20261227;
static double en(double a, double b) {
    semilla = semilla * 1664525u + 1013904223u;
    return a + (b - a) * (double)(semilla >> 8) / 16777216.0;
}

static void figuras(texto *t, int n) {
    for (int k = 0; k < n; k++) {
        const double x = en(0, LADO), y = en(0, LADO), r = en(4, 60), giro = en(0, 6);
        const int lados = 3 + (int)en(0, 9);
        poner(t, "%.3f %.3f %.3f rg ", en(0, 1), en(0, 1), en(0, 1));
        for (int i = 0; i < lados; i++) {
            const double g = giro + 6.2831853 * i / lados;
            poner(t, "%.2f %.2f %s ", x + r * cos(g), y + r * sin(g), i ? "l" : "m");
        }
        poner(t, "h f\n");
    }
}

int main(void) {
    static uint8_t una[GRANDE * GRANDE * 4], otra[GRANDE * GRANDE * 4];
    static const char *const estorbos[] = {"/A gs ", "/M gs ", "1 0 0 1 .4 0 cm ", "30 30 390 380 re W n ", ".2 .6 .4 rg 60 60 90 50 re f "};
    for (int i = 0; i < PDFS; i++) {
        const int niveles = 2 + i % (NIVELES - 1), estorbo = i % 3 == 2 ? (i / 3) % 6 : -1;
        const double x0 = en(-10, 60), y0 = en(-10, 60), x1 = x0 + en(330, 430), y1 = y0 + en(330, 430), g = i % 4 ? en(-.2, .2) : 0.0;
        pdf p = {0};
        pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
        pdf_objeto(&p, "<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /F %d 0 R >> >> >>", LADO, LADO, PRIMERO);
        texto t = {0};
        if (i % 2) poner(&t, "%.2f .8 %.2f rg 0 0 %d %d re f ", en(0, 1), en(0, 1), LADO, LADO);
        poner(&t, "q %.5f %.5f %.5f %.5f %.2f %.2f cm /F Do Q", cos(g), sin(g), -sin(g), cos(g), 40 * fabs(g), 40 * fabs(g));
        pdf_contenido(&p, t.b);
        free(t.b);
        for (int k = 0; k < niveles; k++) {
            texto c = {0};
            if (k + 1 < niveles) {
                const char *algo = estorbo >= 0 && estorbo < 5 && k == i / 18 % (niveles - 1) ? estorbos[estorbo] : "";
                poner(&c, "q %s/F Do Q%s", algo, estorbo == 5 && k == 0 ? " /F Do" : "");
            } else {
                if (i % 5 != 4) poner(&c, "q /C gs %d g -50 -50 700 700 re f -50 -50 700 700 re f Q\n", i / 2 % 2);
                figuras(&c, 25);
                if (i % 4 == 3) { /* el degradado pinta a mano en sus filas: esa parte del formulario ya está hecha cuando se compone */
                    poner(&c, "q %.1f %.1f 120 30 re W n /S sh Q\n", en(80, 250), en(80, 300));
                    figuras(&c, 10);
                }
            }
            char hijo[32] = "";
            if (k + 1 < niveles) snprintf(hijo, sizeof(hijo), "/F %d 0 R", PRIMERO + k + 1);
            pdf_flujo(&p, c.b, c.n, "/Type /XObject /Subtype /Form %s/BBox [%.3f %.3f %.3f %.3f] /Resources << /ExtGState << /A << /ca .95 >> /C << /ca .995 >> %s>> "
                      "/Shading << /S << /ShadingType 2 /ColorSpace /DeviceGray /Coords [90 0 380 0] /Extend [true true] "
                      "/Function << /FunctionType 2 /Domain [0 1] /C0 [0] /C1 [1] /N 1 >> >> >> /XObject << %s >> >>", estorbo == 0 || estorbo == 1 || i % 4 == 1 ? "/Group << /S /Transparency >> " : "",
                      x0 + en(-.4, .4), y0 + en(-.4, .4), x1 + en(-.4, .4), y1 + en(-.4, .4),
                      estorbo == 1 ? "/M << /BM /Multiply >> " : "", hijo);
            free(c.b);
        }
        pdf_acabar(&p);
        bp_doc *d = pdf_abrir(&p);
        const int lado = i % 2 ? GRANDE : 1003;
        dibujar(d, 0, lado, lado, 1, una);
        for (int h = 2; h <= 8; h *= 2) {
            dibujar(d, 0, lado, lado, h, otra);
            COMPROBAR(memcmp(una, otra, (size_t)lado * (size_t)lado * 4u) == 0, "PDF %d: con %d hilos no sale como con 1", i, h);
        }
        bp_close(d);
        pdf_liberar(&p);
    }
    return resultado("formularios_envueltos");
}
