/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las máscaras de 1 bit más finas que su imagen (Kripta Studios), como las de un escaneo por capas: el alfa de cada
 * píxel se cuenta por bits. Con la misma máscara en 8 bits se suma muestra a muestra, así que el dibujo ha de ser el mismo byte a
 * byte: /SMask, con /Decode [1 0] y /Mask de plantilla; recta, reflejada, a 90 grados y torcida; con varias reducciones, también a
 * saltos; entera y cortada, y con uno y ocho hilos. La imagen, más pequeña que el dibujo o, también ella, reducida. Y con la
 * máscara de la medida de la imagen, que se salta lo que no se ve: en 1 y en 8 bits, como en 2, que lo mira todo. Sale con 0 si todo
 * va bien. */
#include "prueba.h"

enum { LADO = 200, SUAVE = 0, REVES, PLANTILLA, CLASES };

/* Letras, manchas, trama fina y ruido; o, en casi_nada, filas vacías, letras sueltas y alguna fila entera. */
static bool casi_nada;
static int bit(int x, int y, int ancho) {
    if (casi_nada) {
        if (y % 40 < 17) return 0;
        if (y % 40 == 39) return 1;
        const unsigned letra = (unsigned)(x / 13 * 31 + y / 40 * 17) * 2654435761u >> 28;
        return x < 3 || x > ancho - 2 || (letra < 5 && x % 13 > 4 && (x + y) % 5 < 2);
    }
    const int zona = x * 4 / ancho;
    if (zona == 0) return (x / 7 + y / 11) % 3 == 0;
    if (zona == 1) return y % 97 < 90;
    if (zona == 2) return (x + y) & 1;
    return (int)(((unsigned)(x * 73 + y * 179) * 2654435761u) >> 31);
}

static bp_doc *documento(pdf *p, int clase, int bits, int w, int h, bool cortada, const char *cm, int iw, int ih) {
    pdf_arbol(p, 1, 3, 1);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /I 5 0 R >> >> >>", LADO, LADO);
    char c[200];
    const int k = snprintf(c, sizeof(c), "0.8 0.9 0.7 rg 0 0 %d %d re f q %s cm /I Do Q", LADO, LADO, cm);
    pdf_flujo(p, c, (size_t)k, "%s", "");
    static uint8_t color[1201 * 900 * 3];
    const size_t bytes = (size_t)iw * (size_t)ih * 3u;
    for (size_t i = 0; i < bytes; i++) color[i] = (uint8_t)(i * 37u % 200u);
    const bool plantilla = clase == PLANTILLA && bits == 1;
    pdf_flujo(p, color, bytes, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace /DeviceRGB /%s 6 0 R", iw, ih,
              plantilla ? "Mask" : "SMask");
    const size_t fila = ((size_t)w * (size_t)bits + 7u) / 8u;
    const int filas = cortada ? h * 3 / 4 : h;
    uint8_t *m = (uint8_t *)calloc(fila, (size_t)h);
    if (!m) exit(2);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            const int b = bit(x, y, w); /* en una plantilla, lo que se pinta va a cero (8.9.6.2) */
            if (bits == 2) m[(size_t)y * fila + (size_t)x / 4u] |= (uint8_t)(3 * b << (6 - x % 4 * 2));
            else if (bits == 1) m[(size_t)y * fila + (size_t)x / 8u] |= (uint8_t)((plantilla ? !b : b) << (7 - x % 8));
            else m[(size_t)y * fila + (size_t)x] = b ? 255 : 0;
        }
        if (bits == 1 && w % 8) m[(size_t)y * fila + (size_t)w / 8u] |= (uint8_t)(255 >> (w % 8)); /* lo que sobra de la fila no cuenta */
    }
    pdf_flujo(p, m, fila * (size_t)filas, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent %d %s %s", w, h, bits,
              plantilla ? "/ImageMask true" : "/ColorSpace /DeviceGray", clase == REVES ? "/Decode [1 0]" : "");
    free(m);
    pdf_acabar(p);
    return pdf_abrir(p);
}

int main(void) {
    static uint8_t px[LADO * LADO * 4], otra[LADO * LADO * 4];
    static const int medidas[][2] = {{230, 401}, {617, 700}, {1201, 900}, {2407, 2100}, {3600, 1500}};
    static const char *const matrices[] = {"170.3 0 0 160.7 11.1 20.2", "170 0 0 -160 15 185", "-260 0 0 230 220 -20", "0 171 -165 0 180 12",
                                           "120 41 -37 130 60 15"};
    for (int clase = 0; clase < CLASES; clase++)
        for (int t = 0; t < 5; t++)
            for (int g = 0; g < (t < 3 ? 20 : 10); g++) { /* desde 5, con la imagen grande; desde 10, como la máscara */
                const bool cortada = clase != PLANTILLA && (t + g) % 4 == 3;
                const bool misma = g >= 10;
                const int iw = misma ? medidas[t][0] : g < 5 ? 23 : 290, ih = misma ? medidas[t][1] : g < 5 ? 17 : 310;
                casi_nada = g >= 15;
                pdf p = {0}, q = {0};
                bp_doc *a = documento(&p, clase, 1, medidas[t][0], medidas[t][1], cortada, matrices[g % 5], iw, ih);
                bp_doc *b = documento(&q, clase, 8, medidas[t][0], medidas[t][1], cortada, matrices[g % 5], iw, ih);
                dibujar(a, 0, LADO, LADO, 1, px);
                dibujar(a, 0, LADO, LADO, 8, otra);
                COMPROBAR(memcmp(px, otra, sizeof(px)) == 0, "clase %d, %d x %d, matriz %d: con ocho hilos sale otra cosa", clase, medidas[t][0],
                          medidas[t][1], g);
                dibujar(b, 0, LADO, LADO, 1, otra);
                size_t distintos = 0, pintados = 0;
                for (size_t i = 0; i < sizeof(px); i++) distintos += px[i] != otra[i], pintados += px[i] != px[i % 4u];
                COMPROBAR(distintos == 0, "clase %d, %d x %d, matriz %d: %zu bytes distintos de los de la máscara de 8 bits", clase, medidas[t][0],
                          medidas[t][1], g, distintos);
                COMPROBAR(pintados > 1000, "clase %d, %d x %d, matriz %d: la imagen no se ve", clase, medidas[t][0], medidas[t][1], g);
                if (misma) {
                    pdf d = {0};
                    bp_doc *dos = documento(&d, clase, 2, medidas[t][0], medidas[t][1], cortada, matrices[g % 5], iw, ih);
                    dibujar(dos, 0, LADO, LADO, 1, otra);
                    COMPROBAR(memcmp(px, otra, sizeof(px)) == 0, "clase %d, %d x %d, matriz %d: con la máscara en 2 bits sale otra cosa", clase,
                              medidas[t][0], medidas[t][1], g);
                    bp_close(dos);
                    pdf_liberar(&d);
                }
                bp_close(a);
                bp_close(b);
                pdf_liberar(&p);
                pdf_liberar(&q);
            }
    return resultado("mascara_bits");
}
