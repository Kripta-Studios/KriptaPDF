/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los guiones con remate (Kripta Studios): la tinta de cada línea discontinua frente a la que tiene su dibujo
 * exacto (la unión de los guiones, cada uno alargado por sus remates). Con periodo menor que un cuarto de píxel, donde
 * el trazo se pinta como un tono, y con guiones de longitud 0, que son puntos o cuadrados según el remate y nada sin
 * él. Cada línea va en su página, que sale idéntica byte a byte con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kret_pdf_engine.h"

enum { LADO = 200, MAX_CASOS = 24 };
#define PI 3.14159265358979323846

typedef struct caso {
    const char *trazo;
    double tinta;  /* px² de negro de la página entera */
    double margen; /* parte de la tinta que puede diferir */
} caso;

/* La página mide 200 × 200 puntos a un píxel por punto. */
static const caso casos[] = {
    {"0 J 40 w [0.02 0.02] 0 d 50 100 m 150 100 l S", 0.5 * 40 * 100, 0.005},
    {"1 J 40 w [0.02 0.02] 0 d 50 100 m 150 100 l S", 40 * 100 + PI * 400, 0.005},
    {"2 J 40 w [0.02 0.02] 0 d 50 100 m 150 100 l S", 40 * 140, 0.005},
    {"2 J 40 w [0.02] 0 d 50 100 m 150 100 l S", 40 * 140, 0.005},
    {"2 J 40 w [0.01 0.03] 0 d 50 100 m 150 100 l S", 40 * 140, 0.005},
    {"1 J 40 w [0 0.05] 0 d 50 100 m 150 100 l S", 40 * 100 + PI * 400, 0.005},
    {"0 J 40 w [0 0.05] 0 d 50 100 m 150 100 l S", 0, 0},
    /* trazos más finos que el hueco: los remates no llegan a juntar los guiones */
    {"2 J 0.12 w [0 0.24] 0 d 20 100.5 m 180 100.5 l S", 0.06 * 160, 0.05},
    {"1 J 0.12 w [0 0.24] 0 d 20 100.5 m 180 100.5 l S", PI * 0.0036 / 0.24 * 160, 0.05},
    {"2 J 0.1 w [0.02 0.1 0 0.12] 0 d 20 100.5 m 180 100.5 l S", 0.1 * 0.22 / 0.24 * 160, 0.05},
    /* periodo visible */
    {"1 J 12 w [0 30] 0 d 25 100 m 175 100 l S", 6 * PI * 36, 0.01},
    {"2 J 12 w [0 30] 0 d 25 100 m 175 100 l S", 6 * 144, 0.01},
    {"0 J 12 w [0 30] 0 d 25 100 m 175 100 l S", 0, 0},
    {"1 J 12 w [0 30] 15 d 25 100 m 175 100 l S", 5 * PI * 36, 0.01},
    {"2 J 12 w [0 30] 0 d 40 40 m 130 160 l S", 6 * 144, 0.02},
    {"1 J 12 w [0 20 10 20] 20 d 20 100 m 119 100 l S", 2 * (PI * 36 + 120) + 2 * PI * 36, 0.01},
    {"1 J 12 w [0 40] 0 d 40 40 m 100 40 l 100 80 l S", 3 * PI * 36, 0.01},
    {"1 J 0.5 w [0 4] 0 d 20 100 m 180 100 l S", 41 * PI * 0.0625, 0.05}, /* 8 × 8 muestras por píxel */
};
enum { N_CASOS = sizeof(casos) / sizeof(casos[0]) };
_Static_assert(N_CASOS <= MAX_CASOS, "caben en el PDF de prueba");

static size_t pdf_de_prueba(char *b, size_t cap) {
    size_t off[2 + 2 * MAX_CASOS], n = (size_t)snprintf(b, cap, "%%PDF-1.4\n");
    int k = 0;
    off[k++] = n;
    n += (size_t)snprintf(b + n, cap - n, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    off[k++] = n;
    n += (size_t)snprintf(b + n, cap - n, "2 0 obj\n<< /Type /Pages /Count %d /Kids [", (int)N_CASOS);
    for (int i = 0; i < N_CASOS; i++) n += (size_t)snprintf(b + n, cap - n, "%d 0 R ", 3 + 2 * i);
    n += (size_t)snprintf(b + n, cap - n, "] >>\nendobj\n");
    for (int i = 0; i < N_CASOS; i++) {
        off[k++] = n;
        n += (size_t)snprintf(b + n, cap - n, "%d 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d]"
                              " /Contents %d 0 R /Resources << >> >>\nendobj\n", 3 + 2 * i, LADO, LADO, 4 + 2 * i);
        off[k++] = n;
        n += (size_t)snprintf(b + n, cap - n, "%d 0 obj\n<< /Length %zu >>\nstream\n%s\nendstream\nendobj\n", 4 + 2 * i,
                              strlen(casos[i].trazo), casos[i].trazo);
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
    static char pdf[32768];
    char err[256] = "";
    size_t n = pdf_de_prueba(pdf, sizeof(pdf));
    bp_doc *d = bp_open_memory((const uint8_t *)pdf, n, err, sizeof(err));
    if (!d) {
        fprintf(stderr, "FALLO: bp_open_memory: %s\n", err);
        return 1;
    }
    static uint8_t px[LADO * LADO * 4], otra[LADO * LADO * 4];
    for (int i = 0; i < N_CASOS; i++) {
        dibujar(d, i, 1, px);
        dibujar(d, i, 8, otra);
        COMPROBAR(memcmp(px, otra, sizeof(px)) == 0, "distinta con 1 y con 8 hilos: %s", casos[i].trazo);
        double tinta = 0.0;
        for (size_t p = 0; p < (size_t)LADO * LADO; p++) tinta += (255 - px[p * 4]) / 255.0;
        COMPROBAR(fabs(tinta - casos[i].tinta) <= casos[i].margen * casos[i].tinta, "%.2f px² de tinta y no %.2f: %s",
                  tinta, casos[i].tinta, casos[i].trazo);
    }
    bp_close(d);
    if (fallos == 0) printf("guiones: %d casos bien\n", (int)N_CASOS);
    return fallos != 0;
}
