/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de la reducción de imágenes grandes (Kripta Studios). Cada página de 100 x 100 puntos se pinta de azul y
 * encima lleva una imagen de más de 16 MiB alineada con los ejes, con bordes que no caen en píxeles enteros. Lo que se
 * espera de cada píxel es la media por área de lo que cae en él (muestras y fondo), calculada aquí en coma flotante:
 *  1. RGB con Flate.                      2. La misma reflejada en los dos ejes.
 *  3. Gris con Flate y /Decode [1 0].     4. CMYK con Flate.
 *  5. RGB sin comprimir y /ca 0.5.        6. RGB con Flate que se sale de la página por los cuatro lados.
 * La imagen es ruido con calles blancas estrechas: un reparto por columnas o filas enteras se desvía varios niveles.
 * Cada página, igual con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zlib.h>

#include "kret_pdf_engine.h"

enum { LADO = 100 };

typedef struct pagina {
    int w, h, comps;
    int flate, invertida;    /* invertida: /Decode [1 0] */
    double ca;
    double m[4];             /* a, d, e, f de la matriz de la imagen */
} pagina;

static const pagina paginas[] = {
    {2600, 2500, 3, 1, 0, 1.0, {81.37, 77.71, 7.23, 12.61}},
    {2600, 2500, 3, 1, 0, 1.0, {-81.37, -77.71, 91.4, 88.9}},
    {4400, 4300, 1, 1, 1, 1.0, {63.3, 90.2, 20.55, 4.45}},
    {2300, 2200, 4, 1, 0, 1.0, {90.1, -70.6, 4.7, 85.3}},
    {2600, 2500, 3, 0, 0, 0.5, {81.37, 77.71, 7.23, 12.61}},
    {2600, 2500, 3, 1, 0, 1.0, {321.7, 283.9, -101.3, -77.7}},
};
enum { NPAG = sizeof(paginas) / sizeof(paginas[0]) };

static const double fondo[3] = {0.2, 0.4, 0.8};

static int fallos = 0;
#define COMPROBAR(c, ...) do { if (!(c)) { fprintf(stderr, "FALLO: " __VA_ARGS__); fputc('\n', stderr); fallos++; } } while (0)

static void *reservar(size_t n) {
    void *p = calloc(n, 1);
    if (!p) {
        fprintf(stderr, "FALLO: sin memoria\n");
        exit(1);
    }
    return p;
}

static uint8_t *imagen(const pagina *g) {
    uint8_t *px = reservar((size_t)g->w * (size_t)g->h * (size_t)g->comps), *p = px;
    uint32_t x = 2463534242u;
    for (int j = 0; j < g->h; j++)
        for (int i = 0; i < g->w; i++)
            for (int k = 0; k < g->comps; k++) {
                x ^= x << 13;
                x ^= x >> 17;
                x ^= x << 5;
                *p++ = (i % 97 < 5 || j % 89 < 5) ? 255 : (uint8_t)(x >> 24);
            }
    return px;
}

/* Lo que tapa de cada píxel [k, k + 1) el tramo [a, b): como mucho dos píxeles, desde *k. */
static void repartir(double a, double b, int *k, double parte[2]) {
    if (a > b) {
        double t = a;
        a = b;
        b = t;
    }
    *k = (int)floor(a);
    parte[0] = fmin(b, *k + 1.0) - a;
    parte[1] = fmax(b - (*k + 1.0), 0.0);
}

static void esperada(const pagina *g, const uint8_t *px, double *sal) {
    static double suma[LADO][LADO][4];
    memset(suma, 0, sizeof(suma));
    const double a = g->m[0], d = g->m[1], e = g->m[2], f = g->m[3];
    for (int j = 0; j < g->h; j++) {
        int y;
        double py[2];
        repartir(LADO - (d * (1.0 - (double)j / g->h) + f), LADO - (d * (1.0 - (j + 1.0) / g->h) + f), &y, py);
        for (int i = 0; i < g->w; i++) {
            const uint8_t *q = px + ((size_t)j * (size_t)g->w + (size_t)i) * (size_t)g->comps;
            int x;
            double qx[2], c[3];
            repartir(a * i / g->w + e, a * (i + 1.0) / g->w + e, &x, qx);
            for (int k = 0; k < 3; k++) {
                if (g->comps == 4) c[k] = (255 - q[k]) * (255 - q[3]) / 65025.0;
                else c[k] = q[g->comps == 3 ? k : 0] / 255.0;
                if (g->invertida) c[k] = 1.0 - c[k];
            }
            for (int t = 0; t < 4; t++) {
                const int cx = x + (t & 1), cy = y + (t >> 1);
                const double p = qx[t & 1] * py[t >> 1];
                if (p <= 0.0 || cx < 0 || cy < 0 || cx >= LADO || cy >= LADO) continue;
                for (int k = 0; k < 3; k++) suma[cy][cx][k] += p * c[k];
                suma[cy][cx][3] += p;
            }
        }
    }
    for (int y = 0; y < LADO; y++)
        for (int x = 0; x < LADO; x++)
            for (int k = 0; k < 3; k++)
                *sal++ = 255.0 * (g->ca * suma[y][x][k] + (1.0 - g->ca * suma[y][x][3]) * fondo[k]);
}

/* PDF de una página con la imagen px. */
static uint8_t *pdf_de_prueba(const pagina *g, const uint8_t *px, size_t *len) {
    const size_t crudo = (size_t)g->w * (size_t)g->h * (size_t)g->comps;
    uLongf n_datos = g->flate ? compressBound((uLong)crudo) : (uLongf)crudo;
    uint8_t *datos = reservar(n_datos);
    if (g->flate) COMPROBAR(compress2(datos, &n_datos, px, (uLong)crudo, 1) == Z_OK, "compress2");
    else memcpy(datos, px, crudo);

    const size_t cap = n_datos + 4096;
    char *b = reservar(cap), contenido[256];
    size_t off[5], n = (size_t)snprintf(b, cap, "%%PDF-1.4\n");
    const int nc = snprintf(contenido, sizeof(contenido), "%g %g %g rg 0 0 100 100 re f /G gs q %g 0 0 %g %g %g cm /Im Do Q",
                            fondo[0], fondo[1], fondo[2], g->m[0], g->m[1], g->m[2], g->m[3]);
    off[0] = n;
    n += (size_t)snprintf(b + n, cap - n, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    off[1] = n;
    n += (size_t)snprintf(b + n, cap - n, "2 0 obj\n<< /Type /Pages /Count 1 /Kids [3 0 R] >>\nendobj\n");
    off[2] = n;
    n += (size_t)snprintf(b + n, cap - n, "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R"
                          " /Resources << /ExtGState << /G << /ca %g >> >> /XObject << /Im 5 0 R >> >> >>\nendobj\n", g->ca);
    off[3] = n;
    n += (size_t)snprintf(b + n, cap - n, "4 0 obj\n<< /Length %d >>\nstream\n%s\nendstream\nendobj\n", nc, contenido);
    off[4] = n;
    n += (size_t)snprintf(b + n, cap - n, "5 0 obj\n<< /Type /XObject /Subtype /Image /Width %d /Height %d"
                          " /BitsPerComponent 8 /ColorSpace /Device%s%s%s /Length %zu >>\nstream\n", g->w, g->h,
                          g->comps == 1 ? "Gray" : g->comps == 3 ? "RGB" : "CMYK", g->invertida ? " /Decode [1 0]" : "",
                          g->flate ? " /Filter /FlateDecode" : "", (size_t)n_datos);
    memcpy(b + n, datos, n_datos);
    n += n_datos;
    n += (size_t)snprintf(b + n, cap - n, "\nendstream\nendobj\n");
    const size_t xref = n;
    n += (size_t)snprintf(b + n, cap - n, "xref\n0 6\n0000000000 65535 f \n");
    for (int i = 0; i < 5; i++) n += (size_t)snprintf(b + n, cap - n, "%010zu 00000 n \n", off[i]);
    n += (size_t)snprintf(b + n, cap - n, "trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", xref);
    free(datos);
    *len = n;
    return (uint8_t *)b;
}

static void dibujar(bp_doc *d, int pagina, int hilos, uint8_t *px) {
    bp_render_opts o;
    memset(&o, 0, sizeof(o));
    o.num_threads = hilos;
    COMPROBAR(bp_render_page(d, 0, LADO, LADO, &o, px) == 0, "bp_render_page(página %d, %d hilos)", pagina + 1, hilos);
}

int main(void) {
    static uint8_t a[LADO * LADO * 4], b[LADO * LADO * 4];
    static double e[LADO * LADO * 3];
    for (int p = 0; p < NPAG; p++) {
        char err[256] = "";
        size_t n;
        uint8_t *px = imagen(&paginas[p]), *pdf = pdf_de_prueba(&paginas[p], px, &n);
        bp_doc *d = bp_open_memory(pdf, n, err, sizeof(err));
        COMPROBAR(d, "bp_open_memory: %s", err);
        if (d) {
            dibujar(d, p, 1, a);
            dibujar(d, p, 8, b);
            COMPROBAR(memcmp(a, b, sizeof(a)) == 0, "página %d distinta con 1 y con 8 hilos", p + 1);
            esperada(&paginas[p], px, e);
            double peor = 0.0;
            for (int i = 0; i < LADO * LADO * 3; i++) peor = fmax(peor, fabs(a[i / 3 * 4 + i % 3] - e[i]));
            COMPROBAR(peor <= 1.0, "página %d: un píxel se aparta %.2f niveles de la media por área", p + 1, peor);
            bp_close(d);
        }
        free(pdf);
        free(px);
    }
    printf("reduccion: %s\n", fallos ? "FALLA" : "ok");
    return fallos ? 1 : 0;
}
