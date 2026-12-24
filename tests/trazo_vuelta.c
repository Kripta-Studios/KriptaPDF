/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los trazos que vuelven por donde han ido (Kripta Studios; ISO 32000-1, 8.4.3.4 y 8.4.3.5): el tramo de vuelta
 * cubre lo mismo que el de ida, y en el vértice va la unión, que con inglete pasa su límite y se queda en bisel. El trazo es
 * la recta sola y, con unión redonda, un círculo en la punta. Con muchos ángulos: el producto de las direcciones de los dos
 * tramos, que debería ser cero, sale de un signo o de otro según cómo se redondee. Sale con 0 si todo va bien. */
#include "prueba.h"

#include <math.h>

#define LADO 160
#define PI 3.14159265358979323846
enum { ANGULOS = 60, MODOS = 6 };

int main(void) {
    pdf o = {0};
    pdf_arbol(&o, 2 * ANGULOS * MODOS, 3, 2);
    /* Páginas impares: el trazo de ida y vuelta; pares: lo que debe salir. */
    for (int i = 0; i < ANGULOS * MODOS; i++) {
        const int j = i % 3, guion = i % MODOS >= 3;
        const double t = 2 * PI * (i / MODOS) / ANGULOS + 0.02 + 0.013 * (i % 5), x = cos(t), y = sin(t);
        for (int k = 0; k < 2; k++) {
            texto c = {0};
            poner(&c, "1 0 0 %d 80 80 cm 19.2 w %d j ", i / MODOS % 2 ? -1 : 1, j);
            if (guion) poner(&c, "[350 7] 0 d ");
            poner(&c, "%.5f %.5f m %.5f %.5f l ", -50 * x, -50 * y, 54 * x, 54 * y);
            if (k == 0) poner(&c, "%.5f %.5f l ", i & 1 ? -50 * x : 6 * x, i & 1 ? -50 * y : 6 * y);
            poner(&c, "S");
            if (k == 1 && j == 1) poner(&c, " 1 J [] 0 d %.5f %.5f m %.5f %.5f l S", 54 * x, 54 * y, 54 * x, 54 * y);
            pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R >>", LADO, LADO, o.n + 2);
            pdf_contenido(&o, c.b);
            free(c.b);
        }
    }
    pdf_acabar(&o);
    bp_doc *d = pdf_abrir(&o);
    static uint8_t im[LADO * LADO * 4], debe[LADO * LADO * 4];
    for (int i = 0; i < ANGULOS * MODOS; i++) {
        dibujar_igual(d, 2 * i, LADO, im);
        dibujar_igual(d, 2 * i + 1, LADO, debe);
        double hay = 0, son = 0;
        for (int k = 0; k < LADO * LADO; k++) hay += 255 - im[4 * k], son += 255 - debe[4 * k];
        COMPROBAR(fabs(hay / son - 1) <= 0.01, "ángulo %d, unión %d%s: %.0f de tinta y son %.0f", i / MODOS, i % 3,
                  i % MODOS >= 3 ? ", con guiones" : "", hay / 255, son / 255);
    }
    bp_close(d);
    pdf_liberar(&o);
    return resultado("trazo que vuelve");
}
