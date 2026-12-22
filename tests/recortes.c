/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los recortes de caja pequeña (Kripta Studios; ISO 32000-1, 8.5.4). Un recorte pequeño usa una máscara del
 * grupo del intérprete (kripta_mascaras.inc); una ruta de más de 1024 puntos, una máscara nueva de página entera. Cada
 * página se dibuja dos veces: con sus recortes tal cual y con el primer vértice de cada recorte repetido 1100 veces,
 * que es la misma figura. Las dos imágenes tienen que ser iguales byte a byte, con 1 y con 8 hilos, y no estar
 * vacías. Sale con 0 si todo va bien. */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kret_pdf_engine.h"

enum { LADO = 300, REPETIDOS = 1100 };

static int fallos = 0;
#define COMPROBAR(c, ...) do { if (!(c)) { fprintf(stderr, "FALLO: " __VA_ARGS__); fputc('\n', stderr); fallos++; } } while (0)

typedef struct buf {
    char *b;
    size_t n, cap;
    int lento;          /* repetir el primer vértice de los recortes */
} buf;

static void ponerf(buf *o, const char *fmt, ...) {
    if (o->cap - o->n < 4096) {
        o->cap = 2 * o->cap + 65536;
        o->b = (char *)realloc(o->b, o->cap);
        if (!o->b) exit(2);
    }
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(o->b + o->n, o->cap - o->n, fmt, ap);
    va_end(ap);
    if (n > 0) o->n += (size_t)n;
}

/* Recorte con el polígono xy de n vértices. */
static void recorte(buf *o, const double *xy, int n, const char *op) {
    ponerf(o, "%.3f %.3f m ", xy[0], xy[1]);
    for (int i = 0; o->lento && i < REPETIDOS; i++) ponerf(o, "%.3f %.3f l ", xy[0], xy[1]);
    for (int i = 1; i < n; i++) ponerf(o, "%.3f %.3f l ", xy[2 * i], xy[2 * i + 1]);
    ponerf(o, "h %s n\n", op);
}

/* A múltiplos de 0,5 (exactos en píxeles, a 1,5 px por punto): el intérprete guarda los rectángulos en float y la ruta
 * con vértices repetidos va en double. */
static void rect(buf *o, double x, double y, double w, double h) {
    x = floor(2.0 * x) / 2.0;
    y = floor(2.0 * y) / 2.0;
    w = floor(2.0 * w) / 2.0;
    h = floor(2.0 * h) / 2.0;
    recorte(o, (const double[]){x, y, x + w, y, x + w, y + h, x, y + h}, 4, "W");
}

static void triangulo(buf *o, double x, double y, double l) {
    recorte(o, (const double[]){x, y, x + l, y + l * 0.3, x + l * 0.2, y + l}, 3, "W");
}

/* Pentágono estrellado: con W* el centro queda fuera. */
static void estrella(buf *o, double x, double y, double l, const char *op) {
    recorte(o, (const double[]){x + l * 0.5, y + l, x + l * 0.2, y, x + l, y + l * 0.62, x, y + l * 0.62, x + l * 0.8, y}, 5, op);
}

static void color(buf *o, int k) { ponerf(o, "%.2f %.2f %.2f rg ", (k * 37 % 100) / 100.0, (k * 59 % 100) / 100.0, (k * 83 % 100) / 100.0); }

/* Miles de recortes seguidos: rectángulos, triángulos y estrellas, con rellenos y puntos. */
static void seguidos(buf *o) {
    ponerf(o, "1 J 0.4 w\n");
    for (int k = 0; k < 900; k++) {
        double x = 3 + (k % 30) * 6.5, y = 3 + (double)(k / 30) * 6.5;
        ponerf(o, "q ");
        if (k % 3 == 0) rect(o, x, y, 5.3, 4.1);
        else if (k % 3 == 1) triangulo(o, x, y, 6.2);
        else estrella(o, x, y, 6.2, k % 2 ? "W*" : "W");
        color(o, k);
        ponerf(o, "%.3f %.3f 5 5 re f ", x + 1, y + 1);
        ponerf(o, "%.3f %.3f m %.3f %.3f l S Q\n", x + 2, y + 2, x + 2, y + 2);
    }
}

/* Recortes dentro de recortes, más hondos que el grupo de máscaras, con rellenos al bajar y al subir. */
static void anidados(buf *o) {
    for (int g = 0; g < 9; g++) {
        double x = 5 + (g % 3) * 65, y = 5 + (double)(g / 3) * 65;
        for (int k = 0; k < 14; k++) {
            ponerf(o, "q ");
            if (k % 2) estrella(o, x + k, y + k, 60 - k, g % 2 ? "W*" : "W");
            else rect(o, x + k * 0.7, y + k * 0.9, 58 - 2 * k, 57 - 2 * k);
            color(o, 14 * g + k);
            ponerf(o, "%.3f %.3f %.3f 60 re f\n", x + 2 * k, y, 60.0 - 3 * k);
        }
        for (int k = 13; k >= 0; k--) {
            color(o, 200 + 14 * g + k);
            ponerf(o, "%.3f %.3f 9 3 re f Q\n", x + 3 * k, y + 4 * k);
        }
    }
}

/* Dos recortes en el mismo q, recortes que no dejan nada, fuera de la página y que la cruzan por cada lado. */
static void bordes(buf *o) {
    static const double c[][2] = {{-20, 40}, {185, 60}, {80, -25}, {90, 180}, {-30, -30}, {180, 180}, {-90, 50}, {260, 50}, {50, 300}};
    for (int k = 0; k < 9; k++) {
        for (int j = 0; j < 3; j++) {
            ponerf(o, "q ");
            if (j == 0) rect(o, c[k][0], c[k][1], 40, 35);
            else if (j == 1) triangulo(o, c[k][0], c[k][1], 44);
            else estrella(o, c[k][0], c[k][1], 44, "W*");
            color(o, 9 * j + k);
            ponerf(o, "%.3f %.3f 30 200 re f Q\n", c[k][0] + 9 * j, c[k][1] - 50);
        }
    }
    for (int k = 0; k < 40; k++) {
        double x = 45 + (k % 8) * 14, y = 45 + (double)(k / 8) * 20;
        ponerf(o, "q ");
        triangulo(o, x, y, 13);
        color(o, k);
        ponerf(o, "%.3f %.3f 6 20 re f\n", x, y);
        if (k % 4 == 0) rect(o, x + 20, y, 3, 3); /* disjunto: no queda nada */
        else if (k % 4 == 1) ponerf(o, "0 0 m W n "); /* sin área */
        else rect(o, x + 2, y + 1, 7, 9);
        color(o, k + 50);
        ponerf(o, "%.3f %.3f 20 20 re f Q\n", x, y);
    }
}

/* Lo que lee la máscara de otras formas: degradado, máscara suave, formulario, imagen, patrón, texto y /Multiply. */
static void lectores(buf *o) {
    static const char *const que[] = {
        "/Sh sh", "/S gs 0 0.4 0.8 rg 0 0 200 200 re f", "/Fm Do", "/Gr Do",
        "200 0 0 200 0 0 cm BI /W 2 /H 2 /CS /G /BPC 8 ID \x20\x90\x60\xC0 EI", "/Pattern cs /P scn 0 0 200 200 re f",
        "/M gs 0.9 0.5 0.2 rg 0 0 200 200 re f", "0.2 0.7 0.1 RG 5 w 0 0 m 200 200 l 0 200 m 200 0 l S",
        "BT /F1 60 Tf 7 Tr 0 0 Td (HWHW) Tj ET 0.7 0 0.7 rg 0 0 200 200 re f",
    };
    ponerf(o, "0.95 0.9 0.8 rg 0 0 200 200 re f\n");
    for (int v = 0; v < 2; v++) {
        for (int k = 0; k < 81; k++) {
            double x = 2 + (k % 9) * 22 + v, y = 2 + (double)(k / 9) * 22 - v;
            ponerf(o, "q ");
            if ((k + v) % 2) triangulo(o, x, y, 20);
            else rect(o, x, y, 17.5, 18.5);
            if (k % 5 == 0) {
                ponerf(o, "q ");
                estrella(o, x, y, 19, "W*");
            }
            ponerf(o, "%s\n%s", que[(k + k / 9) % 9], k % 5 == 0 ? "Q " : "");
            color(o, k);
            ponerf(o, "%.3f %.3f 3 40 re f Q\n", x + 8, y);
        }
    }
}

static void (*const paginas[])(buf *) = {seguidos, anidados, bordes, lectores};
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
static void formulario(buf *o, int k) {
    for (int i = 0; i < 25; i++) {
        double x = (i % 5) * 40, y = (double)(i / 5) * 40;
        ponerf(o, "q ");
        if ((i + k) % 2) triangulo(o, x, y, 38);
        else estrella(o, x, y, 38, "W*");
        if (k == 2) ponerf(o, "%.2f g ", 0.3 + i / 40.0);
        else color(o, 11 * k + i);
        ponerf(o, "0 0 200 200 re f Q\n");
    }
}

static buf pdf_de_prueba(int lento) {
    buf o = {0};
    size_t off[OBJ_FORMAS + 3];
    int k = 0;
    ponerf(&o, "%%PDF-1.4\n");
    off[k++] = o.n;
    ponerf(&o, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    off[k++] = o.n;
    ponerf(&o, "2 0 obj\n<< /Type /Pages /Count %d /Kids [", NPAG);
    for (int i = 0; i < NPAG; i++) ponerf(&o, " %d 0 R", 3 + 2 * i);
    ponerf(&o, " ] >>\nendobj\n");
    for (int i = 0; i < NPAG + 3; i++) {
        /* El contenido del grupo va siempre tal cual: el motor lo dibuja de otra forma según lo que ocupa. */
        buf c = {.lento = lento && i != NPAG + 1};
        if (i < NPAG) paginas[i](&c);
        else formulario(&c, i - NPAG);
        if (i < NPAG) {
            off[k++] = o.n;
            ponerf(&o, "%d 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents %d 0 R /Resources ", k, k + 1);
            ponerf(&o, "%s >>\nendobj\n", RECURSOS);
        }
        off[k++] = o.n;
        ponerf(&o, "%d 0 obj\n<< /Length %zu", k, c.n);
        if (i >= NPAG) ponerf(&o, " /Type /XObject /Subtype /Form /BBox [0 0 200 200]");
        if (i > NPAG) ponerf(&o, " /Group << /S /Transparency /CS /%s >>", i == NPAG + 2 ? "DeviceGray" : "DeviceRGB");
        ponerf(&o, " >>\nstream\n");
        while (o.cap - o.n < c.n + 1) {
            o.cap *= 2;
            o.b = (char *)realloc(o.b, o.cap);
            if (!o.b) exit(2);
        }
        memcpy(o.b + o.n, c.b, c.n);
        o.n += c.n;
        ponerf(&o, "\nendstream\nendobj\n");
        free(c.b);
    }
    size_t xref = o.n;
    ponerf(&o, "xref\n0 %d\n0000000000 65535 f \n", k + 1);
    for (int i = 0; i < k; i++) ponerf(&o, "%010zu 00000 n \n", off[i]);
    ponerf(&o, "trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", k + 1, xref);
    return o;
}

int main(void) {
    static uint8_t img[4][LADO * LADO * 4];
    buf pdf[2] = {pdf_de_prueba(0), pdf_de_prueba(1)};
    bp_doc *d[2];
    for (int v = 0; v < 2; v++) {
        char err[256] = "";
        d[v] = bp_open_memory((const uint8_t *)pdf[v].b, pdf[v].n, err, sizeof(err));
        if (!d[v]) {
            fprintf(stderr, "FALLO: bp_open_memory: %s\n", err);
            return 1;
        }
    }
    for (int p = 0; p < NPAG; p++) {
        for (int k = 0; k < 4; k++) { /* k: bit 0, vértices repetidos; bit 1, 8 hilos */
            bp_render_opts o;
            memset(&o, 0, sizeof(o));
            o.num_threads = k & 2 ? 8 : 1;
            COMPROBAR(bp_render_page(d[k & 1], p, LADO, LADO, &o, img[k]) == 0, "bp_render_page(página %d)", p + 1);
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
        free(pdf[v].b);
    }
    printf("recortes: %s\n", fallos ? "FALLA" : "ok");
    return fallos ? 1 : 0;
}
