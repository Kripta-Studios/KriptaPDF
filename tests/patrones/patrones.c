/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las celdas de los patrones de mosaico (Kripta Studios; ISO 32000-1, 8.7.3): llenar la página de 100 x 100 con
 * una celda de 50 es dibujarla cuatro veces. Cada par es la celda repetida con cm y la celda como patrón, con lo que una
 * celda puede llevar además de trayectos opacos: estado por ExtGState, guiones, recortes, sombreados, formularios,
 * imágenes en línea, transparencia, texto Type3 y patrones incoloros; y celdas mayores que el paso, que se pisan. Sale
 * con 0 si todo va bien. */
#include "pares.h"

#define FONDO ".9 .9 .6 rg 0 0 50 50 re f "
#define MARCO "15 15 20 20 re "

#define C_LW FONDO "1 0 0 RG /W gs " MARCO "S"
#define C_LJ FONDO "0 0 1 RG /J gs 10 10 m 25 40 l 40 10 l S"
#define C_D FONDO "1 0 0 RG 6 w [4 3] 0 d 10 25 m 40 25 l S"
#define C_PUNTAS FONDO "0 .3 0 RG 8 w 15 25 m 35 25 l S"
#define C_CLIP FONDO "q 20 20 10 30 re W n 1 0 0 rg 10 10 30 30 re f Q"
#define C_CLIPTRI FONDO "q 10 10 m 40 10 l 25 40 l h W n 1 0 0 rg 10 10 30 30 re f Q"
#define C_SH FONDO "q 10 10 20 20 re W n /S sh Q"
#define C_CA FONDO "/A gs 1 0 0 rg 10 10 30 30 re f"
#define C_INL FONDO "q 30 0 0 30 10 10 cm BI /W 1 /H 1 /CS /RGB /BPC 8 /F /AHx ID ff0000> EI Q"
#define C_T3 FONDO "0 0 1 rg BT /T3 20 Tf 15 15 Td (a) Tj ET"
#define C_ICC FONDO "/Gris cs .2 scn 10 10 30 30 re f"
#define C_INC "10 10 30 30 re f 6 w 5 5 m 45 5 l S"
/* En un patrón incoloro los operadores de color no cuentan, tampoco en sus formularios. */
#define C_INC_COLOR "0 0 1 rg /Gris cs .5 sc 0 1 0 RG " C_INC
#define C_INC_LINEA "6 w [4 3] 0 d 10 5 m 40 5 l S "
#define C_INC_DO "1 g 0 1 0 RG " C_INC_LINEA "/F Do 0 0 1 rg 40 40 5 5 re f"
#define C_DO FONDO "0 .5 0 rg /F Do 0 0 1 rg 40 40 5 5 re f"
#define C_DO_EN_LINEA FONDO "0 .5 0 rg q 10 10 20 30 re f 1 0 0 rg 12 12 5 5 re f Q 0 0 1 rg 40 40 5 5 re f"

#define VECES(c) "q " c " Q q 1 0 0 1 50 0 cm " c " Q q 1 0 0 1 0 50 cm " c " Q q 1 0 0 1 50 50 cm " c " Q"
#define LLENA(n) "/Pattern cs /" n " scn 0 0 100 100 re f"

/* Celdas que se pisan: cada una se pinta entera sobre las anteriores, por filas y, en cada fila, por columnas. Cuatro
 * cuadrantes de 25 con paso 25; en la escalera, cinco pasos por eje. */
#define C_PISA "1 0 0 rg 0 0 25 25 re f 0 0 1 rg 25 0 25 25 re f 0 .6 0 rg 5 25 20 25 re f .2 g 25 30 20 20 re f"
#define C_PISA_CA "/A gs " C_PISA
#define C_ESCALERA "1 0 0 rg 0 0 12 12 re f 0 .6 0 rg 45 45 10 10 re f 0 0 1 rg 80 80 15 12 re f .3 g 85 5 10 10 re f"
#define C_HIJO "1 0 0 rg 0 0 20 20 re f /Pattern cs /HIJO scn 0 0 50 50 re f"
#define C_HIJO_CM "1 0 0 rg 0 0 20 20 re f 0 0 1 rg 0 0 5 50 re 10 0 5 50 re 20 0 5 50 re 30 0 5 50 re 40 0 5 50 re f"
#define EN(x, y, c) "q 1 0 0 1 " x " " y " cm " c " Q "
#define FILA25(y, c) EN("-25", y, c) EN("0", y, c) EN("25", y, c) EN("50", y, c) EN("75", y, c)
#define VECES25(c) FILA25("-25", c) FILA25("0", c) FILA25("25", c) FILA25("50", c) FILA25("75", c)
#define FILA20(y, c) EN("-80", y, c) EN("-60", y, c) EN("-40", y, c) EN("-20", y, c) EN("0", y, c) EN("20", y, c) \
    EN("40", y, c) EN("60", y, c) EN("80", y, c)
#define VECES20(c) FILA20("-80", c) FILA20("-60", c) FILA20("-40", c) FILA20("-20", c) FILA20("0", c) FILA20("20", c) \
    FILA20("40", c) FILA20("60", c) FILA20("80", c)

#define EGS "/ExtGState << /W << /LW 9 >> /J << /LW 6 /LC 1 /LJ 1 >> /A << /ca .3 /CA .3 >> >> "
#define RES EGS "/Shading << /S << /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 50 0]" \
    " /Function << /FunctionType 2 /Domain [0 1] /C0 [1 0 0] /C1 [0 0 1] /N 1 >> >> >>" \
    " /ColorSpace << /Gris [/CalGray << /WhitePoint [.95 1 1.08] >>] /Inc [/Pattern /DeviceRGB] >>" \
    " /Font << /T3 4 0 R >> /XObject << /F 3 0 R /M 20 0 R >> "
#define CELDA(pt) "/Type /Pattern /PatternType 1 /PaintType " pt " /TilingType 1 /BBox [0 0 50 50] /XStep 50 /YStep 50" \
    " /Resources << " RES " >>"

#define PISA(lado, paso) "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 " lado " " lado "] /XStep " paso \
    " /YStep " paso " /Resources << " EGS "/Pattern << /HIJO 27 0 R >> >>"

static const par_objeto objetos[] = {
    {"/Type /XObject /Subtype /Form /BBox [0 0 30 30] /Matrix [1 0 0 1 10 10] /Resources << >>",
     "0 0 20 40 re f 1 0 0 rg 2 2 5 5 re f"},
    {"/Type /Font /Subtype /Type3 /FontBBox [0 0 1 1] /FontMatrix [1 0 0 1 0 0] /FirstChar 97 /LastChar 97 /Widths [1]"
     " /Encoding << /Differences [97 /a] >> /CharProcs << /a 5 0 R >> /Resources << >>", NULL},
    {"", "1 0 d0 0 0 1 1 re f"},
    {CELDA("1"), C_LW}, {CELDA("1"), C_LJ}, {CELDA("1"), C_D}, {CELDA("1"), C_PUNTAS}, {CELDA("1"), C_CLIP},
    {CELDA("1"), C_CLIPTRI}, {CELDA("1"), C_SH}, {CELDA("1"), C_CA}, {CELDA("1"), C_INL}, {CELDA("1"), C_T3},
    {CELDA("1"), C_ICC}, {CELDA("2"), C_INC}, {CELDA("1"), C_DO},
    /* se usa a sí mismo: no se pinta por dentro, y acaba */
    {"/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 50 50] /XStep 50 /YStep 50"
     " /Resources << /Pattern << /Yo 19 0 R >> " EGS " >>", C_CA " /Pattern cs /Yo scn 0 0 50 50 re f"},
    {"/Type /XObject /Subtype /Image /ImageMask true /Width 2 /Height 2 /BitsPerComponent 1", "\x40\x80"},
    {"/Type /Pattern /PatternType 2 /Matrix [1 .25 0 1 4 5] /Shading << /ShadingType 2 /ColorSpace /DeviceRGB"
     " /Coords [0 0 90 0] /Extend [true true] /Function << /FunctionType 2 /Domain [0 1]"
     " /C0 [1 0 0] /C1 [0 0 1] /N 1 >> >>", NULL},
    {PISA("50", "25"), C_PISA}, {PISA("50", "-25"), C_PISA}, {PISA("50", "25"), C_PISA_CA}, {PISA("100", "20"), C_ESCALERA},
    {PISA("50", "25"), C_HIJO},
    {"/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 10 10] /XStep 10 /YStep 10 /Resources << >>",
     "0 0 1 rg 0 0 5 10 re f"},
    {CELDA("2"), C_INC_COLOR}, {CELDA("2"), C_INC_DO},
};

/* A 200 px la celda mide 100 px justos y el patrón es la copia exacta, salvo en los bordes oblicuos que el patrón dibuja
 * por muestras (LC y LJ) o el intérprete recorta con otra cobertura fuera de la página (el triángulo). A 230 cae en
 * fracciones de píxel y todo va por muestras. */
static const par pares[] = {
    {"sombreado en las últimas filas", "/Pattern cs /Grad scn 10 0 80 32 re f",
     "10 0 80 32 re W n /Pattern cs /Grad scn 0 0 100 100 re f", 500, 0},
    {"sombreado con recorte vacío", "0 g 2 2 3 3 re f",
     "0 g 2 2 3 3 re f 0 0 25 25 re W n /Pattern cs /Grad scn 50 50 40 40 re f", 200, 0},
    {"gs con LW", VECES(C_LW), LLENA("LW"), 200, 0},
    {"gs con LC y LJ", VECES(C_LJ), LLENA("LJ"), 200, 96},
    {"guiones", VECES(C_D), LLENA("D"), 200, 0},
    {"puntas a tope", VECES(C_PUNTAS), LLENA("PUNTAS"), 200, 0},
    {"recorte rectangular", VECES(C_CLIP), LLENA("CLIP"), 200, 0},
    {"recorte triangular", VECES(C_CLIPTRI), LLENA("CLIPTRI"), 200, 60},
    {"sh", VECES(C_SH), LLENA("SH"), 200, 1},
    {"ca", VECES(C_CA), LLENA("CA"), 200, 1},
    {"imagen en línea", VECES(C_INL), LLENA("INL"), 200, 0},
    {"texto Type3", VECES(C_T3), LLENA("T3"), 200, 0},
    {"espacio de color de los recursos", VECES(C_ICC), LLENA("ICC"), 200, 1},
    {"incoloro", ".8 .1 .3 rg .8 .1 .3 RG " VECES(C_INC), "/Inc cs .8 .1 .3 /INC scn 0 0 100 100 re f", 200, 0},
    {"incoloro, rejilla con fracciones", ".8 .1 .3 rg .8 .1 .3 RG " VECES(C_INC), "/Inc cs .8 .1 .3 /INC scn 0 0 100 100 re f", 230, 60},
    {"incoloro con operadores de color", ".8 .1 .3 rg .8 .1 .3 RG " VECES(C_INC), "/Inc cs .8 .1 .3 /INCC scn 0 0 100 100 re f", 200, 0},
    {"incoloro con un formulario de color", ".8 .1 .3 rg .8 .1 .3 RG " VECES(C_INC_LINEA "10 10 20 30 re f 40 40 5 5 re f"),
     "/Inc cs .8 .1 .3 /INCD scn 0 0 100 100 re f", 200, 8}, /* el formulario va por su textura */
    {"formulario", VECES(C_DO_EN_LINEA), LLENA("DO"), 200, 0},
    {"dentro de sí mismo", VECES(C_CA), LLENA("YO"), 200, 1},
    {"celdas que se pisan", VECES25(C_PISA), LLENA("PISA"), 200, 0},
    {"celdas que se pisan, pasos negativos", VECES25(C_PISA), LLENA("PISAN"), 200, 0},
    {"celdas que se pisan, con alfa", VECES25(C_PISA_CA), LLENA("PISACA"), 200, 1},
    {"celdas que se pisan, cinco por eje", VECES20(C_ESCALERA), LLENA("ESCALERA"), 200, 0},
    {"celdas que se pisan, con un mosaico dentro", VECES25(C_HIJO_CM), LLENA("PISAH"), 200, 0},
    {"plantilla con mosaico", "/Pattern cs /DO scn 10 50 40 40 re 50 10 40 40 re f",
     "/Pattern cs /DO scn 80 0 0 80 10 10 cm /M Do", 200, 0},
    {"plantilla con sombreado", "/Pattern cs /Grad scn 10 50 40 40 re 50 10 40 40 re f",
     "/Pattern cs /Grad scn 80 0 0 80 10 10 cm /M Do", 300, 0},
    {"plantilla en línea, recorte y alfa", "0 g 0 0 5 5 re f /A gs /Pattern cs /Grad scn 10 50 40 40 re f",
     "0 g 0 0 5 5 re f /A gs /Pattern cs /Grad scn 0 0 50 100 re W n 80 0 0 80 10 10 cm "
     "BI /W 2 /H 2 /IM true /F /AHx ID 4080> EI", 200, 0},
    {"trazo con sombreado y escala desigual", "/Pattern cs /Grad scn 10 40 80 20 re f",
     "/Pattern CS /Grad SCN 2 0 0 .5 0 0 cm 40 w 5 100 m 45 100 l S", 300, 0},
    {"remate saliente", "/Pattern cs /DO scn 10 40 80 20 re f",
     "/Pattern CS /DO SCN 2 J 20 w 20 50 m 80 50 l S", 200, 0},
    {"trazo con mosaico incoloro", "/Inc cs .8 .1 .3 /INC scn 10 40 80 20 re f",
     "/Inc CS .8 .1 .3 /INC SCN 20 w 10 50 m 90 50 l S", 200, 0},
    {"segmento inclinado", "/Pattern cs /Grad scn 6 13 m 66 93 l 74 87 l 14 7 l h f",
     "/Pattern CS /Grad SCN 10 w 10 10 m 70 90 l S", 200, 0},
    {"varios segmentos, alfa y recorte", "0 g 2 2 3 3 re f /A gs /Pattern cs /Grad scn 10 20 40 10 re 10 70 40 10 re f",
     "0 g 2 2 3 3 re f /A gs /Pattern CS /Grad SCN 0 0 50 100 re W n 10 w 10 25 m 90 25 l 10 75 m 90 75 l S", 200, 0},
    {"guiones y relleno independiente", "/Pattern cs /Grad scn 10 40 10 20 re 30 40 10 20 re 50 40 10 20 re 70 40 10 20 re f "
     "0 .6 0 rg 10 10 80 8 re f", "0 .6 0 rg /Pattern CS /Grad SCN [10 10] 0 d 20 w 10 50 m 90 50 l S 10 10 80 8 re f", 200, 0},
};

int main(void) {
    pares_correr("patrones", RES "/Pattern << /LW 6 0 R /LJ 7 0 R /D 8 0 R /PUNTAS 9 0 R /CLIP 10 0 R /CLIPTRI 11 0 R"
                        " /SH 12 0 R /CA 13 0 R /INL 14 0 R /T3 15 0 R /ICC 16 0 R /INC 17 0 R /DO 18 0 R /YO 19 0 R /Grad 21 0 R"
                        " /PISA 22 0 R /PISAN 23 0 R /PISACA 24 0 R /ESCALERA 25 0 R /PISAH 26 0 R /INCC 28 0 R /INCD 29 0 R >>",
                        objetos, sizeof(objetos) / sizeof(objetos[0]), pares, sizeof(pares) / sizeof(pares[0]));
    return fallos != 0;
}
