/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los recortes de caja pequeña (Kripta Studios; ISO 32000-1, 8.5.4). Un recorte pequeño usa una máscara del
 * grupo del intérprete (kripta_mascaras_recorte.inc); una ruta de más de 1024 puntos, una máscara nueva de página
 * entera. Cada página se dibuja dos veces: con sus recortes tal cual y con el primer vértice de cada recorte repetido
 * 1100 veces, que es la misma figura. Las dos imágenes tienen que ser iguales byte a byte, con 1 y con 8 hilos, y no
 * estar vacías. Sale con 0 si todo va bien. */
#include <math.h>

#include "prueba.h"

enum { LADO = 300, REPETIDOS = 1100 };

static bool lento; /* repetir el primer vértice de los recortes */

/* Recorte con el polígono xy de n vértices. */
static void recorte(texto *o, const double *xy, int n, const char *op) {
    poner(o, "%.3f %.3f m ", xy[0], xy[1]);
    for (int i = 0; lento && i < REPETIDOS; i++) poner(o, "%.3f %.3f l ", xy[0], xy[1]);
    for (int i = 1; i < n; i++) poner(o, "%.3f %.3f l ", xy[2 * i], xy[2 * i + 1]);
    poner(o, "h %s n\n", op);
}

/* A múltiplos de 0,5 (exactos en píxeles, a 1,5 px por punto): el intérprete guarda los rectángulos en float y la ruta
 * con vértices repetidos va en double. */
static void rect(texto *o, double x, double y, double w, double h) {
    x = floor(2.0 * x) / 2.0;
    y = floor(2.0 * y) / 2.0;
    w = floor(2.0 * w) / 2.0;
    h = floor(2.0 * h) / 2.0;
    recorte(o, (const double[]){x, y, x + w, y, x + w, y + h, x, y + h}, 4, "W");
}

static void triangulo(texto *o, double x, double y, double l) {
    recorte(o, (const double[]){x, y, x + l, y + l * 0.3, x + l * 0.2, y + l}, 3, "W");
}

/* Pentágono estrellado: con W* el centro queda fuera. */
static void estrella(texto *o, double x, double y, double l, const char *op) {
    recorte(o, (const double[]){x + l * 0.5, y + l, x + l * 0.2, y, x + l, y + l * 0.62, x, y + l * 0.62, x + l * 0.8, y}, 5, op);
}

static void color(texto *o, int k) { poner(o, "%.2f %.2f %.2f rg ", (k * 37 % 100) / 100.0, (k * 59 % 100) / 100.0, (k * 83 % 100) / 100.0); }

/* Miles de recortes seguidos: rectángulos, triángulos y estrellas, con rellenos y puntos. */
static void seguidos(texto *o) {
    poner(o, "1 J 0.4 w\n");
    for (int k = 0; k < 900; k++) {
        double x = 3 + (k % 30) * 6.5, y = 3 + (double)(k / 30) * 6.5;
        poner(o, "q ");
        if (k % 3 == 0) rect(o, x, y, 5.3, 4.1);
        else if (k % 3 == 1) triangulo(o, x, y, 6.2);
        else estrella(o, x, y, 6.2, k % 2 ? "W*" : "W");
        color(o, k);
        poner(o, "%.3f %.3f 5 5 re f ", x + 1, y + 1);
        poner(o, "%.3f %.3f m %.3f %.3f l S Q\n", x + 2, y + 2, x + 2, y + 2);
    }
}

/* Recortes dentro de recortes, más hondos que el grupo de máscaras, con rellenos al bajar y al subir. */
static void anidados(texto *o) {
    for (int g = 0; g < 9; g++) {
        double x = 5 + (g % 3) * 65, y = 5 + (double)(g / 3) * 65;
        for (int k = 0; k < 14; k++) {
            poner(o, "q ");
            if (k % 2) estrella(o, x + k, y + k, 60 - k, g % 2 ? "W*" : "W");
            else rect(o, x + k * 0.7, y + k * 0.9, 58 - 2 * k, 57 - 2 * k);
            color(o, 14 * g + k);
            poner(o, "%.3f %.3f %.3f 60 re f\n", x + 2 * k, y, 60.0 - 3 * k);
        }
        for (int k = 13; k >= 0; k--) {
            color(o, 200 + 14 * g + k);
            poner(o, "%.3f %.3f 9 3 re f Q\n", x + 3 * k, y + 4 * k);
        }
    }
}

/* Dos recortes en el mismo q, recortes que no dejan nada, fuera de la página y que la cruzan por cada lado. */
static void bordes(texto *o) {
    static const double c[][2] = {{-20, 40}, {185, 60}, {80, -25}, {90, 180}, {-30, -30}, {180, 180}, {-90, 50}, {260, 50}, {50, 300}};
    for (int k = 0; k < 9; k++) {
        for (int j = 0; j < 3; j++) {
            poner(o, "q ");
            if (j == 0) rect(o, c[k][0], c[k][1], 40, 35);
            else if (j == 1) triangulo(o, c[k][0], c[k][1], 44);
            else estrella(o, c[k][0], c[k][1], 44, "W*");
            color(o, 9 * j + k);
            poner(o, "%.3f %.3f 30 200 re f Q\n", c[k][0] + 9 * j, c[k][1] - 50);
        }
    }
    for (int k = 0; k < 40; k++) {
        double x = 45 + (k % 8) * 14, y = 45 + (double)(k / 8) * 20;
        poner(o, "q ");
        triangulo(o, x, y, 13);
        color(o, k);
        poner(o, "%.3f %.3f 6 20 re f\n", x, y);
        if (k % 4 == 0) rect(o, x + 20, y, 3, 3); /* disjunto: no queda nada */
        else if (k % 4 == 1) poner(o, "0 0 m W n "); /* sin área */
        else rect(o, x + 2, y + 1, 7, 9);
        color(o, k + 50);
        poner(o, "%.3f %.3f 20 20 re f Q\n", x, y);
    }
}

/* Lo que lee la máscara de otras formas: degradado, máscara suave, formulario, imagen, patrón, texto y /Multiply. */
static void lectores(texto *o) {
    static const char *const que[] = {
        "/Sh sh", "/S gs 0 0.4 0.8 rg 0 0 200 200 re f", "/Fm Do", "/Gr Do",
        "200 0 0 200 0 0 cm BI /W 2 /H 2 /CS /G /BPC 8 ID \x20\x90\x60\xC0 EI", "/Pattern cs /P scn 0 0 200 200 re f",
        "/M gs 0.9 0.5 0.2 rg 0 0 200 200 re f", "0.2 0.7 0.1 RG 5 w 0 0 m 200 200 l 0 200 m 200 0 l S",
        "BT /F1 60 Tf 7 Tr 0 0 Td (HWHW) Tj ET 0.7 0 0.7 rg 0 0 200 200 re f",
    };
    poner(o, "0.95 0.9 0.8 rg 0 0 200 200 re f\n");
    for (int v = 0; v < 2; v++) {
        for (int k = 0; k < 81; k++) {
            double x = 2 + (k % 9) * 22 + v, y = 2 + (double)(k / 9) * 22 - v;
            poner(o, "q ");
            if ((k + v) % 2) triangulo(o, x, y, 20);
            else rect(o, x, y, 17.5, 18.5);
            if (k % 5 == 0) {
                poner(o, "q ");
                estrella(o, x, y, 19, "W*");
            }
            poner(o, "%s\n%s", que[(k + k / 9) % 9], k % 5 == 0 ? "Q " : "");
            color(o, k);
            poner(o, "%.3f %.3f 3 40 re f Q\n", x + 8, y);
        }
    }
}

static void (*const paginas[])(texto *) = {seguidos, anidados, bordes, lectores};
enum { NPAG = sizeof(paginas) / sizeof(paginas[0]), OBJ_FORMAS = 3 + 2 * NPAG };
_Static_assert(OBJ_FORMAS == 11, "los recursos citan los formularios como 11, 12 y 13");

#define RECURSOS "<< /Font << /F1 << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >>" \
    " /Shading << /Sh << /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 200 200] /Extend [true true]" \
    " /Function << /FunctionType 2 /Domain [0 1] /C0 [1 0 0] /C1 [0 0 1] /N 1 >> >> >>" \
    " /Pattern << /P << /PatternType 2 /Shading << /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 200 200 0]" \
    " /Function << /FunctionType 2 /Domain [0 1] /C0 [0 1 0] /C1 [0 0 0] /N 1 >> >> >> >>" \
    " /ExtGState << /M << /BM /Multiply >> /S << /SMask << /S /Luminosity /G 13 0 R >> >> >>" \
    " /XObject << /Fm 11 0 R /Gr 12 0 R >> >>"

/* Formularios: uno corriente, un grupo de transparencia y el de la máscara suave, todos con recortes dentro. */
static void formulario(texto *o, int k) {
    for (int i = 0; i < 25; i++) {
        double x = (i % 5) * 40, y = (double)(i / 5) * 40;
        poner(o, "q ");
        if ((i + k) % 2) triangulo(o, x, y, 38);
        else estrella(o, x, y, 38, "W*");
        if (k == 2) poner(o, "%.2f g ", 0.3 + i / 40.0);
        else color(o, 11 * k + i);
        poner(o, "0 0 200 200 re f Q\n");
    }
}

static pdf pdf_de_prueba(bool repetidos) {
    pdf p = {0};
    pdf_arbol(&p, NPAG, 3, 2);
    for (int i = 0; i < NPAG + 3; i++) {
        texto c = {0};
        /* El contenido del formulario y del grupo va siempre tal cual: el motor los dibuja de otra forma según lo que ocupa. */
        lento = repetidos && (i < NPAG || i == NPAG + 2);
        if (i < NPAG) paginas[i](&c);
        else formulario(&c, i - NPAG);
        if (i < NPAG) {
            pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents %d 0 R /Resources %s >>", 4 + 2 * i,
                       RECURSOS);
            pdf_contenido(&p, c.b);
        } else {
            static const char *const grupo[] = {"", "/Group << /S /Transparency /CS /DeviceRGB >>",
                                                "/Group << /S /Transparency /CS /DeviceGray >>"};
            pdf_flujo(&p, c.b, c.n, "/Type /XObject /Subtype /Form /BBox [0 0 200 200] %s", grupo[i - NPAG]);
        }
        free(c.b);
    }
    pdf_acabar(&p);
    return p;
}

int main(void) {
    static uint8_t img[4][LADO * LADO * 4];
    pdf doc[2] = {pdf_de_prueba(false), pdf_de_prueba(true)};
    bp_doc *d[2] = {pdf_abrir(&doc[0]), pdf_abrir(&doc[1])};
    for (int p = 0; p < NPAG; p++) {
        for (int k = 0; k < 4; k++) { /* k: bit 0, vértices repetidos; bit 1, 8 hilos */
            dibujar(d[k & 1], p, LADO, LADO, k & 2 ? 8 : 1, img[k]);
        }
        size_t pintados = 0;
        for (size_t i = 0; i < LADO * LADO; i++) {
            const uint8_t *c = &img[0][i * 4];
            pintados += c[0] != 255 || c[1] != 255 || c[2] != 255;
        }
        COMPROBAR(pintados > LADO * LADO / 8, "página %d casi vacía (%zu píxeles)", p + 1, pintados);
        for (int k = 1; k < 4; k++) {
            size_t dif = 0;
            for (size_t i = 0; i < sizeof(img[0]); i++) dif += img[0][i] != img[k][i];
            COMPROBAR(dif == 0, "página %d: %zu bytes distintos (%s, %d hilos)", p + 1, dif,
                      k & 1 ? "vértices repetidos" : "tal cual", k & 2 ? 8 : 1);
        }
    }
    for (int v = 0; v < 2; v++) {
        bp_close(d[v]);
        pdf_liberar(&doc[v]);
    }
    return resultado("recortes");
}
