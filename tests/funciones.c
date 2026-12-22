/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de funciones de color con datos que se salen de lo previsto (Kripta Studios; ISO 32000-1, 7.10). Cada página de
 * 64 x 64 es un sombreado que sale de un solo color:
 *  - tipo 4 con idiv y mod de -2^63 entre -1, que no cabe en 64 bits: ni para el proceso ni cambia con los hilos. Con las
 *    constantes escritas (se pliegan al compilar) y con el dividendo calculado en cada punto.
 *  - tipo 2 con más salidas en /C0 y /C1 que pares en /Range: el /Range no vale y no se lee fuera de él (lo ve ASan).
 * Cada página, igual con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 64 };

typedef struct pagina {
    const char *sombreado; /* lo que lleva además de /ColorSpace /DeviceRGB */
    const char *programa;  /* de la función tipo 4 a la que se refiere, o NULL */
    uint8_t rgb[3];
} pagina;

#define T4 "/ShadingType 1 /Domain [0 64 0 64]"

/* El cociente da la vuelta y queda en -2^63 (negativo); el resto es 0. */
static const pagina paginas[] = {
    {T4, "{ pop pop -9223372036854775808 -1 idiv 0 lt { 1 } { 0 } ifelse 0 0 }", {255, 0, 0}},
    {T4, "{ pop pop 0 -9223372036854775808 -1 mod 0 eq { 1 } { 0 } ifelse 0 }", {0, 255, 0}},
    {T4, "{ pop 0 mul 9223372036854775808 sub -1 idiv 0 lt { 1 } { 0 } ifelse 0 0 }", {255, 0, 0}},
    {T4, "{ pop 0 mul 9223372036854775808 sub -1 mod 0 eq { 0 1 } { 0 0 } ifelse 0 }", {0, 255, 0}},
    {"/ShadingType 2 /Coords [0 0 64 0] /Extend [true true] /Function << /FunctionType 2 /Domain [0 1] /N 1"
     " /C0 [0 0.6 1] /C1 [0 0.6 1] /Range [0 1] >>", NULL, {0, 153, 255}},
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
        if (g->programa) pdf_objeto(&p, "<< /ColorSpace /DeviceRGB %s /Function %d 0 R >>", g->sombreado, 6 + 4 * i);
        else pdf_objeto(&p, "<< /ColorSpace /DeviceRGB %s >>", g->sombreado);
        const char *c = g->programa ? g->programa : "";
        pdf_flujo(&p, c, strlen(c), "/FunctionType 4 /Domain [0 64 0 64] /Range [0 1 0 1 0 1]");
    }
    pdf_acabar(&p);
    return p;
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
    return resultado("funciones");
}
