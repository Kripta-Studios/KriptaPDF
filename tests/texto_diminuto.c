/* SPDX-License-Identifier: AGPL-3.0-only */
/* Texto diminuto (Kripta Studios; ISO 32000-1, 9.3.6): el de una fracción de píxel de alto deja la misma tinta sea o no
 * lo último antes de ET. Lo mismo en un contenido de varios MiB, que se lee en paralelo. */
#include "pares.h"

#define TINTA "0 g 5 90 5 5 re f "
#define NADA "0 g 0 g\n"

int main(void) {
    static const char cff_hex[] =
        "01000401" "000101010241" "00010101071d0000002511" "0000" "0000" "000000000000000000000000"
        "00030101020320" "0e" "0e" "bd8b8b15" "f75c06" "fa7c07" "fb5c06" "bdf7c0fe7c15" "f75c06" "fa7c07" "fb5c06" "0e>";
    static const char recursos[] = "/Font << /F 3 0 R >>";
    static const par_objeto objetos[] = {
        /* 3 */ {"/Type /Font /Subtype /Type1 /BaseFont /A /FirstChar 33 /LastChar 33 /Widths [600] /FontDescriptor 4 0 R", NULL},
        /* 4 */ {"/Type /FontDescriptor /FontName /A /Flags 4 /FontBBox [0 0 500 1000] /ItalicAngle 0 /Ascent 1000 /Descent 0"
                 " /CapHeight 1000 /StemV 200 /FontFile3 5 0 R", NULL},
        /* 5 */ {"/Subtype /Type1C /Filter /ASCIIHexDecode", cff_hex},
    };
#define FILA(y, final) "1 0 0 1 5 " #y " Tm (!!!!!!!!!!!!!!!!!!!!) Tj " final
#define PEQUENO(final) TINTA "BT /F 0.13 Tf " FILA(50, final) "ET BT " FILA(50.3, final) "ET"
    char *a = pares_largo(NADA, PEQUENO("")), *b = pares_largo(NADA, PEQUENO("0 g "));
    const par pares[] = {
        {"diminuto antes de ET", PEQUENO("0 g "), PEQUENO(""), 300, 0},
        {"diminuto antes de ET, contenido largo", b, a, 300, 0},
    };
    pares_correr("texto_diminuto", recursos, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])), pares, (int)(sizeof(pares) / sizeof(pares[0])));
    free(a);
    free(b);
    return fallos != 0;
}
