/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las imágenes de 1 bit reducidas (Kripta Studios): se pintan contando bits. La misma imagen con 16 bits por muestra
 * se suma muestra a muestra, así que los dos dibujos han de ser el mismo: byte a byte en gris y al revés (/Decode [1 0]), y con
 * un nivel de redondeo en algún byte con paleta y como plantilla blanca sobre negro (contar una muestra de más son diez); recta, reflejada, a 90 grados y torcida; con varias reducciones, también a saltos;
 * saliéndose de la página, con opacidad y fundida, y con uno y ocho hilos. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 200, GRIS = 0, REVES, PALETA, PLANTILLA, CLASES };

/* Letras y manchas, papel, trama fina y ruido. */
static int bit(int x, int y, int ancho) {
    const int zona = x * 4 / ancho;
    if (zona == 0) return (x / 7 + y / 11) % 3 == 0;
    if (zona == 1) return y % 97 < 90;
    if (zona == 2) return (x + y) & 1;
    return (int)(((unsigned)(x * 73 + y * 179) * 2654435761u) >> 31);
}

static bp_doc *documento(pdf *p, int clase, bool bits, int w, int h, const char *cm, const char *estado) {
    static const uint8_t color[2][3] = {{0, 0, 0}, {255, 0, 51}};
    pdf_arbol(p, 1, 3, 1);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /I 5 0 R >> "
                  "/ExtGState << /G << %s >> >> >> >>", LADO, LADO, estado);
    char c[200];
    const int k = snprintf(c, sizeof(c), "%s rg 0 0 %d %d re f 1 g /G gs q %s cm /I Do Q", clase == PLANTILLA ? "0 0 0" : "0.8 0.9 0.7",
                           LADO, LADO, cm);
    pdf_flujo(p, c, (size_t)k, "%s", "");
    const int n = clase == PALETA ? 3 : 1;
    const size_t fila = bits ? ((size_t)w + 7u) / 8u : (size_t)w * (size_t)n * 2u;
    uint8_t *m = (uint8_t *)calloc(fila, (size_t)h);
    if (!m) exit(2);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            const int b = bit(x, y, w);
            uint8_t *q = m + (size_t)y * fila;
            if (bits) q[x / 8] |= (uint8_t)(b << (7 - x % 8));
            else for (int i = 0; i < 2 * n; i++) q[(size_t)(x * 2 * n + i)] = n == 3 ? color[b][i / 2] : b ? 255 : 0;
        }
        if (bits && w % 8) m[(size_t)y * fila + (size_t)w / 8u] |= (uint8_t)(255 >> (w % 8)); /* lo que sobra de la fila no cuenta */
    }
    static const char *const uno[CLASES] = {"/BitsPerComponent 1 /ColorSpace /DeviceGray", "/BitsPerComponent 1 /ColorSpace /DeviceGray /Decode [1 0]",
        "/BitsPerComponent 1 /ColorSpace [/Indexed /DeviceRGB 1 <000000FF0033>]", "/ImageMask true /BitsPerComponent 1 /Decode [1 0]"};
    static const char *const muchos[CLASES] = {"/BitsPerComponent 16 /ColorSpace /DeviceGray", "/BitsPerComponent 16 /ColorSpace /DeviceGray /Decode [1 0]",
        "/BitsPerComponent 16 /ColorSpace /DeviceRGB", "/BitsPerComponent 16 /ColorSpace /DeviceGray"};
    pdf_flujo(p, m, fila * (size_t)h, "/Type /XObject /Subtype /Image /Width %d /Height %d %s", w, h, bits ? uno[clase] : muchos[clase]);
    free(m);
    pdf_acabar(p);
    return pdf_abrir(p);
}

int main(void) {
    static uint8_t px[LADO * LADO * 4], otra[LADO * LADO * 4];
    static const int medidas[][2] = {{333, 401}, {617, 700}, {1201, 900}, {2407, 2100}, {3600, 1500}};
    static const char *const matrices[] = {"170.3 0 0 160.7 11.1 20.2", "170 0 0 -160 15 185", "-260 0 0 230 220 -20", "0 171 -165 0 180 12",
                                           "0 -150.5 149.2 0 20 170", "120 41 -37 130 60 15"};
    static const char *const estados[] = {"/ca 1", "/ca 0.6", "/BM /Multiply"};
    for (int clase = 0; clase < CLASES; clase++)
        for (int t = 0; t < 5; t++)
            for (int g = 0; g < 6; g++) {
                const int e = (clase + t + g) % 3;
                if (clase == PLANTILLA && e == 2) continue; /* un alfa y un gris no se funden igual */
                pdf p = {0}, q = {0};
                bp_doc *a = documento(&p, clase, true, medidas[t][0], medidas[t][1], matrices[g], clase == PLANTILLA ? "/ca 1" : estados[e]);
                bp_doc *b = documento(&q, clase, false, medidas[t][0], medidas[t][1], matrices[g], clase == PLANTILLA ? "/ca 1" : estados[e]);
                dibujar(a, 0, LADO, LADO, 1, px);
                dibujar(a, 0, LADO, LADO, 8, otra);
                COMPROBAR(memcmp(px, otra, sizeof(px)) == 0, "clase %d, %d x %d, matriz %d: con ocho hilos sale otra cosa", clase, medidas[t][0],
                          medidas[t][1], g);
                dibujar(b, 0, LADO, LADO, 1, otra);
                size_t distintos = 0, pintados = 0;
                int peor = 0;
                for (size_t i = 0; i < sizeof(px); i++) {
                    const int dif = abs((int)px[i] - (int)otra[i]);
                    distintos += dif != 0, pintados += px[i] != px[i % 4u];
                    if (dif > peor) peor = dif;
                }
                COMPROBAR(clase >= PALETA ? peor <= 1 && distintos < sizeof(px) / 100u : distintos == 0,
                          "clase %d, %d x %d, matriz %d: %zu bytes distintos de los de 16 bits, hasta %d niveles", clase, medidas[t][0],
                          medidas[t][1], g, distintos, peor);
                COMPROBAR(pintados > 1000, "clase %d, %d x %d, matriz %d: la imagen no se ve", clase, medidas[t][0], medidas[t][1], g);
                bp_close(a);
                bp_close(b);
                pdf_liberar(&p);
                pdf_liberar(&q);
            }
    /* Cajas vacías en el borde de una imagen enorme: con ASan se vería leer detrás de la última fila. */
    pdf p = {0};
    bp_doc *a = documento(&p, GRIS, true, 8, 512, "0 100000000000000000 100 0 0 -99999999999999968", "/ca 1");
    dibujar(a, 0, LADO, LADO, 1, px);
    bp_close(a);
    pdf_liberar(&p);
    return resultado("imagen_bits");
}
