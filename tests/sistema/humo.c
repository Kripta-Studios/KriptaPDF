/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de humo de KriptaPDF (Kripta Studios): abre un PDF de dos páginas generado en memoria y comprueba
 *  - página 1 (rectángulo rojo de 50 x 50 en una página de 100 x 100): centro rojo y esquina blanca;
 *  - página 2 (sombreado tipo 1 con una función PostScript tipo 4, la ruta de F1/E1/OF1): no es de un solo color;
 *  - las dos páginas salen idénticas byte a byte con 1 y con 8 hilos.
 * Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 64 };

static pdf pdf_de_prueba(void) {
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Kids [3 0 R 6 0 R] /Count 2 >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R >>");
    pdf_objeto(&p, "<< /Length 25 >>\nstream\n1 0 0 rg 25 25 50 50 re f\nendstream");
    pdf_objeto(&p, "<< /FunctionType 4 /Domain [0 1 0 1] /Range [0 1 0 1 0 1] /Length 14 >>\nstream\n{ 2 copy mul }\nendstream");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 7 0 R"
                   " /Resources << /Shading << /S1 8 0 R >> >> >>");
    pdf_objeto(&p, "<< /Length 6 >>\nstream\n/S1 sh\nendstream");
    pdf_objeto(&p, "<< /ShadingType 1 /ColorSpace /DeviceRGB /Domain [0 1 0 1] /Matrix [100 0 0 100 0 0] /Function 5 0 R >>");
    pdf_acabar(&p);
    return p;
}

int main(void) {
    pdf doc = pdf_de_prueba();
    bp_doc *d = pdf_abrir(&doc);
    COMPROBAR(bp_page_count(d) == 2, "bp_page_count = %d, se esperaban 2", bp_page_count(d));
    static uint8_t a[LADO * LADO * 4];
    for (int p = 0; p < 2; p++) {
        dibujar_igual(d, p, LADO, a);
        if (p == 0) {
            const uint8_t *c = a + ((size_t)(LADO / 2) * LADO + LADO / 2) * 4u, *e = a;
            COMPROBAR(c[0] == 255 && c[1] == 0 && c[2] == 0, "centro de la página 1 = (%d, %d, %d), se esperaba rojo", c[0], c[1], c[2]);
            COMPROBAR(e[0] == 255 && e[1] == 255 && e[2] == 255, "esquina de la página 1 = (%d, %d, %d), se esperaba blanco", e[0], e[1], e[2]);
        } else {
            int distintos = 0;
            for (size_t i = 4; i < sizeof(a); i += 4) distintos += memcmp(a + i, a, 3) != 0;
            COMPROBAR(distintos > LADO * LADO / 2, "página 2 casi de un solo color (%d píxeles distintos)", distintos);
        }
    }
    bp_close(d);
    pdf_liberar(&doc);
    return resultado("humo");
}
