/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los trazos finos que no son opacos (Kripta Studios; ISO 32000-1, 8.5.3.2 y 11.7.4.4): un trazo es un solo objeto
 * también con dos píxeles de grosor o menos, así que su tinta es largo · grosor · CA, tenga los puntos que tenga, y ningún
 * píxel lleva más que CA. Compuesto tramo a tramo, uno de tramos de menos de un píxel sale casi opaco.
 *
 * Lo mismo en las texturas de los formularios, donde un trazo de menos de un píxel es solo su área: la mayor cobertura de sus
 * tramos la perdería y su suma compuesta de uno en uno la pasa. Sale con 0 si todo va bien. */
#include "prueba.h"

#include <math.h>

#define LADO 200
#define PI 3.14159265358979323846

typedef struct caso {
    const char *nombre, *estado; /* /A: CA 0.5; /M: Multiply con CA 1 */
    const char *trazo;           /* operadores antes del trayecto */
    double w;
    int puntos, copias;          /* del trayecto; copias en otro subtrayecto, idénticas */
    int form;                    /* 0: en la página; k: en un grupo dibujado k veces a un décimo */
    double tinta;                /* parte de largo · w que se pinta (guiones) */
    double margen;
} caso;

static const caso casos[] = {
    {"0,4 px, 60 puntos", "A", "1 J 1 j", 0.4, 60, 1, 0, 1, 0.04},
    {"0,4 px, 4000 puntos", "A", "1 J 1 j", 0.4, 4000, 1, 0, 1, 0.04},
    {"0,8 px, 4000 puntos, a tope e inglete", "A", "0 J 0 j", 0.8, 4000, 1, 0, 1, 0.04},
    {"1 px, 4000 puntos, bisel", "A", "2 J 2 j", 1.0, 4000, 1, 0, 1, 0.04},
    {"0 w, 4000 puntos", "A", "0 J 0 j 0 w", 0, 4000, 1, 0, 1, 0.04},
    {"1,3 px, 4000 puntos, redondo", "A", "1 J 1 j", 1.3, 4000, 1, 0, 1, 0.04},
    {"1,5 px, 4000 puntos, a tope e inglete", "A", "0 J 0 j", 1.5, 4000, 1, 0, 1, 0.04},
    {"1,9 px, 4000 puntos, cuadrado e inglete", "A", "2 J 0 j", 1.9, 4000, 1, 0, 1, 0.04},
    {"2 px, 4000 puntos, redondo e inglete", "A", "1 J 0 j", 2.0, 4000, 1, 0, 1, 0.04},
    {"1,3 px, dos veces en el mismo trayecto", "A", "1 J 1 j", 1.3, 800, 2, 0, 1, 0.04},
    {"1,3 px, Multiply", "M", "1 J 1 j", 1.3, 4000, 1, 0, 1, 0.04},
    {"0,6 px, Multiply", "M", "0 J 1 j", 0.6, 4000, 1, 0, 1, 0.04},
    {"1,2 px con guiones, dos veces", "A", "0 J 1 j [6 4] 0 d", 1.2, 4000, 2, 0, 0.6, 0.05},
    {"0,7 px con guiones", "A", "0 J 1 j [6 4] 0 d", 0.7, 4000, 1, 0, 0.6, 0.05},
    {"0,5 px, en un formulario", "A", "1 J 1 j", 5, 4000, 1, 5, 1, 0.05},
    {"0,08 px, en un formulario", "A", "1 j", 0.8, 4000, 1, 5, 1, 0.12},
    {"0,5 px, en un formulario, dos veces y Multiply", "M", "1 J 1 j", 5, 1000, 1, 5, 1, 0.05},
};
#define CASOS ((int)(sizeof(casos) / sizeof(casos[0])))

/* Una onda de lado `lado`: su trayecto en t y su largo. */
static double onda(texto *t, const caso *c, double lado) {
    double largo = 0;
    for (int k = 0; k < c->copias; k++) {
        double x0 = 0, y0 = 0;
        for (int i = 0; i < c->puntos; i++) {
            const double u = (double)i / (c->puntos - 1), x = lado * (0.1013 + 0.8 * u), y = lado * (0.5021 + 0.3 * sin(2 * PI * 2 * u));
            poner(t, "%.5f %.5f %s ", x, y, i ? "l" : "m");
            if (i && !k) largo += hypot(x - x0, y - y0);
            x0 = x, y0 = y;
        }
    }
    return largo;
}

int main(void) {
    pdf o = {0};
    texto hijas = {0};
    for (int i = 0; i < CASOS; i++) poner(&hijas, " %d 0 R", 3 + 3 * i);
    pdf_objeto(&o, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&o, "<< /Type /Pages /Count %d /MediaBox [0 0 %d %d] /Kids [%s ] >>", CASOS, LADO, LADO, hijas.b);
    free(hijas.b);
    const char *estados = "/ExtGState << /A << /CA .5 >> /M << /BM /Multiply >> >>";
    double tinta[CASOS];
    for (int i = 0; i < CASOS; i++) {
        const caso *c = &casos[i];
        texto t = {0}, p = {0};
        poner(&t, "0.4 G %g w %s /%s gs ", c->w, c->trazo, c->estado);
        const double escala = c->form ? 0.1 : 1.0, lado = c->form ? 900 : LADO;
        const double largo = onda(&t, c, lado) * escala, w = c->w > 0 ? c->w * escala : 1.0;
        poner(&t, "S");
        /* 0.4 de gris: con CA 0.5 o con Multiply, sobre blanco, un píxel lleno pierde 0.3 o 0.6 */
        tinta[i] = largo * w * c->tinta * (c->estado[0] == 'A' ? 0.3 : 0.6) * (c->form ? c->form : 1);
        for (int k = 0; k < c->form; k++) poner(&p, "q 0.1 0 0 0.1 %d %d cm /F Do Q ", 5 + 100 * (k % 2), 5 + 33 * k);
        pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /Contents %d 0 R /Resources << %s /XObject << /F %d 0 R >> >> >>", 4 + 3 * i, estados,
                   5 + 3 * i);
        pdf_contenido(&o, c->form ? p.b : t.b);
        pdf_flujo(&o, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 900 900] /Resources << %s >>", estados);
        free(t.b);
        free(p.b);
    }
    pdf_acabar(&o);
    bp_doc *d = pdf_abrir(&o);
    static uint8_t im[LADO * LADO * 4];
    for (int i = 0; i < CASOS; i++) {
        const caso *c = &casos[i];
        dibujar_igual(d, i, LADO, im);
        double suma = 0;
        int menor = 255;
        for (int k = 0; k < LADO * LADO; k++) {
            suma += (255 - im[4 * k]) / 255.0;
            if (im[4 * k] < menor) menor = im[4 * k];
        }
        const int tope = c->estado[0] == 'A' ? 178 : 102;
        COMPROBAR(fabs(suma / tinta[i] - 1) <= c->margen, "%s: %.1f px² de tinta y son %.1f", c->nombre, suma, tinta[i]);
        COMPROBAR(c->form || menor >= tope - 2, "%s: hay un píxel a %d, y el trazo es %d", c->nombre, menor, tope);
    }
    bp_close(d);
    pdf_liberar(&o);
    return resultado("trazo fino que no es opaco");
}
