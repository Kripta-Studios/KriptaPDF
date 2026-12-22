/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de /D y /Font de ExtGState (Kripta Studios; ISO 32000-1, tabla 58): `gs` con ellos es lo mismo que `d` y `Tf`,
 * en la página, en un formulario, en la celda de un patrón, entre trazos que van por lotes y con el contenido largo que se
 * lee en paralelo; q/Q los guardan, y un Tf posterior con la fuente de antes la vuelve a poner. Sale con 0 si todo va bien. */
#include "pares.h"

#define ESTADOS                                                                                                   \
    "/ExtGState << /D1 << /D [[9 4] 2] >> /D0 << /D [[] 0] >> /DM << /D [3] /LW 9 >> "     \
    "/F1 << /Font [5 0 R 18] >> /F3 << /Font [6 0 R 20] >> /FM << /Font [5 0 R] >> >> "
#define FUENTES "/Font << /F 5 0 R /G 7 0 R /T 6 0 R >> "
#define FORMA "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << " ESTADOS FUENTES ">>"
#define CELDA                                                                                               \
    "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 100 100] /XStep 100 /YStep 100 " \
    "/Resources << " ESTADOS FUENTES ">>"
#define TRAZO "4 w 1 0 0 RG 10 50 m 90 60 l S 10 20 30 20 re S "
#define TEXTO "5 40 Td (Hola mundo) Tj "
#define LLENA(n) "/Pattern cs /" n " scn 0 0 100 100 re f"
#define VARIOS "0 0 1 RG 1 w 5 90 m 95 91 l S 5 85 m 95 84 l S 5 80 m 95 81 l S "

static const par_objeto objetos[] = {
    {FORMA, "[9 4] 2 d " TRAZO "BT /F 18 Tf " TEXTO "ET"},
    {FORMA, "/D1 gs " TRAZO "BT /F1 gs " TEXTO "ET"},
    {"/Type /Font /Subtype /Type1 /BaseFont /Helvetica", NULL},
    {"/Type /Font /Subtype /Type3 /FontBBox [0 0 1000 1000] /FontMatrix [.001 0 0 .001 0 0] /FirstChar 65 /LastChar 65 "
     "/Widths [1000] /Encoding << /Differences [65 /c] >> /CharProcs << /c 8 0 R >> /Resources << >>", NULL},
    {"/Type /Font /Subtype /Type1 /BaseFont /Times-Bold", NULL},
    {"", "1000 0 d0 100 100 700 500 re f"},
    {CELDA, "[9 4] 2 d " TRAZO},
    {CELDA, "/D1 gs " TRAZO},
};

static const par pares[] = {
    {"/D", "[9 4] 2 d " TRAZO, "/D1 gs " TRAZO, 200, 0},
    {"/D vacío quita los guiones", TRAZO, "[9 4] 2 d /D0 gs " TRAZO, 200, 0},
    {"/D mal formado no cambia nada", "[9 4] 2 d 9 w 10 50 m 90 60 l S", "[9 4] 2 d /DM gs 10 50 m 90 60 l S", 200, 0},
    {"/D entre trazos en lote", VARIOS "[9 4] 2 d " VARIOS TRAZO "[] 0 d " VARIOS,
     VARIOS "/D1 gs " VARIOS TRAZO "/D0 gs " VARIOS, 200, 0},
    {"/D con q y Q", "[9 4] 2 d " TRAZO "[] 0 d " VARIOS, "q /D1 gs " TRAZO "Q " VARIOS, 200, 0},
    {"/Font", "BT /F 18 Tf " TEXTO "ET", "BT /F1 gs " TEXTO "ET", 200, 0},
    {"/Font, Type3", "BT /T 20 Tf 5 40 Td (AAA) Tj ET", "BT /F3 gs 5 40 Td (AAA) Tj ET", 200, 0},
    {"/Font mal formado no cambia nada", "BT /G 18 Tf " TEXTO "ET", "BT /G 18 Tf /FM gs " TEXTO "ET", 200, 0},
    {"/Font y vuelta a la de antes", "BT /F 18 Tf 5 10 Td (Uno) Tj /G 18 Tf 0 30 Td (Dos) Tj ET",
     "/G 9 Tf BT /F1 gs 5 10 Td (Uno) Tj ET BT /G 18 Tf 5 40 Td (Dos) Tj ET", 200, 0},
    {"/Font con q y Q", "BT /F 18 Tf 5 10 Td (Uno) Tj /G 18 Tf 0 30 Td (Dos) Tj ET",
     "/G 18 Tf q /F1 gs BT 5 10 Td (Uno) Tj ET Q BT 5 40 Td (Dos) Tj ET", 200, 0},
    {"formulario", "/X0 Do", "/X1 Do", 200, 0},
    {"celda de patrón", LLENA("P0"), LLENA("P1"), 200, 0},
};

int main(void) {
    int fallos = pares_correr("extgstate",
                              ESTADOS FUENTES "/XObject << /X0 3 0 R /X1 4 0 R >> /Pattern << /P0 9 0 R /P1 10 0 R >>",
                              objetos, sizeof(objetos) / sizeof(objetos[0]), pares, sizeof(pares) / sizeof(pares[0]));
    const char *fin_a = "[9 4] 2 d " TRAZO "/G 18 Tf BT 5 70 Td (Uno) Tj ET /F 18 Tf BT 5 10 Td (Dos) Tj ET "
                        "BT /G 18 Tf 5 40 Td (Tres) Tj ET";
    const char *fin_b = "/D1 gs " TRAZO "/G 18 Tf BT 5 70 Td (Uno) Tj ET /F1 gs BT 5 10 Td (Dos) Tj ET "
                        "BT /G 18 Tf 5 40 Td (Tres) Tj ET";
    char *a = pares_largo("0 0 1 rg 5 5 9 9 re f 0 g\n", fin_a), *b = pares_largo("0 0 1 rg 5 5 9 9 re f 0 g\n", fin_b);
    const par grande = {"contenido largo", a, b, 200, 0};
    fallos += pares_correr("extgstate (largo)", ESTADOS FUENTES, objetos, sizeof(objetos) / sizeof(objetos[0]), &grande, 1);
    free(a);
    free(b);
    return fallos != 0;
}
