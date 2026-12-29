/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un mosaico relleno en parte con otro enseña el trozo del de dentro que cae en esa parte, y no su color medio: el espacio
 * del de dentro es el de la celda que lo usa (ISO 32000-1, 8.7.3.1). Se ve en celdas menores que el píxel, donde cada píxel
 * es la media de la celda. Los colores esperados salen de hacer la cuenta a mano. */
#include "prueba.h"

enum { LADO = 60, DESDE = 4 };
#define CELDA "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1"

typedef struct caso {
    const char *que;
    const char *fuera;       /* la celda de fuera, de 1 x 1; /H es el de dentro */
    const char *caja_fuera;
    const char *dentro;      /* la de dentro, de 1 x 1 en su espacio */
    const char *caja, *matriz;
    double r, g, b;
} caso;

/* La de dentro: roja a la izquierda y azul a la derecha. */
#define FRANJAS "1 0 0 rg 0 0 .5 1 re f 0 0 1 rg .5 0 .5 1 re f"
#define UNA "[0 0 1 1]"
#define IGUAL "[1 0 0 1 0 0]"
#define H "/Pattern cs /H scn "

static const caso casos[] = {
    {"mitad izquierda", H "0 0 .5 1 re f", UNA, FRANJAS, UNA, IGUAL, 1.0, 0.5, 0.5},
    {"mitad derecha", H ".5 0 .5 1 re f", UNA, FRANJAS, UNA, IGUAL, 0.5, 0.5, 1.0},
    {"mitad de abajo, que reparte por igual", H "0 0 1 .5 re f", UNA, FRANJAS, UNA, IGUAL, 0.75, 0.5, 0.75},
    {"de dentro, corrido un cuarto", H "0 0 .5 1 re f", UNA, FRANJAS, UNA, "[1 0 0 1 .25 0]", 0.75, 0.5, 0.75},
    {"de dentro, girado", H "0 0 .5 1 re f", UNA, FRANJAS, UNA, "[0 1 -1 0 0 0]", 0.75, 0.5, 0.75},
    {"de dentro, girado y abajo", H "0 0 1 .5 re f", UNA, FRANJAS, UNA, "[0 1 -1 0 0 0]", 1.0, 0.5, 0.5},
    /* de 0 a 0,75 caben una vuelta y media de las de medio paso: tres cuartos de rojo sobre el triple de ancho */
    {"vuelta y media", H "0 0 .75 1 re f", UNA, FRANJAS, UNA, "[.5 0 0 1 0 0]", 0.75, 0.25, 0.5},
    {"sobre otro color", "0 1 0 rg 0 0 1 1 re f " H "0 0 .5 1 re f", UNA, FRANJAS, UNA, IGUAL, 0.5, 0.5, 0.0},
    {"debajo de otro color", H "0 0 1 1 re f 0 1 0 rg .5 0 .5 1 re f", UNA, FRANJAS, UNA, IGUAL, 0.5, 0.5, 0.0},
    {"triángulo", H "0 0 m .5 0 l 0 1 l h f", UNA, FRANJAS, UNA, IGUAL, 1.0, 0.75, 0.75},
    {"triángulo sobre color", "0 1 0 rg 0 0 1 1 re f " H ".5 0 m 1 0 l 1 1 l h f", UNA, FRANJAS, UNA, IGUAL, 0.0, 0.75, 0.25},
    /* el fondo de la celda partida es el de dentro: todo menos el triángulo de la esquina roja */
    {"todo menos un triángulo", H "0 0 1 1 re f 0 1 0 rg 0 0 m .5 0 l 0 1 l h f", UNA, FRANJAS, UNA, IGUAL, 0.25, 0.25, 0.5},
    /* con huecos y algo debajo no hay partición por áreas: va por puntos */
    {"con huecos, sobre un color", "0 1 0 rg 0 0 1 1 re f " H "0 0 1 1 re f", UNA, "1 0 0 rg 0 0 .5 .5 re f", UNA, IGUAL, 0.25, 0.75, 0.0},
    {"con huecos, media celda", "0 1 0 rg 0 0 1 1 re f " H "0 0 .5 1 re f", UNA, "1 0 0 rg 0 0 .5 1 re f", UNA, IGUAL, 0.5, 0.5, 0.0},
    /* la /BBox recorta lo que la celda pinta fuera de ella: por ahí se ve lo de debajo */
    {"fondo tras uno de /BBox corta", "0 1 0 rg 0 0 1 1 re f " H "0 0 1 1 re f", UNA, FRANJAS, "[0 0 .5 1]", IGUAL, 0.5, 0.5, 0.0},
    {"y de /BBox baja", "0 1 0 rg 0 0 1 1 re f " H "0 0 1 1 re f", UNA, FRANJAS, "[0 0 1 .5]", IGUAL, 0.25, 0.5, 0.25},
    {"el trazo de una línea", "0 1 0 rg 0 0 1 1 re f " H "0 0 .5 1 re f 0 0 0 RG .5 w .25 0 m .25 1 l S", UNA, FRANJAS, UNA, IGUAL, 0.0, 0.5, 0.0},
    /* celdas que se pisan: cada una pinta 1,5 de ancho y la siguiente la tapa: se ve [0, 1) de cada una */
    {"celdas que se pisan", H "0 0 1.5 1 re f", "[0 0 1.5 1]", FRANJAS " 0 1 0 rg 1 0 .5 1 re f", "[0 0 2 1]", IGUAL, 0.5, 0.0, 0.5},
};
enum { CASOS = sizeof(casos) / sizeof(casos[0]) };

int main(void) {
    static const double escala[] = {0.04, 0.11, 0.25}; /* lado de la celda en puntos: un píxel cada uno */
    enum { ESCALAS = sizeof(escala) / sizeof(escala[0]), PAGINAS = CASOS * ESCALAS };
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, DESDE);
    for (int i = 0; i < PAGINAS; i++) {
        const caso *c = &casos[i / ESCALAS];
        const double e = escala[i % ESCALAS];
        const int yo = 3 + DESDE * i;
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /Pattern << /P %d 0 R >> >> >>",
                   LADO, LADO, yo + 1, yo + 2);
        pdf_contenido(&p, "/Pattern cs /P scn 0 0 60 60 re f");
        pdf_flujo(&p, c->fuera, strlen(c->fuera), CELDA " /BBox %s /XStep 1 /YStep 1 /Matrix [%g 0 0 %g 0 0]"
                  " /Resources << /Pattern << /H %d 0 R >> >>", c->caja_fuera, e, e, yo + 3);
        pdf_flujo(&p, c->dentro, strlen(c->dentro), CELDA " /BBox %s /XStep %d /YStep 1 /Matrix %s /Resources << >>", c->caja,
                  c->caja[5] == '2' ? 2 : 1, c->matriz);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    static uint8_t px[LADO * LADO * 4];
    for (int i = 0; i < PAGINAS; i++) {
        const caso *c = &casos[i / ESCALAS];
        const double espero[3] = {255.0 * c->r, 255.0 * c->g, 255.0 * c->b};
        dibujar_igual(d, i, LADO, px);
        for (int k = 0; k < 3; k++) {
            double s = 0.0;
            for (int j = 0; j < LADO * LADO; j++) s += px[j * 4 + k];
            s /= LADO * LADO;
            COMPROBAR(s > espero[k] - 2.0 && s < espero[k] + 2.0, "%s, celda de %g: canal %d, %.1f y no %.1f", c->que,
                      escala[i % ESCALAS], k, s, espero[k]);
        }
    }
    bp_close(d);
    pdf_liberar(&p);
    return resultado("patron_vista");
}
