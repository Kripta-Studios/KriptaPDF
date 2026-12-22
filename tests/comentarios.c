/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los comentarios y las cadenas dentro de los diccionarios en línea del contenido (Kripta Studios;
 * ISO 32000-1, 7.2.3 y 7.3.4): un comentario vale por un blanco esté donde esté, y ningún delimitador de dentro de un
 * comentario o de una cadena abre ni cierra nada. Cada par es el mismo dibujo sin y con ellos, en la página y en la celda
 * de un patrón, con el contenido corto (en secuencia) y largo (lectura en paralelo). Sale con 0 si todo va bien. */
#include "pares.h"

#define DIBUJO "9 w 1 0 0 RG 10 50 m 90 50 l S 0 0 1 rg 20 10 30 20 re f "
#define MARCA(dic) "/P " dic " BDC " DIBUJO "EMC 0 .5 0 rg 60 70 20 20 re f"
#define LIMPIO MARCA("<< /MCID 0 >>")
#define CELDA "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 100 100] /XStep 100 /YStep 100 /Resources << >>"
#define LLENA(n) "/Pattern cs /" n " scn 0 0 100 100 re f"

static const char paren[] = MARCA("<< /MCID % (\n 0 >>");
static const char dicc[] = MARCA("<< /MCID %<<\r 0 >>");
static const char cierra[] = MARCA("<< /MCID % >> ] Q )\r\n 0 >>");
static const char cadena[] = MARCA("<< /A (%\\) >> \\\\) /B <25> /C << /D (>>) >> /E [(]) <3e3E>] >>");
static const char hexa[] = MARCA("<< /A << /B <41>>> /C <42>>>");
static const char punto[] = "/P << /A % (\n 1 >> DP " DIBUJO "/P << /A << /B % >>\n 1 >> >> DP 0 .5 0 rg 60 70 20 20 re f";

static const par_objeto objetos[] = {{CELDA, LIMPIO}, {CELDA, paren}, {CELDA, dicc}, {CELDA, cierra}, {CELDA, cadena}};

static const par pares[] = {
    {"paréntesis en un comentario", LIMPIO, paren, 200, 0},
    {"<< en un comentario", LIMPIO, dicc, 200, 0},
    {">> en un comentario", LIMPIO, cierra, 200, 0},
    {"cadenas con delimitadores", LIMPIO, cadena, 200, 0},
    {"cadena hexadecimal junto al cierre", LIMPIO, hexa, 200, 0},
    {"DP", LIMPIO, punto, 200, 0},
    {"celda, paréntesis en un comentario", LLENA("P0"), LLENA("P1"), 200, 0},
    {"celda, << en un comentario", LLENA("P0"), LLENA("P2"), 200, 0},
    {"celda, >> en un comentario", LLENA("P0"), LLENA("P3"), 200, 0},
    {"celda, cadenas con delimitadores", LLENA("P0"), LLENA("P4"), 200, 0},
};
enum { N = sizeof(pares) / sizeof(pares[0]) };

int main(void) {
    int fallos = pares_correr("comentarios", "/Pattern << /P0 3 0 R /P1 4 0 R /P2 5 0 R /P3 6 0 R /P4 7 0 R >>", objetos,
                              sizeof(objetos) / sizeof(objetos[0]), pares, N);
    char *a = pares_largo("0 0 1 rg 5 5 9 9 re f [3 1] 0 d [] 0 d\n", LIMPIO);
    char *b = pares_largo("0 0 1 rg 5 5 9 9 re f [3 % ] (\n 1] 0 d [] 0 d\n", paren);
    const par grande = {"contenido largo", a, b, 200, 0};
    fallos += pares_correr("comentarios (largo)", "", NULL, 0, &grande, 1);
    free(a);
    free(b);
    return fallos != 0;
}
