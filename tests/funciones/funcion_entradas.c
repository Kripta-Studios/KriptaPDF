/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de funciones muestreadas de muchas entradas (Kripta Studios; ISO 32000-1, 7.10.2 y 8.6.6.5): la que pasa a RGB un DeviceN de 12,
 * 13, 16, 17 y 32 tintas. Hay que interpolar entre las muestras vecinas en todas las entradas, y no quedarse con la más cercana. Las
 * muestras son la media de las tintas que varían, su producto y (1 - el producto de 1 - 2t) / 2, que interpolando salen exactas.
 * En un relleno, en una imagen y en un degradado, con 1 y 8 hilos. También con 16 y 17 tintas a la vez
 * entre dos muestras, y con tres muestras en la primera. Sale con 0 si todo va bien. */
#include "prueba.h"

#include <math.h>

enum { LADO = 60, NCASOS = 7 };
typedef struct {
    int n, varian, cada; /* tintas; las que tienen dos muestras (las demás, una); una de cada tantas */
    int bits;            /* por muestra */
    int primera;         /* muestras de la primera entrada, 2 o 3: con 3, las vecinas de un color no van seguidas */
    double t[17];
} caso;

int main(void) {
    static const caso casos[NCASOS] = {
        {12, 12, 1, 8, 2, {0.3, 0.8, 0.9, 0.95, 0.9, 0.85, 0.9, 0.95, 0.9, 0.9, 0.95, 0.9}},
        {13, 13, 1, 8, 2, {0.3, 0.8, 0.9, 0.95, 0.9, 0.85, 0.9, 0.95, 0.9, 0.9, 0.95, 0.9, 0.9}},
        {16, 16, 1, 16, 2, {0.2, 0.9, 0.9, 0.95, 0.9, 0.95, 0.9, 0.95, 0.9, 0.9, 0.95, 0.9, 0.9, 0.95, 0.95, 0.9}},
        {17, 17, 1, 8, 2, {0.4, 0.9, 0.9, 0.95, 0.9, 0.95, 0.9, 0.95, 0.9, 0.9, 0.002, 0.9, 0.9, 0.95, 0.95, 0.9, 0.7}},
        {32, 3, 13, 8, 2, {0.4, 0.7, 0.8}}, /* la última que varía es la 27 */
        {32, 16, 2, 4, 2, {0.2, 0.9, 0.9, 0.95, 0.9, 0.95, 0.9, 0.95, 0.9, 0.9, 0.95, 0.9, 0.9, 0.95, 0.95, 0.9}},
        {16, 16, 1, 8, 3, {0.3, 0.7, 0.8, 0.85, 0.7, 0.8, 0.9, 0.75, 0.9, 0.8, 0.7, 0.9, 0.85, 0.9, 0.8, 0.7}},
    };
    pdf doc = {0};
    pdf_arbol(&doc, NCASOS, 3, 6);
    double espera[NCASOS][3];
    for (int q = 0; q < NCASOS; q++) {
        const caso *c = &casos[q];
        const int o = 3 + 6 * q;
        texto tintas = {0}, dominio = {0}, tam = {0}, img = {0}, pinta = {0}, c0 = {0};
        double media = 0, todas = 1, signo = 1;
        for (int i = 0; i < c->n; i++) {
            const int v = i % c->cada == 0 && i / c->cada < c->varian ? i / c->cada : -1;
            const uint8_t b = v < 0 ? 77 : (uint8_t)(c->t[v] * 255.0 + 0.5);
            const double t = b / 255.0;
            poner(&tintas, "/T%d ", i);
            poner(&dominio, "0 1 ");
            poner(&tam, "%d ", v < 0 ? 1 : i == 0 ? c->primera : 2);
            poner(&c0, "%.6f ", t);
            if (v < 0) continue;
            media += t / c->varian;
            todas *= t;
            signo *= 1.0 - 2.0 * t;
        }
        for (int k = 0; k < 4; k++)
            for (int i = 0; i < c->n; i++) {
                const int v = i % c->cada == 0 && i / c->cada < c->varian ? i / c->cada : -1;
                poner(&img, "%02x", v < 0 ? 77 : (unsigned)(c->t[v] * 255.0 + 0.5));
            }
        poner(&img, ">");
        espera[q][0] = media;
        espera[q][1] = todas;
        espera[q][2] = (1.0 - signo) / 2.0;
        pdf_objeto(&doc, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 60 60] /Contents %d 0 R /Resources << /ColorSpace << /C %d 0 R >>"
                   " /XObject << /I %d 0 R >> /Shading << /S %d 0 R >> >> >>", o + 1, o + 2, o + 4, o + 5);
        poner(&pinta, "/C cs %s scn 0 0 60 20 re f q 60 0 0 20 0 20 cm /I Do Q 0 40 60 20 re W n /S sh", c0.b);
        pdf_contenido(&doc, pinta.b);
        pdf_objeto(&doc, "[/DeviceN [%s] /DeviceRGB %d 0 R]", tintas.b, o + 3);
        const size_t nm = (size_t)c->primera << (c->varian - 1), bytes = (nm * 3u * (size_t)c->bits + 7u) / 8u;
        uint8_t *m = (uint8_t *)calloc(bytes, 1);
        if (!m) return 2;
        const unsigned tope = (1u << c->bits) - 1u;
        size_t bit = 0;
        for (size_t i = 0; i < nm; i++) {
            const size_t p = (size_t)c->primera; /* las primeras van más deprisa */
            double suma = (double)(i % p) / (double)(p - 1), todo = suma, giro = 1.0 - 2.0 * suma;
            for (int k = 0; k < c->varian - 1; k++) {
                const double alta = (double)((i / p >> k) & 1u);
                suma += alta;
                todo *= alta;
                giro *= 1.0 - 2.0 * alta;
            }
            const unsigned v[3] = {(unsigned)(suma / c->varian * tope + 0.5), (unsigned)(todo * tope + 0.5), (unsigned)((1.0 - giro) / 2.0 * tope + 0.5)};
            for (int j = 0; j < 3; j++)
                for (int k = c->bits - 1; k >= 0; k--, bit++)
                    if ((v[j] >> k) & 1u) m[bit / 8] |= (uint8_t)(0x80u >> (bit % 8));
        }
        pdf_flujo(&doc, m, bytes, "/FunctionType 0 /Domain [%s] /Range [0 1 0 1 0 1] /Size [%s] /BitsPerSample %d", dominio.b, tam.b, c->bits);
        pdf_flujo(&doc, img.b, img.n, "/Type /XObject /Subtype /Image /Width 2 /Height 2 /BitsPerComponent 8 /Filter /ASCIIHexDecode /ColorSpace %d 0 R", o + 2);
        pdf_objeto(&doc, "<< /ShadingType 2 /ColorSpace %d 0 R /Coords [0 0 60 0] /Function << /FunctionType 2 /Domain [0 1] /N 1 /C0 [%s] /C1 [%s] >> >>",
                   o + 2, c0.b, c0.b);
        free(m);
        free(tintas.b);
        free(dominio.b);
        free(tam.b);
        free(img.b);
        free(pinta.b);
        free(c0.b);
    }
    pdf_acabar(&doc);
    bp_doc *d = pdf_abrir(&doc);
    static uint8_t px[LADO * LADO * 4];
    for (int q = 0; q < NCASOS; q++) {
        dibujar_hilos(d, q, LADO, px);
        uint8_t e[3];
        for (int j = 0; j < 3; j++) e[j] = (uint8_t)(espera[q][j] * 255.0 + 0.5);
        const int tol = casos[q].bits == 4 ? 5 : 2; /* con 4 bits, la media ya va redondeada en las muestras */
        for (int y = 10; y < LADO; y += 20) comprobar_punto(px, LADO, q, 30, y, e, tol);
    }
    bp_close(d);
    pdf_liberar(&doc);
    return resultado("funcion_entradas");
}
