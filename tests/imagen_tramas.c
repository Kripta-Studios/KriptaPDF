/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de la reducción de tramas (Kripta Studios): una imagen de 2 x 2 a 8 x 8 muestras por motivo que se reduce 20 o 32
 * veces por eje tiene que dar la media de lo que cae en cada píxel (ISO 32000-1, 10.6.5), no el color de las columnas o filas
 * que toque mirar. Páginas de 40 x 40 puntos a 1 píxel por punto, con la imagen alineada y un poco girada:
 * rayas verticales, rayas horizontales, puntos y ajedrez de periodo 2 y 4, en gris de 8 bits, en una plantilla de 1 bit y en
 * la /SMask de una imagen de una muestra. Cada página, igual con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 40, NPAG = 48 };

/* La trama t (0 a 3), de periodo per, y cuánta tinta tiene, en cuartos. */
static bool tinta(int t, int per, int x, int y) {
    const bool c = x % per < per / 2, f = y % per < per / 2;
    return t == 0 ? c : t == 1 ? f : t == 2 ? c && f : c != f;
}

int main(void) {
    pdf p = {0};
    pdf_arbol(&p, NPAG, 3, 4);
    for (int i = 0; i < NPAG; i++) {
        const int t = i % 4, per = i / 4 % 2 ? 4 : 2, modo = i / 8 % 3, n = i / 24 ? 1280 : 800, o = 3 + 4 * i;
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 40 40] /Contents %d 0 R"
                       " /Resources << /XObject << /I %d 0 R >> >> >>", o + 1, o + 2);
        pdf_contenido(&p, i % 3 ? "0 g 40 0 0 40 0 0 cm /I Do" : "0 g 40 1.5 -1.5 40 0.7 -0.7 cm /I Do");
        const size_t fila = modo == 1 ? (size_t)n / 8 : (size_t)n;
        uint8_t *m = (uint8_t *)calloc(fila, (size_t)n);
        if (!m) return 2;
        for (int y = 0; y < n; y++)
            for (int x = 0; x < n; x++) {
                const bool pinta = tinta(t, per, x, y); /* negro */
                if (modo == 1) m[(size_t)y * fila + (size_t)x / 8] |= (uint8_t)((!pinta) << (7 - x % 8));
                else m[(size_t)y * fila + (size_t)x] = pinta == (modo == 2) ? 255 : 0;
            }
        const char *im = "/Type /XObject /Subtype /Image";
        if (modo == 2) pdf_flujo(&p, "", 1, "%s /Width 1 /Height 1 /ColorSpace /DeviceGray /BitsPerComponent 8 /SMask %d 0 R", im, o + 3);
        texto z = zlib_sin_comprimir((const char *)m, fila * (size_t)n);
        free(m);
        pdf_flujo(&p, z.b, z.n, "%s /Width %d /Height %d /Filter /FlateDecode %s", im, n, n,
                  modo == 1 ? "/ImageMask true" : "/ColorSpace /DeviceGray /BitsPerComponent 8");
        free(z.b);
        if (modo != 2) pdf_objeto(&p, "null");
    }
    pdf_acabar(&p);
    static uint8_t px[LADO * LADO * 4];
    bp_doc *d = pdf_abrir(&p);
    for (int i = 0; i < NPAG; i++) {
        const uint8_t v = i % 4 == 2 ? 191 : 127, c[3] = {v, v, v};
        dibujar_igual(d, i, LADO, px);
        for (int y = 6; y < LADO - 4; y += 3)
            for (int x = 5; x < LADO - 4; x += 3)
                if (fallos < 40) comprobar_punto(px, LADO, i, x, y, c, 15); /* de nueve filas, cinco: 1/18 sobre 127,5 */
    }
    bp_close(d);
    pdf_liberar(&p);
    return resultado("imagen_tramas");
}
