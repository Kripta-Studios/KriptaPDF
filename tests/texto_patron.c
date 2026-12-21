/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del texto rellenado con un patrón (Kripta Studios; ISO 32000-1, 9.3.6 y 8.7.3): el color de relleno en
 * el espacio /Pattern pinta el patrón dentro del contorno de los glifos, como en un trayecto. La fuente es una
 * TrueType incrustada con un solo glifo, una caja de -0,2 a 1,2 em de ancho y de -0,3 a 1,2 de alto (la de
 * conforme.py de PDF Arena). Cada página de 100 x 100:
 *  1. Tj de cuerpo 100 que cubre la página, con un patrón de mosaico de celdas de 20 (azul, con dos cuadros
 *     amarillos de 10): amarillo en (5, 5) y azul en (15, 5).
 *  2. Lo mismo con un patrón de sombreado axial de rojo (x = 0) a azul (x = 100).
 *  3. TJ de cuerpo 20 en (40, 40) con el mosaico: azul dentro de la caja (50, 50) y blanco fuera (10, 10).
 *  4. Como 3 con el modo 2 (relleno y trazo verde de 2): el trazo sigue con su color (36, 50) y dentro, el patrón.
 * Cada página, igual con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kret_pdf_engine.h"

enum { LADO = 100 };

/* La fuente: glifo 1 (código 65, «A») = la caja */
static const char ttf_hex[] =
    "000100000009008000030010636d6170000c00740000009c0000002c676c7966048908d4000000c800000022686561646307446a0000"
    "00ec0000003668686561089a02bf0000012400000024686d747807d0ff3800000148000000086c6f636100000022000001500000000c"
    "6d617870000400050000015c000000206e616d65000600000000017c00000006706f7374000300000000018400000020000000010003"
    "00010000000c00040020000000040004000100000041ffff00000041ffffffc00001000000000001ff38fed404b004b0000300000101"
    "0101ff3805780000fa88fed4000005dc00000000000100000001000004c431635f0f3cf5000b03e80000000000000000000000000000"
    "0000ff38fed404b004b00000000800020001000000000001000004b0fed4000003e8ff38000004b00001000000000000000000000000"
    "0000000203e8000003e8ff38000000000000000000000022000100000002000400010000000000010000000000000000000000000000"
    "000000000000000600000003000000000000000000000000000000000000000000000000000000000000";

#define MOSAICO "/P 14 0 R"
#define AXIAL "/P << /PatternType 2 /Shading << /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 100 0] /Extend [true true]" \
              " /Function << /FunctionType 2 /Domain [0 1] /C0 [1 0 0] /C1 [0 0 1] /N 1 >> >> >>"

typedef struct pagina {
    const char *patron, *contenido;
    int x[2], y[2];     /* puntos que se miran, en el espacio de la página */
    uint8_t rgb[2][3];  /* color esperado en cada uno */
} pagina;

static const pagina paginas[] = {
    {MOSAICO, "/Pattern cs /P scn BT /F1 100 Tf 0 0 Td (A) Tj ET", {5, 15}, {5, 5}, {{255, 255, 0}, {0, 0, 255}}},
    {AXIAL, "/Pattern cs /P scn BT /F1 100 Tf 0 0 Td (A) Tj ET", {10, 90}, {50, 50}, {{230, 0, 25}, {25, 0, 230}}},
    {MOSAICO, "/Pattern cs /P scn BT /F1 20 Tf 40 40 Td [(A)] TJ ET", {50, 10}, {50, 10}, {{0, 0, 255}, {255, 255, 255}}},
    {MOSAICO, "/Pattern cs /P scn 0 1 0 RG 2 w BT 2 Tr /F1 20 Tf 40 40 Td (A) Tj ET", {50, 36}, {50, 50},
     {{0, 0, 255}, {0, 255, 0}}},
};
enum { NPAG = sizeof(paginas) / sizeof(paginas[0]) };

static int fallos = 0;
#define COMPROBAR(c, ...) do { if (!(c)) { fprintf(stderr, "FALLO: " __VA_ARGS__); fputc('\n', stderr); fallos++; } } while (0)

typedef struct buf {
    uint8_t *b;
    size_t n, cap;
} buf;

static void poner(buf *o, const void *d, size_t n) {
    if (o->n + n > o->cap) {
        o->cap = 2 * (o->n + n);
        o->b = (uint8_t *)realloc(o->b, o->cap);
        if (!o->b) exit(2);
    }
    memcpy(o->b + o->n, d, n);
    o->n += n;
}

static void ponerf(buf *o, const char *fmt, ...) {
    char t[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(t, sizeof(t), fmt, ap);
    va_end(ap);
    if (n > 0) poner(o, t, (size_t)n < sizeof(t) ? (size_t)n : sizeof(t) - 1);
}

/* Objetos: 1 catálogo, 2 páginas, 3 + 2i la página i y 4 + 2i su contenido; luego la fuente (F), su descriptor
 * (F + 1), el programa (F + 2) y el patrón de mosaico (F + 3). */
enum { F = 3 + 2 * NPAG };
_Static_assert(F + 3 == 14, "MOSAICO cita el patrón como 14 0 R");

static buf pdf_de_prueba(void) {
    buf o = {0};
    size_t off[F + 3];
    int k = 0;
    ponerf(&o, "%%PDF-1.4\n");
    off[k++] = o.n;
    ponerf(&o, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    off[k++] = o.n;
    ponerf(&o, "2 0 obj\n<< /Type /Pages /Count %d /Kids [", NPAG);
    for (int i = 0; i < NPAG; i++) ponerf(&o, " %d 0 R", 3 + 2 * i);
    ponerf(&o, " ] >>\nendobj\n");
    for (int i = 0; i < NPAG; i++) {
        off[k++] = o.n;
        ponerf(&o, "%d 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << /Font << /F1 %d 0 R >>"
                   " /Pattern << %s >> >> /Contents %d 0 R >>\nendobj\n", 3 + 2 * i, F, paginas[i].patron, 4 + 2 * i);
        off[k++] = o.n;
        ponerf(&o, "%d 0 obj\n<< /Length %zu >>\nstream\n%s\nendstream\nendobj\n", 4 + 2 * i,
               strlen(paginas[i].contenido), paginas[i].contenido);
    }
    off[k++] = o.n;
    ponerf(&o, "%d 0 obj\n<< /Type /Font /Subtype /TrueType /BaseFont /Caja /FirstChar 65 /LastChar 65 /Widths [1000]"
               " /FontDescriptor %d 0 R /Encoding /WinAnsiEncoding >>\nendobj\n", F, F + 1);
    off[k++] = o.n;
    ponerf(&o, "%d 0 obj\n<< /Type /FontDescriptor /FontName /Caja /Flags 32 /FontBBox [-200 -300 1200 1200]"
               " /ItalicAngle 0 /Ascent 1200 /Descent -300 /CapHeight 1000 /StemV 80 /FontFile2 %d 0 R >>\nendobj\n",
           F + 1, F + 2);
    uint8_t ttf[1024];
    size_t nt = 0;
    for (const char *h = ttf_hex; h[0] && h[1] && nt < sizeof(ttf); h += 2) {
        unsigned v;
        if (sscanf(h, "%2x", &v) != 1) break;
        ttf[nt++] = (uint8_t)v;
    }
    off[k++] = o.n;
    ponerf(&o, "%d 0 obj\n<< /Length %zu /Length1 %zu >>\nstream\n", F + 2, nt, nt);
    poner(&o, ttf, nt);
    ponerf(&o, "\nendstream\nendobj\n");
    const char *celda = "0 0 1 rg 0 0 20 20 re f 1 1 0 rg 0 0 10 10 re 10 10 10 10 re f";
    off[k++] = o.n;
    ponerf(&o, "%d 0 obj\n<< /Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 20 20] /XStep 20"
               " /YStep 20 /Resources << >> /Length %zu >>\nstream\n%s\nendstream\nendobj\n", F + 3, strlen(celda), celda);
    size_t xref = o.n;
    ponerf(&o, "xref\n0 %d\n0000000000 65535 f \n", k + 1);
    for (int i = 0; i < k; i++) ponerf(&o, "%010zu 00000 n \n", off[i]);
    ponerf(&o, "trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", k + 1, xref);
    return o;
}

static void dibujar(bp_doc *d, int pagina, int hilos, uint8_t *px) {
    bp_render_opts o;
    memset(&o, 0, sizeof(o));
    o.num_threads = hilos;
    COMPROBAR(bp_render_page(d, pagina, LADO, LADO, &o, px) == 0, "bp_render_page(página %d, %d hilos)", pagina + 1, hilos);
}

int main(void) {
    buf pdf = pdf_de_prueba();
    char err[256] = "";
    bp_doc *d = bp_open_memory(pdf.b, pdf.n, err, sizeof(err));
    if (!d) {
        fprintf(stderr, "FALLO: bp_open_memory: %s\n", err);
        return 1;
    }
    static uint8_t a[LADO * LADO * 4], b[LADO * LADO * 4];
    for (int p = 0; p < NPAG; p++) {
        dibujar(d, p, 1, a);
        dibujar(d, p, 8, b);
        COMPROBAR(memcmp(a, b, sizeof(a)) == 0, "página %d distinta con 1 y con 8 hilos", p + 1);
        for (int k = 0; k < 2; k++) {
            /* el píxel cuyo centro es el punto (x + 0.5, y - 0.5) de la página: 1 px = 1 pt */
            const uint8_t *c = a + ((size_t)(LADO - paginas[p].y[k]) * LADO + (size_t)paginas[p].x[k]) * 4u;
            const uint8_t *e = paginas[p].rgb[k];
            int ok = 1;
            for (int j = 0; j < 3; j++) ok &= abs((int)c[j] - (int)e[j]) <= 3;
            COMPROBAR(ok, "página %d, punto (%d, %d) = (%d, %d, %d), se esperaba (%d, %d, %d)", p + 1, paginas[p].x[k],
                      paginas[p].y[k], c[0], c[1], c[2], e[0], e[1], e[2]);
        }
    }
    bp_close(d);
    free(pdf.b);
    printf("texto_patron: %s\n", fallos ? "FALLA" : "ok");
    return fallos ? 1 : 0;
}
