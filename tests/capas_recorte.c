/* SPDX-License-Identifier: AGPL-3.0-only */
/* Dentro de una capa oculta no se pinta, pero el estado gráfico cambia, recorte incluido (Kripta Studios; ISO 32000-1,
 * 8.11.3.2): cada contenido, contra el mismo sin lo que se oculta. */
#include "pares.h"

#define FONDO "1 0.8 0 rg 0 0 100 100 re f "
#define PINTA "0 0 0.6 rg 0 0 100 100 re f"
#define OCULTA "/OC /No BDC "

int main(void) {
    static const char recursos[] = "/Properties << /No 3 0 R /Si 4 0 R >>";
    static const par_objeto objetos[] = {{"/Type /OCG /Name (no)", NULL}, {"/Type /OCG /Name (si)", NULL}};
    pares_catalogo = "/OCProperties << /OCGs [3 0 R 4 0 R] /D << /OFF [3 0 R] >> >>";
    char *la = pares_largo("1 1 m 2 2 l n ", FONDO "10 20 50 60 re W n " PINTA);
    char *lb = pares_largo("1 1 m 2 2 l n ", FONDO OCULTA "10 20 50 60 re W n 1 0 0 rg 0 0 100 100 re f EMC " PINTA);
    const par pares[] = {
        {"recorte", FONDO "10 20 50 60 re W n " PINTA, FONDO OCULTA "10 20 50 60 re W n 1 0 0 rg 0 0 100 100 re f EMC " PINTA, 100, 0},
        {"recorte sobre otro", FONDO "0 0 80 50 re W n 10 20 50 60 re W n " PINTA, FONDO "0 0 80 50 re W n " OCULTA "10 20 50 60 re W n EMC " PINTA, 100, 0},
        {"con cm", FONDO "2 0 0 2 5 5 cm 5 5 20 30 re W n " PINTA, FONDO OCULTA "2 0 0 2 5 5 cm 5 5 20 30 re W n EMC " PINTA, 100, 0},
        {"par-impar girado", FONDO "50 0 m 100 50 l 50 100 l 0 50 l h 30 30 40 40 re W* n " PINTA,
         FONDO OCULTA "50 0 m 100 50 l 50 100 l 0 50 l h 30 30 40 40 re W* n EMC " PINTA, 100, 0},
        {"dentro de q y Q no sale", FONDO PINTA " 1 0 0 rg 0 0 50 50 re f", FONDO OCULTA "q 10 20 50 60 re W n " PINTA " Q EMC " PINTA " 1 0 0 rg 0 0 50 50 re f", 100, 0},
        {"q por fuera", FONDO "q 10 20 50 60 re W n " PINTA " Q 1 0 0 rg 0 0 30 30 re f",
         FONDO "q " OCULTA "10 20 50 60 re W n EMC " PINTA " Q 1 0 0 rg 0 0 30 30 re f", 100, 0},
        {"capa visible", FONDO "10 20 50 60 re W n " PINTA, FONDO "/OC /Si BDC 10 20 50 60 re W n EMC " PINTA, 100, 0},
        {"tras pintar", FONDO "0 0.5 0 rg 0 0 70 70 re f 10 20 50 60 re W n " PINTA,
         FONDO "0 0.5 0 rg 0 0 70 70 re f " OCULTA "0 0 70 70 re f 10 20 50 60 re W f EMC " PINTA, 100, 0},
        {"contenido largo", la, lb, 100, 0},
    };
    pares_correr("capas_recorte", recursos, objetos, 2, pares, (int)(sizeof(pares) / sizeof(pares[0])));
    free(la);
    free(lb);
    return fallos != 0;
}
