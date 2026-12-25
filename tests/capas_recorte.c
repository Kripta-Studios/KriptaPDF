/* SPDX-License-Identifier: AGPL-3.0-only */
/* Dentro de una capa oculta no se pinta, pero el estado gráfico cambia, recorte incluido (Kripta Studios; ISO 32000-1,
 * 8.11.3.2): cada contenido, contra el mismo sin lo que se oculta. */
#include "pares.h"

#define FONDO "1 0.8 0 rg 0 0 100 100 re f "
#define PINTA "0 0 0.6 rg 0 0 100 100 re f"
#define OCULTA "/OC /No BDC "
/* rectas paralelas que se tocan: se guardan y se pintan juntas (kripta_trazos_lote.inc) */
#define RECTAS "1 0 0 RG 3.2 w " \
    "10 12 m 90 20 l S 10 15 m 90 23 l S 10 18 m 90 26 l S 10 21 m 90 29 l S 10 24 m 90 32 l S 10 27 m 90 35 l S 10 30 m 90 38 l S 10 33 m 90 41 l S 10 36 m 90 44 l S 10 39 m 90 47 l S " \
    "10 42 m 90 50 l S 10 45 m 90 53 l S 10 48 m 90 56 l S 10 51 m 90 59 l S 10 54 m 90 62 l S 10 57 m 90 65 l S 10 60 m 90 68 l S 10 63 m 90 71 l S 10 66 m 90 74 l S 10 69 m 90 77 l S "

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
        {"rectas a tope", FONDO "10 20 50 60 re W n 0 0 1 RG 3 w 5 70 m 95 60 l S", FONDO OCULTA "10 20 50 60 re W n " RECTAS "EMC 0 0 1 RG 3 w 5 70 m 95 60 l S", 100, 0},
        {"rectas a tope, sin recorte dentro", FONDO "0 0 1 RG 3 w 5 90 m 95 80 l S",
         FONDO OCULTA RECTAS "EMC 0 0 1 RG 3 w 5 90 m 95 80 l S", 100, 0},
        {"rectas a tope, en otro recorte", FONDO "50 0 m 100 50 l 50 100 l 0 50 l h W n 10 20 50 60 re W n 0 0 1 RG 3 w 5 70 m 95 60 l S",
         FONDO "50 0 m 100 50 l 50 100 l 0 50 l h W n " OCULTA "10 20 50 60 re W n " RECTAS "EMC 0 0 1 RG 3 w 5 70 m 95 60 l S", 100, 0},
        {"contenido largo", la, lb, 100, 0},
    };
    pares_correr("capas_recorte", recursos, objetos, 2, pares, (int)(sizeof(pares) / sizeof(pares[0])));
    free(la);
    free(lb);
    return fallos != 0;
}
