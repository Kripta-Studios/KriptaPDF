/* SPDX-License-Identifier: AGPL-3.0-only */
/* Sombreados de tipo 1 en el origen de una coordenada (ISO 32000-1, 8.7.4.5.2).
 * Una función discontinua da un color distinto a cada signo y al cero. El color del centro de un
 * píxel ha de ser el mismo si se recortan sus vecinos. */
#include "prueba.h"

enum { LADO = 32 };

/* Con la matriz [a 0 c d e 0.5], en el punto (c + 1.5, d + 0.5) se tiene v = 1 y u = (1.5 - e) / a.
 * Intercambiar las columnas del sistema intercambia u y v. */
static void signo(int a, int c, int d, bool permuta, int despl, bool limite) {
    /* Los dos valores contiguos a 1.5 en doble y, a ambos lados, otros dos más alejados. */
    static const char *const origen[] = {
        "1.49999999999998", "1.4999999999999998", "1.5", "1.5000000000000002", "1.50000000000002"
    };
    const char *e = origen[despl + 2];
    const char *dom = !limite ? "-500 500 -500 500" : permuta ? "-500 500 0 500" : "0 500 -500 500";
    char m[80], clip[80];
    if (permuta) snprintf(m, sizeof(m), "%d %d %d 0 %s 0.5", c, d, a, e);
    else snprintf(m, sizeof(m), "%d 0 %d %d %s 0.5", a, c, d, e);
    snprintf(clip, sizeof(clip), "%d 0 1 %d re W n /S sh", c + 1, LADO);

    pdf p = {0};
    pdf_arbol(&p, 2, 3, 2);
    for (int j = 0; j < 2; j++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R"
                       " /Resources << /Shading << /S 7 0 R >> >> >>", LADO, LADO, 4 + 2 * j);
        pdf_contenido(&p, j ? clip : "/S sh");
    }
    pdf_objeto(&p, "<< /ShadingType 1 /ColorSpace /DeviceRGB /Domain [%s] /Matrix [%s] /Function 8 0 R >>", dom, m);
    char f[128];
    snprintf(f, sizeof(f), "{ %spop dup 0 lt { pop 0 1 0 } { 0 gt { 1 0 0 } { 0 0 1 } ifelse } ifelse }",
             permuta ? "exch " : "");
    pdf_flujo(&p, f, strlen(f), "/FunctionType 4 /Domain [%s] /Range [0 1 0 1 0 1]", dom);
    pdf_acabar(&p);

    const uint8_t rojo[3] = {255, 0, 0}, verde[3] = {0, 255, 0}, azul[3] = {0, 0, 255}, blanco[3] = {255, 255, 255};
    const uint8_t *rgb = despl < 0 ? rojo : despl == 0 ? azul : limite ? blanco : verde;
    bp_doc *doc = pdf_abrir(&p);
    for (int j = 0; j < 2; j++) {
        uint8_t px[LADO * LADO * 4];
        dibujar_igual(doc, j, LADO, px);
        comprobar_punto(px, LADO, j, c + 1, d + 1, rgb, 0);
    }
    bp_close(doc);
    pdf_liberar(&p);
}

int main(void) {
    for (int permuta = 0; permuta < 2; permuta++) {
        for (int despl = -2; despl <= 2; despl++) {
            for (int limite = 0; limite < 2; limite++) {
                signo(3, 0, 1, permuta, despl, limite);
                signo(2, 6, 13, permuta, despl, limite);
                signo(5, 21, 25, permuta, despl, limite);
            }
        }
    }
    return resultado("origen_sombreado");
}
