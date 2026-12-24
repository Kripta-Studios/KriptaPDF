/* SPDX-License-Identifier: AGPL-3.0-only */
/* Imágenes de más de 16 MiB, de las que se leen por filas, al azar y siempre las mismas: tamaño, escala en cada eje, giro y
 * sesgo. Cada píxel que cubren enteros lleva la media de lo que le toca, los que no tocan siguen blancos, sale lo mismo con
 * un hilo que con ocho, y un trozo de la página es igual que la página. Sale con 0 si todo va bien. */
#include <math.h>

#include "prueba.h"

enum { LADO = 160, TROZO = 80, CASOS = 24, MUESTRAS = 17200000, PARTES = 8 };
static const double PI = 3.14159265358979323846;

static uint64_t semilla = 9;
/* De 0 a 1, sin llegar a 1. */
static double azar(void) {
    semilla ^= semilla << 13;
    semilla ^= semilla >> 7;
    semilla ^= semilla << 17;
    return (double)(semilla >> 11) / 9007199254740992.0;
}
static double entre(double a, double b) { return a + (b - a) * azar(); }

/* n valores de una onda suave: sumados los de la columna y la fila, de 13 a 223, y así ninguno es blanco. */
static uint8_t *onda(int n, double medio, double alto) {
    uint8_t *v = (uint8_t *)malloc((size_t)n);
    if (!v) exit(2);
    const double periodo = fmax(48.0, (double)n / (azar() < 0.5 ? 1.0 : 3.0)), fase = entre(0.0, 2.0 * PI);
    for (int i = 0; i < n; i++) v[i] = (uint8_t)lround(medio + alto * sin(2.0 * PI * i / periodo + fase));
    return v;
}

static int distintos(const uint8_t *a, const uint8_t *b, int x0, int y0) {
    int n = 0;
    for (int y = 0; y < TROZO; y++)
        n += memcmp(a + 4 * ((size_t)(y0 + y) * LADO + (size_t)x0), b + 4 * (size_t)y * TROZO, 4 * TROZO) != 0;
    return n;
}

static void caso(int k) {
    const int w = (int)pow(10.0, entre(1.5, 5.5)), h = MUESTRAS / w + 1;
    /* La matriz: recta, casi recta o girada, con sesgo o sin él, y un punto de la imagen en uno de la página. */
    const double clase = azar(), recto = floor(entre(0.0, 4.0)) * PI / 2.0;
    const double giro = clase < 0.25 ? recto : clase < 0.45 ? recto + pow(10.0, entre(-5.0, -1.0)) : entre(0.0, 2.0 * PI);
    const double sesgo = clase < 0.45 || azar() < 0.5 ? 0.0 : entre(-8.0, 8.0);
    const double an = LADO * pow(10.0, entre(-1.3, azar() < 0.6 ? 0.3 : 3.0)), al = LADO * pow(10.0, entre(-1.3, azar() < 0.6 ? 0.3 : 3.0));
    const double co = clase < 0.25 ? round(cos(giro)) : cos(giro), se = clase < 0.25 ? round(sin(giro)) : sin(giro);
    const double a = an * co, b = an * se, c = al * (sesgo * co - se), d = al * (sesgo * se + co), u0 = azar(), v0 = azar();
    const double e = entre(0.0, LADO) - a * u0 - c * v0, f = entre(0.0, LADO) - b * u0 - d * v0, det = a * d - b * c;

    uint8_t *cols = onda(w, 68.0, 55.0), *filas = onda(h, 50.0, 50.0);
    uint8_t *llano = (uint8_t *)malloc((size_t)w * (size_t)h);
    if (!llano) exit(2);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) llano[(size_t)y * (size_t)w + (size_t)x] = (uint8_t)(cols[x] + filas[y]);
    texto z = zlib_sin_comprimir((const char *)llano, (size_t)w * (size_t)h);
    free(llano);

    const int x0 = (int)entre(0.0, LADO - TROZO), y0 = (int)entre(0.0, LADO - TROZO); /* desde arriba */
    pdf p = {0};
    pdf_arbol(&p, 2, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 5 0 R /Resources << /XObject << /I 6 0 R >> >> >>",
               LADO, LADO);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [%d %d %d %d] /Contents 5 0 R /Resources << /XObject << /I 6 0 R >> >> >>",
               x0, LADO - y0 - TROZO, x0 + TROZO, LADO - y0);
    char m[256];
    snprintf(m, sizeof(m), "%.7f %.7f %.7f %.7f %.7f %.7f cm /I Do", a, b, c, d, e, f);
    pdf_contenido(&p, m);
    pdf_flujo(&p, z.b, z.n, "/Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /DeviceGray /BitsPerComponent 8"
                            " /Filter /FlateDecode", w, h);
    free(z.b);
    pdf_acabar(&p);
    static uint8_t uno[LADO * LADO * 4], ocho[LADO * LADO * 4], trozo[TROZO * TROZO * 4];
    bp_doc *doc = pdf_abrir(&p);
    dibujar(doc, 0, LADO, LADO, 1, uno);
    dibujar(doc, 0, LADO, LADO, 8, ocho);
    dibujar(doc, 1, TROZO, TROZO, k % 2 ? 8 : 1, trozo);
    bp_close(doc);
    pdf_liberar(&p);

    int huecos = 0, lejos = 0, sobran = 0;
    double peor = 0.0;
    for (int y = 0; y < LADO; y++) {
        for (int x = 0; x < LADO; x++) {
            const int v = uno[4 * (y * LADO + x)];
            double suma = 0.0, u1 = 1e30, u2 = -1e30, v1 = 1e30, v2 = -1e30;
            for (int i = 0; i < 4; i++) { /* las esquinas, en coordenadas de la imagen */
                const double px = x + i % 2 - e, py = LADO - y - i / 2 - f, u = (d * px - c * py) / det, t = (a * py - b * px) / det;
                u1 = fmin(u1, u), u2 = fmax(u2, u), v1 = fmin(v1, t), v2 = fmax(v2, t);
            }
            if (u2 < 0.0 || u1 > 1.0 || v2 < 0.0 || v1 > 1.0) {
                sobran += v != 255;
                continue;
            }
            if (u1 < 0.0 || u2 > 1.0 || v1 < 0.0 || v2 > 1.0) continue;
            for (int i = 0; i < PARTES * PARTES; i++) {
                const double px = x + (i % PARTES + 0.5) / PARTES - e, py = LADO - y - (i / PARTES + 0.5) / PARTES - f;
                const int col = (int)((d * px - c * py) / det * w), fila = (int)((1.0 - (a * py - b * px) / det) * h);
                suma += cols[col < w ? col : w - 1] + filas[fila < h ? fila : h - 1];
            }
            const double falta = fabs(v - suma / (PARTES * PARTES));
            huecos += v == 255;
            lejos += falta > 8.0;
            peor = fmax(peor, falta);
        }
    }
    free(cols);
    free(filas);
    if (getenv("AZAR_VERBOSO")) printf("%d: %dx%d %s: peor %.1f\n", k, w, h, m, peor);
    COMPROBAR(huecos == 0 && lejos == 0, "%d (%dx%d, %s): %d huecos y %d píxeles lejos de la media, hasta %.1f", k, w, h, m, huecos, lejos, peor);
    COMPROBAR(sobran == 0, "%d (%dx%d, %s): %d píxeles pintados fuera de la imagen", k, w, h, m, sobran);
    COMPROBAR(memcmp(uno, ocho, sizeof(uno)) == 0, "%d (%dx%d, %s): cambia con ocho hilos", k, w, h, m);
    const int filas_mal = distintos(uno, trozo, x0, y0);
    COMPROBAR(filas_mal == 0, "%d (%dx%d, %s): el trozo de la página no es igual en %d filas", k, w, h, m, filas_mal);
}

int main(void) {
    for (int k = 0; k < CASOS; k++) caso(k);
    return resultado("imagen_azar");
}
