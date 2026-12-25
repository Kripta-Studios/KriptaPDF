/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las imágenes alineadas con los ejes, que se pintan por filas (Kripta Studios): de paleta con su /Decode escrito,
 * de gris y RGB, con /SMask y sin ella, a su tamaño y reducidas a la mitad y a un cuarto. Cada píxel es la media de sus
 * muestras, hecha aquí aparte (en la paleta puede entrar una fila o columna vecina), con uno y con ocho hilos; y un Flate con ventana de 4 KiB, como los de Adobe, da lo mismo que
 * con la de 32. Sale con 0 si todo va bien. */
#include <math.h>
#include <zlib.h>

#include "prueba.h"

enum { ANCHO = 176, ALTO = 144 };

static uint8_t muestra(int tipo, int x, int y, int c) {
    if (tipo == 3) return (uint8_t)((x + 2 * y) / 2);                       /* la máscara */
    if (tipo == 0) return (uint8_t)((x + y) * 199 / (ANCHO + ALTO));        /* índices */
    return (uint8_t)((x * (c + 2) + y * (5 - c) + (x ^ y) % 7) % 256);
}

static uint8_t color(int tipo, int x, int y, int c) {
    if (tipo != 0) return muestra(tipo, x, y, tipo == 1 ? 0 : c);
    const int i = muestra(0, x, y, 0);
    return (uint8_t)(c == 0 ? i : c == 1 ? 255 - i : i / 2 + 60);
}

/* Las muestras de una imagen, en zlib con 2^bits bytes de ventana. */
static uint8_t *comprimir(int tipo, int bits, uLongf *largo) {
    const int n = tipo == 2 ? 3 : 1;
    const size_t total = (size_t)ANCHO * ALTO * (size_t)n;
    uint8_t *llano = (uint8_t *)malloc(total), *z = (uint8_t *)malloc(total + 4096);
    if (!llano || !z) exit(2);
    for (int y = 0; y < ALTO; y++)
        for (int x = 0; x < ANCHO; x++)
            for (int c = 0; c < n; c++) llano[((size_t)y * ANCHO + (size_t)x) * (size_t)n + (size_t)c] = muestra(tipo, x, y, c);
    z_stream s = {0};
    if (deflateInit2(&s, 9, Z_DEFLATED, bits, 8, Z_DEFAULT_STRATEGY) != Z_OK) exit(2);
    s.next_in = llano;
    s.avail_in = (uInt)total;
    s.next_out = z;
    s.avail_out = (uInt)(total + 4096);
    if (deflate(&s, Z_FINISH) != Z_STREAM_END) exit(2);
    *largo = s.total_out;
    deflateEnd(&s);
    free(llano);
    return z;
}

static bp_doc *documento(pdf *p, int tipo, bool mascara, int bits) {
    char paleta[200 * 6 + 1];
    for (int i = 0; i < 200; i++) snprintf(paleta + 6 * i, 7, "%02x%02x%02x", i, 255 - i, i / 2 + 60);
    pdf_arbol(p, 1, 3, 1);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /I 5 0 R >> >> >>",
               ANCHO, ALTO);
    char c[80];
    const int n = snprintf(c, sizeof(c), "q %d 0 0 %d 0 0 cm /I Do Q", ANCHO, ALTO);
    pdf_flujo(p, c, (size_t)n, "%s", "");
    uLongf largo;
    uint8_t *z = comprimir(tipo, bits, &largo);
    char espacio[sizeof(paleta) + 80];
    if (tipo == 0) snprintf(espacio, sizeof(espacio), "[/Indexed /DeviceRGB 199 <%s>] /Decode [0 255]", paleta);
    else snprintf(espacio, sizeof(espacio), "%s", tipo == 1 ? "/DeviceGray" : "/DeviceRGB");
    pdf_flujo(p, z, largo, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /Filter /FlateDecode"
                           " /ColorSpace %s%s", ANCHO, ALTO, espacio, mascara ? " /SMask 6 0 R" : "");
    free(z);
    z = comprimir(3, bits, &largo);
    pdf_flujo(p, z, largo, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /Filter /FlateDecode"
                           " /ColorSpace /DeviceGray", ANCHO, ALTO);
    free(z);
    pdf_acabar(p);
    return pdf_abrir(p);
}

/* La media de las k x k muestras del píxel (x, y), por su alfa, sobre blanco. */
static double esperado(int tipo, bool mascara, int k, int x, int y, int c) {
    double suma = 0.0, alfa = 0.0;
    for (int j = 0; j < k; j++)
        for (int i = 0; i < k; i++) {
            const double a = mascara ? muestra(3, x * k + i, y * k + j, 0) / 255.0 : 1.0;
            suma += a * color(tipo, x * k + i, y * k + j, c);
            alfa += a;
        }
    return (suma + (k * k - alfa) * 255.0) / (k * k);
}

int main(void) {
    static uint8_t px[ANCHO * ALTO * 4], otra[ANCHO * ALTO * 4];
    for (int caso = 0; caso < 6; caso++) {
        const int tipo = caso / 2;
        const bool mascara = caso % 2;
        pdf p = {0}, q = {0};
        bp_doc *d = documento(&p, tipo, mascara, 12), *e = documento(&q, tipo, mascara, 15);
        for (int k = 1; k <= 4; k *= 2) {
            const int w = ANCHO / k, h = ALTO / k;
            const size_t bytes = (size_t)w * (size_t)h * 4u;
            dibujar(d, 0, w, h, 1, px);
            dibujar(d, 0, w, h, 8, otra);
            COMPROBAR(memcmp(px, otra, bytes) == 0, "caso %d, 1/%d: con ocho hilos sale otra cosa", caso, k);
            dibujar(e, 0, w, h, 1, otra);
            COMPROBAR(memcmp(px, otra, bytes) == 0, "caso %d, 1/%d: con otra ventana de Flate sale otra cosa", caso, k);
            double peor = 0.0;
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++)
                    for (int c = 0; c < 3; c++) {
                        const double dif = fabs(px[((size_t)y * (size_t)w + (size_t)x) * 4u + (size_t)c] -
                                                esperado(tipo, mascara, k, x, y, c));
                        if (dif > peor) peor = dif;
                    }
            COMPROBAR(peor <= (tipo == 0 ? 3.0 : 1.01), "caso %d, 1/%d: a %.2f niveles de la media de sus muestras", caso, k, peor);
        }
        bp_close(d);
        bp_close(e);
        pdf_liberar(&p);
        pdf_liberar(&q);
    }
    return resultado("imagen_filas");
}
