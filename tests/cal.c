/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de CalGray y CalRGB (Kripta Studios; ISO 32000-1, 8.6.5.2 y 8.6.5.3): se aplican /Gamma, /Matrix y /WhitePoint, y
 * el color es el mismo se pinte como se pinte. Cada página es un espacio y un color, en seis columnas: relleno, trazo,
 * sombreado axial, y ese color como alternativo de una Separation (relleno y sombreado) y como base de un Indexed. Con los
 * primarios de sRGB el resultado se sabe sin pasar por XYZ: la curva de sRGB de la componente elevada a su gamma. Cada
 * página, igual con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 120, COLUMNAS = 6, ANCHO = LADO / COLUMNAS };

#define D65 "/WhitePoint [0.9505 1 1.089] "
#define SRGB "/Matrix [0.4124 0.2126 0.0193 0.3576 0.7152 0.1192 0.1805 0.0722 0.9505] "
#define D50 "/WhitePoint [0.96422 1 0.82521] /Matrix [0.43607 0.22250 0.01393 0.38506 0.71688 0.09710 0.14308 0.06062 0.71417] "

typedef struct espacio {
    const char *cs;
    int n;            /* componentes */
    uint8_t c[3], rgb[3];
} espacio;

static const espacio espacios[] = {
    {"[/CalRGB << " D65 SRGB ">>]", 3, {128, 64, 191}, {188, 137, 225}},
    {"[/CalRGB << " D65 SRGB "/Gamma [2.2 2.2 2.2] >>]", 3, {128, 64, 191}, {129, 62, 192}},
    {"[/CalRGB << " D50 ">>]", 3, {128, 64, 191}, {188, 137, 225}}, /* el blanco D50 se adapta */
    {"[/CalRGB << " D50 "/Gamma [1.8 1.8 1.8] >>]", 3, {255, 255, 255}, {255, 255, 255}},
    {"[/CalGray << " D65 ">>]", 1, {64}, {137, 137, 137}},
    {"[/CalGray << " D65 "/Gamma 2.2 >>]", 1, {64}, {62, 62, 62}},
    {"[/CalRGB << " SRGB ">>]", 3, {128, 64, 191}, {128, 64, 191}}, /* sin /WhitePoint no vale: como DeviceRGB */
};
enum { NPAG = sizeof(espacios) / sizeof(espacios[0]) };

static pdf pdf_de_prueba(void) {
    pdf d = {0};
    pdf_arbol(&d, NPAG, 3, 2);
    for (int i = 0; i < NPAG; i++) {
        const espacio *e = &espacios[i];
        char v[64], hex[8], tinta[640];
        if (e->n == 1) {
            snprintf(v, sizeof(v), "%.6f", e->c[0] / 255.0);
            snprintf(hex, sizeof(hex), "%02x", e->c[0]);
        } else {
            snprintf(v, sizeof(v), "%.6f %.6f %.6f", e->c[0] / 255.0, e->c[1] / 255.0, e->c[2] / 255.0);
            snprintf(hex, sizeof(hex), "%02x%02x%02x", e->c[0], e->c[1], e->c[2]);
        }
        snprintf(tinta, sizeof(tinta), "[/Separation /Tinta %s << /FunctionType 2 /Domain [0 1] /N 1 /C0 [%s] /C1 [%s] >>]",
                 e->cs, v, v);
        pdf_objeto(&d, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 120 120] /Contents %d 0 R /Resources <<"
                       " /ColorSpace << /C %s /T %s /I [/Indexed %s 0 <%s>] >> /Shading <<"
                       " /A << /ShadingType 2 /ColorSpace %s /Coords [0 0 120 0] /Function"
                       " << /FunctionType 2 /Domain [0 1] /N 1 /C0 [%s] /C1 [%s] >> >>"
                       " /B << /ShadingType 2 /ColorSpace %s /Coords [0 0 120 0] /Function"
                       " << /FunctionType 2 /Domain [0 1] /N 1 /C0 [0] /C1 [1] >> >> >> >> >>",
                   4 + 2 * i, e->cs, tinta, e->cs, hex, e->cs, v, v, tinta);
        texto c = {0};
        poner(&c, "/C cs %s scn 0 0 20 120 re f /C CS %s SCN 20 w 30 0 m 30 120 l S q 40 0 20 120 re W n /A sh Q"
                  " /T cs 1 scn 60 0 20 120 re f q 80 0 20 120 re W n /B sh Q /I cs 0 scn 100 0 20 120 re f", v, v);
        pdf_contenido(&d, c.b);
        free(c.b);
    }
    pdf_acabar(&d);
    return d;
}

int main(void) {
    pdf doc = pdf_de_prueba();
    bp_doc *d = pdf_abrir(&doc);
    static uint8_t a[LADO * LADO * 4];
    for (int p = 0; p < NPAG; p++) {
        dibujar_igual(d, p, LADO, a);
        for (int k = 0; k < COLUMNAS; k++) comprobar_punto(a, LADO, p, ANCHO * k + ANCHO / 2, LADO / 2, espacios[p].rgb, 1);
    }
    bp_close(d);
    pdf_liberar(&doc);
    return resultado("cal");
}
