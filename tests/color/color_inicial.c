/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del color inicial (Kripta Studios; ISO 32000-1, 8.6.3 a 8.6.6): tras cs o CS se pinta con el color con el que
 * empieza ese espacio, no con el que hubiera, tanto en la página como en un formulario y en la celda de un mosaico. */
#include "pares.h"

#define CUADRO "10 10 60 60 re f"
#define LINEA "8 w 10 85 m 90 85 l S"
#define ANTES "1 0 0 rg 0 1 0 RG "

int main(void) {
    static const char recursos[] = "/XObject << /A 3 0 R /B 4 0 R >> /Pattern << /P 5 0 R /Q 6 0 R /V 11 0 R /W 12 0 R >> /ColorSpace << /I [/Indexed /DeviceRGB 1 <0000FFFF8000>]"
        " /S [/Separation /Tinta /DeviceRGB 7 0 R] /N [/DeviceN [/Uno /Dos] /DeviceRGB 8 0 R] /L [/Lab << /WhitePoint [0.95 1 1.09] /Range [20 60 -50 -10] >>]"
        " /C 9 0 R /K [/ICCBased 10 0 R] /G [/CalGray << /WhitePoint [0.95 1 1.09] >>] >>";
#define FORM "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << >>"
#define CELDA "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 20 20] /XStep 20 /YStep 20 /Resources << >>"
    static const par_objeto objetos[] = {
        /*  3 A */ {FORM, "0 g " CUADRO},
        /*  4 B */ {FORM, ANTES "/DeviceRGB cs " CUADRO},
        /*  5 P */ {CELDA, "0 g 2 2 12 12 re f"},
        /*  6 Q */ {CELDA, "1 0 0 rg /DeviceGray cs 2 2 12 12 re f"},
        /*  7 */ {"/FunctionType 2 /Domain [0 1] /C0 [1 1 1] /C1 [0 0.4 0.8] /N 1", NULL},
        /*  8 */ {"/FunctionType 4 /Domain [0 1 0 1] /Range [0 1 0 1 0 1]", "{ 0.5 mul exch 0.2 mul exch 0 }"},
        /*  9 C */ {"/Nada 0", NULL},
        /* 10 K */ {"/N 4 /Alternate /DeviceCMYK", ""},
        /* 11 V */ {CELDA, "0 0.4 0.8 rg 0 0.4 0.8 RG 2 2 12 12 re f"},
        /* 12 W */ {"/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 20 20] /XStep 20 /YStep 20"
                    " /Resources << /ColorSpace << /S [/Separation /Tinta /DeviceRGB 7 0 R] >> >>",
                    "1 0 0 rg 0 1 0 RG /S cs /S CS 2 2 12 12 re f"},
    };
    texto largo = {0}; /* cada cuadrado pone el espacio; se lee por trozos */
    for (int i = 0; i < 70000; i++) {
        const int x = i % 100, y = i / 100 % 100;
        poner(&largo, ANTES "/S cs /S CS %d %d 1 1 re f %d %d.5 m %d %d.5 l S\n", x, y, x, y, x + 1, y);
    }
    const par pares[] = {
        {"DeviceGray", "0 g 0 G " CUADRO " " LINEA, ANTES "/DeviceGray cs /DeviceGray CS " CUADRO " " LINEA, 200, 0},
        {"DeviceRGB", "0 g 0 G " CUADRO " " LINEA, ANTES "/DeviceRGB cs /DeviceRGB CS " CUADRO " " LINEA, 200, 0},
        {"DeviceCMYK", "0 0 0 1 k 0 0 0 1 K " CUADRO " " LINEA, ANTES "/DeviceCMYK cs /DeviceCMYK CS " CUADRO " " LINEA, 200, 0},
        {"CalGray", "0 g 0 G " CUADRO " " LINEA, ANTES "/G cs /G CS " CUADRO " " LINEA, 200, 0},
        {"Indexed", "0 0 1 rg 0 0 1 RG " CUADRO " " LINEA, ANTES "/I cs /I CS " CUADRO " " LINEA, 200, 0},
        {"Separation", "0 0.4 0.8 rg 0 0.4 0.8 RG " CUADRO " " LINEA, ANTES "/S cs /S CS " CUADRO " " LINEA, 200, 0},
        {"DeviceN", "/N cs 1 1 scn /N CS 1 1 SCN " CUADRO " " LINEA, ANTES "/N cs /N CS " CUADRO " " LINEA, 200, 0},
        {"Lab, dentro de /Range", "/L cs 0 20 -10 scn /L CS 0 20 -10 SCN " CUADRO " " LINEA, ANTES "/L cs /L CS " CUADRO " " LINEA, 200, 0},
        {"ICCBased de cuatro", "0 g 0 0 100 100 re f 0 0 0 0 k 0 0 0 0 K " CUADRO " " LINEA,
         "0 g 0 0 100 100 re f " ANTES "/K cs /K CS " CUADRO " " LINEA, 200, 0},
        {"el que se pone después manda", "0 0 1 rg " CUADRO, "/DeviceRGB cs 0 0 1 sc " CUADRO, 200, 0},
        {"q y Q lo devuelven", "1 0 0 rg " CUADRO, "1 0 0 rg q /S cs Q " CUADRO, 200, 0},
        {"en un formulario", "/A Do", "/B Do", 200, 0},
        {"Separation en la celda de un mosaico", "/Pattern cs /V scn 0 0 100 100 re f", "/Pattern cs /W scn 0 0 100 100 re f", 200, 0},
        {"Separation en un contenido largo", "0 0.4 0.8 rg 0 0 100 100 re f", largo.b, 100, 0},
        {"en la celda de un mosaico", "/Pattern cs /P scn 0 0 100 100 re f", "/Pattern cs /Q scn 0 0 100 100 re f", 200, 0},
    };
    pares_correr("color_inicial", recursos, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])), pares, (int)(sizeof(pares) / sizeof(pares[0])));
    free(largo.b);
    return fallos != 0;
}
