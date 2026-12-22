/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las fuentes estándar sin incrustar (Kripta Studios): Helvetica, Times y Courier en sus cuatro estilos (y,
 * donde el motor las lleva, Symbol y ZapfDingbats), sin /Widths ni descriptor, salen con sus anchos haya o no fuentes
 * en el sistema. Cada página escribe cuatro M en blanco y una I en negro: el centro de la tinta tiene que caer a
 * cuatro avances de M más medio avance de I (los de las métricas de Adobe). Sale con 0 si todo va bien. */
#include <math.h>

#include "prueba.h"

enum { LADO = 200, CUERPO = 40 };

static const struct {
    const char *nombre;
    int m, i; /* avances de M y de I, en milésimas */
} caras[] = {
    {"Helvetica", 833, 278},   {"Helvetica-Bold", 833, 278},    {"Helvetica-Oblique", 833, 278},
    {"Helvetica-BoldOblique", 833, 278},                        {"Times-Roman", 889, 333},
    {"Times-Bold", 944, 389},  {"Times-Italic", 833, 333},      {"Times-BoldItalic", 889, 389},
    {"Courier", 600, 600},     {"Courier-Bold", 600, 600},      {"Courier-Oblique", 600, 600},
    {"Courier-BoldOblique", 600, 600},
#if !defined(_WIN32) && !defined(__APPLE__)
    {"Symbol", 889, 333},      {"ZapfDingbats", 833, 823}, /* los códigos de M y de I en su codificación */
#endif
};
enum { N_CARAS = sizeof(caras) / sizeof(caras[0]) };

static pdf pdf_de_prueba(const char *fuente) {
    char cont[128];
    snprintf(cont, sizeof(cont), "BT /F1 %d Tf 1 g 10 80 Td (MMMM) Tj 0 g (I) Tj ET", CUERPO);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R"
                   " /Resources << /Font << /F1 5 0 R >> >> >>", LADO, LADO);
    pdf_contenido(&p, cont);
    pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /%s >>", fuente);
    pdf_acabar(&p);
    return p;
}

int main(void) {
    static uint8_t px[LADO * LADO * 4];
    for (int c = 0; c < N_CARAS; c++) {
        pdf p = pdf_de_prueba(caras[c].nombre);
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, LADO, LADO, 1, px);
        bp_close(d);
        pdf_liberar(&p);
        double tinta = 0.0, suma = 0.0;
        for (int i = 0; i < LADO * LADO; i++) {
            double t = 255.0 - px[4 * i];
            tinta += t;
            suma += t * (i % LADO + 0.5);
        }
        double x = tinta > 0.0 ? suma / tinta : -1.0;
        double quiere = 10.0 + CUERPO * (4.0 * caras[c].m + 0.5 * caras[c].i) / 1000.0;
        /* la inclinación de las cursivas corre el centro de la I hacia la derecha */
        double tol = strstr(caras[c].nombre, "Oblique") || strstr(caras[c].nombre, "Italic") ? 0.12 : 0.02;
        COMPROBAR(fabs(x - quiere) <= tol * CUERPO, "%s: el centro de la I está en %.2f, se esperaba %.2f", caras[c].nombre, x,
                  quiere);
    }
    return resultado("estandar");
}
