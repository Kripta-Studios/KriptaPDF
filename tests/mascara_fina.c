/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las imágenes con una máscara de más muestras que ellas (Kripta Studios; ISO 32000-1, 11.6.5.3): la máscara
 * se lee en su rejilla. Una imagen roja de 2 x 2 cubre la página de 64 x 64 con un ajedrez de 8 x 8 en la máscara:
 * páginas 1 y 2, /SMask y /Mask de 64 x 64 (una muestra por píxel); 3 y 4, de 512 x 512 (se promedian).
 * Cada página, igual con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 64, NPAG = 4 };

int main(void) {
    pdf p = {0};
    pdf_arbol(&p, NPAG, 3, 4);
    for (int i = 0; i < NPAG; i++) {
        const bool plantilla = i & 1;
        const int n = i < 2 ? 64 : 512, fila = n / 8, casilla = n / 8;
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 64 64] /Contents %d 0 R"
                       " /Resources << /XObject << /I %d 0 R >> >> >>", 4 + 4 * i, 5 + 4 * i);
        pdf_contenido(&p, "64 0 0 64 0 0 cm /I Do");
        pdf_flujo(&p, "\xff\0\0\xff\0\0\xff\0\0\xff\0\0", 12, "/Type /XObject /Subtype /Image /Width 2 /Height 2"
                  " /ColorSpace /DeviceRGB /BitsPerComponent 8 /%s %d 0 R", plantilla ? "Mask" : "SMask", 6 + 4 * i);
        uint8_t *m = (uint8_t *)calloc((size_t)fila, (size_t)n);
        if (!m) return 2;
        for (int y = 0; y < n; y++) {
            for (int x = 0; x < n; x++) {
                const bool roja = (x / casilla + y / casilla) & 1; /* en la plantilla pinta el 0 */
                if (roja != plantilla) m[y * fila + x / 8] |= (uint8_t)(0x80 >> (x & 7));
            }
        }
        pdf_flujo(&p, m, (size_t)fila * (size_t)n, "/Type /XObject /Subtype /Image /Width %d /Height %d %s"
                  " /BitsPerComponent 1", n, n, plantilla ? "/ImageMask true" : "/ColorSpace /DeviceGray");
        free(m);
    }
    pdf_acabar(&p);
    static const uint8_t color[2][3] = {{255, 255, 255}, {255, 0, 0}};
    static uint8_t px[LADO * LADO * 4];
    bp_doc *d = pdf_abrir(&p);
    for (int i = 0; i < NPAG; i++) {
        dibujar_igual(d, i, LADO, px);
        /* el centro de cada casilla; las filas de la imagen van de arriba abajo */
        for (int k = 0; k < 64; k++) {
            const int x = k % 8, y = k / 8;
            comprobar_punto(px, LADO, i, 8 * x + 4, 60 - 8 * y, color[(x + y) & 1], 0);
        }
    }
    bp_close(d);
    pdf_liberar(&p);
    return resultado("mascara_fina");
}
