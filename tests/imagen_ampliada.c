/* SPDX-License-Identifier: AGPL-3.0-only */
/* Una imagen de más de 16 MiB, de las que se leen por filas, ampliada: no deja huecos, ni girada ni oblicua, ni pierde la
 * fila que asoma por el borde de la página; y con un recorte sale lo mismo que sin él. Sale con 0 si todo va bien. */
#include <zlib.h>

#include "prueba.h"

enum { LADO = 400, ANCHO = 20000, ALTO = 1000 };

static pdf documento(const char *antes, const char *matriz) {
    const size_t n = (size_t)ANCHO * ALTO;
    uint8_t *llano = (uint8_t *)malloc(n);
    uLongf largo = compressBound((uLong)n);
    uint8_t *z = (uint8_t *)malloc(largo);
    if (!llano || !z) exit(2);
    for (int y = 0; y < ALTO; y++) memset(llano + (size_t)y * ANCHO, 40 + y % 5 * 40, ANCHO); /* nunca blanco */
    if (compress2(z, &largo, llano, (uLong)n, 1) != Z_OK) exit(2);
    free(llano);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /I 5 0 R >> >> >>",
               LADO, LADO);
    char c[200];
    snprintf(c, sizeof(c), "%s %s cm /I Do", antes, matriz);
    pdf_contenido(&p, c);
    pdf_flujo(&p, z, largo, "/Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /DeviceGray /BitsPerComponent 8"
                            " /Filter /FlateDecode", ANCHO, ALTO);
    free(z);
    pdf_acabar(&p);
    return p;
}

static void pintar(const char *antes, const char *matriz, uint8_t *px) {
    pdf p = documento(antes, matriz);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, 1, px);
    bp_close(d);
    pdf_liberar(&p);
}

int main(void) {
    /* Todas cubren la página: alineada, con el centro de la primera fila fuera; dos cuartos de giro; y oblicua. */
    static const char *const matrices[] = {"400 0 0 8000 0 -7595", "0 400 -8000 0 4000 0", "0 -400 8000 0 -4000 400",
                                           "500 30 -30 8000 -40 -4000"};
    static uint8_t entera[LADO * LADO * 4], trozo[LADO * LADO * 4];
    for (int i = 0; i < 4; i++) {
        pintar("", matrices[i], entera);
        int huecos = 0;
        for (int k = 0; k < LADO * LADO; k++) huecos += entera[4 * k] > 210;
        COMPROBAR(huecos == 0, "%s: %d huecos", matrices[i], huecos);
        pintar("100 103 200 3 re W n", matrices[i], trozo); /* tres filas: menos de las ocho que cubre una de la imagen */
        int distintos = 0;
        for (int y = LADO - 106; y < LADO - 103; y++)
            distintos += memcmp(entera + 4 * (y * LADO + 100), trozo + 4 * (y * LADO + 100), 4 * 200) != 0;
        COMPROBAR(distintos == 0, "%s: %d filas cambian con el recorte", matrices[i], distintos);
    }
    return resultado("imagen_ampliada");
}
