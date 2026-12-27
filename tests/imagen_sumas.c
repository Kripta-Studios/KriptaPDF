/* SPDX-License-Identifier: AGPL-3.0-only */
/* Imágenes de 8 bits reducidas de 1,5 a 16 veces por eje, con un paso distinto en cada uno y sin caer en píxeles enteros: cada
 * píxel que cubren entero lleva la media de sus muestras por lo que cae de cada una dentro, hecha aquí aparte. Las sumas van en
 * enteros: con la imagen blanca y el paso más grande, si no cupieran se vería. Igual con uno que con ocho hilos. Sale con 0 si
 * todo va bien. */
#include <math.h>

#include "prueba.h"

enum { LADO = 120, CASOS = 36 };

static uint8_t muestra(int modo, int x, int y, int c) {
    if (modo == 0) return 255;
    if (modo == 1) return (uint8_t)((x ^ y) & 1 ? 255 : 0);
    return (uint8_t)((unsigned)(x * 7919 + y * 104729 + c * 31) * 2654435761u >> 24);
}

int main(void) {
    static uint8_t px[LADO * LADO * 4], otra[LADO * LADO * 4];
    static const double pasos[6] = {1.53, 2.0, 3.37, 7.9, 15.0, 15.97};
    for (int caso = 0; caso < CASOS; caso++) {
        const int n = caso / 18 ? 3 : 1, modo = caso % 3;
        const double px_x = pasos[caso / 3 % 6], px_y = pasos[(caso / 3 * 5 + 2) % 6];
        const double x0 = 3.3, y0 = 4.6, ancho = 111.45, alto = 109.8; /* en píxeles, desde arriba a la izquierda */
        const int w = (int)(ancho * px_x), h = (int)(alto * px_y);
        uint8_t *m = (uint8_t *)malloc((size_t)w * (size_t)h * (size_t)n);
        if (!m) return 2;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                for (int c = 0; c < n; c++) m[((size_t)y * (size_t)w + (size_t)x) * (size_t)n + (size_t)c] = muestra(modo, x, y, c);
        pdf p = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /I 5 0 R >> >> >>",
                   LADO, LADO);
        char o[120];
        snprintf(o, sizeof(o), "q %.4f 0 0 %.4f %.4f %.4f cm /I Do Q", ancho, alto, x0, LADO - y0 - alto);
        pdf_contenido(&p, o);
        pdf_flujo(&p, m, (size_t)w * (size_t)h * (size_t)n,
                  "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace /Device%s", w, h,
                  n == 3 ? "RGB" : "Gray");
        pdf_acabar(&p);
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, LADO, LADO, 1, px);
        dibujar(d, 0, LADO, LADO, 8, otra);
        COMPROBAR(memcmp(px, otra, sizeof(px)) == 0, "caso %d: con ocho hilos sale otra cosa", caso);
        double peor = 0.0;
        for (int y = (int)y0 + 1; y + 1 <= y0 + alto; y++)
            for (int x = (int)x0 + 1; x + 1 <= x0 + ancho; x++) {
                const double ax = (x - x0) * w / ancho, bx = (x + 1 - x0) * w / ancho;
                const double ay = (y - y0) * h / alto, by = (y + 1 - y0) * h / alto;
                double suma[3] = {0}, peso = 0.0;
                for (int j = (int)ay; j < h && j < by; j++)
                    for (int i = (int)ax; i < w && i < bx; i++) {
                        const double q = (fmin(by, j + 1) - fmax(ay, j)) * (fmin(bx, i + 1) - fmax(ax, i));
                        for (int c = 0; c < 3; c++) suma[c] += q * muestra(modo, i, j, n == 3 ? c : 0);
                        peso += q;
                    }
                for (int c = 0; c < 3; c++) {
                    const double dif = fabs(px[((size_t)y * LADO + (size_t)x) * 4u + (size_t)c] - suma[c] / peso);
                    if (dif > peor) peor = dif;
                }
            }
        COMPROBAR(peor <= 1.01, "caso %d (%d x %d): a %.2f niveles de la media de sus muestras", caso, w, h, peor);
        bp_close(d);
        pdf_liberar(&p);
        free(m);
    }
    return resultado("imagen_sumas");
}
