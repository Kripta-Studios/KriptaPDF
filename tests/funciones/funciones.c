/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de funciones de color con datos que se salen de lo previsto (Kripta Studios; ISO 32000-1, 7.10). Cada página de
 * 64 x 64 es un sombreado que sale de un solo color:
 *  - tipo 4 con idiv y mod de -2^63 entre -1, que no cabe en 64 bits: ni para el proceso ni cambia con los hilos. Con las
 *    constantes escritas (se pliegan al compilar) y con el dividendo calculado en cada punto.
 *  - tipo 2 con más salidas en /C0 y /C1 que pares en /Range: el /Range no vale y no se lee fuera de él (lo ve ASan).
 *  - un degradado en un DeviceN de 9 tintas, con una función de 9 salidas y con 9 funciones de una: caben hasta 32.
 *  - una función de nueve entradas en un sombreado axial, sola o por componente, y en uno de tipo 1: no vale y no pinta.
 * Y una bomba: funciones del tipo 3 que repiten la siguiente ocho veces, con una hoja de tipo 2 o PostScript. Con diez niveles
 * serían mil millones de copias: se pinta, porque cada una se lee una vez. Con más de 16 niveles, o en un ciclo, no vale. Una
 * de 70.000 tramos, sí.
 * Cada página, igual con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 64 };

typedef struct pagina {
    const char *sombreado; /* su diccionario; si es de tipo 1, sin /Function */
    const char *programa;  /* de la función tipo 4 de la página, o NULL */
    uint8_t rgb[3];
} pagina;

#define RGB "/ColorSpace /DeviceRGB "
#define T4 RGB "/ShadingType 1 /Domain [0 64 0 64]"
#define EJE "/ShadingType 2 /Coords [0 0 64 0] /Extend [true true] "
#define NUEVE(x) x x x x x x x x x
/* Pinta de rojo lo que valga la novena tinta; n, el objeto de su función. */
#define TINTAS(n) "/ColorSpace [/DeviceN [/A /B /C /D /E /F /G /H /I] /DeviceRGB " n " 0 R] "
#define NOVENA "{ 9 1 roll pop pop pop pop pop pop pop pop 0 0 }"
#define NEGRO9 "{ " NUEVE("pop ") "0 0 0 }" /* de nueve entradas */

/* El cociente da la vuelta y queda en -2^63 (negativo); el resto es 0. */
static const pagina paginas[] = {
    {T4, "{ pop pop -9223372036854775808 -1 idiv 0 lt { 1 } { 0 } ifelse 0 0 }", {255, 0, 0}},
    {T4, "{ pop pop 0 -9223372036854775808 -1 mod 0 eq { 1 } { 0 } ifelse 0 }", {0, 255, 0}},
    {T4, "{ pop 0 mul 9223372036854775808 sub -1 idiv 0 lt { 1 } { 0 } ifelse 0 0 }", {255, 0, 0}},
    {T4, "{ pop 0 mul 9223372036854775808 sub -1 mod 0 eq { 0 1 } { 0 0 } ifelse 0 }", {0, 255, 0}},
    {RGB EJE "/Function << /FunctionType 2 /Domain [0 1] /N 1"
     " /C0 [0 0.6 1] /C1 [0 0.6 1] /Range [0 1] >>", NULL, {0, 153, 255}},
    {TINTAS("26") EJE "/Function << /FunctionType 2 /Domain [0 1] /N 1 /C0 [0 0 0 0 0 0 0 0 0.6]"
     " /C1 [0 0 0 0 0 0 0 0 0.6] >>", NOVENA, {153, 0, 0}},
    {TINTAS("30") EJE "/Function [" NUEVE("<< /FunctionType 2 /Domain [0 1] /N 1 /C0 [0.6] /C1 [0.6] >> ") "]",
     NOVENA, {153, 0, 0}},
    {RGB EJE "/Function 34 0 R", NEGRO9, {255, 255, 255}},
    {RGB EJE "/Function [38 0 R 38 0 R 38 0 R]", NEGRO9, {255, 255, 255}},
    {T4 "/Function 42 0 R", NEGRO9, {255, 255, 255}},
};
enum { NPAG = sizeof(paginas) / sizeof(paginas[0]) };

/* Por página i: 3 + 4i la página, 4 + 4i el contenido, 5 + 4i el sombreado y 6 + 4i la función (vacía si no hay). */
static pdf pdf_de_prueba(void) {
    pdf p = {0};
    pdf_arbol(&p, NPAG, 3, 4);
    for (int i = 0; i < NPAG; i++) {
        const pagina *g = &paginas[i];
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 64 64] /Contents %d 0 R"
                       " /Resources << /Shading << /S %d 0 R >> >> >>", 4 + 4 * i, 5 + 4 * i);
        pdf_contenido(&p, "/S sh");
        const bool tipo1 = strstr(g->sombreado, "/ShadingType 1") && !strstr(g->sombreado, "/Function ");
        if (tipo1) pdf_objeto(&p, "<< %s /Function %d 0 R >>", g->sombreado, 6 + 4 * i);
        else pdf_objeto(&p, "<< %s >>", g->sombreado);
        const char *c = g->programa ? g->programa : "";
        pdf_flujo(&p, c, strlen(c), "/FunctionType 4 /Domain [%s] /Range [0 1 0 1 0 1]",
                  tipo1 ? "0 64 0 64" : NUEVE("0 1 "));
    }
    pdf_acabar(&p);
    return p;
}

static void bomba(void) {
    enum { TRAMOS = 70000, CASOS = 6 };
    static const int niveles[CASOS] = {5, 10, 10, 16, 17, 3};
    static const char hoja[] = "<< /FunctionType 2 /Domain [0 1] /N 1 /C0 [0 0 1] /C1 [0 0 1] >>";
    static const uint8_t azul[] = {0, 0, 255}, blanco[] = {255, 255, 255}, rojo[] = {255, 0, 0};
    static uint8_t a[LADO * LADO * 4];
    for (int k = 0; k <= CASOS; k++) {
        pdf p = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 64 64] /Contents 4 0 R /Resources << /Shading"
                       " << /S << /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 64 0] /Function 5 0 R >> >> >> >>");
        pdf_contenido(&p, "1 0 0 rg 0 0 64 20 re f 0 20 64 44 re W n /S sh");
        for (int i = 0; k < CASOS && i < niveles[k]; i++) {
            texto t = {0};
            const int otra = k == 5 && i == 2 ? 5 : 6 + i; /* el último caso es un ciclo */
            for (int j = 0; j < 8; j++) poner(&t, "%d 0 R ", otra);
            pdf_objeto(&p, "<< /FunctionType 3 /Domain [0 1] /Bounds [.125 .25 .375 .5 .625 .75 .875]"
                           " /Encode [0 1 0 1 0 1 0 1 0 1 0 1 0 1 0 1] /Functions [%s] >>", t.b);
            free(t.b);
        }
        if (k == CASOS) {
            texto t = {0};
            poner(&t, "<< /FunctionType 3 /Domain [0 1] /Functions [");
            for (int j = 0; j < TRAMOS; j++) poner(&t, "6 0 R ");
            poner(&t, "] /Encode [");
            for (int j = 0; j < TRAMOS; j++) poner(&t, "0 1 ");
            poner(&t, "] /Bounds [");
            for (int j = 1; j < TRAMOS; j++) poner(&t, "%.7f ", (double)j / TRAMOS);
            pdf_objeto(&p, "%s] >>", t.b);
            free(t.b);
        }
        if (k == 2) pdf_flujo(&p, "{pop 0 0 1}", 11, "/FunctionType 4 /Domain [0 1] /Range [0 1 0 1 0 1]");
        else pdf_objeto(&p, "%s", hoja);
        pdf_acabar(&p);
        bp_doc *d = pdf_abrir(&p);
        dibujar_igual(d, 0, LADO, a);
        comprobar_punto(a, LADO, k, 32, 10, rojo, 1);
        comprobar_punto(a, LADO, k, 32, 54, k == 4 || k == 5 ? blanco : azul, 1);
        bp_close(d);
        pdf_liberar(&p);
    }
}

int main(void) {
    pdf doc = pdf_de_prueba();
    bp_doc *d = pdf_abrir(&doc);
    static uint8_t a[LADO * LADO * 4];
    for (int p = 0; p < NPAG; p++) {
        dibujar_igual(d, p, LADO, a);
        comprobar_punto(a, LADO, p, 10, 50, paginas[p].rgb, 1);
        comprobar_punto(a, LADO, p, 50, 10, paginas[p].rgb, 1);
    }
    bp_close(d);
    pdf_liberar(&doc);
    bomba();
    return resultado("funciones");
}
