/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las texturas por objeto que se dibujan al acabar de grabar (Kripta Studios; ISO 32000-1, 11.3 y 11.4.7). Un formulario sin
 * /Group y de varios objetos, uno con una función de tipo 4, se dibuja translúcido dentro de otro, que solo lo coloca, con
 * varias opacidades, un modo de fusión y dos tamaños: cada objeto se compone por su cuenta. Con 1 hilo las texturas se dibujan
 * en el momento y con 8, al acabar de grabar: las páginas tienen que salir idénticas, recién abierto el documento y también con uno que ya ha
 * dibujado muchas, en otro orden y a otros tamaños. Otro formulario lleva un trazo de cientos de vértices entre dos rellenos: al
 * acabar de grabar se lee una vez y se dibuja en las texturas de todas las opacidades. */
#include "prueba.h"
#include <math.h>

enum { MAYOR = 400, TAMANOS = 3, PAGINAS = 4, VUELTAS = 10 };
static const int lado[TAMANOS] = {400, 250, 330};

static pdf pdf_de_prueba(void) {
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, 2);
    const char *fuera[PAGINAS] = {"1 .9 .7 rg 0 0 400 400 re f q 1 0 0 1 10 10 cm /P Do Q q .9 .2 -.2 .9 90 10 cm /P Do Q",
                                  "q 1.2 0 0 .8 5 60 cm /P Do Q 0 .5 .5 rg 0 0 400 60 re f",
                                  "1 .9 .7 rg 0 0 400 400 re f q 1 0 0 1 10 10 cm /Q Do Q q .9 .2 -.2 .9 90 10 cm /Q Do Q",
                                  "q 1.2 0 0 .8 5 60 cm /Q Do Q 0 .5 .5 rg 0 0 400 60 re f q .5 0 0 .5 20 0 cm /P Do Q"};
    for (int i = 0; i < PAGINAS; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] /Contents %d 0 R "
                       "/Resources << /XObject << /P %d 0 R /Q %d 0 R >> >> >>", 4 + 2 * i, 3 + 2 * PAGINAS, 6 + 2 * PAGINAS);
        pdf_contenido(&p, fuera[i]);
    }
    const char *dentro = "q /A gs 1 0 0 1 10 10 cm /F Do Q q /B gs 1 0 0 1 60 40 cm /F Do Q "
                         "q /C gs 1 0 0 1 120 70 cm /F Do Q q /A gs .6 0 0 .6 200 20 cm /F Do Q "
                         "q /A gs 1 0 0 1 180 150 cm /F Do Q";
    char dic[400];
    const char *grupo = "/Type /XObject /Subtype /Form /BBox [0 0 300 300] /Group << /S /Transparency /I true >> /Resources << "
                        "/XObject << /F %d 0 R >> /ExtGState << /A << /ca .5 /CA .7 >> /B << /ca .3 /CA .3 >> "
                        "/C << /ca .8 /CA .8 /BM /Multiply >> %s >> >>";
    snprintf(dic, sizeof(dic), grupo, 4 + 2 * PAGINAS, "");
    pdf_flujo(&p, dentro, strlen(dentro), "%s", dic);
    const char *hoja = "1 0 0 rg 5 5 60 60 re f 0 .6 0 rg 30 30 m 95 35 l 60 95 l h f 6 w 0 0 .8 RG 10 80 m 90 20 l S /S sh";
    pdf_flujo(&p, hoja, strlen(hoja), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << /Shading << /S << "
                                      "/ShadingType 1 /ColorSpace /DeviceRGB /Matrix [40 0 0 30 50 60] /Function 13 0 R >> >> >>");
    _Static_assert(PAGINAS == 4, "la función es el objeto 5 + 2 * PAGINAS");
    const char *f = "{ 2 copy mul 3 1 roll add 360 mul sin abs exch dup 1 exch sub }";
    pdf_flujo(&p, f, strlen(f), "/FunctionType 4 /Domain [0 1 0 1] /Range [0 1 0 1 0 1]");
    /* con Darken cada objeto va en su textura; con las demás opacidades, todos en una, que se compone con esas */
    const char *dentro2 = "q /D gs 1 0 0 1 30 120 cm /F Do Q q /A gs 1 0 0 1 10 10 cm /F Do Q q /B gs 1 0 0 1 60 40 cm /F Do Q "
                          "q /C gs 1 0 0 1 120 70 cm /F Do Q q /A gs .6 0 0 .6 200 20 cm /F Do Q";
    snprintf(dic, sizeof(dic), grupo, 7 + 2 * PAGINAS, "/D << /ca .6 /CA .9 /BM /Darken >>");
    pdf_flujo(&p, dentro2, strlen(dentro2), "%s", dic);
    static char largo[16384];
    int n = snprintf(largo, sizeof(largo), "1 0 0 rg 5 5 60 60 re f .8 w 0 0 .8 RG 50 50 m ");
    for (int i = 1; i <= 400; i++) {
        const double a = 0.11 * i, r = 4.0 + 0.1 * i;
        n += snprintf(largo + n, sizeof(largo) - (size_t)n, "%.3f %.3f l ", 50.0 + r * cos(a), 50.0 + r * sin(a * 1.3));
    }
    n += snprintf(largo + n, sizeof(largo) - (size_t)n, "S 0 .6 0 rg 30 30 m 95 35 l 60 95 l h f");
    pdf_flujo(&p, largo, (size_t)n, "/Type /XObject /Subtype /Form /BBox [0 0 100 100]");
    pdf_acabar(&p);
    return p;
}

int main(void) {
    pdf doc = pdf_de_prueba();
    static uint8_t una[PAGINAS][TAMANOS][MAYOR * MAYOR * 4], otra[MAYOR * MAYOR * 4];
    for (int k = 0; k < PAGINAS * TAMANOS; k++) {
        const int pag = k % PAGINAS, t = k / PAGINAS;
        const size_t bytes = (size_t)lado[t] * (size_t)lado[t] * 4u;
        bp_doc *d = pdf_abrir(&doc);
        dibujar(d, pag, lado[t], lado[t], 1, una[pag][t]);
        bp_close(d);
        d = pdf_abrir(&doc);
        dibujar(d, pag, lado[t], lado[t], 8, otra);
        COMPROBAR(memcmp(una[pag][t], otra, bytes) == 0, "página %d a %d px, recién abierta: distinta con 8 hilos", pag + 1, lado[t]);
        bp_close(d);
    }
    bp_doc *d = pdf_abrir(&doc);
    for (int k = 0; k < VUELTAS * PAGINAS * TAMANOS; k++) {
        const int pag = (k + k / 5) % PAGINAS, t = (k * 2 + k / 7) % TAMANOS;
        dibujar(d, pag, lado[t], lado[t], 8, otra);
        COMPROBAR(memcmp(una[pag][t], otra, (size_t)lado[t] * (size_t)lado[t] * 4u) == 0,
                  "página %d a %d px, dibujo %d del documento: distinta con 8 hilos", pag + 1, lado[t], k + 1);
    }
    bp_close(d);
    pdf_liberar(&doc);
    return resultado("texturas_al_acabar");
}
