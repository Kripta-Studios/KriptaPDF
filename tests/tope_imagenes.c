/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de una página con más de 2 GiB de imágenes descomprimidas en muy pocos bytes de fichero (Kripta Studios): una
 * imagen Flate de 8000 x 8000 con su /SMask, pintada doce veces, sale las doce, y también el formulario comprimido que va
 * detrás. Las dos páginas son iguales: el tope empieza de nuevo en cada una. Y lo que el flujo da de más, en una imagen
 * pequeña o entre dos filtros, no se infla cada vez que se pinta. Sale con 0 si todo va bien. */
#include <time.h>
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

/* CPU de pintar veces veces una imagen de 10 x 10 cuyo flujo se infla a 512 MiB. Con cadena, esos 512 MiB los da el
 * primero de dos filtros, y el segundo saca de ellos los 100 bytes de la imagen. */
static double bomba(bool cadena, int veces) {
    enum { GRANDE = 512 << 20 };
    uint8_t *llano = (uint8_t *)calloc(GRANDE, 1), muestras[100] = {0};
    uLongf n = compressBound(GRANDE), m = 1000;
    uint8_t *z = (uint8_t *)malloc(n);
    if (!llano || !z) exit(2);
    if (cadena && compress(llano, &m, muestras, sizeof(muestras)) != Z_OK) exit(2);
    if (compress2(z, &n, llano, GRANDE, 1) != Z_OK) exit(2);
    free(llano);
    texto c = {0};
    for (int i = 0; i < veces; i++) anadir(&c, "q 90 0 0 90 9 9 cm /I Do Q\n", 27);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 120 120] /Contents 4 0 R /Resources << /XObject << /I 5 0 R >> >> >>");
    pdf_flujo(&p, c.b, c.n, "%s", "");
    pdf_flujo(&p, z, n, "/Type /XObject /Subtype /Image /Width 10 /Height 10 /ColorSpace /DeviceGray /BitsPerComponent 8"
                        " /Filter %s", cadena ? "[/FlateDecode /FlateDecode]" : "/FlateDecode");
    free(z);
    free(c.b);
    pdf_acabar(&p);
    static const uint8_t negro[3] = {0, 0, 0};
    static uint8_t px[LADO * LADO * 4];
    bp_doc *d = pdf_abrir(&p);
    const clock_t t0 = clock();
    dibujar(d, 0, LADO, LADO, 1, px);
    const double t = (double)(clock() - t0) / CLOCKS_PER_SEC;
    comprobar_punto(px, LADO, 0, 60, 60, negro, 0);
    bp_close(d);
    pdf_liberar(&p);
    return t;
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
    /* de las treinta y dos veces se inflan cuatro, los 2 GiB de la página; sin contarlo bien, dieciséis o todas */
    for (int cadena = 0; cadena < 2; cadena++) {
        const double una = bomba(cadena, 1), todas = bomba(cadena, 32);
        COMPROBAR(todas <= 6 * una + 0.05, "%s: %.2f s de CPU pintada 32 veces y %.2f una", cadena ? "cadena" : "imagen", todas, una);
    }
    return resultado("tope_imagenes");
}
