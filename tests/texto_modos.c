/* SPDX-License-Identifier: AGPL-3.0-only */
/* Modos de texto (Kripta Studios; ISO 32000-1, 9.3.6). Las letras son dos cajas de 200 x 1000 unidades.
 *  1. Relleno y trazo de letras que se pisan: cada letra se rellena y se traza antes que la siguiente, como si fuera en su
 *     propio Tj. Con colores, con un patrón y recortando.
 *  2. Un texto de una fracción de píxel de alto con Tr 7 recorta: lo que se pinta detrás casi no se ve.
 * Lo mismo en un contenido de varios MiB, que se lee en paralelo. */
#include "pares.h"

#define DOS_COLORES "1 0.8 0 rg 0 0 0.6 RG 4 w "
#define PATRON "/Pattern cs /P scn 0 0 0.6 RG 4 w "
#define TINTA "0 g 5 90 5 5 re f "
#define NADA "0 g 0 g\n"

int main(void) {
    static const char cff_hex[] =
        "01000401" "000101010241" "00010101071d0000002511" "0000" "0000" "000000000000000000000000"
        "00030101020320" "0e" "0e" "bd8b8b15" "f75c06" "fa7c07" "fb5c06" "bdf7c0fe7c15" "f75c06" "fa7c07" "fb5c06" "0e>";
    static const char recursos[] = "/Font << /F 3 0 R >> /Pattern << /P 6 0 R >>";
    static const par_objeto objetos[] = {
        /* 3 */ {"/Type /Font /Subtype /Type1 /BaseFont /A /FirstChar 33 /LastChar 33 /Widths [600] /FontDescriptor 4 0 R", NULL},
        /* 4 */ {"/Type /FontDescriptor /FontName /A /Flags 4 /FontBBox [0 0 500 1000] /ItalicAngle 0 /Ascent 1000 /Descent 0"
                 " /CapHeight 1000 /StemV 200 /FontFile3 5 0 R", NULL},
        /* 5 */ {"/Subtype /Type1C /Filter /ASCIIHexDecode", cff_hex},
        /* 6 */ {"/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 10 10] /XStep 10 /YStep 10 /Resources << >>",
                 "1 0.8 0 rg 0 0 10 10 re f 0.8 0 0 rg 0 0 5 5 re f"},
    };
#define PEGADAS "BT /F 50 Tf -25 Tc 2 Tr 10 20 Td (!!!!) Tj ET"
#define SUELTAS "BT /F 50 Tf -25 Tc 2 Tr 10 20 Td (!) Tj (!) Tj (!) Tj (!) Tj ET"
#define RECORTE "BT 7 Tr /F 0.05 Tf 1 0 0 1 5 50 Tm (!) Tj ET 0 0 100 100 re f"
    char *c = pares_largo(NADA, TINTA RECORTE);
    const par pares[] = {
        {"letras que se pisan", DOS_COLORES SUELTAS, DOS_COLORES PEGADAS, 300, 0},
        {"con un patrón", PATRON SUELTAS, PATRON PEGADAS, 300, 0},
        {"recortando", DOS_COLORES "BT /F 50 Tf -25 Tc 6 Tr 10 20 Td (!) Tj (!) Tj ET 1 0 0 rg 0 0 100 40 re f",
         DOS_COLORES "BT /F 50 Tf -25 Tc 6 Tr 10 20 Td (!!) Tj ET 1 0 0 rg 0 0 100 40 re f", 300, 0},
        {"recorte diminuto", TINTA, TINTA RECORTE, 300, 6},
        {"recorte diminuto, contenido largo", TINTA, c, 300, 6},
    };
    pares_correr("texto_modos", recursos, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])), pares, (int)(sizeof(pares) / sizeof(pares[0])));
    free(c);
    return fallos != 0;
}
