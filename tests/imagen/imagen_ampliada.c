/* SPDX-License-Identifier: AGPL-3.0-only */
/* Una imagen de más de 16 MiB, de las que se leen por filas, ampliada: no deja huecos, ni girada ni oblicua, ni pierde la
 * fila que asoma por el borde de la página; y con un recorte sale lo mismo que sin él, y con ocho hilos lo mismo que con uno.
 * Pintada quinientas veces sigue saliendo, y reducida en un eje da la media de lo que cae en cada píxel. Lo que cuesta va
 * con lo que se pinta, y no con lo que mide la matriz ni con las filas o columnas que sobran. El borde de la página no quita
 * nada, el sesgo no descoloca las filas y a una cortada le queda lo que llega, también con ocho hilos. Sale con 0 si todo va
 * bien. */
#include <math.h>
#include <sys/resource.h>
#include <time.h>
#include <zlib.h>

#include "prueba.h"

/* Con un analizador no se comparan ni el tiempo ni la memoria. */
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define ANALIZADOR 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define ANALIZADOR 1
#endif
#endif
#ifndef ANALIZADOR
#define ANALIZADOR 0
#endif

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

static int lado = LADO;   /* píxeles de lado de la página de gris() */
static double llega = 1; /* la parte del flujo que no se ha perdido */
static double alfa = 1;
static bool png = false; /* cada fila, menos la de antes (predictor Up) */

/* Una imagen de w x h grises (muestra), con esa matriz y en `veces` tiras verticales que cubren la página. Los segundos de CPU de
 * dibujarla. */
static double gris(int w, int h, uint8_t (*muestra)(int, int), bool comprimida, const char *matriz, int veces, int hilos, uint8_t *px) {
    const size_t fila = (size_t)w + (png ? 1u : 0u), n = fila * (size_t)h;
    uint8_t *llano = (uint8_t *)malloc(n);
    if (!llano) exit(2);
    for (int y = 0; y < h; y++) {
        uint8_t *f = llano + (size_t)y * fila;
        if (png) *f++ = 2;
        for (int x = 0; x < w; x++) f[x] = (uint8_t)(muestra(x, y) - (png && y > 0 ? muestra(x, y - 1) : 0));
    }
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
    z.n = (size_t)((double)z.n * llega);
    texto c = {0};
    for (int k = 0; k < veces; k++) {
        const double ancho = (double)LADO / veces;
        poner(&c, "q /G gs %.4f 0 %.4f %d re W n %s cm /I Do Q\n", k * ancho, ancho, LADO, matriz);
    }
    char columnas[80];
    snprintf(columnas, sizeof(columnas), " /DecodeParms << /Predictor 12 /Columns %d >>", w);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /I 5 0 R >>"
                   " /ExtGState << /G << /ca %.2f >> >> >> >>", LADO, LADO, alfa);
    pdf_flujo(&p, c.b, c.n, "%s", "");
    pdf_flujo(&p, z.b, z.n, "/Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /DeviceGray /BitsPerComponent 8"
                            " /Filter /FlateDecode%s", w, h, png ? columnas : "");
    free(c.b);
    free(z.b);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    const clock_t t0 = clock();
    dibujar(d, 0, lado, lado, hilos, px);
    const double cpu = (double)(clock() - t0) / CLOCKS_PER_SEC;
    bp_close(d);
    pdf_liberar(&p);
    return cpu;
}

static uint8_t trama(int x, int y) { return (uint8_t)((x * 37 + y * 91 + x * y) % 200); }
static uint8_t de_cinco_en_cinco(int x, int y) { (void)x; return (uint8_t)(y % 5 * 40); } /* 80 de media */
static uint8_t columnas_de_cinco(int x, int y) { (void)y; return (uint8_t)(x % 5 * 40); }
static uint8_t a_franjas(int x, int y) { (void)y; return (uint8_t)(40 + x * 1000 / 4000 % 2 * 150); }
static uint8_t oscura(int x, int y) { (void)x; (void)y; return 60; }

/* Cuántos píxeles se alejan más de tol del gris v. */
static int lejos(const uint8_t *px, int v, int tol) {
    int n = 0;
    for (int k = 0; k < LADO * LADO; k++) n += abs(px[4 * k] - v) > tol;
    return n;
}

/* La media de a_franjas (4000 columnas) en el píxel (px, py), con esa matriz; negativa si la imagen no lo llena. */
static double media_franjas(const double m[6], int px, int py) {
    double s = 0.0;
    for (int k = 0; k < 256; k++) {
        const double x = px + (k % 16 + 0.5) / 16 - m[4], y = LADO - (py + (k / 16 + 0.5) / 16) - m[5];
        const double det = m[0] * m[3] - m[1] * m[2], u = (m[3] * x - m[2] * y) / det, v = (m[0] * y - m[1] * x) / det;
        if (u < 0.0 || u >= 1.0 || v < 0.0 || v >= 1.0) return -1.0;
        s += a_franjas((int)(u * 4000), 0);
    }
    return s / 256;
}

/* El máximo de memoria del proceso hasta ahora, en MB. */
static double megas(void) {
    struct rusage r;
    getrusage(RUSAGE_SELF, &r);
#ifdef __APPLE__
    return (double)r.ru_maxrss / 1048576.0;
#else
    return (double)r.ru_maxrss / 1024.0;
#endif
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
    /* Y si ocupa poco en el fichero la infla un hilo y la pintan varios, por vueltas: también oblicua con las filas juntadas de
     * muchas en muchas, con alfa, con predictor y cortada. */
    static const char *const poco[] = {"9000 0 0 8000 -4000 -4000", "430 0 0 -4100 -10 4000", "0 9000 -8000 0 4000 -4000",
                                       "5200 700 -600 4600 -2000 -2300", "900 60 -48 720 -230 -170"};
    alfa = 0.5;
    for (int i = 0; i < 10; i++) {
        const int w = i % 5 == 4 ? 600 : 4800, h = i % 5 == 4 ? 30000 : 4000;
        png = i >= 5;
        llega = i % 5 == 1 ? 0.6 : 1;
        gris(w, h, trama, true, poco[i % 5], 1, 1, entera);
        COMPROBAR(llega < 1 || lejos(entera, 180, 60) == 0, "%s: %d huecos", poco[i % 5], lejos(entera, 180, 60));
        for (int hilos = 2; hilos <= 8; hilos += 3) {
            gris(w, h, trama, true, poco[i % 5], 1, hilos, trozos);
            COMPROBAR(memcmp(entera, trozos, sizeof(entera)) == 0, "%s%s: distinta con 1 y con %d hilos", poco[i % 5],
                      png ? ", con predictor" : "", hilos);
        }
    }
    png = false;
    llega = alfa = 1;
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
    COMPROBAR(ANALIZADOR || enorme < 3.0, "de mil millones de puntos: %.2f s de CPU", enorme);
    COMPROBAR(lejos(entera, 60, 0) < LADO * LADO, "de mil millones de puntos: no se pinta nada");
    /* Dos filas de 2^24 columnas con mucho sesgo: se ven todas, pero de cada línea, unos cientos. */
    gris(1 << 24, 2, oscura, true, "0 1 -1 0 0 0", 1, 1, entera); /* lo que cuesta sin contar cómo se pinta */
    const double antes = megas();
    gris(1 << 24, 2, oscura, true, "9000000 2 -9000000 300 150 0", 1, 1, entera);
    COMPROBAR(ANALIZADOR || megas() - antes < 150.0, "sesgada: %.0f MB más", megas() - antes);
    /* 100000 filas en 1,2 puntos: asoman 0,15 por arriba, y es una línea entera. */
    gris(400, 100000, oscura, true, "280 0.0001 -0.0001 1.2 10 399.85", 1, 1, entera);
    int asoma = 0;
    for (int x = 0; x < LADO; x++) asoma += entera[4 * x] != 255;
    COMPROBAR(asoma >= 279 && asoma <= 281, "fina que asoma: %d píxeles de 280", asoma);
    /* Mil franjas de columnas de tres píxeles, y las filas corridas ocho veces lo que miden de alto. */
    static const double sesgo[6] = {3000, 20, 800, 105.333333, -1900, 90};
    gris(4000, 20000, a_franjas, true, "3000 20 800 105.333333 -1900 90", 1, 1, entera);
    int corridos = 0, llenos = 0;
    for (int k = 0; k < LADO * LADO; k++) {
        const double v = media_franjas(sesgo, k % LADO, k / LADO);
        llenos += v >= 0.0;
        corridos += v >= 0.0 && fabs(entera[4 * k] - v) > 30.0;
    }
    COMPROBAR(llenos > 20000 && corridos == 0, "con sesgo: %d píxeles de %d no son la media", corridos, llenos);
    /* Cortada, con ocho hilos sale lo mismo que con uno, y con alfa no se pinta dos veces: oblicua, reducida, reducida y
     * boca abajo, ampliada, de lado. */
    static const char *const cortadas[] = {"5200 700 -600 4600 -2000 -2300", "360 0 0 380 20 10", "360 0 0 -380 20 390",
                                           "5200 0 0 9000 -2000 -8000", "0 380 -360 0 380 10"};
    alfa = 0.5;
    for (int i = 0; i < (int)(sizeof(cortadas) / sizeof(cortadas[0])); i++) {
        llega = i % 2 ? 0.9 : 0.5;
        gris(4800, 8000, trama, false, cortadas[i], 1, 1, entera);
        gris(4800, 8000, trama, false, cortadas[i], 1, 8, trozos);
        int queda = 0;
        for (int k = 0; k < LADO * LADO; k++) queda += entera[4 * k] != 255;
        COMPROBAR(queda > LADO * LADO / 10, "cortada %d: solo quedan %d píxeles", i, queda);
        COMPROBAR(memcmp(entera, trozos, sizeof(entera)) == 0, "cortada %d: distinta con 1 y con 8 hilos", i);
    }
    llega = alfa = 1;
    /* 66 filas o columnas, a treinta píxeles cada una, y en el otro eje 200 por píxel, girada 23 grados. */
    enum { GRANDE = 2000 };
    static uint8_t grande[GRANDE * GRANDE * 4];
    lado = GRANDE;
    for (int i = 0; i < 2; i++) {
        double t[2] = {0}; /* así y con un cuarto de vuelta justo: la mejor de tres, a vueltas alternas */
        for (int v = 0; v < (ANALIZADOR ? 1 : 3); v++) {
            for (int k = 1; k >= 0; k--) {
                const double s = gris(i ? 66 : 400000, i ? 400000 : 66, i ? de_cinco_en_cinco : columnas_de_cinco, true,
                                      k ? "0 400 -400 0 400 0" : "368.4 155.8 -155.8 368.4 93.7 -62", 1, 1, grande);
                if (v == 0 || s < t[k]) t[k] = s;
            }
        }
        if (getenv("PRUEBA_VER")) printf("densa %d: %.3f s y %.3f, %.2f veces\n", i, t[0], t[1], t[0] / t[1]);
        int malos = 0;
        for (int y = 750; y < 1250; y++) /* el centro de la página, todo dentro */
            for (int x = 750; x < 1250; x++) malos += abs(grande[4 * (y * GRANDE + x)] - 80) > 6;
        COMPROBAR(malos == 0, "densa %d: %d píxeles no son la media", i, malos);
        COMPROBAR(ANALIZADOR || (t[0] < (i ? 7.0 : 12.0) * t[1] + 0.1 && t[0] < 15.0),
                  "densa %d: %.2f s de CPU, y con un cuarto de vuelta %.2f", i, t[0], t[1]);
    }
    return resultado("imagen_ampliada");
}
