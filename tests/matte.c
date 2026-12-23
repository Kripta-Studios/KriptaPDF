/* SPDX-License-Identifier: AGPL-3.0-only */
/* /Matte: una imagen ya mezclada con ese color, y su máscara suave, contra la misma imagen sin mezclar con la misma máscara
 * (Kripta Studios; ISO 32000-1, 11.6.5.3). La máscara es de 2 x 2, con opacidades 1/3, 1, 1/3 y 2/3. */
#include "pares.h"

#define IMAGEN "/Type /XObject /Subtype /Image /Filter /ASCIIHexDecode "
#define DOS IMAGEN "/Width 2 /Height 2 "
#define SUAVE DOS "/ColorSpace /DeviceGray /BitsPerComponent 8 "
#define RGB DOS "/ColorSpace /DeviceRGB /BitsPerComponent 8 "
#define CMYK DOS "/ColorSpace /DeviceCMYK /BitsPerComponent 8 "
#define GRIS DOS "/ColorSpace /DeviceGray /BitsPerComponent "
#define PON(x) "0.2 0.6 0.4 rg 0 0 100 100 re f 100 0 0 100 0 0 cm /" x " Do"

int main(void) {
    static const char recursos[] = "/XObject << /A 7 0 R /B 8 0 R /C 9 0 R /D 10 0 R /E 11 0 R /F 12 0 R /G 13 0 R /H 14 0 R"
        " /I 15 0 R /J 16 0 R >>";
    static const par_objeto objetos[] = {
        /*  3 */ {SUAVE, "55FF55AA>"},
        /*  4 */ {SUAVE "/Matte [0 0 1]", "55FF55AA>"},
        /*  5 */ {SUAVE "/Matte [0 0 0 0]", "55FF55AA>"},
        /*  6 */ {SUAVE "/Matte [1]", "55FF55AA>"},
        /*  7 */ {RGB "/SMask 3 0 R", "FF0000 00FF00 FF0000 FF0000>"},
        /*  8 */ {RGB "/SMask 4 0 R", "5500AA 00FF00 5500AA AA0055>"},
        /*  9 */ {CMYK "/SMask 3 0 R", "FF009900 0000FF00 FF009900 FF009900>"},
        /* 10 */ {CMYK "/SMask 5 0 R", "55003300 0000FF00 55003300 AA006600>"},
        /* 11 */ {GRIS "8 /Decode [1 0] /SMask 3 0 R", "FF33FFFF>"},
        /* 12 */ {GRIS "8 /Decode [1 0] /SMask 6 0 R", "553355AA>"},
        /* 13 */ {GRIS "4 /SMask 3 0 R", "0300>"},
        /* 14 */ {GRIS "4 /SMask 6 0 R", "A3A5>"},
        /* 15 */ {GRIS "16 /SMask 3 0 R", "0000 3333 0000 0000>"},
        /* 16 */ {GRIS "16 /SMask 6 0 R", "AAAA 3333 AAAA 5555>"},
    };
    static const par pares[] = {
        {"RGB", PON("A"), PON("B"), 200, 1},
        {"CMYK", PON("C"), PON("D"), 200, 1},
        {"gris con /Decode", PON("E"), PON("F"), 200, 1},
        {"gris de 4 bits", PON("G"), PON("H"), 200, 1},
        {"gris de 16 bits", PON("I"), PON("J"), 200, 1},
    };
    pares_correr("matte", recursos, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])), pares, (int)(sizeof(pares) / sizeof(pares[0])));
    return fallos != 0;
}
