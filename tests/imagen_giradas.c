/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las imágenes reducidas que no van alineadas con los ejes (Kripta Studios). Con 8 bits, las muestras de cada píxel se
 * suman leyéndolas de una tabla; con 16, una a una. Unas van inclinadas y otras giradas un cuarto de vuelta justo, que con 8 bits se
 * pintan por teselas. Las de 16 bits son aquí las de 8 repetidas (257 v / 65535 = v / 255), así que los dos dibujos han de ser el
 * mismo, byte a byte: en gris, RGB y CMYK, sin máscara, con una de la medida de la imagen, con otra más fina, con una plantilla y con
 * una mezclada con su color (/Matte), y con uno y ocho hilos. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { ANCHO = 300, ALTO = 260, LADO = 200 };

static uint8_t valor(int clase, int x, int y, int c) {
    if (clase == 4 && x % 60 < 40) return x % 60 < 20 ? 0 : 255; /* tramos que no se ven y tramos opacos */
    const unsigned r = (unsigned)(x * 73 + y * 179 + c * 31 + clase * 7) * 2654435761u;
    return (uint8_t)((r >> 24) / 2u + (unsigned)(x + y * (c + 1)) % 128u);
}

/* Un flujo de imagen de w x h y n componentes, con 8 o 16 bits. */
static void imagen(pdf *p, int clase, int w, int h, int n, int bits, const char *resto) {
    const size_t b = (size_t)bits / 8u, total = (size_t)w * (size_t)h * (size_t)n * b;
    uint8_t *m = (uint8_t *)malloc(total);
    if (!m) exit(2);
    for (size_t i = 0; i < total; i++) {
        const size_t s = i / b, x = s / (size_t)n % (size_t)w, y = s / (size_t)n / (size_t)w;
        m[i] = valor(clase, (int)x, (int)y, (int)(s % (size_t)n));
    }
    pdf_flujo(p, m, total, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent %d %s", w, h, bits, resto);
    free(m);
}

/* mascara: 0, ninguna; 1, de la medida de la imagen; 2, más fina; 3, plantilla de 1 bit; 4, como la 1 y con /Matte. */
static bp_doc *documento(pdf *p, int n, int mascara, int bits, double lado, bool cuarto) {
    pdf_arbol(p, 1, 3, 1);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /I 5 0 R >> >> >>",
               LADO, LADO);
    char c[120], resto[120];
    const int k = snprintf(c, sizeof(c), "0.8 0.9 0.7 rg 0 0 %d %d re f q %.3f %.3f %.3f %.3f %d %d cm /I Do Q", LADO, LADO, cuarto ? 0.0 : lado,
                           cuarto ? lado : lado * 0.27, cuarto ? -lado * 0.83 : -lado * 0.31, cuarto ? 0.0 : lado * 0.9, cuarto ? 170 : 60, 20);
    pdf_flujo(p, c, (size_t)k, "%s", "");
    snprintf(resto, sizeof(resto), "/ColorSpace %s%s", n == 1 ? "/DeviceGray" : n == 3 ? "/DeviceRGB" : "/DeviceCMYK",
             mascara == 0 ? "" : mascara == 3 ? " /Mask 6 0 R" : " /SMask 6 0 R");
    imagen(p, 1, ANCHO, ALTO, n, bits, resto);
    if (mascara == 3) {
        static uint8_t trama[(ANCHO + 7) / 8 * ALTO];
        for (size_t i = 0; i < sizeof(trama); i++) trama[i] = valor(5, (int)(i % 38u), (int)(i / 38u), 0);
        pdf_flujo(p, trama, sizeof(trama), "/Type /XObject /Subtype /Image /ImageMask true /Width %d /Height %d /BitsPerComponent 1",
                  ANCHO, ALTO);
    } else {
        const int f = mascara == 2 ? 2 : 1;
        imagen(p, mascara == 4 ? 4 : 3, ANCHO * f, ALTO * f, 1, bits,
               mascara != 4 ? "/ColorSpace /DeviceGray" : n == 1 ? "/ColorSpace /DeviceGray /Matte [0.4]"
               : n == 3 ? "/ColorSpace /DeviceGray /Matte [0.2 0.5 0.9]" : "/ColorSpace /DeviceGray /Matte [0.2 0.5 0.9 0.1]");
    }
    pdf_acabar(p);
    return pdf_abrir(p);
}

int main(void) {
    static uint8_t px[LADO * LADO * 4], otra[LADO * LADO * 4];
    static const double lados[] = {60.0, 110.0, 150.0}; /* con saltos no, y de 1,7 a 4,5 muestras por píxel */
    for (int n = 1; n <= 4; n += n == 1 ? 2 : 1)
        for (int mascara = 0; mascara < 5; mascara++)
            for (int l = 0; l < 6; l++) {
                const double lado = lados[l % 3];
                const char *giro = l < 3 ? "inclinada" : "un cuarto de vuelta";
                pdf p = {0}, q = {0};
                bp_doc *d = documento(&p, n, mascara, 8, lado, l >= 3), *e = documento(&q, n, mascara, 16, lado, l >= 3);
                dibujar(d, 0, LADO, LADO, 1, px);
                dibujar(d, 0, LADO, LADO, 8, otra);
                COMPROBAR(memcmp(px, otra, sizeof(px)) == 0, "%d componentes, %s, máscara %d, lado %.0f: con ocho hilos sale otra cosa", n, giro,
                          mascara, lado);
                dibujar(e, 0, LADO, LADO, 1, otra);
                size_t distintos = 0, pintados = 0;
                for (size_t i = 0; i < sizeof(px); i++) distintos += px[i] != otra[i], pintados += px[i] != px[i % 4u];
                COMPROBAR(distintos == 0, "%d componentes, %s, máscara %d, lado %.0f: %zu bytes distintos de los de 16 bits", n, giro, mascara,
                          lado, distintos);
                COMPROBAR(pintados > 1000, "%d componentes, %s, máscara %d, lado %.0f: la imagen no se ve", n, giro, mascara, lado);
                bp_close(d);
                bp_close(e);
                pdf_liberar(&p);
                pdf_liberar(&q);
            }
    return resultado("imagen_giradas");
}
