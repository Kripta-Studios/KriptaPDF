/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los trazos con una CTM que no conserva los ángulos (Kripta Studios; ISO 32000-1, 8.4.3.2): el grosor se mide
 * en el espacio de usuario, así que en el dispositivo depende de la dirección. Cada par es el contorno del trazo relleno
 * y el trazo: líneas, cajas sueltas y en lote, uniones, remates, puntos, guiones, alfa, recorte, contenido que se lee
 * por trozos y la celda de un mosaico con /Matrix inclinada. Sale con 0 si todo va bien. */
#include "pares.h"

#define K "0.5522847498"
/* círculo unidad como ruta */
#define CIRCULO "1 0 m 1 " K " " K " 1 0 1 c -" K " 1 -1 " K " -1 0 c -1 -" K " -" K " -1 0 -1 c " K " -1 1 -" K " 1 0 c h "
#define ANCHO "4 0 0 1 0 0 cm "

/* marco de `re` 5 20 15 60 con grosor 2: 8 px por lado y 2 arriba y abajo por unidad, a 4 veces en x */
#define MARCO_F "16 19 68 62 re 24 21 52 58 re f* "
#define MARCO_S "q " ANCHO "2 w 5 20 15 60 re S Q "
#define DOS_F "6 9 38 32 re 14 11 22 28 re f* 56 9 38 32 re 64 11 22 28 re f* "
#define DOS_S "q " ANCHO "2 w 2.5 10 7.5 30 re 15 10 7.5 30 re S Q "

/* celda de 20 con dos trazos abiertos, uno curvo, y la rejilla inclinada que cubre la página */
#define CELDA "1 0 0 RG 1 4.75 m 1 6.82 2.68 8.5 4.75 8.5 c 6.82 8.5 8.5 6.82 8.5 4.75 c S " \
    "0 0 1 RG 1.5 w 11 3 m 17 12 l 11 17 l S "
#define EN(x, y) "q 1 0 0 1 " x " " y " cm " CELDA "Q "
#define FILA(y) EN("0", y) EN("20", y) EN("40", y) EN("60", y) EN("80", y) EN("100", y) EN("120", y)
#define REJILLA "q 1.4 1 -.5 .7 0 0 cm " FILA("-120") FILA("-100") FILA("-80") FILA("-60") FILA("-40") FILA("-20") \
    FILA("0") FILA("20") FILA("40") FILA("60") FILA("80") FILA("100") "Q "

/* dos trazos que se tocan en (60, 25) sin unirse, y el que dobla allí */
#define TOCAN_F "12 23 48 4 re 52 25 16 55 re f"
#define DOBLA_F "12 23 56 4 re 52 23 16 57 re f"
#define TOCAN "3 25 m 15 25 l 15 25 m 15 80 l S Q"
#define DOBLA "3 25 m 15 25 l 15 80 l S Q"
#define PLUMA "q " ANCHO "4 w "
#define L "5 20 m 20 20 l 20 80 l 12.5 80 l 12.5 50 l 5 50 l "
#define PUNTA "-13 48 m -3 50 l -13 52 l S Q"
/* patrones de más de 16 longitudes */
#define RESTO "3 4 5 6 7 8 9 10 11 12 13 14 15 16 17] 0 d "

/* Un marco en un formulario, que se pinta en una textura con más muestras que la página: la CTM lo deforma una décima de
 * píxel de la página, que no se ve, y lleva el grosor de siempre (el de la escala media). */
#define FORMULARIO "/Type /XObject /Subtype /Form /BBox [0 0 60 40] /Group << /S /Transparency >> /Resources << >>"

static const par_objeto objetos[] = {
    {"/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 2 /BBox [0 0 20 20] /XStep 20 /YStep 20"
     " /Matrix [1.4 1 -.5 .7 0 0] /Resources << >>", CELDA},
    {FORMULARIO, "1.2 w 10 10 40 20 re S"},
    {FORMULARIO, "1.02 0 0 .98 0 0 cm 1.2 w 9.8039215686 10.2040816327 39.2156862745 20.4081632653 re S"},
};

enum { N_OBJETOS = sizeof(objetos) / sizeof(objetos[0]) };

/* Las tolerancias son las de los bordes que no caen en píxeles enteros. */
static const par pares[] = {
    {"línea vertical", "46 10 8 80 re f", "q " ANCHO "2 w 12.5 10 m 12.5 90 l S Q", 200, 0},
    {"línea horizontal", "20 49 60 2 re f", "q " ANCHO "2 w 5 50 m 20 50 l S Q", 200, 0},
    {"inclinada, remate cuadrado", "q 1 .5 -.2 .8 20 5 cm 5 25 60 10 re f Q",
     "q 1 .5 -.2 .8 20 5 cm 10 w 2 J 10 30 m 60 30 l S Q", 200, 1},
    {"caja", MARCO_F, MARCO_S, 200, 0},
    {"cajas en lote", DOS_F "6 59 38 32 re 14 61 22 28 re f*", DOS_S "q " ANCHO "2 w 2.5 60 7.5 30 re S Q", 200, 0},
    {"alfa", "/A gs " MARCO_F, "/A gs " MARCO_S, 200, 1},
    {"recorte", "q 0 0 50 100 re W n " MARCO_F "Q", "q 0 0 50 100 re W n " MARCO_S "Q", 200, 0},
    {"inglete", "20 20 m 60 20 l 60 80 l 56 80 l 56 21 l 20 21 l f",
     "q " ANCHO "1 w 5 20.5 m 14.5 20.5 l 14.5 80 l S Q", 200, 0},
    {"bisel", "20 20 m 58 20 l 60 20.5 l 60 80 l 56 80 l 56 21 l 20 21 l f",
     "q " ANCHO "1 w 2 j 5 20.5 m 14.5 20.5 l 14.5 80 l S Q", 200, 1},
    {"punto", "q 40 0 0 10 50 50 cm " CIRCULO "f Q", "q " ANCHO "20 w 1 J 12.5 50 m 12.5 50 l S Q", 200, 18},
    {"remate y unión redondos",
     "q 20 0 0 5 20 20 cm " CIRCULO "f Q q 20 0 0 5 80 20 cm " CIRCULO "f Q q 20 0 0 5 80 80 cm " CIRCULO "f Q "
     "20 15 60 10 re f 60 20 40 60 re f",
     "q " ANCHO "10 w 1 J 1 j 5 20 m 20 20 l 20 80 l S Q", 200, 12},
    {"guiones", "20 45 20 10 re 60 45 20 10 re f 46 60 8 10 re 46 80 8 10 re f",
     "q " ANCHO "10 w [5 5] 0 d 5 50 m 20 50 l S 2 w [10] 0 d 12.5 60 m 12.5 90 l S Q", 200, 0},
    /* Un guion solo se une consigo mismo: ni con el del subtrayecto siguiente ni con el que empieza donde acaba él (un
     * hueco de longitud 0). El patrón vuelve a empezar en cada subtrayecto y no da la vuelta al cerrarlo (8.4.3.6). */
    {"guiones de dos subtrayectos", TOCAN_F, PLUMA "[400 7] 0 d " TOCAN, 200, 0},
    {"lo mismo, remate redondo", PLUMA "1 J " TOCAN, PLUMA "1 J [400 7] 0 d " TOCAN, 200, 0},
    {"guion que dobla", DOBLA_F, PLUMA "[400 7] 0 d " DOBLA, 200, 0},
    {"hueco de longitud 0 en el vértice", TOCAN_F, PLUMA "[12 0 400 7] 0 d " DOBLA, 200, 0},
    {"lo mismo, remate redondo", PLUMA "1 J " TOCAN, PLUMA "1 J [12 0 400 7] 0 d " DOBLA, 200, 0},
    {"hueco de longitud 0 antes del vértice", DOBLA_F, PLUMA "[6 0 400 7] 0 d " DOBLA, 200, 0},
    {"contorno cerrado, un guion", PLUMA L "5 20 l S Q", PLUMA "[400 7] 0 d " L "h S Q", 200, 0},
    {"patrón largo, dos subtrayectos", TOCAN_F, PLUMA "[400 1 2 " RESTO TOCAN, 200, 0},
    {"patrón largo, guion que dobla", DOBLA_F, PLUMA "[400 1 2 " RESTO DOBLA, 200, 0},
    {"patrón largo, hueco de longitud 0", TOCAN_F, PLUMA "[12 0 400 " RESTO DOBLA, 200, 0},
    {"patrón largo, inglete de un vértice de fuera", PLUMA PUNTA, PLUMA "[400 1 2 " RESTO PUNTA, 200, 0},
    {"formulario, deformación que no se ve", "q 1 0 0 1 20 30 cm /F Do Q", "q 1 0 0 1 20 30 cm /G Do Q", 200, 1},
    {"línea con escalas muy distintas", "0 40 100 8 re f", "q .1 0 0 4 0 0 cm 2 w 0 11 m 1000 11 l S Q", 200, 0},
    {"celda de mosaico inclinada", REJILLA, "/Pattern cs /P scn 0 0 100 100 re f", 800, 45},
};

int main(void) {
    static const char recursos[] = "/ExtGState << /A << /CA .6 /ca .6 >> >> /Pattern << /P 3 0 R >> "
        "/XObject << /F 4 0 R /G 5 0 R >>";
    pares_correr("trazo_deformado", recursos, objetos, N_OBJETOS, pares, sizeof(pares) / sizeof(pares[0]));
    char *a = pares_largo("q 0 g Q ", MARCO_F DOS_F), *b = pares_largo("q 0 g Q ", MARCO_S DOS_S);
    const par largo[] = {{"cajas, contenido por trozos", a, b, 200, 0}};
    pares_correr("trazo_deformado, por trozos", recursos, objetos, N_OBJETOS, largo, 1);
    free(a);
    free(b);
    return fallos != 0;
}
