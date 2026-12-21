/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del /Background de los sombreados (Kripta Studios; ISO 32000-1, 8.7.4.3, tabla 78). Cada página de
 * 100 x 100 se pinta de rojo y luego se rellena entera con un patrón de sombreado (o se pinta con `sh`); la función
 * del sombreado da verde y el /Background es azul. Se mira el color en dos puntos:
 *  1. Axial sin /Extend con el eje en x = 0..20, como patrón: verde en x = 10, azul en x = 75.
 *  2. El mismo con /BBox [0 0 50 100]: el fondo solo dentro de la caja (azul en x = 25, rojo en x = 75).
 *  3. Radial de radio 10 en el centro: verde en el centro, azul fuera.
 *  4. El axial de 1 pintado con `sh`: sin fondo (rojo en x = 75).
 *  5. Tipo 1 (función de x e y) con /Domain hasta x = 20, con `sh`: sin fondo (rojo en x = 75).
 *  6. Malla tipo 4 de un triángulo en la esquina de abajo a la izquierda, como patrón: verde dentro, azul fuera.
 *  7. El patrón de 1 con /ca 0.5: el fondo se compone una sola vez (mitad rojo, mitad azul en x = 75).
 * Cada página, igual con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kret_pdf_engine.h"

enum { LADO = 100 };

#define VERDE "<< /FunctionType 2 /Domain [0 1] /C0 [0 1 0] /C1 [0 1 0] /N 1 >>"
#define AXIAL "/ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 20 0] /Function " VERDE " /Background [0 0 1]"
#define PATRON(sh) "<< /Pattern << /P << /Type /Pattern /PatternType 2 /Shading " sh " >> >> >>"
#define RELLENO "1 0 0 rg 0 0 100 100 re f /Pattern cs /P scn 0 0 100 100 re f"

typedef struct pagina {
    const char *recursos, *contenido;
    int x[2], y[2];          /* puntos que se miran, en el espacio de la página */
    uint8_t rgb[2][3];       /* color esperado en cada uno */
} pagina;

static const pagina paginas[] = {
    {PATRON("<< " AXIAL " >>"), RELLENO, {10, 75}, {50, 50}, {{0, 255, 0}, {0, 0, 255}}},
    {PATRON("<< " AXIAL " /BBox [0 0 50 100] >>"), RELLENO, {25, 75}, {50, 50}, {{0, 0, 255}, {255, 0, 0}}},
    {PATRON("<< /ShadingType 3 /ColorSpace /DeviceRGB /Coords [50 50 0 50 50 10] /Function " VERDE
            " /Background [0 0 1] >>"), RELLENO, {50, 10}, {50, 10}, {{0, 255, 0}, {0, 0, 255}}},
    {"<< /Shading << /S << " AXIAL " >> >> >>", "1 0 0 rg 0 0 100 100 re f /S sh", {10, 75}, {50, 50},
     {{0, 255, 0}, {255, 0, 0}}},
    {"<< /Shading << /S << /ShadingType 1 /ColorSpace /DeviceRGB /Domain [0 20 0 100] /Function 17 0 R"
     " /Background [0 0 1] >> >> >>", "1 0 0 rg 0 0 100 100 re f /S sh", {10, 75}, {50, 50},
     {{0, 255, 0}, {255, 0, 0}}},
    {PATRON("18 0 R"), RELLENO, {10, 75}, {10, 75}, {{0, 255, 0}, {0, 0, 255}}},
    {"<< /ExtGState << /G << /ca 0.5 >> >> /Pattern << /P << /Type /Pattern /PatternType 2 /Shading << " AXIAL
     " >> >> >> >>", "1 0 0 rg 0 0 100 100 re f /G gs /Pattern cs /P scn 0 0 100 100 re f", {10, 75}, {50, 50},
     {{128, 128, 0}, {128, 0, 128}}},
};
enum { NPAG = sizeof(paginas) / sizeof(paginas[0]) };

/* Flujos (no pueden ir directos), numerados a partir de 3 + 2 * NPAG = 17 */
static const char *const flujos[] = {
    "<< /FunctionType 4 /Domain [0 20 0 100] /Range [0 1 0 1 0 1] /Length 17 >>\nstream\n{ pop pop 0 1 0 }\nendstream",
    "<< /ShadingType 4 /ColorSpace /DeviceRGB /BitsPerCoordinate 8 /BitsPerComponent 8 /BitsPerFlag 8"
    " /Decode [0 255 0 255 0 1 0 1 0 1] /Background [0 0 1] /Filter /ASCIIHexDecode /Length 42 >>\nstream\n"
    "000000 00FF00 003200 00FF00 000032 00FF00>\nendstream",
};
enum { NFLUJOS = sizeof(flujos) / sizeof(flujos[0]) };
_Static_assert(3 + 2 * NPAG == 17, "las páginas citan los flujos como 17 0 R y 18 0 R");

static size_t pdf_de_prueba(char *b, size_t cap) {
    size_t off[2 + 2 * NPAG + NFLUJOS], n = (size_t)snprintf(b, cap, "%%PDF-1.4\n");
    int k = 0;
    off[k++] = n;
    n += (size_t)snprintf(b + n, cap - n, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    off[k++] = n;
    n += (size_t)snprintf(b + n, cap - n, "2 0 obj\n<< /Type /Pages /Count %d /Kids [", NPAG);
    for (int i = 0; i < NPAG; i++) n += (size_t)snprintf(b + n, cap - n, " %d 0 R", 3 + 2 * i);
    n += (size_t)snprintf(b + n, cap - n, " ] >>\nendobj\n");
    for (int i = 0; i < NPAG; i++) {
        off[k++] = n;
        n += (size_t)snprintf(b + n, cap - n, "%d 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100]"
                              " /Resources %s /Contents %d 0 R >>\nendobj\n", 3 + 2 * i, paginas[i].recursos, 4 + 2 * i);
        off[k++] = n;
        n += (size_t)snprintf(b + n, cap - n, "%d 0 obj\n<< /Length %zu >>\nstream\n%s\nendstream\nendobj\n",
                              4 + 2 * i, strlen(paginas[i].contenido), paginas[i].contenido);
    }
    for (int i = 0; i < NFLUJOS; i++) {
        off[k++] = n;
        n += (size_t)snprintf(b + n, cap - n, "%d 0 obj\n%s\nendobj\n", k, flujos[i]);
    }
    size_t xref = n;
    n += (size_t)snprintf(b + n, cap - n, "xref\n0 %d\n0000000000 65535 f \n", k + 1);
    for (int i = 0; i < k; i++) n += (size_t)snprintf(b + n, cap - n, "%010zu 00000 n \n", off[i]);
    n += (size_t)snprintf(b + n, cap - n, "trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", k + 1, xref);
    return n;
}

static int fallos = 0;
#define COMPROBAR(c, ...) do { if (!(c)) { fprintf(stderr, "FALLO: " __VA_ARGS__); fputc('\n', stderr); fallos++; } } while (0)

static void dibujar(bp_doc *d, int pagina, int hilos, uint8_t *px) {
    bp_render_opts o;
    memset(&o, 0, sizeof(o));
    o.num_threads = hilos;
    COMPROBAR(bp_render_page(d, pagina, LADO, LADO, &o, px) == 0, "bp_render_page(página %d, %d hilos)", pagina + 1, hilos);
}

int main(void) {
    static char pdf[16384];
    char err[256] = "";
    size_t n = pdf_de_prueba(pdf, sizeof(pdf));
    bp_doc *d = bp_open_memory((const uint8_t *)pdf, n, err, sizeof(err));
    if (!d) {
        fprintf(stderr, "FALLO: bp_open_memory: %s\n", err);
        return 1;
    }
    static uint8_t a[LADO * LADO * 4], b[LADO * LADO * 4];
    for (int p = 0; p < NPAG; p++) {
        dibujar(d, p, 1, a);
        dibujar(d, p, 8, b);
        COMPROBAR(memcmp(a, b, sizeof(a)) == 0, "página %d distinta con 1 y con 8 hilos", p + 1);
        for (int k = 0; k < 2; k++) {
            /* el píxel cuyo centro es el punto (x + 0.5, y - 0.5) de la página: 1 px = 1 pt */
            const uint8_t *c = a + ((size_t)(LADO - paginas[p].y[k]) * LADO + (size_t)paginas[p].x[k]) * 4u;
            const uint8_t *e = paginas[p].rgb[k];
            int ok = 1;
            for (int j = 0; j < 3; j++) ok &= abs((int)c[j] - (int)e[j]) <= 2;
            COMPROBAR(ok, "página %d, punto (%d, %d) = (%d, %d, %d), se esperaba (%d, %d, %d)", p + 1, paginas[p].x[k],
                      paginas[p].y[k], c[0], c[1], c[2], e[0], e[1], e[2]);
        }
    }
    bp_close(d);
    printf("fondo: %s\n", fallos ? "FALLA" : "ok");
    return fallos ? 1 : 0;
}
