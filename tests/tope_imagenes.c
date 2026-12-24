/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de una página con más de 2 GiB de imágenes descomprimidas en muy pocos bytes de fichero (Kripta Studios): una
 * imagen Flate de 8000 x 8000 con su /SMask, pintada doce veces, sale las doce, y también el formulario comprimido que va
 * detrás. Las dos páginas son iguales: el tope empieza de nuevo en cada una. Sale con 0 si todo va bien. */
#include <zlib.h>

#include "prueba.h"

enum { LADO = 120, VECES = 12, IMG = 8000 };

/* Un flujo zlib que da n bytes c. */
static uint8_t *repetido(uint8_t c, size_t n, uLongf *largo) {
    uint8_t *llano = (uint8_t *)malloc(n), *z = (uint8_t *)malloc(*largo = compressBound((uLong)n));
    if (!llano || !z) exit(2);
    memset(llano, c, n);
    if (compress2(z, largo, llano, (uLong)n, 1) != Z_OK) exit(2);
    free(llano);
    return z;
}

int main(void) {
    pdf p = {0};
    pdf_arbol(&p, 2, 3, 1);
    for (int i = 0; i < 2; i++)
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 120 120] /Contents 5 0 R"
                       " /Resources << /XObject << /I 6 0 R /F 8 0 R >> >> >>");
    char c[1024];
    int k = 0;
    for (int i = 0; i < VECES; i++)
        k += snprintf(c + k, sizeof(c) - (size_t)k, "q 28 0 0 28 %d %d cm /I Do Q\n", 1 + 30 * (i % 4), 31 + 30 * (i / 4));
    snprintf(c + k, sizeof(c) - (size_t)k, "/F Do");
    pdf_contenido(&p, c);
    uLongf n;
    uint8_t *z = repetido(0, (size_t)IMG * IMG * 3, &n);
    pdf_flujo(&p, z, n, "/Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /DeviceRGB /BitsPerComponent 8"
                        " /Filter /FlateDecode /SMask 7 0 R", IMG, IMG);
    free(z);
    z = repetido(255, (size_t)IMG * IMG, &n);
    pdf_flujo(&p, z, n, "/Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /DeviceGray /BitsPerComponent 8"
                        " /Filter /FlateDecode", IMG, IMG);
    free(z);
    static const char f[] = "0 0 120 28 re f";
    n = compressBound(sizeof(f) - 1);
    z = (uint8_t *)malloc(n);
    if (!z || compress(z, &n, (const Bytef *)f, sizeof(f) - 1) != Z_OK) return 2;
    pdf_flujo(&p, z, n, "/Type /XObject /Subtype /Form /BBox [0 0 120 30] /Filter /FlateDecode");
    free(z);
    pdf_acabar(&p);

    static const uint8_t negro[3] = {0, 0, 0}, blanco[3] = {255, 255, 255};
    static uint8_t px[LADO * LADO * 4];
    bp_doc *d = pdf_abrir(&p);
    for (int i = 0; i < 2; i++) {
        dibujar_igual(d, i, LADO, px);
        for (int j = 0; j < VECES; j++) comprobar_punto(px, LADO, i, 15 + 30 * (j % 4), 45 + 30 * (j / 4), negro, 0);
        comprobar_punto(px, LADO, i, 60, 15, negro, 0);
        comprobar_punto(px, LADO, i, 30, 45, blanco, 0);
    }
    bp_close(d);
    pdf_liberar(&p);
    return resultado("tope_imagenes");
}
