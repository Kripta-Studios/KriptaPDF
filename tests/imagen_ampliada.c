/* SPDX-License-Identifier: AGPL-3.0-only */
/* Una imagen de más de 16 MiB, de las que se leen por filas, ampliada: no deja huecos, ni girada ni oblicua, ni pierde la
 * fila que asoma por el borde de la página; y con un recorte sale lo mismo que sin él, y con ocho hilos lo mismo que con uno.
 * Pintada quinientas veces sigue saliendo, y reducida en un eje da la media de lo que cae en cada píxel. Lo que cuesta va
 * con lo que se pinta, y no con lo que mide la matriz ni con las filas o columnas que sobran. Sale con 0 si todo va bien. */
#include <time.h>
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

static int lado = LADO; /* píxeles de lado de la página de gris() */

/* Una imagen de w x h grises (muestra), con esa matriz y en `veces` tiras verticales que cubren la página. */
static void gris(int w, int h, uint8_t (*muestra)(int, int), bool comprimida, const char *matriz, int veces, int hilos, uint8_t *px) {
    const size_t n = (size_t)w * (size_t)h;
    uint8_t *llano = (uint8_t *)malloc(n);
    if (!llano) exit(2);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) llano[(size_t)y * (size_t)w + (size_t)x] = muestra(x, y);
    texto z;
    if (comprimida) {
        uLongf largo = compressBound((uLong)n);
        z = (texto){(char *)malloc(largo), 0, largo};
        if (!z.b || compress2((Bytef *)z.b, &largo, llano, (uLong)n, 1) != Z_OK) exit(2);
        z.n = largo;
    } else {
        z = zlib_sin_comprimir((const char *)llano, n);
    }
    free(llano);
    texto c = {0};
    for (int k = 0; k < veces; k++) {
        const double ancho = (double)LADO / veces;
        poner(&c, "q %.4f 0 %.4f %d re W n %s cm /I Do Q\n", k * ancho, ancho, LADO, matriz);
    }
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /I 5 0 R >> >> >>",
               LADO, LADO);
    pdf_flujo(&p, c.b, c.n, "%s", "");
    pdf_flujo(&p, z.b, z.n, "/Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /DeviceGray /BitsPerComponent 8"
                            " /Filter /FlateDecode", w, h);
    free(c.b);
    free(z.b);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, lado, lado, hilos, px);
    bp_close(d);
    pdf_liberar(&p);
}

static uint8_t trama(int x, int y) { return (uint8_t)((x * 37 + y * 91 + x * y) % 200); }
static uint8_t de_cinco_en_cinco(int x, int y) { (void)x; return (uint8_t)(y % 5 * 40); } /* 80 de media */
static uint8_t columnas_de_cinco(int x, int y) { (void)y; return (uint8_t)(x % 5 * 40); }
static uint8_t oscura(int x, int y) { (void)x; (void)y; return 60; }

/* Cuántos píxeles se alejan más de tol del gris v. */
static int lejos(const uint8_t *px, int v, int tol) {
    int n = 0;
    for (int k = 0; k < LADO * LADO; k++) n += abs(px[4 * k] - v) > tol;
    return n;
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
    /* Más de 16 MiB también en el fichero: con varios hilos se infla a trozos, y las filas llegan en cualquier orden. */
    static const char *const giros[] = {"9000 0 0 8000 -4000 -4000", "20000 0 0 -20000 -4000 9000", "0 9000 -8000 0 4000 -4000",
                                        "5200 700 -600 4600 -2000 -2300"};
    for (int i = 0; i < 4; i++) {
        gris(4800, 4000, trama, false, giros[i], 1, 1, entera);
        gris(4800, 4000, trama, false, giros[i], 1, 8, trozos);
        COMPROBAR(memcmp(entera, trozos, sizeof(entera)) == 0, "%s: distinta con 1 y con 8 hilos", giros[i]);
        COMPROBAR(lejos(entera, 100, 110) == 0, "%s: %d huecos", giros[i], lejos(entera, 100, 110));
    }
    /* 500 veces 18 MB: más de lo que se descodifica entero en una página. */
    gris(60000, 300, oscura, true, "400 0 0 400 0 0", 500, 1, entera);
    COMPROBAR(lejos(entera, 60, 0) == 0, "pintada 500 veces faltan %d píxeles", lejos(entera, 60, 0));
    /* Ampliada a lo ancho y con 40 filas por píxel, girada y oblicua. */
    static const char *const reducidas[] = {"0 700 -750 0 575 -150", "900 60 -48 720 -230 -170"};
    for (int i = 0; i < 2; i++) {
        gris(600, 30000, de_cinco_en_cinco, true, reducidas[i], 1, 1, entera);
        COMPROBAR(lejos(entera, 80, 6) == 0, "%s: %d píxeles no son la media", reducidas[i], lejos(entera, 80, 6));
    }
    /* Dos filas de 8,4 millones de columnas, que miden mil millones de puntos de alto: oblicuas, y se ve un trocito. */
    clock_t t0 = clock();
    gris(8400000, 2, oscura, true, "368.4 155.8 -389418342.3 921060994 194709187 -460530375", 1, 1, entera);
    const double enorme = (double)(clock() - t0) / CLOCKS_PER_SEC;
    COMPROBAR(enorme < 3.0, "de mil millones de puntos: %.2f s de CPU", enorme);
    COMPROBAR(lejos(entera, 60, 0) < LADO * LADO, "de mil millones de puntos: no se pinta nada");
    /* 66 filas o columnas, a treinta píxeles cada una, y en el otro eje 200 por píxel, girada 23 grados. */
    enum { GRANDE = 2000 };
    static uint8_t grande[GRANDE * GRANDE * 4];
    lado = GRANDE;
    for (int i = 0; i < 2; i++) {
        t0 = clock();
        gris(i ? 66 : 400000, i ? 400000 : 66, i ? de_cinco_en_cinco : columnas_de_cinco, true,
             "368.4 155.8 -155.8 368.4 93.7 -62", 1, 1, grande);
        const double t = (double)(clock() - t0) / CLOCKS_PER_SEC;
        int malos = 0;
        for (int y = 750; y < 1250; y++) /* el centro de la página, todo dentro */
            for (int x = 750; x < 1250; x++) malos += abs(grande[4 * (y * GRANDE + x)] - 80) > 6;
        COMPROBAR(malos == 0, "densa %d: %d píxeles no son la media", i, malos);
        COMPROBAR(t < 3.0, "densa %d: %.2f s de CPU", i, t);
    }
    return resultado("imagen_ampliada");
}
