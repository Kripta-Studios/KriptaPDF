/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las imágenes de 1 bit reducidas (Kripta Studios): cada píxel es la media de las muestras que pisa, cada una por la parte
 * que pisa, contada aquí aparte con dobles; con dos niveles de margen, que es lo que da el redondeo (contar una muestra de más son
 * diez o más). En gris y al revés (/Decode [1 0]), con paleta y como plantilla blanca sobre negro; recta, reflejada, a 90 grados y
 * torcida; saliéndose de la página, con opacidad y fundida; por ventanas, y con uno y ocho hilos. Reducida más de 16 veces en un eje
 * va a saltos, y ahí es la misma que la de 16 bits por muestra. Un ajedrez reducido entre 1,6 y 4,4 veces sale liso.
 * Sale con 0 si todo va bien. */
#include <math.h>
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

/* Lo que se sale de lo esperado el píxel que peor sale; -1 si va a saltos. */
static int modelo(const uint8_t *px, int clase, int estado, int w, int h, const char *cm) {
    double a, b, c, d, e, f;
    if (sscanf(cm, "%lf %lf %lf %lf %lf %lf", &a, &b, &c, &d, &e, &f) != 6) exit(2);
    const double det = a * d - b * c, pasox = hypot(d, c) / fabs(det) * w, pasoy = hypot(b, a) / fabs(det) * h;
    static const double colores[CLASES][2][3] = {{{0, 0, 0}, {1, 1, 1}}, {{1, 1, 1}, {0, 0, 0}}, {{0, 0, 0}, {1, 0, 0.2}}, {{0, 0, 0}, {1, 1, 1}}};
    static const double papel[3] = {0.8, 0.9, 0.7};
    if (pasox > 16.0 || pasoy > 16.0) return -1;
    const bool torcida = a * b != 0; /* su borde se funde con el fondo */
    const double mu = torcida ? pasox / w : 1e-6, mv = torcida ? pasoy / h : 1e-6;
    double peor = 0;
    for (int y = 0; y < LADO; y++) {
        for (int x = 0; x < LADO; x++) {
            const double X = x + 0.5 - e, Y = LADO - y - 0.5 - f, u = (d * X - c * Y) / det, v = (a * Y - b * X) / det;
            if (!(u > mu && u < 1 - mu && v > mv && v < 1 - mv)) continue;
            const double sx = u * w, sy = (1 - v) * h, x0 = fmax(sx - pasox / 2, 0), x1 = fmin(sx + pasox / 2, w),
                         y0 = fmax(sy - pasoy / 2, 0), y1 = fmin(sy + pasoy / 2, h);
            double unos = 0;
            for (int j = (int)y0; j < y1; j++)
                for (int i = (int)x0; i < x1; i++)
                    if (bit(i, j, w)) unos += (fmin(i + 1, x1) - fmax(i, x0)) * (fmin(j + 1, y1) - fmax(j, y0));
            unos /= (x1 - x0) * (y1 - y0);
            for (int k = 0; k < 3; k++) {
                const double q = colores[clase][0][k] * (1 - unos) + colores[clase][1][k] * unos, bajo = clase == PLANTILLA ? 0 : papel[k],
                             sale = clase == PLANTILLA || estado == 0 ? q : estado == 1 ? bajo * 0.4 + q * 0.6 : bajo * q;
                peor = fmax(peor, fabs(sale * 255 - px[(y * LADO + x) * 4 + k]));
            }
        }
    }
    return (int)ceil(peor);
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
                comprobar_ventanas(a, 0, LADO, LADO);
                const int sale = modelo(px, clase, e, medidas[t][0], medidas[t][1], matrices[g]);
                COMPROBAR(sale <= 2, "clase %d, %d x %d, matriz %d: a %d niveles de la media", clase, medidas[t][0], medidas[t][1], g, sale);
                dibujar(b, 0, LADO, LADO, 1, otra);
                size_t distintos = 0, pintados = 0;
                int peor = 0;
                for (size_t i = 0; i < sizeof(px); i++) {
                    const int dif = abs((int)px[i] - (int)otra[i]);
                    distintos += dif != 0, pintados += px[i] != px[i % 4u];
                    if (dif > peor) peor = dif;
                }
                COMPROBAR(sale >= 0 || (clase >= PALETA ? peor <= 1 && distintos < sizeof(px) / 100u : distintos == 0),
                          "clase %d, %d x %d, matriz %d: %zu bytes distintos de los de 16 bits, hasta %d niveles", clase, medidas[t][0],
                          medidas[t][1], g, distintos, peor);
                COMPROBAR(pintados > 1000, "clase %d, %d x %d, matriz %d: la imagen no se ve", clase, medidas[t][0], medidas[t][1], g);
                bp_close(a);
                bp_close(b);
                pdf_liberar(&p);
                pdf_liberar(&q);
            }
    /* El ajedrez de la tercera zona, a 1,6, 1,8… muestras por píxel: gris liso, y el suyo. */
    for (int k = 0; k < 15; k++) {
        const double paso = k == 14 ? 2.0 : 1.6 + 0.2137 * k;
        char cm[80];
        snprintf(cm, sizeof(cm), k % 2 ? "%.5f 0 0 %.5f 0 0" : "0 %.5f -%.5f 0 200 0", 800 / paso, 800 / paso);
        pdf r = {0};
        bp_doc *a = documento(&r, GRIS, true, 800, 800, cm, "/ca 1");
        dibujar(a, 0, LADO, LADO, 1, px);
        const double ancho = 800 / paso;
        int peor = 0, vistos = 0;
        for (int y = 0; y < LADO; y++)
            for (int x = 0; x < LADO; x++) {
                const double z = (k % 2 ? x : LADO - 1 - y) / ancho; /* por dónde va a lo ancho de la imagen */
                if (z < 0.52 || z > 0.73 || (k % 2 ? LADO - 1 - y : LADO - 1 - x) > ancho - 2) continue;
                const int dif = abs((int)px[(y * LADO + x) * 4] - 127);
                vistos++;
                if (dif > peor) peor = dif;
            }
        /* Un píxel de 1,6 muestras no puede quedar liso del todo con un ajedrez: la parte de más es de una muestra. */
        const double sobra = fabs(paso - 2 * floor(paso / 2 + 0.5)), margen = 127.5 * sobra * sobra / (paso * paso) + 3;
        COMPROBAR(vistos == 0 || peor <= margen, "ajedrez a %.4f: hasta %d niveles del gris (margen %.1f)", paso, peor, margen);
        bp_close(a);
        pdf_liberar(&r);
    }
    /* Imágenes estrechas, de uno a dieciocho bytes por fila, reducidas entre 1,7 y 15 veces: al leer ocho píxeles a la vez no caben los
     * bytes de siempre, y con más de ocho muestras cada píxel va en dos trozos. Rectas, reflejadas y como plantilla. */
    for (int w = 3; w <= 144; w += w < 20 ? 1 : 9)
        for (int k = 0; k < 4; k++) {
            const double paso = k == 0 ? 1.7 : k == 1 ? 2.48 : k == 2 ? 7.9 : 14.7, ancho = w / paso, alto = 150 / (k == 3 ? 2.2 : paso);
            const int clase = (w + k) % CLASES;
            char cm[120];
            snprintf(cm, sizeof(cm), "%.5f 0 0 %.5f %.5f 30.3", w & 1 ? ancho : -ancho, alto, w & 1 ? 20.4 : 20.4 + ancho);
            pdf r = {0};
            bp_doc *a = documento(&r, clase, true, w, 150, cm, "/ca 1");
            dibujar(a, 0, LADO, LADO, 1, px);
            dibujar(a, 0, LADO, LADO, 8, otra);
            COMPROBAR(memcmp(px, otra, sizeof(px)) == 0, "%d de ancho a %.2f: con ocho hilos sale otra cosa", w, paso);
            comprobar_ventanas(a, 0, LADO, LADO);
            const int sale = modelo(px, clase, 0, w, 150, cm);
            COMPROBAR(sale >= 0 && sale <= 2, "%d de ancho a %.2f, clase %d: a %d niveles de la media", w, paso, clase, sale);
            bp_close(a);
            pdf_liberar(&r);
        }
    /* Un escaneo enderezado: girado muy poco, hacia un lado y hacia el otro. Los píxeles que solo pisan papel o solo tinta van por tramos. */
    for (int clase = 0; clase < CLASES; clase++)
        for (int t = 0; t < 5; t++)
            for (int g = 0; g < 4; g++) {
                static const double giro[4] = {0.0153, -0.0087, 0.05, -0.09};
                const double c = 165 * cos(giro[g]), d = 165 * sin(giro[g]);
                char cm[120];
                snprintf(cm, sizeof(cm), "%.5f %.5f %.5f %.5f %.3f %.3f", c, d, -d, c, d > 0 ? 28.3 : 12.1, d > 0 ? 9.2 : 24.7);
                pdf r = {0};
                bp_doc *a = documento(&r, clase, true, medidas[t][0], medidas[t][1], cm, clase == PLANTILLA ? "/ca 1" : estados[t % 2]);
                dibujar(a, 0, LADO, LADO, 1, px);
                dibujar(a, 0, LADO, LADO, 8, otra);
                COMPROBAR(memcmp(px, otra, sizeof(px)) == 0, "clase %d, %d x %d, giro %.4f: con ocho hilos sale otra cosa", clase, medidas[t][0],
                          medidas[t][1], giro[g]);
                comprobar_ventanas(a, 0, LADO, LADO);
                const int sale = modelo(px, clase, clase == PLANTILLA ? 0 : t % 2, medidas[t][0], medidas[t][1], cm);
                COMPROBAR(sale <= 2, "clase %d, %d x %d, giro %.4f: a %d niveles de la media", clase, medidas[t][0], medidas[t][1], giro[g], sale);
                bp_close(a);
                pdf_liberar(&r);
            }
    /* Cajas vacías en el borde de una imagen enorme: con ASan se vería leer detrás de la última fila. */
    pdf p = {0};
    bp_doc *a = documento(&p, GRIS, true, 8, 512, "0 100000000000000000 100 0 0 -99999999999999968", "/ca 1");
    dibujar(a, 0, LADO, LADO, 1, px);
    bp_close(a);
    pdf_liberar(&p);
    return resultado("imagen_bits");
}
