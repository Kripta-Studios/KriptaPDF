/* SPDX-License-Identifier: AGPL-3.0-only */
/* Una imagen de más de 16 MiB, de las que se leen por filas, ampliada: no deja huecos, ni girada ni oblicua, ni pierde la
 * fila que asoma por el borde de la página; y con un recorte sale lo mismo que sin él. Sale con 0 si todo va bien. */
#include <zlib.h>

#include "prueba.h"

enum { LADO = 400, ANCHO = 20000, ALTO = 1000, TIRAS = 16 };
/* El recorte k: una tira de un píxel. Una fila de la imagen cubre unos ocho, y las tiras pasan por todos ellos. */
#define TIRA(k) (100 + 9 * (k))

static pdf documento(bool tiras, const char *matriz) {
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
    texto c = {0};
    for (int k = 0; k < (tiras ? TIRAS : 1); k++) {
        char o[200];
        const int n = tiras ? snprintf(o, sizeof(o), "q 0 %d %d 1 re W n %s cm /I Do Q\n", TIRA(k), LADO, matriz)
                            : snprintf(o, sizeof(o), "%s cm /I Do", matriz);
        anadir(&c, o, (size_t)n);
    }
    pdf_flujo(&p, c.b, c.n, "%s", "");
    free(c.b);
    pdf_flujo(&p, z, largo, "/Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /DeviceGray /BitsPerComponent 8"
                            " /Filter /FlateDecode", ANCHO, ALTO);
    free(z);
    pdf_acabar(&p);
    return p;
}

static void pintar(bool tiras, const char *matriz, uint8_t *px) {
    pdf p = documento(tiras, matriz);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, 1, px);
    bp_close(d);
    pdf_liberar(&p);
}

int main(void) {
    /* Todas cubren la página: alineada, con el centro de la primera fila fuera; dos cuartos de giro; y oblicua. */
    static const char *const matrices[] = {"400 0 0 8000 0 -7595", "0 400 -8000 0 4000 0", "0 -400 8000 0 -4000 400",
                                           "500 30 -30 8000 -40 -4000"};
    static uint8_t entera[LADO * LADO * 4], trozos[LADO * LADO * 4];
    for (int i = 0; i < 4; i++) {
        pintar(false, matrices[i], entera);
        int huecos = 0;
        for (int k = 0; k < LADO * LADO; k++) huecos += entera[4 * k] > 210;
        COMPROBAR(huecos == 0, "%s: %d huecos", matrices[i], huecos);
        pintar(true, matrices[i], trozos);
        int distintas = 0;
        for (int k = 0; k < TIRAS; k++) {
            const size_t fila = (size_t)(LADO - 1 - TIRA(k)) * LADO * 4;
            distintas += memcmp(entera + fila, trozos + fila, LADO * 4) != 0;
        }
        COMPROBAR(distintas == 0, "%s: %d de %d tiras cambian con el recorte", matrices[i], distintas, (int)TIRAS);
    }
    return resultado("imagen_ampliada");
}
