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

int main(void) {
    static const par_objeto objetos[] = {
        {"/Type /XObject /Subtype /Form /BBox [0 0 100 100]", DIBUJO},
        {"/Type /XObject /Subtype /Form /BBox [0 0 100 100]", HONDO("q ") DIBUJO HONDO("Q ") DESPUES},
        {"/Type /XObject /Subtype /Form /BBox [0 0 100 100]", "q " DIBUJO "Q " DESPUES},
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
#define VECES(s) for (int i = 0; i < n; i++) poner(&t, "%s", s)
        VECES("q ");
        if (k < 2) {
            poner(&t, "0 0 1 rg 1.2 .1 0 .8 2 1 cm ");
            VECES("q ");
            poner(&t, "%s", DIBUJO);
            VECES("Q ");
            poner(&t, "40 5 20 15 re f ");
            VECES("Q ");
        } else {
            poner(&t, "%s", "10 5 m 90 20 l 80 90 l 5 70 l h W n q 50 0 m 99 50 l 50 99 l 0 50 l h W n 0 0 60 60 re f Q 1 0 0 rg 50 50 50 50 re f ");
            VECES("Q ");
        }
        poner(&t, "%s", DESPUES);
        miles[k] = t.b;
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
        /* aquí Q ya no devuelve el estado, pero cada uno cierra su q */
        {"dos millones", "0 .5 0 rg 5 60 30 30 re f", muchos, 40, 255},
    };
    pares_correr("pila_honda", "/XObject << /D 3 0 R /H 4 0 R /U 5 0 R >>", objetos, 3, pares, (int)(sizeof(pares) / sizeof(pares[0])));
    /* Una capa oculta que se cierra con q abiertos dentro, en el límite de la pila: el EMC también los cierra, y los Q que
     * les tocaban devuelven niveles de fuera, donde todo se ve. */
    pares_catalogo = "/OCProperties << /OCGs [3 0 R] /D << /OFF [3 0 R] >> >>";
    static const par_objeto capa[] = {{"/Type /OCG /Name (X)", NULL}};
#define OCULTO "/OC /X BDC q q q 1 0 0 rg 0 0 100 100 re f EMC "
    static const par capas[] = {
        {"capa oculta", "0 .5 0 rg 20 20 50 50 re f", Q8("q q q q q q q ") "q q q q q q " OCULTO "Q Q Q 0 .5 0 rg 20 20 50 50 re f", 200, 0},
    };
    pares_correr("pila_honda, capas", "/Properties << /X 3 0 R >>", capa, 1, capas, 1);
    free(largo[0]);
    free(largo[1]);
    free(muchos);
    for (int k = 0; k < 4; k++) free(miles[k]);
    return fallos != 0;
}
