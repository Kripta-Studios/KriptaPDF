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
 *  5. Al revés que 4: relleno rojo y trazo de 4 con el mosaico, amarillo en (36, 55).
 *  6. Modo 1 (solo trazo) con el sombreado axial: su color en (36, 50) y nada dentro.
 * Cada página, igual con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include "prueba.h"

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

#define MOSAICO "/P 18 0 R"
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
    {MOSAICO, "/Pattern CS /P SCN 1 0 0 rg 4 w BT 2 Tr /F1 20 Tf 40 40 Td (A) Tj ET", {50, 36}, {50, 55},
     {{255, 0, 0}, {255, 255, 0}}},
    {AXIAL, "/Pattern CS /P SCN 4 w BT 1 Tr /F1 20 Tf 40 40 Td (A) Tj ET", {50, 36}, {50, 50}, {{255, 255, 255}, {162, 0, 93}}},
};
enum { NPAG = sizeof(paginas) / sizeof(paginas[0]) };

/* Objetos: 1 catálogo, 2 páginas, 3 + 2i la página i y 4 + 2i su contenido; luego la fuente (F), su descriptor
 * (F + 1), el programa (F + 2) y el patrón de mosaico (F + 3). */
enum { F = 3 + 2 * NPAG };
_Static_assert(F + 3 == 18, "MOSAICO cita el patrón como 18 0 R");

static pdf pdf_de_prueba(void) {
    static const char celda[] = "0 0 1 rg 0 0 20 20 re f 1 1 0 rg 0 0 10 10 re 10 10 10 10 re f";
    pdf p = {0};
    pdf_arbol(&p, NPAG, 3, 2);
    for (int i = 0; i < NPAG; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << /Font << /F1 %d 0 R >>"
                       " /Pattern << %s >> >> /Contents %d 0 R >>", F, paginas[i].patron, 4 + 2 * i);
        pdf_contenido(&p, paginas[i].contenido);
    }
    pdf_objeto(&p, "<< /Type /Font /Subtype /TrueType /BaseFont /Caja /FirstChar 65 /LastChar 65 /Widths [1000]"
                   " /FontDescriptor %d 0 R /Encoding /WinAnsiEncoding >>", F + 1);
    pdf_objeto(&p, "<< /Type /FontDescriptor /FontName /Caja /Flags 32 /FontBBox [-200 -300 1200 1200]"
                   " /ItalicAngle 0 /Ascent 1200 /Descent -300 /CapHeight 1000 /StemV 80 /FontFile2 %d 0 R >>", F + 2);
    uint8_t ttf[1024];
    const size_t nt = de_hex(ttf_hex, ttf, sizeof(ttf));
    pdf_flujo(&p, ttf, nt, "/Length1 %zu", nt);
    pdf_flujo(&p, celda, strlen(celda), "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 20 20]"
                                        " /XStep 20 /YStep 20 /Resources << >>");
    pdf_acabar(&p);
    return p;
}

int main(void) {
    pdf doc = pdf_de_prueba();
    bp_doc *d = pdf_abrir(&doc);
    static uint8_t a[LADO * LADO * 4];
    for (int p = 0; p < NPAG; p++) {
        dibujar_igual(d, p, LADO, a);
        for (int k = 0; k < 2; k++) {
            comprobar_punto(a, LADO, p, paginas[p].x[k], paginas[p].y[k], paginas[p].rgb[k], 3);
        }
    }
    bp_close(d);
    pdf_liberar(&doc);
    return resultado("texto_patron");
}
