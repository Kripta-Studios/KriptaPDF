/* SPDX-License-Identifier: AGPL-3.0-only */
/* Una imagen de tintas y su escritura en el espacio alternativo, y un color de más de 16 tintas. */
#include "pares.h"

#define VEINTE "[/DeviceN [/A /B /C /D /E /F /G /H /I /J /K /L /M /N /O /P /Q /R /S /T] /DeviceRGB 18 0 R]"
#define CEROS17 "0000000000000000000000000000000000"
#define CEROS20 "0000000000000000000000000000000000000000"
#define DIECISIETE "0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 "
#define CINCO "[/DeviceN [/A /B /C /D /E] /DeviceRGB 17 0 R]"

int main(void) {
    const char *recursos = "/XObject << /A 3 0 R /B 4 0 R /C 5 0 R /D 6 0 R /E 7 0 R /F 8 0 R /G 12 0 R"
                           " /H 13 0 R /I 14 0 R /J 15 0 R /K 16 0 R /L 19 0 R >>"
                           " /ColorSpace << /V " VEINTE " /W [/Indexed " VEINTE " 1 <" CEROS20 CEROS17 "ff3366>] >>";
    static const par_objeto objetos[] = {
        {"/Type /XObject /Subtype /Image /Width 2 /Height 2 /BitsPerComponent 8 "
         "/ColorSpace [/DeviceN [/Clara /Oscura] /DeviceRGB 9 0 R]", "aBCDefGH"},
        {"/Type /XObject /Subtype /Image /Width 2 /Height 2 /BitsPerComponent 8 "
         "/ColorSpace /DeviceRGB", "B3aD3Cf3eH3G"},
        {"/Type /XObject /Subtype /Image /Width 4 /Height 2 /BitsPerComponent 1 /Decode [1 0] "
         "/ColorSpace [/Separation /Pardo /DeviceGray 10 0 R]", "\x90\x30"},
        {"/Type /XObject /Subtype /Image /Width 4 /Height 2 /BitsPerComponent 1 "
         "/ColorSpace /DeviceGray", "\x90\x30"},
        {"/Type /XObject /Subtype /Image /Width 2 /Height 1 /BitsPerComponent 8 "
         "/ColorSpace [/DeviceN [/Uno /Dos /Tres /Cuatro] /DeviceCMYK 11 0 R] /Mask [65 65 66 66 67 67 68 68]", "ABCDabcd"},
        {"/Type /XObject /Subtype /Image /Width 2 /Height 1 /BitsPerComponent 8 "
         "/ColorSpace /DeviceCMYK /Mask [65 65 66 66 68 68 67 67]", "ABDCabdc"},
        {"/FunctionType 4 /Domain [0 1 0 1] /Range [0 1 0 1 0 1]", "{ exch 0.2 exch }"},
        {"/FunctionType 2 /Domain [0 1] /C0 [1] /C1 [0] /N 1", NULL},
        {"/FunctionType 4 /Domain [0 1 0 1 0 1 0 1] /Range [0 1 0 1 0 1 0 1]", "{ exch }"},
        {"/Type /XObject /Subtype /Image /Width 2 /Height 2 /BitsPerComponent 8 "
         "/ColorSpace [/Separation /None /DeviceGray 10 0 R]", "abcd"},
        /* 13 */
        {"/Type /XObject /Subtype /Image /Width 2 /Height 2 /BitsPerComponent 8 /Mask [65 90 65 90 65 90 65 90 90 90] "
         "/ColorSpace " CINCO, "aBCxxDefyyGHixxABCDZ"},
        {"/Type /XObject /Subtype /Image /Width 2 /Height 2 /BitsPerComponent 8 /Mask [65 65 66 66 67 67] "
         "/ColorSpace /DeviceRGB", "aBCDefGHiABC"},
        {"/Type /XObject /Subtype /Image /Width 2 /Height 1 /BitsPerComponent 4 /Decode [1 0 0 1 0 0.5 0 1 0 1] "
         "/Filter /ASCIIHexDecode /ColorSpace " CINCO, "0F8223F0FF>"},
        {"/Type /XObject /Subtype /Image /Width 2 /Height 1 /BitsPerComponent 8 "
         "/Filter /ASCIIHexDecode /ColorSpace /DeviceRGB", "FFFF44 CCFF00>"},
        {"/FunctionType 4 /Domain [0 1 0 1 0 1 0 1 0 1] /Range [0 1 0 1 0 1]", "{ pop pop }"},
        /* 18: el color son las tres últimas de las veinte */
        {"/FunctionType 4 /Domain [0 1 0 1 0 1 0 1 0 1 0 1 0 1 0 1 0 1 0 1 0 1 0 1 0 1 0 1 0 1 0 1 0 1 0 1 0 1 0 1]"
         " /Range [0 1 0 1 0 1]", "{ 20 3 roll pop pop pop pop pop pop pop pop pop pop pop pop pop pop pop pop pop }"},
        {"/Type /XObject /Subtype /Image /Width 1 /Height 1 /BitsPerComponent 8 "
         "/ColorSpace [/Indexed " VEINTE " 1 <" CEROS20 CEROS17 "ff3366>]", "\1"},
    };
    static const par pares[] = {
        {"dos tintas", "100 0 0 100 0 0 cm /A Do", "100 0 0 100 0 0 cm /B Do", 336, 0},
        {"una tinta con Decode", "90 5 -10 70 10 10 cm /C Do", "90 5 -10 70 10 10 cm /D Do", 280, 0},
        {"máscara sobre las tintas", "100 0 0 100 0 0 cm /E Do", "100 0 0 100 0 0 cm /F Do", 300, 0},
        {"tinta ausente", "0 0 75 75 re f", "0 0 75 75 re f 100 0 0 100 0 0 cm /G Do", 224, 0},
        {"cinco tintas con máscara", "100 0 0 100 0 0 cm /I Do", "100 0 0 100 0 0 cm /H Do", 224, 0},
        {"veinte tintas", "1 .2 .4 rg 1 .2 .4 RG 10 10 80 40 re f 9 w 10 70 m 90 70 l S",
         "/V cs /V CS " DIECISIETE "1 .2 .4 scn " DIECISIETE "1 .2 .4 SCN 10 10 80 40 re f 9 w 10 70 m 90 70 l S", 224, 0},
        {"veinte tintas en un Indexed", "1 .2 .4 rg 10 10 80 80 re f", "/W cs 1 sc 10 10 80 80 re f", 224, 0},
        {"imagen Indexed de veinte tintas", "1 .2 .4 rg 0 0 100 100 re f", "100 0 0 100 0 0 cm /L Do", 224, 0},
        {"cinco tintas de 4 bits con Decode", "100 0 0 100 0 0 cm /K Do", "100 0 0 100 0 0 cm /J Do", 224, 1},
    };
    pares_correr("tintas_imagen", recursos, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])),
                 pares, (int)(sizeof(pares) / sizeof(pares[0])));
    return fallos != 0;
}
