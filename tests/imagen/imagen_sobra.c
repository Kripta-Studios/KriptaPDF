/* SPDX-License-Identifier: AGPL-3.0-only */
/* Imágenes con muchos más datos de los que caben en sus medidas (Kripta Studios; ISO 32000-1, 7.4 y 8.9.5): valen los primeros y
 * el resto no se mira. Una de 8 x 8 que se infla a más de 2 GiB se dibuja, y sin ocupar lo que ocuparía inflada. */
#include "prueba.h"

#if defined(__unix__) || defined(__APPLE__)
#include <sys/resource.h>
static double pico_mb(void) {
    struct rusage u;
    getrusage(RUSAGE_SELF, &u);
#ifdef __APPLE__
    return (double)u.ru_maxrss / 1048576.0;
#else
    return (double)u.ru_maxrss / 1024.0;
#endif
}
#else
static double pico_mb(void) { return 0.0; }
#endif

enum { LADO = 100, INFLA = 2300000 };

/* La página, verde, y la imagen de 8 x 8 en RGB encima, sin llegar a los bordes. */
static void probar(const char *que, const char *mas, const texto *t, const uint8_t color[3]) {
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << /XObject << /I 5 0 R >> >> /Contents 4 0 R >>");
    pdf_contenido(&p, "0 1 0 rg 0 0 100 100 re f q 60 0 0 60 20 20 cm /I Do Q");
    pdf_flujo(&p, t->b, t->n, "/Type /XObject /Subtype /Image /Width 8 /Height 8 /BitsPerComponent 8 /ColorSpace /DeviceRGB %s", mas);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    static uint8_t im[LADO * LADO * 4];
    dibujar_igual(d, 0, LADO, im);
    printf("%s: pico %.0f MB\n", que, pico_mb());
    comprobar_punto(im, LADO, 0, 50, 50, color, 0);
    comprobar_punto(im, LADO, 0, 25, 75, color, 0);
    comprobar_punto(im, LADO, 0, 10, 50, (const uint8_t[3]){0, 255, 0}, 0);
    bp_close(d);
    pdf_liberar(&p);
}

/* LZW de ceros: cada código es el que se acaba de definir, y da uno más que el anterior. */
static texto lzw_de_ceros(int vueltas) {
    texto t = {0};
    uint32_t bits = 0;
    int n = 0;
    for (int v = 0; v < vueltas; v++) {
        int ancho = 9;
        for (int k = -1; k < 3700; k++) {
            const int codigo = k < 0 ? 256 : k == 0 ? 0 : 257 + k;
            bits = bits << ancho | (uint32_t)codigo;
            for (n += ancho; n >= 8; n -= 8) anadir(&t, &(uint8_t){(uint8_t)(bits >> (n - 8))}, 1);
            const int siguiente = 258 + k; /* el que definirá quien lo lea */
            ancho = k < 1 ? 9 : siguiente >= 2047 ? 12 : siguiente >= 1023 ? 11 : siguiente >= 511 ? 10 : 9;
        }
    }
    return t;
}

int main(void) {
    static const uint8_t negro[3] = {0, 0, 0}, rojo[3] = {255, 0, 0};
    /* Un bloque de deflate con las longitudes de un bit: cada byte a cero son 1032 bytes a cero. */
    static const uint8_t cabeza[] = {0x78, 0x9c, 0xed, 0xc1, 0x01, 0x09, 0x00, 0x00, 0x00, 0x80, 0xa0, 0xfe, 0xaf, 0xee, 0x88, 0x1a};
    uint8_t *ceros = (uint8_t *)calloc(INFLA, 1);
    if (!ceros) return 2;
    texto infla = {0}, hex = {0}, racha = {0};
    anadir(&infla, cabeza, sizeof(cabeza));
    anadir(&infla, ceros, INFLA);
    probar("Flate", "/Filter /FlateDecode", &infla, negro);
    probar("Flate con predictor", "/Filter /FlateDecode /DecodeParms << /Predictor 15 /Colors 3 /Columns 8 >>", &infla, negro);
    static const char cifra[] = "0123456789abcdef";
    for (size_t i = 0; i < infla.n; i++) anadir(&hex, (const char[2]){cifra[(uint8_t)infla.b[i] >> 4], cifra[(uint8_t)infla.b[i] & 15]}, 2);
    probar("ASCIIHex y Flate", "/Filter [/ASCIIHexDecode /FlateDecode]", &hex, negro);
    /* 64 píxeles rojos y después 32 MB de nada */
    for (int i = 0; i < 64; i++) anadir(&racha, (const uint8_t[4]){2, 255, 0, 0}, 4);
    for (int i = 0; i < 262144; i++) anadir(&racha, (const uint8_t[2]){129, 7}, 2);
    probar("RunLength", "/Filter /RunLengthDecode", &racha, rojo);
    texto lzw = lzw_de_ceros(4);
    probar("LZW", "/Filter /LZWDecode", &lzw, negro);
#if !defined(__SANITIZE_ADDRESS__)
    COMPROBAR(pico_mb() < 600.0, "%.0f MB para imágenes de 8 x 8", pico_mb());
#endif
    free(ceros);
    free(infla.b);
    free(hex.b);
    free(racha.b);
    free(lzw.b);
    return resultado("imagen_sobra");
}
