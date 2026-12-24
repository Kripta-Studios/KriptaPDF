/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las texturas por objeto que se dibujan al acabar de grabar (Kripta Studios; ISO 32000-1, 11.3 y 11.4.7). Un formulario sin
 * /Group y de varios objetos, uno con una función de tipo 4, se dibuja translúcido dentro de otro, que solo lo coloca, con
 * varias opacidades, un modo de fusión y dos tamaños: cada objeto se compone por su cuenta. Con 1 hilo las texturas se dibujan
 * en el momento y con 8, al acabar de grabar: las páginas tienen que salir idénticas, recién abierto el documento y también con uno que ya ha
 * dibujado muchas, en otro orden y a otros tamaños. */
#include "prueba.h"

enum { MAYOR = 400, TAMANOS = 3, PAGINAS = 2, VUELTAS = 10 };
static const int lado[TAMANOS] = {400, 250, 330};

static pdf pdf_de_prueba(void) {
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, 2);
    const char *fuera[PAGINAS] = {"1 .9 .7 rg 0 0 400 400 re f q 1 0 0 1 10 10 cm /P Do Q q .9 .2 -.2 .9 90 10 cm /P Do Q",
                                  "q 1.2 0 0 .8 5 60 cm /P Do Q 0 .5 .5 rg 0 0 400 60 re f"};
    for (int i = 0; i < PAGINAS; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] /Contents %d 0 R "
                       "/Resources << /XObject << /P 7 0 R >> >> >>", 4 + 2 * i);
        pdf_contenido(&p, fuera[i]);
    }
    const char *dentro = "q /A gs 1 0 0 1 10 10 cm /F Do Q q /B gs 1 0 0 1 60 40 cm /F Do Q "
                         "q /C gs 1 0 0 1 120 70 cm /F Do Q q /A gs .6 0 0 .6 200 20 cm /F Do Q "
                         "q /A gs 1 0 0 1 180 150 cm /F Do Q";
    pdf_flujo(&p, dentro, strlen(dentro),
              "/Type /XObject /Subtype /Form /BBox [0 0 300 300] /Group << /S /Transparency /I true >> /Resources << "
              "/XObject << /F 8 0 R >> /ExtGState << /A << /ca .5 /CA .7 >> /B << /ca .3 /CA .3 >> "
              "/C << /ca .8 /CA .8 /BM /Multiply >> >> >>");
    const char *hoja = "1 0 0 rg 5 5 60 60 re f 0 .6 0 rg 30 30 m 95 35 l 60 95 l h f 6 w 0 0 .8 RG 10 80 m 90 20 l S /S sh";
    pdf_flujo(&p, hoja, strlen(hoja), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << /Shading << /S << "
                                      "/ShadingType 1 /ColorSpace /DeviceRGB /Matrix [40 0 0 30 50 60] /Function 9 0 R >> >> >>");
    const char *f = "{ 2 copy mul 3 1 roll add 360 mul sin abs exch dup 1 exch sub }";
    pdf_flujo(&p, f, strlen(f), "/FunctionType 4 /Domain [0 1 0 1] /Range [0 1 0 1 0 1]");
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
