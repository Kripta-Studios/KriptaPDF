/* SPDX-License-Identifier: AGPL-3.0-only */
/* Lo que falta o no cuenta en una Type3 (Kripta Studios; ISO 32000-1, 9.6.5 y 9.3.6). Cada texto, contra las mismas
 * cajas pintadas como trayecto:
 *  1. Un código cuyo nombre no está en CharProcs no pinta nada, aunque haya un .notdef, y avanza lo que dice /Widths.
 *  2. Un código fuera de FirstChar..LastChar avanza 0 (tabla 112), diga lo que diga su d1.
 *  3. Una anchura negativa avanza hacia atrás.
 *  4. Sin /Widths, la de d1.
 *  5. El modo de texto no cuenta: con Tr 1, 2, 5 y 7 pinta lo que dice el glifo, y no recorta lo que va detrás. Tampoco en
 *     el texto que escribe el propio glifo.
 *  6. Con Tr 3 no se pinta, como en los demás lectores. */
#include "pares.h"

#define FUENTE "/Type /Font /Subtype /Type3 /FontBBox [0 0 1000 1000] /FontMatrix [0.001 0 0 0.001 0 0]" \
    " /Encoding << /Differences [65 /a /b /falta /a /b] >> /CharProcs << /a 3 0 R /b 4 0 R /.notdef 5 0 R >>"

int main(void) {
    static const char cff_hex[] = /* el ! son dos cajas de 200 x 1000, en x = 0 y en x = 300 */
        "01000401" "000101010241" "00010101071d0000002511" "0000" "0000" "000000000000000000000000"
        "00030101020320" "0e" "0e" "bd8b8b15" "f75c06" "fa7c07" "fb5c06" "bdf7c0fe7c15" "f75c06" "fa7c07" "fb5c06" "0e>";
    static const char recursos[] = "/Font << /F 6 0 R /G 7 0 R /H 8 0 R >>";
    static const par_objeto objetos[] = {
        /* 3 */ {"", "300 0 0 0 200 200 d1 0 0 200 200 re f"},
        /* 4 */ {"", "300 0 0 0 200 200 d1 0 0 200 400 re f"},
        /* 5 */ {"", "300 0 0 0 900 900 d1 0 0 900 900 re f"},
        /* 6 */ {FUENTE " /FirstChar 65 /LastChar 68 /Widths [250 250 400 -250]", NULL}, /* el 69, fuera */
        /* 7 */ {FUENTE, NULL},
        /* 8 */ {"/Type /Font /Subtype /Type3 /FontBBox [0 0 1000 1000] /FontMatrix [0.001 0 0 0.001 0 0] /FirstChar 65 /LastChar 65"
                 " /Widths [250] /Encoding << /Differences [65 /a] >> /CharProcs << /a 9 0 R >> /Resources << /Font << /T 10 0 R >> >>", NULL},
        /* 9 */ {"", "250 0 0 0 200 1000 d1 BT /T 400 Tf (!) Tj ET"},
        /* 10 */ {"/Type /Font /Subtype /Type1 /BaseFont /A /FirstChar 33 /LastChar 33 /Widths [600] /FontDescriptor 11 0 R", NULL},
        /* 11 */ {"/Type /FontDescriptor /FontName /A /Flags 4 /FontBBox [0 0 500 1000] /ItalicAngle 0 /Ascent 1000 /Descent 0"
                  " /CapHeight 1000 /StemV 200 /FontFile3 12 0 R", NULL},
        /* 12 */ {"/Subtype /Type1C /Filter /ASCIIHexDecode", cff_hex},
    };
    static const par pares[] = {
        {"sin CharProc", "5 10 20 20 re 70 10 20 20 re f", "BT /F 100 Tf 5 10 Td (ACA) Tj ET", 300, 0},
        {"fuera de Widths", "5 10 20 40 re 5 10 20 20 re f", "BT /F 100 Tf 5 10 Td (EA) Tj ET", 300, 0},
        {"anchura negativa", "50 10 20 20 re f 25 10 20 40 re f", "BT /F 100 Tf 50 10 Td (DB) Tj ET", 300, 0},
        {"sin Widths", "5 10 20 20 re 35 10 20 40 re f", "BT /G 100 Tf 5 10 Td (AB) Tj ET", 300, 0},
        {"modos", "5 5 20 20 re 30 5 20 20 re 5 50 20 20 re 30 50 20 20 re 60 0 30 90 re f",
         "BT /F 100 Tf 1 Tr 5 5 Td (A) Tj 2 Tr (A) Tj 5 Tr 1 0 0 1 5 50 Tm (A) Tj 7 Tr (A) Tj ET 60 0 30 90 re f", 300, 0},
        {"modos, texto en el glifo", "20 20 8 40 re 32 20 8 40 re 45 20 8 40 re 57 20 8 40 re f",
         "BT /H 100 Tf 1 Tr 20 20 Td (A) Tj 7 Tr (A) Tj ET", 300, 0},
        {"Tr 3", "30 5 20 20 re f", "BT /F 100 Tf 3 Tr 5 5 Td (A) Tj 0 Tr (A) Tj ET", 300, 0},
    };
    pares_correr("type3_faltas", recursos, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])), pares, (int)(sizeof(pares) / sizeof(pares[0])));
    return fallos != 0;
}
