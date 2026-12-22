/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los guiones con remate (Kripta Studios): la tinta de cada línea discontinua frente a la que tiene su dibujo
 * exacto (la unión de los guiones, cada uno alargado por sus remates). Con periodo menor que un cuarto de píxel, donde
 * el trazo se pinta como un tono, y con guiones de longitud 0, que son puntos o cuadrados según el remate y nada sin
 * él. Cada línea va en su página, que sale idéntica byte a byte con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include <math.h>

#include "prueba.h"

enum { LADO = 200 };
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

static pdf pdf_de_prueba(void) {
    pdf p = {0};
    pdf_arbol(&p, N_CASOS, 3, 2);
    for (int i = 0; i < N_CASOS; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << >> >>", LADO, LADO,
                   4 + 2 * i);
        pdf_contenido(&p, casos[i].trazo);
    }
    pdf_acabar(&p);
    return p;
}

int main(void) {
    pdf doc = pdf_de_prueba();
    bp_doc *d = pdf_abrir(&doc);
    static uint8_t px[LADO * LADO * 4];
    for (int i = 0; i < N_CASOS; i++) {
        dibujar_igual(d, i, LADO, px);
        double tinta = 0.0;
        for (size_t p = 0; p < (size_t)LADO * LADO; p++) tinta += (255 - px[p * 4]) / 255.0;
        COMPROBAR(fabs(tinta - casos[i].tinta) <= casos[i].margen * casos[i].tinta, "%.2f px² de tinta y no %.2f: %s",
                  tinta, casos[i].tinta, casos[i].trazo);
    }
    bp_close(d);
    pdf_liberar(&doc);
    return resultado("guiones");
}
