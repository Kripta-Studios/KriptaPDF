/* SPDX-License-Identifier: AGPL-3.0-only */
/* Texto Type3 con un patrón por color (Kripta Studios; ISO 32000-1, 9.6.5 y 8.7.3.1): el patrón es de los recursos y del
 * espacio de la página, no de los del glifo. Cada texto, contra la misma figura pintada como trayecto. */
#include "pares.h"

#define MOSAICO "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 10 10] /XStep 10 /YStep 10 /Resources << >>"
#define FUENTE "/Type /Font /Subtype /Type3 /FontBBox [0 0 1000 1000] /FontMatrix [0.001 0 0 0.001 0 0] /FirstChar 65 /LastChar 66" \
    " /Widths [1000 1000] /Encoding << /Differences [65 /a /b] >> /CharProcs << /a 5 0 R /b 6 0 R >>"
#define FORM "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Matrix [0.5 0 0 0.5 10 10] /Resources << /Pattern << /P 3 0 R >>"

int main(void) {
    static const char recursos[] = "/Pattern << /P 3 0 R /S 4 0 R >> /Font << /F 7 0 R /G 8 0 R >> /XObject << /T 9 0 R /R 10 0 R >>";
    static const par_objeto objetos[] = {
        /*  3 */ {MOSAICO " /Matrix [1.3 0 0 1.3 3 2]", "0 0.4 0.8 rg 0 0 6 6 re f 0.8 0 0 rg 6 6 4 4 re f"},
        /*  4 */ {"/PatternType 2 /Shading << /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 100 40] /Extend [true true]"
                  " /Function << /FunctionType 2 /Domain [0 1] /C0 [0 0 0.5] /C1 [1 0.6 0] /N 1 >> >>", NULL},
        /*  5 */ {"", "1000 0 0 0 1000 1000 d1 100 100 800 700 re f"},
        /*  6 */ {"", "1000 0 0 0 1000 1000 d1 200 w 100 500 m 900 500 l S"},
        /*  7 */ {FUENTE, NULL}, /* sin /Resources */
        /*  8 */ {FUENTE " /Resources << /Pattern << >> >>", NULL},
        /*  9 */ {FORM " /Font << /F 7 0 R >> >>", "/Pattern cs /P scn BT /F 100 Tf (A) Tj ET"},
        /* 10 */ {FORM " >>", "/Pattern cs /P scn 10 10 80 70 re f"},
    };
    static const par pares[] = {
        {"mosaico", "/Pattern cs /P scn 10 10 80 70 re f", "/Pattern cs /P scn BT /F 100 Tf (A) Tj ET", 300, 0},
        {"mosaico, fuente con recursos", "/Pattern cs /P scn 10 10 80 70 re f", "/Pattern cs /P scn BT /G 100 Tf (A) Tj ET", 300, 0},
        {"sombreado", "/Pattern cs /S scn 10 10 80 70 re f", "/Pattern cs /S scn BT /F 100 Tf (A) Tj ET", 300, 0},
        {"trazo", "/Pattern CS /P SCN 20 w 10 50 m 90 50 l S", "/Pattern CS /P SCN BT /F 100 Tf (B) Tj ET", 300, 0},
        {"dos glifos con cm", "q 0.5 0 0 0.5 0 20 cm /Pattern cs /P scn 10 10 80 70 re 110 10 80 70 re f Q",
         "q 0.5 0 0 0.5 0 20 cm /Pattern cs /P scn BT /F 100 Tf (AA) Tj ET Q", 300, 0},
        {"en un formulario", "/R Do", "/T Do", 300, 0},
    };
    pares_correr("type3_patron", recursos, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])), pares, (int)(sizeof(pares) / sizeof(pares[0])));
    return fallos != 0;
}
