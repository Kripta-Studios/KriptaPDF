/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las imágenes ampliadas (Kripta Studios; ISO 32000-1, 8.9.5.3): la máscara de una imagen, si mide otra cosa, se
 * lee en su propia rejilla (8.9.6.3, 11.6.5.3), y con /Interpolate se suavizan todas. Con PIXELADAS, sin /Interpolate cada
 * muestra es un rectángulo de un solo color; si no, solo su centro es de su color, menos en las de paleta y las plantillas.
 * Cada imagen llena una página de 60 x 60 puntos, a 1 píxel por punto:
 *  1. RGB de 3 x 2.                              2. La misma, girada 90 grados.
 *  3. Gris de 4 bits, con /Decode [1 0].         4. Separation.
 *  5. RGB de 3 x 2 y /SMask de 2 x 3.            6. RGB de 3 x 2 y /Mask plantilla de 2 x 3.
 *  7. RGB de 1 x 1 y /SMask de 4 x 4.            8. RGB de 3 x 2 con clave de color.
 *  9. RGB de 2 x 1 con /Interpolate true: el centro de cada muestra, igual; entre las dos, la mezcla.
 * 10 y 11. Lo mismo en una imagen de paleta y en una plantilla negra.
 * 12. Negra de 4 x 4 y /SMask de 2 x 2, más basta que la imagen: la máscara, siempre a escalones.
 * Cada página, igual con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 60, NPAG = 12, LISAS = 8, PIXELADAS = 0 };

static const uint8_t rgb[18] = {200, 30, 40, 20, 180, 60, 10, 50, 220, 240, 230, 20, 90, 0, 120, 5, 200, 210};
static const uint8_t gris4[2] = {0x0F, 0x5A};  /* 2 x 2 */
static const uint8_t grises[4] = {255, 0, 170, 85};
static const uint8_t negra[16] = {0};
static const uint8_t alfa23[6] = {255, 0, 0, 255, 255, 0};
static const uint8_t plantilla23[3] = {0x40, 0x80, 0x40}; /* 0 pinta */
static const uint8_t alfa44[16] = {255, 0, 255, 0, 0, 255, 0, 255, 255, 255, 0, 0, 0, 0, 255, 255};

/* El color de la muestra (x, y) de una rejilla de w x h que llena la página, en el píxel (px, py) contado desde arriba. */
static int muestra(int n, int p) { return p * n / LADO; }

static void esperado(int pag, int x, int y, uint8_t c[3]) {
    const int i = muestra(3, x), j = muestra(2, y), i2 = muestra(2, x), j3 = muestra(3, y);
    const uint8_t *q = rgb + (size_t)(j * 3 + i) * 3u;
    int a = 255;
    if (pag == 2) q = rgb + (size_t)(muestra(2, x) * 3 + 2 - muestra(3, y)) * 3u;
    if (pag == 5 || pag == 6) a = alfa23[j3 * 2 + i2];
    if (pag == 7) {
        q = rgb;
        a = alfa44[muestra(4, y) * 4 + muestra(4, x)];
    }
    if (pag == 8 && i == 1 && j == 0) a = 0;
    for (int k = 0; k < 3; k++) c[k] = a ? q[k] : 255;
    if (pag == 3) c[0] = c[1] = c[2] = grises[muestra(2, y) * 2 + i2];
    if (pag == 4) {                            /* Tinta: del blanco a (0, 0, 1) */
        c[0] = c[1] = i2 ? 0 : 204;
        c[2] = 255;
    }
}

/* ¿Está el píxel p en el centro de una de las n muestras? */
static bool centro(int n, int p) { return p == (2 * muestra(n, p) + 1) * LADO / (2 * n); }

/* Las mismas páginas suavizadas: los centros de las muestras de la imagen o, si lleva, de la máscara; entre dos muestras, la mezcla; y en
 * la 6, cuya máscara es una plantilla, sus bordes, sin suavizar. */
static void suavizadas(int pag, const uint8_t *px, const uint8_t *sin_mascara) {
    static const int nx[LISAS + 1] = {0, 3, 2, 2, 2, 2, 0, 4, 3}, ny[LISAS + 1] = {0, 2, 3, 2, 1, 3, 0, 4, 2};
    for (int y = 0; y < LADO; y++)
        for (int x = 0; x < LADO; x++) {
            uint8_t c[3];
            esperado(pag, x, y, c);
            if ((pag == 5 || pag == 6) && alfa23[muestra(3, y) * 2 + muestra(2, x)]) memcpy(c, sin_mascara + (size_t)(y * LADO + x) * 4u, 3);
            if (pag == 6) {
                if (fallos < 40) comprobar_punto(px, LADO, pag - 1, x, LADO - y, c, 1);
            } else if (centro(nx[pag], x) && centro(ny[pag], y)) {
                if (fallos < 40) comprobar_punto(px, LADO, pag - 1, x, LADO - y, c, 14);
            }
        }
    static const uint8_t mezcla[3] = {110, 105, 50};
    if (pag == 1) comprobar_punto(px, LADO, 0, 20, LADO - 15, mezcla, 8);
}

int main(void) {
    pdf p = {0};
    pdf_arbol(&p, NPAG, 3, 4);
    for (int i = 1; i <= NPAG; i++) {
        const int o = 3 + 4 * (i - 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 60 60] /Contents %d 0 R"
                       " /Resources << /XObject << /I %d 0 R >> >> >>", o + 1, o + 2);
        /* girada: la fila de arriba de la imagen queda a la izquierda, leída de abajo arriba */
        pdf_contenido(&p, i == 2 ? "0 60 -60 0 60 0 cm /I Do" : "60 0 0 60 0 0 cm /I Do");
        const char *im = "/Type /XObject /Subtype /Image";
        if (i == 3) {
            pdf_flujo(&p, gris4, 2, "%s /Width 2 /Height 2 /ColorSpace /DeviceGray /BitsPerComponent 4 /Decode [1 0]", im);
        } else if (i == 4) {
            pdf_flujo(&p, "\x33\xff", 2, "%s /Width 2 /Height 1 /BitsPerComponent 8 /ColorSpace [/Separation /T /DeviceRGB"
                      " << /FunctionType 2 /Domain [0 1] /C0 [1 1 1] /C1 [0 0 1] /N 1 >>]", im);
        } else if (i == 7) {
            pdf_flujo(&p, rgb, 3, "%s /Width 1 /Height 1 /ColorSpace /DeviceRGB /BitsPerComponent 8 /SMask %d 0 R", im, o + 3);
        } else if (i == 9) {
            pdf_flujo(&p, rgb, 6, "%s /Width 2 /Height 1 /ColorSpace /DeviceRGB /BitsPerComponent 8 /Interpolate true", im);
        } else if (i == 10) {
            pdf_flujo(&p, "\x40", 1, "%s /Width 2 /Height 1 /ColorSpace [/Indexed /DeviceRGB 1 <14B43CC81E28>] /BitsPerComponent 1"
                      " /Interpolate true", im);
        } else if (i == 11) {
            pdf_flujo(&p, "\x40", 1, "%s /Width 2 /Height 1 /ImageMask true /Interpolate true", im);
        } else if (i == 12) {
            pdf_flujo(&p, negra, 16, "%s /Width 4 /Height 4 /ColorSpace /DeviceGray /BitsPerComponent 8 /SMask %d 0 R", im, o + 3);
        } else {
            texto m = {0};
            if (i == 5) poner(&m, "/SMask %d 0 R", o + 3);
            if (i == 6) poner(&m, "/Mask %d 0 R", o + 3);
            if (i == 8) poner(&m, "/Mask [15 25 170 190 60 60]");
            pdf_flujo(&p, rgb, 18, "%s /Width 3 /Height 2 /ColorSpace /DeviceRGB /BitsPerComponent 8 %s", im, m.b ? m.b : "");
            free(m.b);
        }
        if (i == 6) pdf_flujo(&p, plantilla23, 3, "%s /Width 2 /Height 3 /ImageMask true", im);
        else if (i == 12) pdf_flujo(&p, grises, 4, "%s /Width 2 /Height 2 /ColorSpace /DeviceGray /BitsPerComponent 8", im);
        else if (i == 7) pdf_flujo(&p, alfa44, 16, "%s /Width 4 /Height 4 /ColorSpace /DeviceGray /BitsPerComponent 8", im);
        else pdf_flujo(&p, alfa23, 6, "%s /Width 2 /Height 3 /ColorSpace /DeviceGray /BitsPerComponent 8", im);
    }
    pdf_acabar(&p);
    static uint8_t px[LADO * LADO * 4], primera[LADO * LADO * 4];
    bp_doc *d = pdf_abrir(&p);
    for (int i = 1; i <= LISAS; i++) {
        dibujar_igual(d, i - 1, LADO, px);
        if (i == 1) memcpy(primera, px, sizeof(px));
        if (!PIXELADAS) suavizadas(i, px, primera);
        for (int y = 0; PIXELADAS && y < LADO; y++)
            for (int x = 0; x < LADO; x++) {
                uint8_t c[3];
                esperado(i, x, y, c);
                if (fallos < 40) comprobar_punto(px, LADO, i - 1, x, LADO - y, c, 1);
            }
    }
    static const uint8_t suaves[3][3][3] = {{{200, 30, 40}, {110, 105, 50}, {20, 180, 60}},
                                            {{20, 180, 60}, {110, 105, 50}, {200, 30, 40}},
                                            {{0, 0, 0}, {128, 128, 128}, {255, 255, 255}}};
    dibujar_igual(d, 11, LADO, px);
    for (int y = 0; y < LADO; y++)
        for (int x = 0; x < LADO; x++) {
            const uint8_t g = (uint8_t)(255 - grises[muestra(2, y) * 2 + muestra(2, x)]), c[3] = {g, g, g};
            if (fallos < 40) comprobar_punto(px, LADO, 11, x, LADO - y, c, 1);
        }
    for (int i = LISAS; i < NPAG - 1; i++) {
        dibujar_igual(d, i, LADO, px);
        for (int k = 0; k < 3; k++) comprobar_punto(px, LADO, i, 14 + 16 * k - (k == 2), 30, suaves[i - LISAS][k], 6);
    }
    bp_close(d);
    pdf_liberar(&p);
    return resultado("imagen_nitida");
}
