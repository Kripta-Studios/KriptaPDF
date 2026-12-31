/* SPDX-License-Identifier: AGPL-3.0-only */
/* Pintar en Separation /None, o en DeviceN con todas las tintas /None, no deja marca (Kripta Studios; ISO 32000-1, 8.6.6.4 y
 * 8.6.6.5): ni con el espacio alternativo ni con el color de antes. Tampoco en /Pattern antes del primer scn (8.6.6.2). */
#include "pares.h"

#define FONDO "0 0 1 rg 0 0 100 100 re f 1 0 0 rg 0 1 0 RG "
#define TODO "10 10 60 60 re f 20 w 0 80 m 100 80 l S "
#define IMAGEN "/Type /XObject /Subtype /Image /Width 1 /Height 1 /BitsPerComponent 8 "
#define NADA "[/Separation /None /DeviceRGB 3 0 R]"
#define NADAS "[/DeviceN [/None /None] /DeviceRGB 4 0 R]"

int main(void) {
    static const char recursos[] = "/ColorSpace << /S " NADA " /N " NADAS " /U [/DeviceN [/None /X] /DeviceRGB 4 0 R] >>"
        " /XObject << /A 5 0 R /B 6 0 R /M 7 0 R /F 9 0 R >> /Shading << /X 8 0 R >> /Pattern << /P 10 0 R >>";
    static const par_objeto objetos[] = {
        /*  3 */ {"/FunctionType 2 /Domain [0 1] /C0 [1 1 1] /C1 [0 0.4 0.8] /N 1", NULL},
        /*  4 */ {"/FunctionType 4 /Domain [0 1 0 1] /Range [0 1 0 1 0 1]", "{ 0 }"},
        /*  5 */ {IMAGEN "/ColorSpace " NADA, "z"},
        /*  6 */ {"/Type /XObject /Subtype /Image /Width 1 /Height 1 /BitsPerComponent 8 /ColorSpace " NADAS, "zz"},
        /*  7 */ {"/Type /XObject /Subtype /Image /Width 1 /Height 1 /ImageMask true /Decode [1 0]", "\xff"},
        /*  8 */ {"/ShadingType 2 /ColorSpace " NADA " /Coords [0 0 100 0] /Function << /FunctionType 2 /Domain [0 1] /C0 [1] /C1 [1] /N 1 >>", NULL},
        /*  9 */ {"/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << >>", TODO},
        /* 10 */ {"/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 20 20] /XStep 20 /YStep 20"
                  " /Resources << /ColorSpace << /S " NADA " >> >>", "1 0 0 rg /S cs 1 scn 0 0 20 20 re f"},
    };
    texto largo = {0};
    poner(&largo, "0 0 1 rg 0 0 100 100 re f\n");
    for (int i = 0; i < 70000; i++) poner(&largo, "1 0 0 rg 0 1 0 RG /S cs /N CS 1 scn 1 1 SCN %d %d 5 5 re f 0 %d m 9 9 l S\n", i % 100, i / 100 % 100, i % 90);
    const par pares[] = {
        {"Separation", FONDO, FONDO "/S cs /S CS 1 scn 1 SCN " TODO, 100, 0},
        {"Separation, sin scn", FONDO, FONDO "/S cs /S CS " TODO, 100, 0},
        {"DeviceN", FONDO, FONDO "/N cs /N CS 1 1 scn 1 1 SCN " TODO, 100, 0},
        {"otra tinta sí pinta", FONDO "0 0 0 rg 0 0 0 RG " TODO, FONDO "/U cs /U CS 0 0 scn 0 0 SCN " TODO, 100, 0},
        {"el color siguiente", FONDO TODO, FONDO "/S cs 1 scn /N CS 1 1 SCN 1 0 0 rg 0 1 0 RG " TODO, 100, 0},
        {"q y Q", FONDO TODO, FONDO "q /S cs 1 scn /N CS 1 1 SCN Q " TODO, 100, 0},
        {"imágenes", FONDO, FONDO "50 0 0 100 0 0 cm /A Do 1 0 0 1 1 0 cm /B Do", 100, 0},
        {"plantilla", FONDO, FONDO "/S cs 1 scn 100 0 0 100 0 0 cm /M Do", 100, 0},
        {"sombreado", FONDO, FONDO "/X sh", 100, 0},
        {"heredado por un formulario", FONDO, FONDO "/S cs 1 scn /N CS 1 1 SCN /F Do", 100, 0},
        {"en una celda", FONDO, FONDO "/Pattern cs /P scn 0 0 100 100 re f", 100, 0},
        {"patrón, sin scn", FONDO, FONDO "/Pattern cs /Pattern CS " TODO, 100, 0},
        {"patrón, sin scn y con otro antes", FONDO, FONDO "/Pattern cs /P scn /Pattern cs /Pattern CS /P SCN /Pattern CS " TODO, 100, 0},
        {"patrón, y luego un color", FONDO TODO, FONDO "/Pattern cs /Pattern CS 1 0 0 rg 0 1 0 RG " TODO, 100, 0},
        {"patrón, sin scn, heredado por un formulario", FONDO, FONDO "/Pattern cs /Pattern CS /F Do", 100, 0},
        {"contenido largo", FONDO, largo.b, 100, 0},
    };
    pares_correr("tinta_none", recursos, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])), pares, (int)(sizeof(pares) / sizeof(pares[0])));
    free(largo.b);
    return fallos != 0;
}
