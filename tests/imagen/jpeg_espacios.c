/* SPDX-License-Identifier: AGPL-3.0-only */
/* DCTDecode en espacios que no son gris, RGB ni CMYK, y /ColorTransform (Kripta Studios; ISO 32000-1, 7.4.8 y 8.9.5): un JPEG
 * liso de 8 x 8 contra las mismas muestras sin comprimir. */
#include "pares.h"

/* Una componente, 200. */
#define GRIS \
        "FFD8FFDB0043000101010101010101010101010101010101010101010101010101010101010101010101010101010101010101010101" \
        "0101010101010101010101010101010101FFC0000B080008000801011100FFC4001400010000000000000000000000000000000AFFC4" \
        "0014100100000000000000000000000000000000FFDA0008010100003F00480FFFD9>"
/* Tres componentes, 200 60 90, sin marca de Adobe ni JFIF. */
#define TRES \
        "FFD8FFDB0043000101010101010101010101010101010101010101010101010101010101010101010101010101010101010101010101" \
        "0101010101010101010101010101010101FFDB0043010101010101010101010101010101010101010101010101010101010101010101" \
        "0101010101010101010101010101010101010101010101010101010101010101FFC00011080008000803011100021101031101FFC400" \
        "1400010000000000000000000000000000000AFFC40014100100000000000000000000000000000000FFC40015010101000000000000" \
        "0000000000000000090AFFC40014110100000000000000000000000000000000FFDA000C03010002110311003F004809DF19EFFFD9>"
#define IMAGEN "/Type /XObject /Subtype /Image /BitsPerComponent 8 "
#define JPEG IMAGEN "/Width 8 /Height 8 /Filter [/ASCIIHexDecode /DCTDecode] "
#define LISA IMAGEN "/Width 1 /Height 1 /Filter /ASCIIHexDecode "
#define SEP "/ColorSpace [/Separation /Tinta /DeviceRGB 3 0 R] "
#define PALETA "/ColorSpace [/Indexed /DeviceRGB 201 4 0 R] "
#define TRIO "/ColorSpace [/DeviceN [/A /B /C] /DeviceRGB 5 0 R] "
#define LAB "/ColorSpace [/Lab << /WhitePoint [0.9505 1 1.089] /Range [-60 60 -60 60] >>] "
#define SIN "/DecodeParms [null << /ColorTransform 0 >>] "
#define PON(x) "100 0 0 100 0 0 cm /" x " Do"

int main(void) {
    static const char recursos[] = "/XObject << /A 6 0 R /B 7 0 R /C 8 0 R /D 9 0 R /E 10 0 R /F 11 0 R /G 12 0 R /H 13 0 R /I 14 0 R" \
        " /J 15 0 R /K 16 0 R /L 17 0 R >>";
    texto pal = {0};
    for (int i = 0; i < 200; i++) poner(&pal, "FFFFFF");
    poner(&pal, "104080 FFFFFF>");
    const par_objeto objetos[] = {
        /*  3 */ {"/FunctionType 2 /Domain [0 1] /C0 [1 1 1] /C1 [0 0.3 0.7] /N 1", NULL},
        /*  4 */ {"/Filter /ASCIIHexDecode", pal.b},
        /*  5 */ {"/FunctionType 4 /Domain [0 1 0 1 0 1] /Range [0 1 0 1 0 1]", "{ 3 1 roll 0.5 mul }"},
        /*  6 */ {LISA SEP, "C8>"}, /*  7 */ {JPEG SEP, GRIS},
        /*  8 */ {LISA PALETA, "C8>"}, /*  9 */ {JPEG PALETA, GRIS},
        /* 10 */ {LISA "/ColorSpace /DeviceRGB", "C83C5A>"}, /* 11 */ {JPEG SIN "/ColorSpace /DeviceRGB", TRES},
        /* 12 */ {LISA TRIO, "C83C5A>"}, /* 13 */ {JPEG SIN TRIO, TRES},
        /* 14 */ {LISA LAB, "C83C5A>"}, /* 15 */ {JPEG SIN LAB, TRES},
        /* 16 */ {JPEG "/ColorSpace /DeviceGray /Mask [198 202]", GRIS},
        /* 17 */ {JPEG SEP "/Decode [1 0]", GRIS},
    };
    static const par pares[] = {
        {"Separation", PON("A"), PON("B"), 60, 1},
        {"Indexed", PON("C"), PON("D"), 60, 0},
        {"/ColorTransform 0", PON("E"), PON("F"), 60, 1},
        {"DeviceN", PON("G"), PON("H"), 60, 1},
        {"Lab", PON("I"), PON("J"), 60, 1},
        {"clave de color en gris", "0 0.2 0.4 rg 0 0 100 100 re f", "0 0.2 0.4 rg 0 0 100 100 re f " PON("K"), 60, 0},
        {"Separation con /Decode", "0.7843 0.849 0.9353 rg 0 0 100 100 re f 0 g 0 0 50 100 re f",
         PON("L") " 0 g 0 0 0.5 1 re f", 60, 2},
    };
    pares_correr("jpeg_espacios", recursos, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])), pares, (int)(sizeof(pares) / sizeof(pares[0])));
    free(pal.b);
    return fallos != 0;
}
