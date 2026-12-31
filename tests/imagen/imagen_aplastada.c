/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de una imagen sesgada tan aplastada que casi es una línea (Kripta Studios; src/imagen/kripta_imagen_borde.inc, bp_ib_caja). Al ajustar a
 * la rejilla sus lados rectos llega más allá de la caja de su cuadrado, y con varios hilos se perdía lo que quedaba fuera de ella: sale
 * igual con cualquier número de hilos y llega a sus dos extremos, suelta y en baldosas. */
#include "prueba.h"

enum { TOPE = 1300, MOSAICOS = 4, OTRAS = 3 };

/* 78,65 x 0,009 puntos, en las cuatro vueltas; las dos últimas, con el sesgo en el otro eje */
static const struct { int giro; const char *cm; } caso[] = {
    {0, "78.65 .00897 1.744662 -.00897 352 123"},   {90, "78.65 .00897 1.744662 -.00897 352 123"},
    {180, "78.65 .00897 1.744662 -.00897 352 123"}, {270, "78.65 .00897 1.744662 -.00897 352 123"},
    {0, "-.00897 1.744662 .00897 78.65 123 352"},   {270, "-.00897 1.744662 .00897 78.65 123 352"},
};
/* Figuras de largo x alto puntos, corridas sesgo de abajo arriba, en filas x columnas baldosas; las impares, de pie. */
static const struct { double x, y, largo, sesgo, alto; int filas, columnas; } mosaico[MOSAICOS] = {
    {90, 300.3, 200, 250, 12, 8, 40}, {90, 300.3, 200, 250, 12, 8, 40}, {110, 210.7, 150, 290, 30, 11, 25}, {110, 210.7, 150, 290, 7, 9, 60}};
enum { CASOS = sizeof(caso) / sizeof(caso[0]), TODAS = CASOS + MOSAICOS + OTRAS };

/* Con los lados de su recorte, a menos de una décima de píxel: una aguja y una de lados rectos; y una de lado recto, pero no del todo. */
static const char *const otra_pagina[OTRAS] = {
    "q 100.02 300 m 300.05 301.02 l 500.1 304.08 l 300.07 303.06 l h W n 200 1 200 3 100.06 300.02 cm /A gs 0 0 .6 rg /I Do Q",
    "q 60 300.27 m 260 300.27 l 520 300.92 l 320 300.92 l h W n 200 0 260 .55 60 300.32 cm /A gs 0 0 .6 rg /I Do Q",
    "q 100 .024 400 -.02 60 300.3 cm /A gs 0 0 .6 rg /I Do Q"};

static void escribir_mosaico(pdf *p, int i) {
    static char texto[80000];
    const double a = mosaico[i].largo / mosaico[i].columnas, c = mosaico[i].sesgo / mosaico[i].filas, d = mosaico[i].alto / mosaico[i].filas;
    size_t n = (size_t)snprintf(texto, sizeof(texto), "/A gs 0 0 .6 rg ");
    for (int k = 0; k < mosaico[i].filas * mosaico[i].columnas; k++) {
        const int fila = k / mosaico[i].columnas, columna = k % mosaico[i].columnas;
        const double x = mosaico[i].x + columna * a + fila * c, y = mosaico[i].y + fila * d;
        n += (size_t)(i % 2 ? snprintf(texto + n, sizeof(texto) - n, "q 0 %.6f %.6f %.6f %.6f %.6f cm /I Do Q\n", a, d, c, y, x)
                            : snprintf(texto + n, sizeof(texto) - n, "q %.6f 0 %.6f %.6f %.6f %.6f cm /I Do Q\n", a, c, d, x, y));
    }
    pdf_contenido(p, texto);
}

int main(void) {
    static const int ancho[] = {300, 600, 900, 1100, TOPE};
    pdf p = {0};
    pdf_arbol(&p, TODAS, 4, 2);
    const uint8_t llena[1] = {0};
    pdf_flujo(&p, llena, sizeof(llena), "/Type /XObject /Subtype /Image /Width 8 /Height 1 /ImageMask true /BitsPerComponent 1 ");
    for (int i = 0; i < TODAS; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 600] /Rotate %d /Contents %d 0 R /Resources << /XObject << /I 3 0 R >>"
                   " /ExtGState << /A << /ca .7 >> >> >> >>", i < CASOS ? caso[i].giro : 0, 5 + 2 * i);
        if (i >= CASOS + MOSAICOS) {
            pdf_contenido(&p, otra_pagina[i - CASOS - MOSAICOS]);
            continue;
        }
        if (i >= CASOS) {
            escribir_mosaico(&p, i - CASOS);
            continue;
        }
        char texto[200];
        snprintf(texto, sizeof(texto), "q /A gs 0 0 .6 rg %s cm /I Do Q", caso[i].cm);
        pdf_contenido(&p, texto);
    }
    pdf_acabar(&p);
    static uint8_t px[TOPE * TOPE * 4], otra[TOPE * TOPE * 4];
    bp_doc *d = pdf_abrir(&p);
    int fuertes = 0;
    for (int i = 0; i < TODAS; i++) {
        for (size_t k = 0; k < sizeof(ancho) / sizeof(ancho[0]); k++) {
            const int w = ancho[k];
            dibujar(d, i, w, w, 1, px);
            for (int hilos = 2; hilos <= 8; hilos *= 2) {
                dibujar(d, i, w, w, hilos, otra);
                COMPROBAR(memcmp(px, otra, (size_t)w * (size_t)w * 4u) == 0, "página %d a %d, distinta con 1 hilo y con %d", i + 1, w, hilos);
            }
            if (i >= CASOS) continue;
            int a = w, b = -1, oscuro = 255; /* a lo largo: de dónde a dónde hay tinta, y la más oscura */
            for (int y = 0; y < w; y++) {
                for (int x = 0; x < w; x++) {
                    const int v = px[((size_t)y * (size_t)w + (size_t)x) * 4u];
                    const int largo = caso[i].giro % 180 == (i < 4 ? 0 : 90) ? x : y;
                    if (v < 255 && largo < a) a = largo;
                    if (v < 255 && largo > b) b = largo;
                    if (v < oscuro) oscuro = v;
                }
            }
            if (b < 0 || oscuro > 200) continue; /* no toca ningún centro: por su cobertura no llega a verse */
            fuertes++;
            const double e = w / 600.0;
            const bool vuelta = i >= 2;
            const double de = (vuelta ? 600.0 - 432.4 : 352.0) * e, hasta = (vuelta ? 248.0 : 432.4) * e;
            COMPROBAR(a <= de + 6.0 && b >= hasta - 6.0, "caso %d a %d: tinta de %d a %d, y la imagen va de %.1f a %.1f", i, w, a, b, de, hasta);
        }
    }
    COMPROBAR(fuertes >= 4, "solo se ve %d veces", fuertes);
    bp_close(d);
    pdf_liberar(&p);
    return resultado("imagen_aplastada");
}
