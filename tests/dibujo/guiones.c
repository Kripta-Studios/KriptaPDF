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

/* El dibujo por franjas sobre un fondo opaco tiene que coincidir con la composición ordinaria. Un
 * lienzo translúcido o transparente conserva su alfa real. Hay intersecciones, remates fuera de página,
 * intervalos cortos y largos por fila, distinta tinta de los guiones y un cambio de modo de fusión. */
static void guiones_por_franjas(void) {
    enum { W = 557, H = 523, BYTES = W * H * 4 };
    texto c = {0};
    for (int i = 0; i < 167; i++) {
        if (i == 131) poner(&c, "q /M gs ");
        if (i == 133) poner(&c, "Q ");
        poner(&c, "0.%03d 0.%03d 0.%03d RG %d w [0.%05d 0.%05d] 0 d %d %d m %d %d l S\n",
              137 * i % 997, 659 * i % 997, 823 * i % 997, 2 + i % 17, 1 + 29 * i % 1039, 1 + 233 * i % 1637,
              59 * i % 733 - 60, 83 * i % 739 - 80, 71 * i % 683 - 71, 229 * i % 707 - 93);
    }
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 2);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R"
                  " /Resources << /ExtGState << /M << /BM /Multiply >> >> >> >>", W, H);
    pdf_flujo(&p, c.b, c.n, "%s", "");
    free(c.b);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    uint8_t *a = (uint8_t *)malloc(BYTES), *b = (uint8_t *)malloc(BYTES);
    if (!a || !b) exit(2);
    static const uint32_t fondos[] = {0xC27432FFu, 0xC2743279u, 0xC2743200u};
    for (int j = 0; j < 3; j++) {
        bp_render_opts opts = {0};
        opts.bg_rgba = fondos[j];
        opts.num_threads = 1;
        COMPROBAR(bp_render_page(d, 0, W, H, &opts, a) == 0, "guiones, fondo %d en serie", j);
        opts.num_threads = 8;
        COMPROBAR(bp_render_page(d, 0, W, H, &opts, b) == 0, "guiones, fondo %d por franjas", j);
        int distintos = 0, pintados = 0;
        for (int i = 0; i < BYTES; i += 4) {
            distintos += memcmp(a + i, b + i, 4) != 0;
            pintados += a[i] != 0xC2;
        }
        COMPROBAR(pintados > 10000 && !distintos, "guiones, fondo %d: %d pintados, %d distintos", j, pintados, distintos);
    }
    free(a);
    free(b);
    bp_close(d);
    pdf_liberar(&p);
}

/* El período de los guiones es 0,04 px. Los remates son planos. La parte de una recta que
 * cabe en un píxel se puede calcular a mano en una junta horizontal y en la diagonal del píxel. */
static void guiones_area(void) {
    enum { W = 600 };
    static const char *const paginas[] = {
        /* Negro al 25 % de y = 0 a y = 100,25, al 75 % de ahí a y = 300. En [100,101)
         * cubre 1/4 por 1/4 más 3/4 por 3/4 = 5/8. Entre 180 y 230 hay otra pasada al 50 %. */
        "0 J 100.25 w [.01 .03] 0 d -50 50.125 m 650 50.125 l S "
        "199.75 w [.03 .01] .02 d 650 200.125 m -50 200.125 l S "
        "50 w [.02 .02] 0 d -50 205 m 650 205 l S",
        /* Los dos bordes se encuentran en y = x. En un píxel partido por esa diagonal
         * se ve el promedio de los dos grises. Se invierte el sentido de una de las líneas. */
        "0 J 28.284271247462 w [.01 .03] 0 d -700 -680 m 1200 1220 l S "
        "[.03 .01] 0 d 1200 1180 m -700 -720 l S",
        /* Vertical, por debajo del primer cuarto de píxel. */
        "0 J 100.25 w [.01 .03] 0 d 50.125 -50 m 50.125 650 l S "
        "199.75 w [.03 .01] 0 d 200.125 650 m 200.125 -50 l S",
        /* Remates que se tocan, pasadas de distinto color y cambios de opacidad del trazo. */
        "0 J 40 w [.01 .03] 0 d 10 100 m 300 100 l S [.03 .01] 0 d 300 100 m 590 100 l S "
        "[.02 .02] 0 d 1 0 0 RG -50 200 m 650 200 l S 0 0 1 RG -50 200 m 650 200 l S "
        "0 G -50 300 m 650 300 l S /A gs -50 300 m 650 300 l S",
    };
    enum { N = sizeof(paginas) / sizeof(paginas[0]) };
    pdf p = {0};
    pdf_arbol(&p, N, 3, 2);
    for (int i = 0; i < N; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R"
                       " /Resources << /ExtGState << /A << /CA .5 >> >> >> >>", W, W, 4 + 2 * i);
        pdf_contenido(&p, paginas[i]);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    uint8_t *px = (uint8_t *)malloc(W * W * 4);
    if (!px) exit(2);
    static const uint8_t claro[] = {191, 191, 191}, oscuro[] = {64, 64, 64}, junta[] = {96, 96, 96};
    dibujar_igual(d, 0, W, px);
    for (int x = 0; x < W; x++) {
        comprobar_punto(px, W, 0, x, 100, claro, 1);
        comprobar_punto(px, W, 0, x, 101, junta, 1);
        comprobar_punto(px, W, 0, x, 102, oscuro, 1);
        comprobar_punto(px, W, 0, x, 206, (const uint8_t[]){32, 32, 32}, 1);
    }
    dibujar_igual(d, 1, W, px);
    for (int x = 0; x < W; x++) comprobar_punto(px, W, 1, x, x + 1, (const uint8_t[]){128, 128, 128}, 1);
    dibujar_igual(d, 2, W, px);
    for (int y = 1; y <= W; y++) comprobar_punto(px, W, 2, 100, y, junta, 1);
    dibujar_igual(d, 3, W, px);
    comprobar_punto(px, W, 3, 299, 100, claro, 1);
    comprobar_punto(px, W, 3, 300, 100, oscuro, 1);
    comprobar_punto(px, W, 3, 5, 100, (const uint8_t[]){255, 255, 255}, 0);
    comprobar_punto(px, W, 3, 300, 200, (const uint8_t[]){128, 64, 191}, 1);
    comprobar_punto(px, W, 3, 300, 300, junta, 1);
    free(px);
    bp_close(d);
    pdf_liberar(&p);
}

/* Cajas giradas con lados de más de 2 px y sin remates: muchos centros de píxel caen justo en el borde de un guion o de un
 * lado. Todas en un trazo, que con varios hilos se reparte por franjas de filas, o cada una en el suyo: el dibujo es el
 * mismo con cualquier número de hilos. Entre las dos formas solo cambian las juntas: dos áreas a y b que se tocan en un
 * píxel dan a + b en un trazo y a + b - ab en dos, como mucho 1/4 menos. */
static void cajas_giradas(void) {
    enum { LADO_CAJAS = 600, BYTES = LADO_CAJAS * LADO_CAJAS * 4 };
    static const char *const giros[] = {"[4 3] 1 d 1.5 w .9 .3 -.3 .9 40 -10 cm", "[2 3] 0 d 1 w .8 .6 -.6 .8 90 -40 cm",
                                        "1 w 1 1 -1 1 100 0 cm .5 0 0 .5 0 0 cm"};
    enum { GIROS = sizeof(giros) / sizeof(giros[0]) };
    static const int hilos[] = {1, 2, 3, 5, 8, 13};
    pdf p = {0};
    pdf_arbol(&p, 2 * GIROS, 3, 2);
    for (int i = 0; i < 2 * GIROS; i++) {
        texto c = {0};
        poner(&c, "%s\n", giros[i / 2]);
        for (int k = 0; k < 24 * 24; k++) {
            const int x = 8 * (k / 24), y = 8 * (k % 24);
            poner(&c, "%d %d m %d %d l %d %d l %d %d l h%s\n", x, y + 7, x, y, x + 7, y, x + 7, y + 7, i & 1 ? " S" : "");
        }
        if (!(i & 1)) poner(&c, "S");
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents %d 0 R /Resources << >> >>", 4 + 2 * i);
        pdf_contenido(&p, c.b);
        free(c.b);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    uint8_t *a = (uint8_t *)malloc(BYTES), *b = (uint8_t *)malloc(BYTES);
    if (!a || !b) exit(2);
    for (int i = 0; i < 2 * GIROS; i++) {
        const char *modo = i & 1 ? "una a una" : "juntas";
        dibujar(d, i, LADO_CAJAS, LADO_CAJAS, 1, b);
        int mas = 0, pintados = 0;
        for (int j = 0; j < BYTES; j++) {
            if ((i & 1) && abs((int)a[j] - (int)b[j]) > mas) mas = abs((int)a[j] - (int)b[j]);
            pintados += b[j] == 0;
        }
        COMPROBAR(pintados > 30000 && mas <= 64, "cajas giradas, giro %d, %s: %d pintados, hasta %d niveles", i / 2, modo, pintados, mas);
        memcpy(a, b, BYTES);
        for (size_t k = 1; k < sizeof(hilos) / sizeof(hilos[0]); k++) {
            dibujar(d, i, LADO_CAJAS, LADO_CAJAS, hilos[k], b);
            COMPROBAR(memcmp(a, b, BYTES) == 0, "cajas giradas, giro %d, %s: %d hilos no dan lo mismo que 1", i / 2, modo, hilos[k]);
        }
    }
    free(a);
    free(b);
    bp_close(d);
    pdf_liberar(&p);
}

int main(void) {
    guiones_area();
    cajas_giradas();
    guiones_por_franjas();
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
