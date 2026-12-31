/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de DeviceN con más de 16 tintas, que admite hasta 32 (Kripta Studios; ISO 32000-1, 8.6.6.5 y anexo C). El tinte
 * da en RGB la primera, la de en medio y la última: con scn y SCN, en la página, en un contenido largo, en la celda de un
 * mosaico y en un patrón incoloro; al elegir el espacio; y de base de una paleta, en un relleno y en una imagen. */
#include "pares.h"

#define CUADRO "10 10 60 60 re f"
#define LINEA "8 w 10 85 m 90 85 l S"
#define CEROS4 "0 0 0 0 "
#define OCHO "/A /B /C /D /E /F /G /H "
#define UNOS8 "0 1 0 1 0 1 0 1 0 1 0 1 0 1 0 1 "
#define POP8 "pop pop pop pop pop pop pop pop "

int main(void) {
    static const char recursos[] = "/XObject << /I 5 0 R >> /Pattern << /P 6 0 R /Q 7 0 R /U 8 0 R >> /ColorSpace << /M [/DeviceN [" OCHO OCHO OCHO OCHO "] /DeviceRGB 3 0 R]"
        " /N [/DeviceN [" OCHO OCHO "/Q] /DeviceRGB 4 0 R] /B [/Pattern [/DeviceN [" OCHO OCHO "/Q] /DeviceRGB 4 0 R]]"
        " /J [/Indexed [/DeviceN [" OCHO OCHO "/Q] /DeviceRGB 4 0 R] 1 <00000000 00000000 00000000 00000000 00 33000000 00000000 66000000 00000000 CC>] >>";
#define T32 "0.2 0 0 0 " CEROS4 CEROS4 "0 0 0 0.4 " CEROS4 CEROS4 CEROS4 "0 0 0 0.8 "
#define T17 "0.2 0 0 0 " CEROS4 "0.4 0 0 0 " CEROS4 "0.8 "
#define CELDA "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 20 20] /XStep 20 /YStep 20 /Resources << /ColorSpace << /N [/DeviceN [" OCHO OCHO "/Q] /DeviceRGB 4 0 R] >> >>"
    static const par_objeto objetos[] = {
        /* 3 */ {"/FunctionType 4 /Domain [" UNOS8 UNOS8 UNOS8 UNOS8 "] /Range [0 1 0 1 0 1]", "{ 31 index 17 index 2 index 35 3 roll " POP8 POP8 POP8 POP8 "}"},
        /* 4 */ {"/FunctionType 4 /Domain [" UNOS8 UNOS8 "0 1] /Range [0 1 0 1 0 1]", "{ 16 index 9 index 2 index 20 3 roll " POP8 POP8 "pop }"},
        /* 5 */ {"/Type /XObject /Subtype /Image /Width 2 /Height 1 /BitsPerComponent 8 /Filter /ASCIIHexDecode /ColorSpace [/Indexed [/DeviceN [" OCHO OCHO
                 "/Q] /DeviceRGB 4 0 R] 1 <00000000 00000000 00000000 00000000 00 33000000 00000000 66000000 00000000 CC>]", "01 01 >"},
        /* 6 */ {CELDA, "0.2 0.4 0.8 rg 2 2 12 12 re f"},
        /* 7 */ {CELDA, "/N cs " T17 "scn 2 2 12 12 re f"},
        /* 8 */ {"/Type /Pattern /PatternType 1 /PaintType 2 /TilingType 1 /BBox [0 0 20 20] /XStep 20 /YStep 20 /Resources << >>", "2 2 12 12 re f"},
    };
    texto largo = {0};
    for (int i = 0; i < 50000; i++) poner(&largo, "/N cs " T17 "scn %d %d 1 1 re f\n", i % 100, i / 100 % 100);
    const par pares[] = {
        {"32 con scn y SCN", "0.2 0.4 0.8 rg 0.2 0.4 0.8 RG " CUADRO " " LINEA, "/M cs " T32 "scn /M CS " T32 "SCN " CUADRO " " LINEA, 200, 1},
        {"17 con scn y SCN", "0.2 0.4 0.8 rg 0.2 0.4 0.8 RG " CUADRO " " LINEA, "/N cs " T17 "scn /N CS " T17 "SCN " CUADRO " " LINEA, 200, 1},
        {"el color inicial", "1 1 1 rg 1 1 1 RG 0 0 1 rg 0 0 100 100 re f 1 g " CUADRO " " LINEA, "0 0 1 rg 0 0 100 100 re f /M cs /M CS " CUADRO " " LINEA, 200, 1},
        {"en un contenido largo", "0.2 0.4 0.8 rg 0 0 100 100 re f", largo.b, 100, 1},
        {"en la celda de un mosaico", "/Pattern cs /P scn 0 0 100 100 re f", "/Pattern cs /Q scn 0 0 100 100 re f", 200, 1},
        {"en un patrón incoloro", "/Pattern cs /P scn 0 0 100 100 re f", "/B cs " T17 "/U scn 0 0 100 100 re f", 200, 1},
        {"de base de una paleta", "0.2 0.4 0.8 rg " CUADRO, "/J cs 1 scn " CUADRO, 200, 1},
        {"paleta de una imagen", "0.2 0.4 0.8 rg " CUADRO, "q 60 0 0 60 10 10 cm /I Do Q", 200, 1},
    };
    pares_correr("devicen_tintas", recursos, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])), pares, (int)(sizeof(pares) / sizeof(pares[0])));
    free(largo.b);
    return fallos != 0;
}
