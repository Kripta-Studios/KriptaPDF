/* SPDX-License-Identifier: AGPL-3.0-only */
/* El espacio Lab (Kripta Studios; ISO 32000-1, 8.6.5.4 y 8.6.6.3): lo que se sale de /Range se ajusta, los índices de una
 * paleta recorren /Range, y vale lo mismo en operadores, imágenes, sombreados y celdas. */
#include "pares.h"

#define LAB(r) "[/Lab << /WhitePoint [0.9505 1 1.089] " r " >>]"
#define CORTO LAB("/Range [-50 50 -20 60]")
#define SEP "[/Separation /Tinta " CORTO " 3 0 R]"
#define IMAGEN "/Type /XObject /Subtype /Image /Width 1 /Height 1 /Filter /ASCIIHexDecode /BitsPerComponent 8 "
#define EJE "/ShadingType 2 /Coords [0 0 100 0] /Extend [true true] "
#define TODO "0 0 100 100 re f "
#define VALE "/C cs 40 50 -20 scn " TODO /* L 40, a y b en el borde de su /Range */

int main(void) {
    static const char recursos[] = "/ColorSpace << /C " CORTO " /L " LAB("") " /S " SEP " /I [/Indexed " CORTO " 1 <00000066FF00>] >>"
        " /XObject << /A 4 0 R /B 5 0 R /D 6 0 R >> /Shading << /X 7 0 R /Y 8 0 R /M 9 0 R /N 10 0 R >> /Pattern << /P 11 0 R >>";
    static const par_objeto objetos[] = {
        /*  3 */ {"/FunctionType 2 /Domain [0 1] /C0 [100 0 0] /C1 [40 50 -20] /N 1", NULL},
        /*  4 */ {IMAGEN "/Decode [0 100 -50 50 -20 60] /ColorSpace " CORTO, "66FF00>"},
        /*  5 */ {IMAGEN "/ColorSpace [/Indexed " CORTO " 1 <00000066FF00>]", "01>"},
        /*  6 */ {IMAGEN "/Decode [0 100 -100 100 -100 100] /ColorSpace " LAB(""), "66FF00>"},
        /*  7 */ {EJE "/ColorSpace " CORTO " /Function << /FunctionType 2 /Domain [0 1] /C0 [40 90 -90] /C1 [40 90 -90] /N 1 >>", NULL},
        /*  8 */ {EJE "/ColorSpace " SEP " /Function << /FunctionType 2 /Domain [0 1] /C0 [1] /C1 [1] /N 1 >>", NULL},
        /*  9 */ {"/ShadingType 4 /ColorSpace " CORTO " /BitsPerCoordinate 8 /BitsPerComponent 8 /BitsPerFlag 8 /Filter /ASCIIHexDecode"
                  " /Decode [0 255 0 255 0 100 -50 50 -20 60]", "00000066FF00 00FF0066FF00 0000FF66FF00>"},
        /* 10 */ {"/ShadingType 4 /ColorSpace [/Indexed " CORTO " 1 <00000066FF00>] /BitsPerCoordinate 8 /BitsPerComponent 8 /BitsPerFlag 8"
                  " /Filter /ASCIIHexDecode /Decode [0 255 0 255 0 255]", "00000001 00FF0001 0000FF01>"},
        /* 11 */ {"/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 20 20] /XStep 20 /YStep 20"
                  " /Resources << /ColorSpace << /C " CORTO " >> >>", "/C cs 40 90 -90 scn 0 0 20 20 re f"},
    };
    static const par pares[] = {
        {"gris de L 40", "0.3685 g " TODO, "/L cs 40 0 0 scn " TODO, 60, 1},
        {"fuera de /Range", VALE, "/C cs 40 90 -90 scn " TODO, 60, 0},
        {"sin /Range, de -100 a 100", "/L cs 40 100 -100 scn " TODO, "/L cs 40 120 -120 scn " TODO, 60, 0},
        {"Separation", VALE, "/S cs 1 scn " TODO, 60, 1},
        {"Indexed", VALE, "/I cs 1 scn " TODO, 60, 1},
        {"imagen", VALE, "100 0 0 100 0 0 cm /A Do", 60, 1},
        {"imagen, de -100 a 100", "/L cs 40 100 -100 scn " TODO, "100 0 0 100 0 0 cm /D Do", 60, 1},
        {"imagen Indexed", VALE, "100 0 0 100 0 0 cm /B Do", 60, 1},
        {"sombreado axial", VALE, "/X sh", 60, 1},
        {"sombreado axial en Separation", VALE, "/Y sh", 60, 1},
        {"malla", VALE, TODO "/M sh", 60, 1},
        {"malla en Indexed", VALE, TODO "/N sh", 60, 1},
        {"celda", VALE, "/Pattern cs /P scn " TODO, 60, 1},
    };
    pares_correr("espacio_lab", recursos, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])), pares, (int)(sizeof(pares) / sizeof(pares[0])));
    return fallos != 0;
}
