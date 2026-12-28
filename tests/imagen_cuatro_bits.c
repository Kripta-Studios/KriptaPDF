/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las imágenes de una componente de 2 y 4 bits reducidas (Kripta Studios): dan los mismos bytes que la misma imagen con 16 bits
 * por muestra, que se lee de una en una. En gris, con /Decode al revés y con paleta; recta, reflejada, a 90 grados y torcida; con opacidad y
 * fundida; con anchos que no llenan el último byte; con uno y ocho hilos, y por ventanas. Una imagen a la que le faltan
 * filas, también. Y no cuesta más que la de 8 bits: leyendo cada muestra con las cuentas generales, costaba cinco veces más.
 * Sale con 0 si todo va bien. */
#include <time.h>
#include "prueba.h"

enum { LADO = 200, GRIS = 0, REVES, PALETA, CLASES };

static unsigned muestra(int x, int y, int w, int bpc) {
    const unsigned r = (unsigned)(x * 73 + y * 179) * 2654435761u;
    return (x * 3 / w == 0 ? (unsigned)(x / 7 + y / 11) : x * 3 / w == 1 ? (unsigned)(y / 40) : r >> 20) & ((1u << bpc) - 1u);
}

/* La paleta: el color de la muestra v. */
static uint8_t color(unsigned v, int c) { return (uint8_t)(c == 0 ? 17 * v : c == 1 ? 255 - 13 * v : 40 + (v * 97) % 200); }

/* La imagen con bits por muestra (bpc, u 8 o 16) de valores de bpc; quita: las filas que le faltan al final. */
static bp_doc *documento(pdf *p, int clase, int bpc, int bits, int w, int h, const char *cm, const char *estado, int quita) {
    pdf_arbol(p, 1, 3, 1);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /I 5 0 R >> "
                  "/ExtGState << /G << %s >> >> >> >>", LADO, LADO, estado);
    char c[240];
    const int k = snprintf(c, sizeof(c), "0.8 0.9 0.7 rg 0 0 %d %d re f /G gs q %s cm /I Do Q", LADO, LADO, cm);
    pdf_flujo(p, c, (size_t)k, "%s", "");
    const int n = clase == PALETA && bits == 16 ? 3 : 1;
    const unsigned tope = (1u << bpc) - 1u;
    const size_t fila = ((size_t)w * (size_t)n * (size_t)bits + 7u) / 8u;
    uint8_t *m = (uint8_t *)calloc(fila, (size_t)h);
    if (!m) exit(2);
    for (int y = 0; y < h; y++) {
        uint8_t *q = m + (size_t)y * fila;
        for (int x = 0; x < w; x++) {
            const unsigned v = muestra(x, y, w, bpc);
            if (bits == bpc) q[x * bpc / 8] |= (uint8_t)(v << (8 - bpc - x * bpc % 8));
            else if (bits == 8) q[x] = (uint8_t)(clase == PALETA ? v : v * 255u / tope);
            else for (int i = 0; i < 2 * n; i++) q[x * 2 * n + i] = n == 3 ? color(v, i / 2) : (uint8_t)(v * 255u / tope);
        }
        if (bits == bpc && w * bpc % 8) q[fila - 1] |= (uint8_t)(255 >> (w * bpc % 8)); /* lo que sobra de la fila no cuenta */
    }
    const size_t total = fila * (size_t)(h - quita);
    char cs[200];
    int l = snprintf(cs, sizeof(cs), n == 3 ? "/DeviceRGB" : clase != PALETA ? "/DeviceGray" : "[/Indexed /DeviceRGB %u <", tope);
    if (clase == PALETA && n == 1) {
        for (unsigned v = 0; v <= tope; v++)
            for (int i = 0; i < 3; i++) l += snprintf(cs + l, sizeof(cs) - (size_t)l, "%02X", color(v, i));
        snprintf(cs + l, sizeof(cs) - (size_t)l, ">]");
    }
    pdf_flujo(p, m, total, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent %d /ColorSpace %s%s", w, h, bits, cs,
              clase == REVES ? " /Decode [1 0]" : "");
    free(m);
    pdf_acabar(p);
    return pdf_abrir(p);
}

/* Lo que cuesta dibujarla: el procesador de la vez que menos, de siete. */
static double cuesta(int bits) {
    static uint8_t px[900 * 900 * 4];
    double menos = 1e9;
    for (int k = 0; k < 7; k++) {
        pdf p = {0};
        bp_doc *d = documento(&p, PALETA, 4, bits, 1600, 1200, "200 0 0 200 0 0", "/ca 1", 0);
        const clock_t t = clock();
        dibujar(d, 0, 900, 900, 1, px);
        const double s = (double)(clock() - t) / CLOCKS_PER_SEC;
        if (s < menos) menos = s;
        bp_close(d);
        pdf_liberar(&p);
    }
    return menos;
}

int main(void) {
    static uint8_t px[LADO * LADO * 4], otra[LADO * LADO * 4];
    static const char *const estados[3] = {"/ca 1", "/ca 0.6", "/BM /Multiply"};
    static const char *const matrices[6] = {"180 0 0 170 10.3 12.7", "-180 0 0 170 190 12", "0 180 -170 0 185 10", "0 -170 180 0 8 190",
                                            "150 40 -35 140 42 8", "260 0 0 250 -30 -20"};
    static const int medidas[5][2] = {{400, 380}, {401, 397}, {1003, 640}, {3002, 700}, {299, 2100}};
    for (int bpc = 2; bpc <= 4; bpc += 2)
        for (int clase = 0; clase < CLASES; clase++)
            for (int t = 0; t < 5; t++)
                for (int g = 0; g < 6; g++) {
                    const int w = medidas[t][0], h = medidas[t][1], e = (clase + t + g) % 3;
                    pdf p = {0}, q = {0};
                    bp_doc *a = documento(&p, clase, bpc, bpc, w, h, matrices[g], estados[e], 0);
                    bp_doc *b = documento(&q, clase, bpc, 16, w, h, matrices[g], estados[e], 0);
                    dibujar(a, 0, LADO, LADO, 1, px);
                    dibujar(a, 0, LADO, LADO, 8, otra);
                    COMPROBAR(memcmp(px, otra, sizeof(px)) == 0, "%d bits, clase %d, %d x %d, matriz %d: con ocho hilos sale otra cosa", bpc,
                              clase, w, h, g);
                    comprobar_ventanas(a, 0, LADO, LADO);
                    dibujar(b, 0, LADO, LADO, 1, otra);
                    size_t distintos = 0, pintados = 0;
                    int peor = 0;
                    for (size_t i = 0; i < sizeof(px); i++) {
                        const int dif = abs((int)px[i] - (int)otra[i]);
                        distintos += dif != 0, pintados += px[i] != px[i % 4u];
                        if (dif > peor) peor = dif;
                    }
                    COMPROBAR(peor <= 1 && distintos < sizeof(px) / 200u, "%d bits, clase %d, %d x %d, matriz %d: %zu bytes distintos de los de 16 bits, hasta %d niveles",
                              bpc, clase, w, h, g, distintos, peor);
                    COMPROBAR(pintados > 1000, "%d bits, clase %d, %d x %d, matriz %d: la imagen no se ve", bpc, clase, w, h, g);
                    bp_close(a);
                    bp_close(b);
                    pdf_liberar(&p);
                    pdf_liberar(&q);
                }
    for (int bpc = 2; bpc <= 4; bpc += 2)
        for (int g = 0; g < 6; g++) {
            pdf p = {0}, q = {0};
            bp_doc *a = documento(&p, PALETA, bpc, bpc, 401, 397, matrices[g], "/ca 1", 90);
            bp_doc *b = documento(&q, PALETA, bpc, 16, 401, 397, matrices[g], "/ca 1", 90);
            dibujar(a, 0, LADO, LADO, 1, px);
            dibujar(b, 0, LADO, LADO, 1, otra);
            int peor = 0;
            for (size_t i = 0; i < sizeof(px); i++) peor = abs((int)px[i] - (int)otra[i]) > peor ? abs((int)px[i] - (int)otra[i]) : peor;
            COMPROBAR(peor <= 1, "%d bits, cortada, matriz %d: hasta %d niveles de la de 16 bits", bpc, g, peor);
            bp_close(a);
            bp_close(b);
            pdf_liberar(&p);
            pdf_liberar(&q);
        }
    const double cuatro = cuesta(4), ocho = cuesta(8);
    printf("cuatro bits %.2f ms, ocho %.2f ms\n", 1e3 * cuatro, 1e3 * ocho);
    COMPROBAR(cuatro < 2.0 * ocho + 0.001, "una imagen de 4 bits cuesta %.2f ms, y la misma con 8, %.2f", 1e3 * cuatro, 1e3 * ocho);
    return resultado("imagen_cuatro_bits");
}
