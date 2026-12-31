/* SPDX-License-Identifier: AGPL-3.0-only */
/* Mosaicos con una /BBox o una /Matrix desmesuradas (Kripta Studios; ISO 32000-1, 8.7.3). La /BBox solo recorta la celda: una que
 * no le quita nada da el mismo dibujo que la justa, y ninguna deja al motor contando celdas sin fin. */
#include <time.h>

#include "pares.h"

#define MOSAICO "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /Resources << >> "
#define CELDA "1 0 0 rg 0 0 5 5 re f 0 .4 0 rg 5 5 m 10 5 l 7 10 l f"
#define TRASLUCIDA "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /Resources << /ExtGState << /G << /ca .5 >> >> >> "

int main(void) {
    static const par_objeto objetos[] = {
        {MOSAICO "/BBox [0 0 10 10] /XStep 10 /YStep 10", CELDA},                                   /* 3 */
        {MOSAICO "/BBox [0 -99999999999999999999999 10 10] /XStep 10 /YStep 10", CELDA},            /* 4 */
        {MOSAICO "/BBox [-1e18 -1e18 1e18 1e18] /XStep 10 /YStep 10", CELDA},                       /* 5 */
        {MOSAICO "/BBox [-2000000000 -2000000000 2000000000 -99999999999999999999999] /XStep 2147483648 /YStep 1",
         "0 0.6 0.3 rg 0 0 m 1 0 l -2147483649 4294967296 l f"},                                    /* 6: no pinta nada */
        {TRASLUCIDA "/BBox [0 -99999999999999999999999 10 10] /XStep 10 /YStep 10", "/G gs " CELDA}, /* 7 */
        {MOSAICO "/BBox [0 -99999999999999999999999 100 100] /XStep 100 /YStep 100 /Matrix [1 2147483648 0 1 0 0]", CELDA}, /* 8 */
        {MOSAICO "/BBox [-1e18 -1e18 1e18 1e18] /XStep 10 /YStep 10 /Matrix [.7 .7 -.7 .7 3 5]", CELDA}, /* 9 */
        {MOSAICO "/BBox [0 0 10 10] /XStep 10 /YStep 10 /Matrix [.7 .7 -.7 .7 3 5]", CELDA},        /* 10 */
        {MOSAICO "/BBox [0 0 5 5] /XStep 5 /YStep 5 /Matrix [1 0 0 1 30000000000000000000000000000000000000 0]",
         "0 1 0 rg 0 0 5 5 re f"},                                                                  /* 11 */
        {MOSAICO "/BBox [0 0 5 5] /XStep 5 /YStep 5 /Matrix [.7 .7 -.7 .7 0 -30000000000000000000]",
         "0 1 0 rg 0 0 5 5 re f"},                                                                  /* 12 */
        /* 1,1 x 12,5 no cabe exacto en un double: el resto está calculado con 128 bits */
        {MOSAICO "/BBox [0 0 12.5 10] /XStep 12.5 /YStep 10 /Matrix [1.1 0 0 1.1 412500000000003 0]", CELDA}, /* 13 */
        {MOSAICO "/BBox [0 0 12.5 10] /XStep 12.5 /YStep 10 /Matrix [1.1 0 0 1.1 2.9666933092612453 0]", CELDA}, /* 14 */
        /* Celdas de una millonésima de punto de ancho, con figuras que las cruzan. A lo alto se ven: son bandas de 500, de 50 y de 25 puntos */
        {MOSAICO "/BBox [0 0 0.000001 1000] /XStep 0.000001 /YStep 1000", "0 .4 0 rg 0 0 m 1 0 l 1 500 l 0 500 l f"}, /* 15 */
        {MOSAICO "/BBox [0 0 0.000001 100] /XStep 0.000001 /YStep 100",
         "0 .4 0 rg 0 0 m 1 0 l 1 50 l 0 50 l f 0 0 .8 rg 0 50 m 1 50 l 1 75 l 0 75 l f"},                         /* 16 */
        /* Y tampoco a lo alto: de cada una solo se ve su media */
        {MOSAICO "/BBox [0 0 0.000001 .01] /XStep 0.000001 /YStep .01", "0 .4 0 rg 0 0 m 1 0 l 1 .005 l 0 .005 l f"}, /* 17 */
    };
    static const par pares[] = {
        {"/BBox larguísima", "/Pattern cs /P4 scn 0 0 100 100 re f", "/Pattern cs /P3 scn 0 0 100 100 re f", 300, 1},
        {"/BBox enorme", "/Pattern cs /P5 scn 5 7 80 80 re f", "/Pattern cs /P3 scn 5 7 80 80 re f", 300, 1},
        {"/BBox enorme y girado", "/Pattern cs /P9 scn 0 0 100 100 re f", "/Pattern cs /P10 scn 0 0 100 100 re f", 300, 1},
        {"no pinta nada", "0 0 9 9 re f /Pattern cs /P6 scn 0 0 100 100 re f", "0 0 9 9 re f", 300, 0},
        {"traslúcido", "0 0 9 9 re f /Pattern cs /P7 scn 0 0 100 100 re f", "0 0 9 9 re f", 300, 255},
        {"/Matrix enorme", "0 0 9 9 re f /Pattern cs /P8 scn 0 0 100 100 re f", "0 0 9 9 re f", 300, 255},
        {"red lejísimos", "/Pattern cs /P11 scn 0 0 60 60 re f", "0 1 0 rg 0 0 60 60 re f", 300, 1},
        {"red girada lejísimos", "/Pattern cs /P12 scn 0 0 60 60 re f", "0 1 0 rg 0 0 60 60 re f", 300, 1},
        {"ancla a 30 billones de celdas", "/Pattern cs /P13 scn 0 0 100 100 re f", "/Pattern cs /P14 scn 0 0 100 100 re f", 300, 1},
        {"celdas estrechísimas", "0 g 0 0 9 9 re f /Pattern cs /P15 scn 15 7 80 80 re f", "0 g 0 0 9 9 re f 0 .4 0 rg 15 7 80 80 re f", 300, 1},
        {"celdas estrechísimas, dos bandas", "/Pattern cs /P16 scn 5 7 80 80 re f",
         "0 .4 0 rg 5 7 80 43 re f 0 0 .8 rg 5 50 80 25 re f", 300, 1},
        {"solo la media", "0 g 0 0 9 9 re f /Pattern cs /P17 scn 15 7 80 80 re f", "0 g 0 0 9 9 re f .5 .7 .5 rg 15 7 80 80 re f", 300, 1},
    };
    const char *recursos = "/Pattern << /P3 3 0 R /P4 4 0 R /P5 5 0 R /P6 6 0 R /P7 7 0 R /P8 8 0 R /P9 9 0 R /P10 10 0 R /P11 11 0 R /P12 12 0 R /P13 13 0 R /P14 14 0 R /P15 15 0 R /P16 16 0 R /P17 17 0 R >>";
    for (int i = 0; i < (int)(sizeof(pares) / sizeof(pares[0])); i++) {
        const clock_t t0 = clock();
        pares_correr("mosaico_desmedido", recursos, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])), &pares[i], 1);
        const double t = (double)(clock() - t0) / CLOCKS_PER_SEC;
        COMPROBAR(t < 20.0, "%s: %.1f s de CPU en cuatro dibujos", pares[i].nombre, t);
    }
    return fallos != 0;
}
