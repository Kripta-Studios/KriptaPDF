/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los q anidados sin tope (Kripta Studios; ISO 32000-1, 8.4.2): lo que se dibuja dentro de cientos de q da lo
 * mismo que fuera, también si dentro hay más q y Q con otro color, otra matriz y otro recorte, y al salir de todos vuelve el
 * estado de antes. En la página, en un formulario que hereda el color y en un contenido de varios MiB, que se lee en
 * paralelo. Y millones de q que nadie cierra no cuestan memoria. Con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include "pares.h"

#define Q8(x) x x x x x x x x
#define HONDO(x) Q8(Q8(x)) Q8(Q8(x)) Q8(Q8(x)) /* 192 */
/* Con dos niveles más dentro: un recorte girado y una caja; al volver, el color y la matriz de fuera. */
#define DIBUJO "0 .5 0 rg 1 0 0 RG 5 w q .8 .3 -.3 .8 20 5 cm 10 10 60 60 re W n 0 0 1 rg q 20 0 0 rg 0 0 30 30 re W* n" \
               " 1 0 0 rg 0 0 90 90 re f Q 30 30 50 50 re f Q 5 60 30 30 re B q 0 g 70 5 20 10 re f Q 70 20 20 10 re f "
#define ANTES "1 0 1 rg .9 0 0 .9 3 3 cm "
#define DESPUES "75 80 20 15 re f"

static void veces(texto *t, const char *s, int n) {
    for (int i = 0; i < n; i++) poner(t, "%s", s);
}

/* s, con cada @ cambiada por mil cien q, que pasan de la pila de la página, cada # por sus Q y cada ~ por mil cien q que guardan un
 * estado distinto cada uno, y pasan también de los que caben aparte. */
static char *hondo(const char *s) {
    texto t = {0};
    for (; *s; s++) {
        const char c[2] = {*s, 0};
        if (*s == '@') veces(&t, "q ", 1100);
        else if (*s == '#') veces(&t, "Q ", 1100);
        else if (*s == '~') for (int i = 0; i < 1100; i++) poner(&t, "q %d w ", i + 1);
        else poner(&t, "%s", c);
    }
    return t.b;
}

int main(void) {
    static const par_objeto objetos[] = {
        {"/Type /XObject /Subtype /Form /BBox [0 0 100 100]", DIBUJO},
        {"/Type /XObject /Subtype /Form /BBox [0 0 100 100]", HONDO("q ") DIBUJO HONDO("Q ") DESPUES},
        {"/Type /XObject /Subtype /Form /BBox [0 0 100 100]", "q " DIBUJO "Q " DESPUES},
        {"/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 5 5] /XStep 5 /YStep 5 /Resources << >>", "1 0 0 rg 0 0 3 3 re f"},
    };
    char *largo[2] = {pares_largo("0 0 0 0 re f 0 0 m n ", ANTES "q " DIBUJO "Q " DESPUES),
                      pares_largo("0 0 0 0 re f 0 0 m n ", ANTES HONDO("q ") DIBUJO HONDO("Q ") DESPUES)};
    /* Cinco mil q seguidos comparten su estado: al volver está el de fuera, también si a media escalera cambia algo, y con recortes
     * que no alteran nada más, que cada Q quite solo el suyo. */
    char *miles[4];
    for (int k = 0; k < 4; k++) {
        texto t = {0};
        const int n = k & 1 ? 5000 : 1;
        poner(&t, "%s", k < 2 ? ANTES : "0 .5 0 rg ");
        veces(&t, "q ", n);
        if (k < 2) {
            poner(&t, "0 0 1 rg 1.2 .1 0 .8 2 1 cm ");
            veces(&t, "q ", n);
            poner(&t, "%s", DIBUJO);
            veces(&t, "Q ", n);
            poner(&t, "40 5 20 15 re f ");
            veces(&t, "Q ", n);
        } else {
            poner(&t, "%s", "10 5 m 90 20 l 80 90 l 5 70 l h W n q 50 0 m 99 50 l 50 99 l 0 50 l h W n 0 0 60 60 re f Q 1 0 0 rg 50 50 50 50 re f ");
            veces(&t, "Q ", n);
        }
        poner(&t, "%s", DESPUES);
        miles[k] = t.b;
    }
#define ROMBO "50 -20 m 120 50 l 50 120 l -20 50 l h W n "
#define OTRO "10 5 m 90 20 l 80 90 l 5 70 l h W n "
#define TODO "50 -900 m 950 50 l 50 950 l -850 50 l h W n " /* no corta nada */
#define FIN "1 0 0 rg 0 0 20 20 re f"
    /* Con un recorte propio en los q de más, que es de uno solo de los que comparten estado, y con uno que no corta nada. */
    char *recortes[2] = {hondo("0 .5 0 rg q " ROMBO "q " OTRO "0 0 60 60 re f Q 50 50 50 50 re f Q " FIN),
                         hondo("0 .5 0 rg @ " ROMBO "@ " OTRO "q q 0 0 60 60 re f Q Q # 50 50 50 50 re f # " FIN)};
    char *nada[2] = {hondo("0 .5 0 rg q " TODO "q " ROMBO "0 0 60 60 re f Q 50 50 50 50 re f Q " FIN),
                     hondo("0 .5 0 rg @ " TODO "@ " ROMBO "0 0 60 60 re f # 50 50 50 50 re f # " FIN)};
    /* Más estados distintos de los que se guardan: los Q de los que sobran no los devuelven, pero cada uno cierra su q. */
    char *distintos = hondo("0 .5 0 rg ~ ~ 1 0 0 rg # # 5 60 30 30 re f");
    /* Entre dos q seguidos no cambia nada; con una sola orden en medio, sea la que sea, el segundo guarda otro estado. */
#define MARCA "20 30 40 25 re f 10 70 m 60 80 l S "
    static const char *const ORDENES[] = {"0 .5 0 rg ", ".7 g ", "0 0 1 RG ", "9 w ", "1 J 12 w ", "[7 5] 0 d ", "1 0 0 1 15 9 cm ", "/T gs ",
                                          "/Pattern cs /M scn ", "30 0 60 90 re W n ", ROMBO, "q 3 w Q 0 1 1 0 k "};
    enum { N_ORDENES = sizeof(ORDENES) / sizeof(ORDENES[0]) };
    texto sueltos[2] = {{0}, {0}};
    for (int k = 0; k < 2; k++) {
        poner(&sueltos[k], "0 0 0 rg 4 w ");
        if (k) veces(&sueltos[k], "q ", 1100);
        for (int i = 0; i < N_ORDENES; i++) {
            poner(&sueltos[k], "q .3 0 0 .3 %d %d cm q q %sq 1 g 5 w 0 0 9 9 re f Q " MARCA "Q 0 -30 100 20 re f Q Q ", i % 4 * 25, i / 4 * 33, ORDENES[i]);
        }
        if (k) veces(&sueltos[k], "Q ", 1100);
    }
    char *muchos = pares_largo("q q q q q q q q q q ", DIBUJO);
    const par pares[] = {
        {"en la página", ANTES "q " DIBUJO "Q " DESPUES, ANTES HONDO("q ") DIBUJO HONDO("Q ") DESPUES, 200, 0},
        {"sin cerrar", ANTES DIBUJO, ANTES HONDO("q ") DIBUJO, 200, 0},
        {"un formulario dentro", ANTES "q /D Do Q " DESPUES, ANTES HONDO("q ") "/D Do " HONDO("Q ") DESPUES, 200, 0},
        {"dentro de un formulario", ANTES "/U Do", ANTES "/H Do", 200, 0},
        {"en paralelo", largo[0], largo[1], 200, 0},
        {"cinco mil", miles[0], miles[1], 200, 0},
        {"cinco mil y recortes", miles[2], miles[3], 200, 0},
        {"recorte propio", recortes[0], recortes[1], 200, 1},
        {"recorte que no corta", nada[0], nada[1], 200, 0},
        {"todos distintos", "0 .5 0 rg 5 60 30 30 re f", distintos, 200, 0},
        {"una orden entre dos q", sueltos[0].b, sueltos[1].b, 300, 0},
        {"dos millones", "0 .5 0 rg 5 60 30 30 re f", muchos, 40, 255},
    };
    pares_correr("pila_honda", "/XObject << /D 3 0 R /H 4 0 R /U 5 0 R >> /ExtGState << /T << /ca .4 /CA .6 /LW 8 >> >> /Pattern << /M 6 0 R >>", objetos, 4, pares, (int)(sizeof(pares) / sizeof(pares[0])));
    /* Una capa oculta que se cierra con q abiertos dentro, en el límite de la pila: el EMC también los cierra, y los Q que
     * les tocaban devuelven niveles de fuera, donde todo se ve. */
    pares_catalogo = "/OCProperties << /OCGs [3 0 R] /D << /OFF [3 0 R] >> >>";
    static const par_objeto capa[] = {{"/Type /OCG /Name (X)", NULL}};
#define OCULTO "/OC /X BDC q q q 1 0 0 rg 0 0 100 100 re f EMC "
    /* Y con más q dentro de los que caben: después de su EMC, los q y los Q de fuera van a la pila, con sus recortes. */
#define CERRADA "/OC /X BDC @ EMC "
#define MENUDO "50 30 m 70 50 l 50 70 l 30 50 l h W n 1 0 0 rg 0 0 100 100 re f "
    char *tras[3] = {hondo(ROMBO "q " CERRADA OTRO "q /OC /X BDC EMC q q " MENUDO "Q 0 .5 0 rg 0 0 100 100 re f"),
                     hondo("1 0 0 rg q " CERRADA "0 .5 0 rg q 0 0 1 rg /OC /X BDC EMC Q 20 20 50 50 re f"),
                     hondo("0 .5 0 rg q " CERRADA ROMBO "q " OTRO "0 0 60 60 re f Q 50 50 50 50 re f")};
    const par capas[] = {
        {"capa oculta", "0 .5 0 rg 20 20 50 50 re f", Q8("q q q q q q q ") "q q q q q q " OCULTO "Q Q Q 0 .5 0 rg 20 20 50 50 re f", 200, 0},
        {"tras la capa, recorte", ROMBO "q " OTRO "q q q " MENUDO "Q 0 .5 0 rg 0 0 100 100 re f", tras[0], 200, 0},
        {"tras la capa, color", "0 .5 0 rg 20 20 50 50 re f", tras[1], 200, 0},
        {"tras la capa, borde", "0 .5 0 rg " ROMBO "q " OTRO "0 0 60 60 re f Q 50 50 50 50 re f", tras[2], 200, 0},
    };
    pares_correr("pila_honda, capas", "/Properties << /X 3 0 R >>", capa, 1, capas, (int)(sizeof(capas) / sizeof(capas[0])));
    free(largo[0]);
    free(largo[1]);
    free(muchos);
    for (int k = 0; k < 2; k++) free(sueltos[k].b);
    for (int k = 0; k < 4; k++) free(miles[k]);
    for (int k = 0; k < 2; k++) free(recortes[k]), free(nada[k]);
    free(distintos);
    for (int k = 0; k < 3; k++) free(tras[k]);
    return fallos != 0;
}
