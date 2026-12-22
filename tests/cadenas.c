/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las cadenas modulares de E1 (Kripta Studios): un sombreado tipo 1 cuya función tipo 4 hace muchas rondas
 * (x, y) -> (y, (x + y^2 + k) mod p) sale idéntico byte a byte con 1 hilo (siempre en la CPU) y con 8 hilos (donde
 * hay Metal, la GPU hace parte de las rondas: la primera pasada la arranca y la segunda ya la encuentra lista), con un
 * módulo del núcleo en float (4093) y otro del núcleo entero (20011). Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 512, RONDAS = 40000 };

/* PDF de una página de LADO x LADO puntos con el sombreado de módulo m. */
static pdf pdf_de_prueba(int m) {
    texto f = {0};
    poner(&f, "{ cvi exch cvi exch ");
    uint32_t s = 12345u;
    for (int i = 0; i < RONDAS; i++) {
        s = s * 1103515245u + 12345u;
        poner(&f, "dup dup mul %u add 3 -1 roll add %d mod ", (s >> 8) % (uint32_t)m, m);
    }
    poner(&f, "exch %d div exch %d div 1 2 index sub }", m - 1, m - 1);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R"
                   " /Resources << /Shading << /S1 5 0 R >> >> >>", LADO, LADO);
    pdf_contenido(&p, "/S1 sh");
    pdf_objeto(&p, "<< /ShadingType 1 /ColorSpace /DeviceRGB /Domain [0 %d 0 %d] /Function 6 0 R >>", LADO, LADO);
    pdf_flujo(&p, f.b, f.n, "/FunctionType 4 /Domain [0 %d 0 %d] /Range [0 1 0 1 0 1]", LADO, LADO);
    pdf_acabar(&p);
    free(f.b);
    return p;
}

int main(void) {
    static const int modulos[2] = {4093, 20011};
    size_t tam = (size_t)LADO * LADO * 4;
    uint8_t *a = (uint8_t *)malloc(tam), *b = (uint8_t *)malloc(tam);
    if (!a || !b) return 1;
    for (int m = 0; m < 2; m++) {
        pdf p = pdf_de_prueba(modulos[m]);
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, LADO, LADO, 1, a);
        int distintos = 0;
        for (size_t i = 4; i < tam; i += 4) distintos += memcmp(a + i, a, 3) != 0;
        COMPROBAR(distintos > LADO * LADO / 2, "módulo %d: casi de un solo color", modulos[m]);
        for (int pasada = 0; pasada < 2; pasada++) {
            memset(b, 0, tam);
            dibujar(d, 0, LADO, LADO, 8, b);
            COMPROBAR(memcmp(a, b, tam) == 0, "módulo %d: distinto con 1 y con 8 hilos (pasada %d)", modulos[m], pasada + 1);
        }
        bp_close(d);
        pdf_liberar(&p);
    }
    free(a);
    free(b);
    return resultado("cadenas");
}
