/* SPDX-License-Identifier: AGPL-3.0-only */
/* Sombreados de función (tipo 1) en Separation, DeviceN y Lab: el color pasa por el espacio (Kripta Studios; ISO 32000-1,
 * 8.7.4.3 y 8.7.4.5.2). Cada uno contra el mismo en DeviceRGB, o contra un color liso. */
#include "pares.h"

#define TIPO1 "/ShadingType 1 /Matrix [100 0 0 100 0 0] "
#define DOS "/FunctionType 4 /Domain [0 1 0 1] "
#define TODO "0 0 100 100 re f "

int main(void) {
    static const char recursos[] = "/ColorSpace << /L [/Lab << /WhitePoint [0.9505 1 1.089] >>] >> /Pattern << /P 13 0 R >>"
        " /Shading << /R 3 0 R /S 5 0 R /N 8 0 R /C 11 0 R /V 15 0 R /W 16 0 R >>";
    static const par_objeto objetos[] = {
        /*  3 */ {TIPO1 "/ColorSpace /DeviceRGB /Function 4 0 R", NULL},
        /*  4 */ {DOS "/Range [0 1 0 1 0 1]", "{ mul dup 1 exch sub exch dup 0.5 mul exch }"},
        /*  5 */ {TIPO1 "/ColorSpace [/Separation /Tinta /DeviceRGB 6 0 R] /Function 7 0 R", NULL},
        /*  6 */ {"/FunctionType 2 /Domain [0 1] /C0 [1 0 0] /C1 [0 0.5 1] /N 1", NULL},
        /*  7 */ {DOS "/Range [0 1]", "{ mul }"},
        /*  8 */ {TIPO1 "/ColorSpace [/DeviceN [/A /B] /DeviceRGB 9 0 R] /Function 10 0 R", NULL},
        /*  9 */ {DOS "/Range [0 1 0 1 0 1]", "{ mul dup 1 exch sub exch dup 0.5 mul exch }"},
        /* 10 */ {DOS "/Range [0 1 0 1]", "{ }"},
        /* 11 */ {TIPO1 "/ColorSpace [/DeviceN [/A /B /C /D /E] /DeviceRGB 12 0 R] /Function [7 0 R 7 0 R 7 0 R 7 0 R 7 0 R]", NULL},
        /* 12 */ {"/FunctionType 4 /Domain [0 1 0 1 0 1 0 1 0 1] /Range [0 1 0 1 0 1]",
                  "{ add add add add 5 div dup 1 exch sub exch dup 0.5 mul exch }"},
        /* 13 */ {"/PatternType 2 /Shading << " TIPO1 "/ColorSpace [/Lab << /WhitePoint [0.9505 1 1.089] >>] /Function 14 0 R >>", NULL},
        /* 14 */ {DOS "/Range [0 100 -100 100 -100 100]", "{ pop pop 40 30 -20 }"},
        /* 15 */ {TIPO1 "/BBox [70 90 20 10] /ColorSpace /DeviceRGB /Function 4 0 R", NULL},
        /* 16 */ {TIPO1 "/BBox [70 90 20 10] /ColorSpace [/Separation /Tinta /DeviceRGB 6 0 R] /Function 7 0 R", NULL},
    };
    static const par pares[] = {
        {"Separation", "/R sh", "/S sh", 60, 1},
        {"DeviceN", "/R sh", "/N sh", 60, 1},
        {"DeviceN con cinco funciones", "/R sh", "/C sh", 60, 1},
        {"Separation con recorte", "20 20 50 50 re W n /R sh", "20 20 50 50 re W n /S sh", 60, 1},
        {"Separation girada, con /BBox", "0.6 0.5 -0.5 0.6 50 0 cm /V sh", "0.6 0.5 -0.5 0.6 50 0 cm /W sh", 60, 1},
        {"Lab como patrón", "/L cs 40 30 -20 scn " TODO, "/Pattern cs /P scn " TODO, 60, 1},
    };
    pares_correr("sombreado_funcion", recursos, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])), pares, (int)(sizeof(pares) / sizeof(pares[0])));
    return fallos != 0;
}
