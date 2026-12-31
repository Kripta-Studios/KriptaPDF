/* SPDX-License-Identifier: AGPL-3.0-only */
/* CMap incrustados en /Encoding (Kripta Studios; ISO 32000-1, 9.7.5.4, 9.7.6.2 y 9.7.6.3). La fuente tiene tres glifos: el
 * 2 son dos cajas y los otros no pintan, y cada uno avanza lo suyo. Cada cadena, contra los mismos CID escritos con
 * Identity-H:
 *  1. /UseCMap en flujo: lo que dice el hijo cambia lo del padre, y /WMode no se hereda.
 *  2. Lo mismo sobre Identity-H, dicho en el diccionario o solo con usecmap en el flujo.
 *  3. notdefrange y notdefchar para los códigos sin pareja; si tampoco, el CID 0.
 *  4. Un código que no cabe en ningún rango gasta los bytes del que mejor casa.
 *  5. Los rangos de códigos se miran byte a byte: uno de cuatro bytes no se toma por dos de dos.
 *  6. Un cidchar dentro de un cidrange ya dicho lo cambia. */
#include "pares.h"

#define FUENTE(cmap) "/Type /Font /Subtype /Type0 /BaseFont /A /DescendantFonts [3 0 R] /Encoding " cmap
#define CMAP "/Type /CMap /CMapName /C /CIDSystemInfo << /Registry (Adobe) /Ordering (Identity) /Supplement 0 >>"
#define UN_BYTE "1 begincodespacerange <00> <FF> endcodespacerange "
#define DOS_BYTES "1 begincodespacerange <0000> <FFFF> endcodespacerange "
#define TEXTO(f, cadena) "BT /" f " 20 Tf 5 20 Td <" cadena "> Tj ET"

int main(void) {
    static const char cff_hex[] =
        "01000401" "000101010241" "00010101071d0000002511" "0000" "0000" "000000000000000000000000"
        "00030101020320" "0e" "0e" "bd8b8b15" "f75c06" "fa7c07" "fb5c06" "bdf7c0fe7c15" "f75c06" "fa7c07" "fb5c06" "0e>";
    static const char recursos[] = "/Font << /I 6 0 R /A 7 0 R /B 8 0 R /C 9 0 R /D 10 0 R /E 11 0 R /F 12 0 R /G 13 0 R >>";
    static const par_objeto objetos[] = {
        /*  3 */ {"/Type /Font /Subtype /CIDFontType0 /BaseFont /A /FontDescriptor 4 0 R /DW 1000 /W [0 [200 400 600]]"
                  " /CIDSystemInfo << /Registry (Adobe) /Ordering (Identity) /Supplement 0 >>", NULL},
        /*  4 */ {"/Type /FontDescriptor /FontName /A /Flags 4 /FontBBox [0 0 500 1000] /ItalicAngle 0 /Ascent 1000 /Descent 0"
                  " /CapHeight 1000 /StemV 200 /FontFile3 5 0 R", NULL},
        /*  5 */ {"/Subtype /CIDFontType0C /Filter /ASCIIHexDecode", cff_hex},
        /*  6 */ {FUENTE("/Identity-H"), NULL},
        /*  7 */ {FUENTE("15 0 R"), NULL},
        /*  8 */ {FUENTE("16 0 R"), NULL},
        /*  9 */ {FUENTE("17 0 R"), NULL},
        /* 10 */ {FUENTE("18 0 R"), NULL},
        /* 11 */ {FUENTE("19 0 R"), NULL},
        /* 12 */ {FUENTE("20 0 R"), NULL},
        /* 13 */ {FUENTE("21 0 R"), NULL},
        /* 14 */ {CMAP " /WMode 1", "/WMode 1 def " UN_BYTE "2 begincidrange <41> <42> 1 <43> <43> 2 endcidrange"},
        /* 15 */ {CMAP " /UseCMap 14 0 R", "/Padre usecmap 2 begincidchar <41> 2 <43> 1 endcidchar"},
        /* 16 */ {CMAP " /UseCMap /Identity-H", "/Identity-H usecmap 1 begincidchar <0041> 2 endcidchar"},
        /* 17 */ {CMAP, "/Identity-H usecmap 1 begincidchar <0041> 2 endcidchar"},
        /* 18 */ {CMAP, UN_BYTE "1 begincidchar <41> 2 endcidchar 1 beginnotdefrange <00> <1F> 1 endnotdefrange"
                  " 1 beginnotdefchar <20> 2 endnotdefchar"},
        /* 19 */ {CMAP, "2 begincodespacerange <20> <7F> <8140> <9FFC> endcodespacerange 2 begincidchar <41> 2 <8145> 2 endcidchar"},
        /* 20 */ {CMAP, "3 begincodespacerange <00> <7F> <8140> <FEFE> <81308130> <FE39FE39> endcodespacerange"
                  " 3 begincidchar <41> 2 <8140> 1 <82308130> 2 endcidchar"},
        /* 21 */ {CMAP, DOS_BYTES "1 begincidrange <0000> <FFFF> 0 endcidrange 2 begincidchar <0041> 2 <0043> 1 endcidchar"},
    };
    static const par pares[] = {
        {"UseCMap en flujo", TEXTO("I", "0002000200010002"), TEXTO("A", "41424342"), 300, 0},
        {"UseCMap Identity-H", TEXTO("I", "0002000100020000"), TEXTO("B", "0041000100020000"), 300, 0},
        {"usecmap sin UseCMap", TEXTO("I", "0002000100020000"), TEXTO("C", "0041000100020000"), 300, 0},
        {"notdef", TEXTO("I", "000200010002000200000002"), TEXTO("D", "410541203041"), 300, 0},
        {"no cabe en ninguno", TEXTO("I", "000200000002000000020002"), TEXTO("E", "41FF418120418145"), 300, 0},
        {"byte a byte", TEXTO("I", "00020001000200020002"), TEXTO("F", "823081308140418230813041"), 300, 0},
        {"cidchar dentro de cidrange", TEXTO("I", "00020001000100020002"), TEXTO("G", "00410001004300020041"), 300, 0},
    };
    pares_correr("cmap_incrustado", recursos, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])), pares, (int)(sizeof(pares) / sizeof(pares[0])));
    return fallos != 0;
}
