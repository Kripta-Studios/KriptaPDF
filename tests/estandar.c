/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las fuentes estándar sin incrustar (Kripta Studios): Helvetica, Times y Courier en sus cuatro estilos (y,
 * donde el motor las lleva, Symbol y ZapfDingbats), sin /Widths ni descriptor, salen con sus anchos haya o no fuentes
 * en el sistema. Cada página escribe cuatro M en blanco y una I en negro: el centro de la tinta tiene que caer a
 * cuatro avances de M más medio avance de I (los de las métricas de Adobe). Sale con 0 si todo va bien. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kret_pdf_engine.h"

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

static size_t pdf_de_prueba(char *b, size_t cap, const char *fuente) {
    char cont[128], obj[5][256];
    int k = snprintf(cont, sizeof(cont), "BT /F1 %d Tf 1 g 10 80 Td (MMMM) Tj 0 g (I) Tj ET", CUERPO);
    snprintf(obj[0], sizeof(obj[0]), "<< /Type /Catalog /Pages 2 0 R >>");
    snprintf(obj[1], sizeof(obj[1]), "<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
    snprintf(obj[2], sizeof(obj[2]), "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R"
             " /Resources << /Font << /F1 5 0 R >> >> >>", LADO, LADO);
    snprintf(obj[3], sizeof(obj[3]), "<< /Length %d >>\nstream\n%s\nendstream", k, cont);
    snprintf(obj[4], sizeof(obj[4]), "<< /Type /Font /Subtype /Type1 /BaseFont /%s >>", fuente);
    size_t off[5], n = (size_t)snprintf(b, cap, "%%PDF-1.4\n");
    for (int i = 0; i < 5; i++) {
        off[i] = n;
        n += (size_t)snprintf(b + n, cap - n, "%d 0 obj\n%s\nendobj\n", i + 1, obj[i]);
    }
    size_t xref = n;
    n += (size_t)snprintf(b + n, cap - n, "xref\n0 6\n0000000000 65535 f \n");
    for (int i = 0; i < 5; i++) n += (size_t)snprintf(b + n, cap - n, "%010zu 00000 n \n", off[i]);
    n += (size_t)snprintf(b + n, cap - n, "trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", xref);
    return n;
}

int main(void) {
    static uint8_t px[LADO * LADO * 4];
    int fallos = 0;
    for (int c = 0; c < N_CARAS; c++) {
        char pdf[2048], err[256] = "";
        size_t n = pdf_de_prueba(pdf, sizeof(pdf), caras[c].nombre);
        bp_doc *d = bp_open_memory((const uint8_t *)pdf, n, err, sizeof(err));
        bp_render_opts o;
        memset(&o, 0, sizeof(o));
        o.num_threads = 1;
        if (!d || bp_render_page(d, 0, LADO, LADO, &o, px) != 0) {
            fprintf(stderr, "FALLO: %s: no se dibuja la página (%s)\n", caras[c].nombre, err);
            fallos++;
        } else {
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
            if (!(fabs(x - quiere) <= tol * CUERPO)) {
                fprintf(stderr, "FALLO: %s: el centro de la I está en %.2f, se esperaba %.2f\n", caras[c].nombre, x, quiere);
                fallos++;
            }
        }
        if (d) bp_close(d);
    }
    printf("estandar: %s\n", fallos ? "FALLA" : "ok");
    return fallos ? 1 : 0;
}
