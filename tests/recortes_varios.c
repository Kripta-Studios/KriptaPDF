/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los recortes de varios tramos por horizontal (kripta_recortes_varios.inc, Kripta Studios). Cada caso son
 * PASOS recortes seguidos y anidados, con rellenos en medio, que se dibujan de dos maneras:
 *  - seguidos: se guardan todos y se ejecutan por franjas, fila a fila;
 *  - con BT ET detrás de cada relleno, que no pinta nada pero no se puede diferir: el lote se cierra ahí, así que cada
 *    recorte es el primero del suyo y va por el camino general, sobre la máscara de la página.
 * Tienen que dar lo mismo (a lo sumo un nivel, por el redondeo de los colores al mezclar) y, los seguidos, igual con 1 y
 * con 8 hilos. Los casos: estrellas con pocas y con muchas puntas, con W, con W* y alternando; con un agujero; polígonos que
 * se cruzan; lados paralelos a los ejes en mitades de píxel; recortes que se salen de la página; vértices al azar;
 * alternados con círculos y convexos; y rellenos con alfa, parciales o ninguno. Todos llevan un cuadrado aparte: con más de
 * un trayecto, un recorte nunca es de un solo tramo, que guarda la parte viva con fracciones y no como el camino general.
 * Por eso los alternados con círculos o convexos solo se comparan entre hilos. */
#include <math.h>

#include "prueba.h"

enum { LADO = 200, PASOS = 60 };

typedef enum { ESTRELLA, AGUJERO, CRUZADO, EJES, FUERA, AZAR, FORMAS } forma;

static uint32_t semilla;
static double azar(double a, double b) {
    semilla = semilla * 1664525u + 1013904223u;
    return a + (b - a) * (double)(semilla >> 8) / 16777216.0;
}

/* Estrella de k puntas (2 k lados) con los valles a r y las puntas a r * punta; con salto > 1, el polígono de k vértices que
 * los une de salto en salto. */
static void estrella(texto *t, double cx, double cy, double r, double punta, int k, int salto, double giro, int sentido) {
    const double pi = 3.14159265358979323846;
    const int n = salto > 1 ? k : 2 * k;
    for (int i = 0; i < n; i++) {
        double a = giro + sentido * (salto > 1 ? 2.0 * pi * i * salto / k : pi * i / k);
        double q = salto > 1 || i % 2 ? r : r * punta;
        poner(t, "%.3f %.3f %s ", cx + q * cos(a), cy + q * sin(a), i ? "l" : "m");
    }
    poner(t, "h ");
}

static void trayecto(texto *t, forma f, int puntas, int i) {
    double v = (double)i / PASOS, cx = 50.0 + 2.0 * cos(9.0 * v), cy = 50.0 + 2.0 * sin(9.0 * v), r = 44.0 - 25.0 * v;
    switch (f) {
    case ESTRELLA: estrella(t, cx, cy, r, 1.3, puntas, 1, 0.5 * v, 1); break;
    case AGUJERO:
        estrella(t, cx, cy, r, 1.2, puntas, 1, 0.5 * v, 1);
        estrella(t, 50.0, 50.0, 2.0 + 8.0 * v, 1.6, 5, 1, -v, -1);
        break;
    case CRUZADO: estrella(t, cx, cy, r + 5.0, 1.0, puntas, 3, 0.2 * v, 1); break;
    case EJES: {
        double d = 0.125 * i;
        poner(t, "%.3f 5 30 90 re %.3f %.3f 40.25 %.3f re ", 5.0 + d, 50.25 + d, 10.0 + d, 80.0 - d);
        break;
    }
    case FUERA: estrella(t, 5.0 + v, 96.0 - v, 120.0 - 50.0 * v, 1.5, puntas, 1, v, 1); break;
    default:
        for (int k = 0; k < puntas; k++) poner(t, "%.2f %.2f %s ", azar(-60.0, 160.0), azar(-60.0, 160.0), k ? "l" : "m");
        poner(t, "h ");
    }
}

typedef struct caso {
    const char *que;
    forma f;
    int puntas;
    const char *regla[2]; /* los pasos pares y los impares */
    int otros;            /* 1: los impares, un círculo; 2: un hexágono */
    int relleno;          /* 0: la página; 1: con alfa; 2: a veces un rectángulo; 3: casi nunca */
} caso;

static void contenido(texto *t, const caso *c, int partir) {
    semilla = 7u;
    for (int i = 0; i < PASOS; i++) {
        double r = 47.0 - 25.0 * i / PASOS, h = 0.5522847498 * r;
        if (c->f == AZAR && i % 3 == 0) poner(t, "%sq ", i ? "Q " : "");
        if (c->otros == 1 && i % 2) {
            poner(t, "%.3f 50 m %.3f %.3f %.3f %.3f 50 %.3f c %.3f %.3f %.3f %.3f %.3f 50 c ", 50 + r, 50 + r, 50 + h, 50 + h,
                  50 + r, 50 + r, 50 - h, 50 + r, 50 - r, 50 + h, 50 - r);
            poner(t, "%.3f %.3f %.3f %.3f 50 %.3f c %.3f %.3f %.3f %.3f %.3f 50 c W n ", 50 - r, 50 - h, 50 - h, 50 - r, 50 - r,
                  50 + h, 50 - r, 50 + r, 50 - h, 50 + r);
        } else if (c->otros == 2 && i % 2) {
            estrella(t, 50.0, 50.0, r, 1.0, 3, 1, 0.01 * i, 1);
            poner(t, "W n ");
        } else {
            trayecto(t, c->f, c->puntas, i);
            poner(t, "48 48 3.7 3.3 re %s n ", c->regla[i % 2]);
        }
        poner(t, "%.3f %.3f %.3f rg ", azar(0.0, 1.0), azar(0.0, 1.0), azar(0.0, 1.0));
        double x = azar(0.0, 80.0), y = azar(0.0, 80.0);
        if (c->relleno == 2 && i % 3) poner(t, "%.2f %.2f 37.3 21.7 re f\n", x, y);
        else if (c->relleno != 3 || i % 10 == 9) poner(t, "%s0 0 100 100 re f\n", c->relleno == 1 ? "/T gs " : "");
        if (partir) poner(t, "BT ET\n");
    }
    if (c->f == AZAR) poner(t, "Q");
}

static uint8_t px[3][LADO * LADO * 4];

static void probar(const caso *c) {
    for (int partir = 0; partir < 2; partir++) {
        texto t = {0};
        contenido(&t, c, partir);
        pdf p = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R "
                       "/Resources << /ExtGState << /T << /ca 0.4 >> >> >> >>");
        pdf_contenido(&p, t.b);
        pdf_acabar(&p);
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, LADO, LADO, 8, px[2 * partir]);
        if (!partir) dibujar(d, 0, LADO, LADO, 1, px[1]);
        bp_close(d);
        pdf_liberar(&p);
        free(t.b);
    }
    COMPROBAR(memcmp(px[0], px[1], sizeof px[0]) == 0, "%s: distinto con 1 y con 8 hilos", c->que);
    if (c->otros) return;
    int malos = 0;
    for (size_t i = 0; i < sizeof px[0]; i++) malos += abs((int)px[0][i] - (int)px[2][i]) > 1;
    COMPROBAR(malos == 0, "%s: %d canales distintos de los del camino general", c->que, malos);
}

/* Recortes de un contorno con varios tramos vivos por subfila (ISO 32000-1, 8.5.4). La respuesta se calcula aparte: en cada
 * subfila, la lista de tramos vivos se corta con los del recorte siguiente, y lo que muere se queda con el color del último
 * relleno. Con pagina, el primer recorte la contiene entera; sin ella es ya el de la figura, el que ve el blanco de fuera. */
typedef struct { double a, b; } tramo;
enum { SUBFILAS = 4, VERTICES = 80, TRAMOS = 400 };

/* Tramos del polígono p en la altura y, en orden y sin tocarse. */
static int tramos_de(const double (*p)[2], int n, int par, double y, tramo *t) {
    double x[VERTICES];
    int dir[VERTICES], nx = 0, nt = 0, vuelta = 0;
    for (int i = 0; i < n; i++) {
        const double *a = p[i], *b = p[(i + 1) % n];
        if ((a[1] <= y) == (b[1] <= y)) continue;
        double c = a[0] + (y - a[1]) / (b[1] - a[1]) * (b[0] - a[0]);
        int j = nx++;
        for (; j > 0 && x[j - 1] > c; j--) {
            x[j] = x[j - 1];
            dir[j] = dir[j - 1];
        }
        x[j] = c;
        dir[j] = a[1] <= y ? 1 : -1;
    }
    for (int i = 0; i < nx; i++) {
        int antes = par ? vuelta & 1 : vuelta != 0;
        vuelta += dir[i];
        int ahora = par ? vuelta & 1 : vuelta != 0;
        if (!antes && ahora) t[nt].a = x[i];
        if (antes && !ahora) t[nt++].b = x[i];
    }
    return nt;
}

static void sumar(double *fila, tramo t, const double *color) {
    for (int px = (int)floor(t.a); px < t.b; px++) {
        double w = (fmin(t.b, px + 1) - fmax(t.a, px)) / SUBFILAS;
        for (int c = 0; c < 3; c++) fila[3 * px + c] += w * color[c];
    }
}

/* figura: 0, estrella; 1, estrella y triángulo; 2, polígono que se cruza; 3, vértices al azar cerca del borde; 4, peine;
 * 5, estrella y círculo de ocho arcos (con cuatro, la curva se aparta de él 0,03 px y el motor la aplana a 0,06, que donde
 * el borde es casi horizontal mueven el corte de una subfila más de un píxel); 6, estrella y polígono convexo; 7, como 5, pero
 * con el círculo primero. */
static void probar_tramos(int figura, int puntas, int par, int pasos, int pagina) {
    static double p[64][VERTICES][2], color[64][3], suma[LADO][3 * LADO];
    static tramo v[2][TRAMOS];
    int n[64];
    texto t = {0};
    semilla = 11u + (uint32_t)figura;
    if (pagina) poner(&t, "-10 -10 120 120 re W n\n");
    for (int i = 0; i < pasos; i++) {
        double f = (double)i / pasos, r = 44.0 - 8.0 * f, giro = 0.4 * f, cx = 50.0 + 3.0 * cos(9.0 * f), cy = 50.0 + 3.0 * sin(9.0 * f);
        int circulo = figura >= 5 && i % 2 == (figura != 7), tri = figura == 1 && i % 4 == 3;
        n[i] = circulo ? 72 : tri ? 3 : figura == 2 || figura == 3 ? puntas : figura == 4 ? 4 * puntas : 2 * puntas;
        for (int k = 0; k < n[i]; k++) {
            double a = giro + 2.0 * M_PI * k * (figura == 2 ? 3 : 1) / n[i], q = r;
            if (circulo) q = 47.0 - 6.0 * f;
            else if (tri) q = 96.0 - 6.0 * f;
            else if (figura != 2 && k % 2 == 0) q = 1.25 * r;
            else if (figura == 3) q = azar(15.0, 44.0);
            double x = (circulo || tri ? 50.0 : cx) + q * cos(a), y = (circulo || tri ? 50.0 : cy) + q * sin(a);
            if (figura == 4) { /* dientes de arriba abajo, unidos por abajo; los huecos crecen por los dos lados */
                double paso = 90.0 / puntas, ancho = paso * (0.7 - 0.4 * f);
                x = 5.0 + paso * (k / 4) + (k % 4 == 1 || k % 4 == 2 ? ancho : 0.0) + 0.1 * paso * f;
                y = (k % 4 == 0 && k) || k % 4 == 3 ? 12.0 : 90.0;
                if (k == 0 || k == n[i] - 1) y = 5.0;
                if (k == n[i] - 1) x = 5.0 + paso * (puntas - 1) + ancho + 0.1 * paso * f;
                if (k % 4 == 0 && k) x = 5.0 + paso * (k / 4) + 0.1 * paso * f;
            }
            p[i][k][0] = round(1000.0 * x) / 1000.0;
            p[i][k][1] = round(1000.0 * y) / 1000.0;
        }
        if (circulo && figura != 6) {
            const double q = 47.0 - 6.0 * f, h = 4.0 / 3.0 * tan(M_PI / 16.0) * q;
            poner(&t, "%.9f 50 m ", 50.0 + q);
            for (int k = 0; k < 8; k++) {
                const double a = M_PI / 4.0 * k, b = a + M_PI / 4.0;
                poner(&t, "%.9f %.9f %.9f %.9f %.9f %.9f c ", 50.0 + q * cos(a) - h * sin(a), 50.0 + q * sin(a) + h * cos(a),
                      50.0 + q * cos(b) + h * sin(b), 50.0 + q * sin(b) - h * cos(b), 50.0 + q * cos(b), 50.0 + q * sin(b));
            }
            n[i] = -1;
        } else {
            for (int k = 0; k < n[i]; k++) poner(&t, "%.3f %.3f %s ", p[i][k][0], p[i][k][1], k ? "l" : "m");
            poner(&t, "h ");
        }
        for (int c = 0; c < 3; c++) color[i][c] = round(1000.0 * azar(0.0, 1.0)) / 1000.0;
        poner(&t, "%s n %.3f %.3f %.3f rg 0 0 100 100 re f\n", par ? "W*" : "W", color[i][0], color[i][1], color[i][2]);
    }
    const double e = LADO / 100.0, blanco[3] = {1.0, 1.0, 1.0};
    memset(suma, 0, sizeof suma);
    int varios = 0;
    for (int s = 0; s < SUBFILAS * LADO; s++) {
        double y = 100.0 - (s + 0.5) / SUBFILAS / e, *fila = suma[s / SUBFILAS];
        int nv = 1;
        v[0][0] = (tramo){0.0, LADO};
        for (int i = 0; i < pasos && nv; i++) {
            const double *antes = i ? color[i - 1] : blanco;
            tramo c[VERTICES];
            double q = 47.0 - 6.0 * i / pasos, h2 = q * q - (y - 50.0) * (y - 50.0);
            int nc = n[i] >= 0 ? tramos_de((const double (*)[2])p[i], n[i], par, y, c) : h2 > 0.0;
            if (n[i] < 0 && nc) c[0] = (tramo){50.0 - sqrt(h2), 50.0 + sqrt(h2)};
            int nn = 0;
            for (int j = 0; j < nv; j++) {
                double hasta = v[0][j].a;
                for (int k = 0; k < nc; k++) {
                    tramo x = {fmax(e * c[k].a, v[0][j].a), fmin(e * c[k].b, v[0][j].b)};
                    if (x.a >= x.b) continue;
                    if (x.a > hasta) sumar(fila, (tramo){hasta, x.a}, antes);
                    v[1][nn++] = x;
                    hasta = x.b;
                }
                if (hasta < v[0][j].b) sumar(fila, (tramo){hasta, v[0][j].b}, antes);
            }
            memcpy(v[0], v[1], (size_t)nn * sizeof(tramo));
            nv = nn;
            varios += nv > 1;
        }
        for (int j = 0; j < nv; j++) sumar(fila, v[0][j], color[pasos - 1]);
    }
    pdf d = {0};
    pdf_arbol(&d, 1, 3, 1);
    pdf_objeto(&d, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R >>");
    pdf_contenido(&d, t.b);
    pdf_acabar(&d);
    bp_doc *doc = pdf_abrir(&d);
    dibujar(doc, 0, LADO, LADO, 8, px[0]);
    dibujar(doc, 0, LADO, LADO, 1, px[1]);
    bp_close(doc);
    pdf_liberar(&d);
    free(t.b);
    int malos = 0, peor = 0;
    for (int i = 0; i < LADO * LADO; i++) {
        for (int c = 0; c < 3; c++) {
            int dif = abs((int)px[0][4 * i + c] - (int)floor(255.0 * suma[i / LADO][3 * (i % LADO) + c] + 0.5));
            if (dif > peor) peor = dif;
            malos += dif > 1;
        }
    }
    COMPROBAR(memcmp(px[0], px[1], sizeof px[0]) == 0, "tramos %d, %d puntas: distinto con 1 y con 8 hilos", figura, puntas);
    COMPROBAR(varios > 0, "tramos %d, %d puntas: no hay subfilas con varios tramos", figura, puntas);
    COMPROBAR(malos == 0, "tramos %d, %d puntas, %s%s: %d canales fuera de su cobertura (hasta %d niveles)", figura, puntas,
              par ? "W*" : "W", pagina ? "" : ", sin recorte de la página", malos, peor);
}

static void dibujar_64(const char *contenido, uint8_t *a) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 64 64] /Contents 4 0 R >>");
    pdf_contenido(&p, contenido);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar_igual(d, 0, 64, a);
    bp_close(d);
    pdf_liberar(&p);
}

/* Dos contornos recortan una zona ya limitada. El lado izquierdo del primero queda a la izquierda de toda la zona
 * viva y cruza cada franja entera. El del segundo solo cruza parte de algunas franjas. Con W se suman sus vueltas,
 * con W* se mira la paridad. Se prueba también con el primero fuera de página, donde su vuelta ya se ha contado al preparar las aristas. */
static void probar_vueltas(void) {
    enum { N = 64 };
    uint8_t a[N * N * 4];
    for (int caso = 0; caso < 6; caso++) {
        const int origen = caso < 3 ? 2 : -2, regla = caso % 3;
        texto t = {0};
        poner(&t, "16 0 32 64 re W n 1 0 0 rg 0 0 64 64 re f\n");
        for (int j = 0; j < 20; j++) {
            poner(&t, "%d 0 %d 64 re %d 21 %d 22 re %s n 0 1 0 rg 0 0 64 64 re f\n",
                  origen, 62 - origen, regla == 2 ? 32 : 8, regla == 2 ? -24 : 24, regla == 1 ? "W*" : "W");
        }
        dibujar_64(t.b, a);
        int malos = 0;
        for (int y = 0; y < N; y++) {
            for (int x = 0; x < N; x++) {
                const uint8_t *c = &a[4 * (y * N + x)];
                bool fuera = x < 16 || x >= 48;
                bool hueco = regla != 0 && x < 32 && y >= 21 && y < 43;
                malos += c[0] != (fuera || hueco ? 255 : 0) || c[1] != (fuera || !hueco ? 255 : 0) ||
                         c[2] != (fuera ? 255 : 0);
            }
        }
        COMPROBAR(!malos, "vueltas %d: %d píxeles incorrectos", caso, malos);
        free(t.b);
    }
}

/* El entrante del contorno está en otras filas, fuera de la zona viva o dentro de un hueco ya recortado.
 * Las dos capas tienen exactamente la misma cobertura que con los rectángulos completos. El borde izquierdo avanza
 * del cuarto a los tres cuartos de un píxel. Queda 1/4 blanco, 1/2 rojo y 1/4 verde. */
static void probar_entrante(void) {
    enum { N = 64 };
    uint8_t a[2][N * N * 4];
    for (int caso = 0; caso < 6; caso++) {
        const int tope = caso == 2 || caso == 3 ? 24 : 64;
        for (int entra = 0; entra <= 1; entra++) {
            texto t = {0};
            if (caso >= 4) poner(&t, "0 0 24 64 re 40 0 24 64 re W n\n");
            else poner(&t, "0 0 %d 64 re W n\n", tope);
            for (int i = 0; i < 2; i++) {
                const char *x = i ? "8.75" : "8.25";
                poner(&t, "%s 4 m 56 4 l 56 60 l %s %s 60 l h %s n %d %d 0 rg 0 0 64 64 re f\n", x,
                      entra ? "40 60 l 40 36.5 l 24 36.5 l 24 60 l" : "", x,
                      caso % 2 ? "W*" : "W", 1 - i, i);
            }
            dibujar_64(t.b, a[entra]);
            free(t.b);
        }
        int inicio = caso < 2 ? 28 * N * 4 : 0;
        COMPROBAR(memcmp(a[0] + inicio, a[1] + inicio, sizeof a[0] - inicio) == 0,
                  "entrante %d: el contorno ajeno a la parte viva cambia su cobertura", caso);
        comprobar_punto(a[1], N, caso, 8, 24, (const uint8_t[3]){191, 128, 64}, 1);
        comprobar_punto(a[1], N, caso, 16, 50, (const uint8_t[3]){0, 255, 0}, 0);
        comprobar_punto(a[1], N, caso, 32, 50, (const uint8_t[3]){255, 255, 255}, 0);
        if (tope == 64) comprobar_punto(a[1], N, caso, 48, 50, (const uint8_t[3]){0, 255, 0}, 0);
    }
}

/* El recorte deja dos ventanas y el ramal [25,31) cae entre ellas. El hueco [12,25) sí toca la primera.
 * El borde de la única rama visible se debe conservar a ambos lados de la página. */
static void probar_ramal(void) {
    enum { N = 64 };
    uint8_t a[N * N * 4];
    for (int i = 0; i < 4; i++) {
        const int espejo = i >= 2;
        texto t = {0};
        if (espejo) poner(&t, "-1 0 0 1 64 0 cm\n");
        poner(&t, "0 40 16 24 re 48 40 16 24 re W n\n");
        for (int k = 0; k < 2; k++) {
            const char *x = k ? "8.75" : "8.25";
            poner(&t, "%s 4 m 31 4 l 31 60 l 25 60 l 25 36 l 12 36 l 12 60 l %s 60 l h %s n "
                      "%d %d 0 rg 0 0 64 64 re f\n", x, x, i % 2 ? "W*" : "W", 1 - k, k);
        }
        dibujar_64(t.b, a);
        free(t.b);
        comprobar_punto(a, N, i, espejo ? 55 : 8, 50, (const uint8_t[3]){191, 128, 64}, 1);
        comprobar_punto(a, N, i, espejo ? 53 : 10, 50, (const uint8_t[3]){0, 255, 0}, 0);
        comprobar_punto(a, N, i, espejo ? 49 : 14, 50, (const uint8_t[3]){255, 255, 255}, 0);
        comprobar_punto(a, N, i, espejo ? 35 : 28, 50, (const uint8_t[3]){255, 255, 255}, 0);
    }
}

/* En la columna 8 quedan 0,27 de blanco, 0,44 de rojo y 0,29 de verde. Las cajas de un recorte fraccionario
 * no deben perder precisión al pasar por el lote de rectángulos. Se usan ambas orientaciones de re y de m l l l h. */
static void probar_cajas(void) {
    enum { N = 64 };
    uint8_t a[N * N * 4];
    for (int i = 0; i < 8; i++) {
        texto t = {0};
        poner(&t, "2 2 60 60 re W n\n");
        for (int k = 0; k < 2; k++) {
            const char *x = k ? "8.71" : "8.27", *w = k ? "47.29" : "47.73";
            switch (i / 2) {
            case 0: poner(&t, "%s 4 %s 56 re ", x, w); break;
            case 1: poner(&t, "56 4 -%s 56 re ", w); break;
            case 2: poner(&t, "%s 4 m 56 4 l 56 60 l %s 60 l h ", x, x); break;
            default: poner(&t, "%s 60 m 56 60 l 56 4 l %s 4 l h ", x, x); break;
            }
            poner(&t, "%s n %d %d 0 rg 0 0 64 64 re f\n", i % 2 ? "W*" : "W", 1 - k, k);
        }
        dibujar_64(t.b, a);
        free(t.b);
        comprobar_punto(a, N, i, 8, 24, (const uint8_t[3]){181, 143, 69}, 1);
        comprobar_punto(a, N, i, 9, 24, (const uint8_t[3]){0, 255, 0}, 0);
        comprobar_punto(a, N, i, 56, 24, (const uint8_t[3]){255, 255, 255}, 0);
    }
}

/* W y W* cambian el recorte después de pintar el trayecto. Una caja exterior que no toca el dibujo no debe
 * cambiar el relleno ni el trazo. Después se pinta de azul para comprobar el nuevo recorte y la regla de relleno. */
static void probar_momento(void) {
    enum { N = 64 };
    static const char *op[] = {"n", "F", "B", "s", "S"};
    static const char *otra[] = {"", "25 26 30 20 re ", "25 26 m 55 26 l 55 46 l 25 46 l "};
    static const uint8_t azul[3] = {0, 0, 255}, blanco[3] = {255, 255, 255}, rojo[3] = {255, 0, 0}, borde[3] = {23, 255, 23};
    uint8_t a[4][N * N * 4];
    for (int caso = 0; caso < 30; caso++) {
        const int k = caso / 6, extra = (caso / 2) % 3, par = caso % 2;
        for (int i = 0; i < 4; i++) {
            texto t = {0};
            if (i == 3) poner(&t, "8 18 42 23 re W n ");
            else if (i) poner(&t, "2 2 60 60 re W n ");
            poner(&t, "1 0 0 rg 0 1 0 RG 2.4 w 0 J 0 j [500 100] 0 d "
                      "11.0078125 13.2890625 34.13 36.21 re %s%s %s\n", otra[extra], par ? "W*" : "W", op[k]);
            if (i >= 2) poner(&t, "0 0 1 rg 0 0 64 64 re f\n");
            dibujar_64(t.b, a[i]);
            free(t.b);
        }
        COMPROBAR(memcmp(a[0], a[1], sizeof a[0]) == 0,
                  "momentos %d: el recorte exterior cambia la pintura de %s", caso, op[k]);
        const uint8_t *fondo = k == 1 || k == 2 ? rojo : blanco;
        comprobar_punto(a[2], N, caso, 17, 24, azul, 0);
        comprobar_punto(a[2], N, caso, 51, 33, extra ? azul : blanco, 0);
        comprobar_punto(a[2], N, caso, 34, 33, extra && par ? fondo : azul, 0);
        comprobar_punto(a[2], N, caso, 8, 52, blanco, 0);
        /* El borde de abajo del trazo, en 13,289 - 1,2 = 12,089: cubre 0,911 del píxel y queda 0,089 de blanco, 23 niveles. */
        comprobar_punto(a[2], N, caso, 16, 13, k >= 2 ? borde : blanco, k >= 2 ? 8 : 0);
        /* El primer recorte también limita la pintura del segundo trayecto y la del fondo azul. */
        comprobar_punto(a[3], N, caso, 17, 24, azul, 0);
        comprobar_punto(a[3], N, caso, 17, 45, blanco, 0);
        comprobar_punto(a[3], N, caso, 51, 33, blanco, 0);
        comprobar_punto(a[3], N, caso, 16, 13, blanco, 0);
    }
}

/* Más huecos por subfila de los que se guardan (32): dos peines de 40 dientes que quitan cada uno la mitad de los huecos,
 * y después otros con todos y los dientes cada vez más estrechos. Los bordes caen dentro de los píxeles. Cada hueco se
 * queda con el color que había al quitarlo, y los dientes, con el último. */
static void probar_agotar(void) {
    enum { N = 400, DIENTES = 40, PEINES = 6 };
    static uint8_t a[2][N * N * 4];
    for (int par = 0; par < 2; par++) {
        texto t = {0};
        poner(&t, ".25 0 0 .25 0 0 cm 0 0 400 400 re W n 1 1 0 rg 0 0 400 400 re f\n");
        for (int i = 0; i < PEINES; i++) {
            const double e = i > 2 ? 0.2 * (i - 2) : 0.0;
            poner(&t, "20.3 20 m ");
            for (int k = 0; k < DIENTES; k++) {
                const double x = 20.3 + 9.0 * k;
                const int abre = k > 0 && (i >= 2 || (k - 1) % 2 == i), cierra = k < DIENTES - 1 && (i >= 2 || k % 2 == i);
                if (abre) poner(&t, "%.1f 40 l %.1f 380 l ", x, x);
                if (k == 0) poner(&t, "20.3 380 l ");
                if (cierra) poner(&t, "%.1f 380 l %.1f 40 l ", x + 5.0 - e, x + 5.0 - e);
            }
            poner(&t, "%.1f 380 l %.1f 20 l h %s n %d %d %d rg 0 0 400 400 re f\n", 20.3 + 9.0 * (DIENTES - 1) + 5.0,
                  20.3 + 9.0 * (DIENTES - 1) + 5.0, par ? "W*" : "W", i == 0, i == 1, i > 1);
        }
        pdf p = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R >>");
        pdf_contenido(&p, t.b);
        pdf_acabar(&p);
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, N, N, 8, a[0]);
        dibujar(d, 0, N, N, 1, a[1]);
        bp_close(d);
        pdf_liberar(&p);
        free(t.b);
        COMPROBAR(memcmp(a[0], a[1], sizeof a[0]) == 0, "agotar %d: distinto con 1 y con 8 hilos", par);
        for (int y = 50; y < 375; y += 40) {
            for (int k = 0; k < DIENTES; k++) {
                comprobar_punto(a[0], N, par, 22 + 9 * k, y, (const uint8_t[3]){0, 0, 255}, 0);
                if (k == DIENTES - 1) continue;
                comprobar_punto(a[0], N, par, 27 + 9 * k, y, k % 2 ? (const uint8_t[3]){255, 0, 0} : (const uint8_t[3]){255, 255, 0}, 0);
            }
        }
    }
}

/* Un dibujo negro partido en dos piezas por una línea en zigzag, cada una con su recorte y su relleno de la página. Cada
 * pieza se pinta con la parte s del píxel que cubre (ISO 32000-1, 8.5.4). De la primera queda 1 - s de blanco y la segunda,
 * que cubre 1 - s, deja s de eso: en la junta se ven 255 s (1 - s) niveles de fondo, 64 como mucho, y fuera de ella, ninguno.
 * Cada pieza puede llevar además otros recortes con su relleno, que no son una serie porque no repiten su figura en otro
 * sitio, y que no dejan ver más. */
enum { SOLA, UN_RECORTE, FRANJAS, CIRCULOS, LA_MISMA, DENTROS };
#define JUNTA_TOL 2.0
static void zigzag(texto *t, int pieza) {
    poner(t, "-10 %d m ", pieza ? 110 : -10);
    for (int k = 0; k <= 12; k++) poner(t, "%d %.3f l ", -10 + 10 * k, k % 2 ? 41.37 : 20.21);
    poner(t, "110 %d l h W n 0 0 100 100 re f\n", pieza ? 110 : -10);
}
/* La parte del píxel (x, y), con la y hacia arriba, que queda debajo de la línea. */
static double bajo_zigzag(int x, int y) {
    enum { COLUMNAS = 256 };
    double suma = 0.0;
    for (int i = 0; i < COLUMNAS; i++) {
        const double u = (x + (i + 0.5) / COLUMNAS + 10.0) / 10.0, de = u - floor(u);
        const double a = (int)u % 2 ? 41.37 : 20.21, b = (int)u % 2 ? 20.21 : 41.37;
        suma += fmin(fmax(a + (b - a) * de - y, 0.0), 1.0);
    }
    return suma / COLUMNAS;
}
static void probar_piezas(int dentro) {
    texto t = {0};
    poner(&t, "0 g\n");
    for (int pieza = 0; pieza < 2; pieza++) {
        poner(&t, "q ");
        zigzag(&t, pieza);
        if (dentro == UN_RECORTE) poner(&t, "20 %d 8 8 re W n 0 0 100 100 re f\n", pieza ? 50 : 5);
        for (int i = 1; i <= 12; i++) {
            if (dentro == FRANJAS) poner(&t, "%d -10 200 200 re W n 0 0 100 100 re f\n", 7 * i);
            if (dentro == LA_MISMA) zigzag(&t, pieza);
            if (dentro != CIRCULOS) continue;
            const double q = 90.0 - 6.0 * i, h = 4.0 / 3.0 * tan(M_PI / 8.0) * q;
            poner(&t, "%.3f 30 m %.3f %.3f %.3f %.3f 50 %.3f c ", 50.0 + q, 50.0 + q, 30.0 + h, 50.0 + h, 30.0 + q, 30.0 + q);
            poner(&t, "%.3f %.3f %.3f %.3f %.3f 30 c ", 50.0 - h, 30.0 + q, 50.0 - q, 30.0 + h, 50.0 - q);
            poner(&t, "%.3f %.3f %.3f %.3f 50 %.3f c ", 50.0 - q, 30.0 - h, 50.0 - h, 30.0 - q, 30.0 - q);
            poner(&t, "%.3f %.3f %.3f %.3f %.3f 30 c h W n 0 0 100 100 re f\n", 50.0 + h, 30.0 - q, 50.0 + q, 30.0 - h, 50.0 + q);
        }
        poner(&t, "Q\n");
    }
    dibujar_64(t.b, px[0]);
    free(t.b);
    int malos = 0, peor = 0;
    for (int i = 0; i < 64 * 64; i++) {
        const double s = bajo_zigzag(i % 64, 63 - i / 64);
        const double sobra = px[0][4 * i] - 255.0 * s * (1.0 - s);
        if (s <= 0.0 || s >= 1.0 ? px[0][4 * i] != 0 : sobra > JUNTA_TOL) malos++;
        if (px[0][4 * i] > peor) peor = px[0][4 * i];
    }
    COMPROBAR(malos == 0 && peor <= 64, "piezas contiguas, dentro %d: %d píxeles dejan ver más fondo que el de la junta (hasta %d niveles)",
              dentro, malos, peor);
}

/* Página cuadrada de lado ancho con una serie de 12 recortes. El relleno que sigue al primero es la página, o sus dos
 * mitades, que por separado no lo son aunque cada una cubra teselas enteras. */
static bp_doc *abrir_serie(pdf *p, int circulo, int mitades, double ancho) {
    texto t = {0};
    for (int i = 0; i < 12; i++) {
        const double q = 46.0 - i, h = 4.0 / 3.0 * tan(M_PI / 16.0) * q;
        if (circulo && i == 0) {
            poner(&t, "%.6f 50 m ", 50.0 + q);
            for (int k = 0; k < 8; k++) {
                const double a = M_PI / 4.0 * k, b = a + M_PI / 4.0;
                poner(&t, "%.6f %.6f %.6f %.6f %.6f %.6f c ", 50.0 + q * cos(a) - h * sin(a), 50.0 + q * sin(a) + h * cos(a),
                      50.0 + q * cos(b) + h * sin(b), 50.0 + q * sin(b) - h * cos(b), 50.0 + q * cos(b), 50.0 + q * sin(b));
            }
        } else {
            estrella(&t, 50.0, 50.0, 36.0 - i, 1.25, 8, 1, 0.1 + 0.02 * i, 1);
        }
        poner(&t, "W n 0.%d 0.2 0.9 rg ", i % 10);
        if (i == 0 && mitades) poner(&t, "0 0 %.3f %.3f re f 0.9 0.1 0.3 rg 0 %.3f %.3f 50 re f\n", ancho, ancho - 50.0, ancho - 50.0, ancho);
        else poner(&t, "0 0 %.3f %.3f re f\n", ancho, ancho);
    }
    pdf_arbol(p, 1, 3, 1);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %.3f %.3f] /Contents 4 0 R >>", ancho, ancho);
    pdf_contenido(p, t.b);
    pdf_acabar(p);
    free(t.b);
    return pdf_abrir(p);
}

/* La zona de lado x lado píxeles que empieza en (x0, y0), a dos píxeles por unidad. */
static void ventana(bp_doc *d, double ancho, int x0, int y0, int lado, uint8_t *a) {
    bp_render_opts o;
    memset(&o, 0, sizeof o);
    o.num_threads = 2;
    o.use_viewport = 1;
    o.vx0 = x0 / (2.0 * ancho);
    o.vx1 = (x0 + lado) / (2.0 * ancho);
    o.vy0 = y0 / (2.0 * ancho);
    o.vy1 = (y0 + lado) / (2.0 * ancho);
    COMPROBAR(bp_render_page(d, 0, lado, lado, &o, a) == 0, "teselas: no dibuja la de (%d, %d)", x0, y0);
}

/* La serie por teselas da lo mismo que en una pieza, también si la página no mide un número entero de píxeles: el relleno
 * llega entonces redondeado a 1/16 px en unas teselas y sin redondear en otras. */
static void probar_teselas(int circulo, int mitades, double ancho) {
    enum { TESELA = LADO / 4 };
    pdf p = {0};
    bp_doc *d = abrir_serie(&p, circulo, mitades, ancho);
    if (ancho == 100.0) dibujar(d, 0, LADO, LADO, 2, px[0]);
    else ventana(d, ancho, 0, 0, LADO, px[0]);
    int malos = 0;
    static uint8_t tes[TESELA * TESELA * 4];
    for (int v = 0; v < 16; v++) {
        const int x0 = v % 4 * TESELA, y0 = v / 4 * TESELA;
        ventana(d, ancho, x0, y0, TESELA, tes);
        for (int i = 0; i < TESELA * TESELA * 4; i++) {
            const int x = x0 + i / 4 % TESELA, y = y0 + i / 4 / TESELA;
            malos += abs((int)tes[i] - (int)px[0][4 * (y * LADO + x) + i % 4]) > 1;
        }
    }
    bp_close(d);
    pdf_liberar(&p);
    COMPROBAR(malos == 0, "teselas de %.3f, %s primero%s: %d canales distintos de los de una pieza", ancho,
              circulo ? "círculo" : "estrella", mitades ? " y dos mitades" : "", malos);
}

/* Con poca memoria la página se pinta por bandas, cada una con su origen, y sale igual. La última, que deja puesto el límite. */
static void probar_bandas(void) {
    enum { N = 512 };
    static uint8_t a[2][2][N * N * 4];
    static const char *const mib[] = {"", "32", "56", "80"};
    for (int k = 0; k < 4; k++) {
#ifdef _WIN32
        if (k) _putenv_s("KRET_PDF_MEM_MB", mib[k]);
#else
        if (k) setenv("KRET_PDF_MEM_MB", mib[k], 1);
#endif
        for (int circulo = 0; circulo < 2; circulo++) {
            pdf p = {0};
            bp_doc *d = abrir_serie(&p, circulo, 0, 100.0);
            dibujar(d, 0, N, N, 2, a[circulo][k > 0]);
            bp_close(d);
            pdf_liberar(&p);
            int malos = 0;
            for (size_t i = 0; k && i < sizeof a[0][0]; i++) malos += abs((int)a[circulo][0][i] - (int)a[circulo][1][i]) > 1;
            COMPROBAR(malos == 0, "bandas con %s MiB, %s primero: %d canales distintos", mib[k], circulo ? "círculo" : "estrella", malos);
        }
    }
}

int main(void) {
    for (int dentro = 0; dentro < DENTROS; dentro++) probar_piezas(dentro);
    static const double anchos[] = {100.0, 100.015, 100.22, 100.36};
    for (int v = 0; v < 16; v++) probar_teselas(v & 1, v >> 1 & 1, anchos[v >> 2]);
    probar_agotar();
    probar_momento();
    probar_cajas();
    probar_ramal();
    probar_entrante();
    probar_vueltas();
    for (int v = 0; v < 4; v++) {
        const int par = v & 1, pagina = v < 2;
        probar_tramos(0, 8, par, 60, pagina);
        probar_tramos(0, 5, par, 40, pagina);
        probar_tramos(0, 30, par, 50, pagina);
        probar_tramos(1, 8, par, 60, pagina);
        probar_tramos(2, 7, par, 40, pagina);
        probar_tramos(3, 24, par, 12, pagina);
        probar_tramos(4, 5, par, 30, pagina);
        probar_tramos(4, 19, par, 30, pagina);
        probar_tramos(5, 8, par, 60, pagina);
        probar_tramos(6, 8, par, 60, pagina);
        probar_tramos(7, 8, par, 60, pagina);
    }
    static const caso casos[] = {
        {"estrella de 8 puntas, W", ESTRELLA, 8, {"W", "W"}, 0, 0},
        {"estrella de 3 puntas, W*", ESTRELLA, 3, {"W*", "W*"}, 0, 0},
        {"estrella de 70 puntas", ESTRELLA, 70, {"W", "W*"}, 0, 0},
        {"estrella con agujero, W", AGUJERO, 8, {"W", "W"}, 0, 0},
        {"estrella con agujero, W*", AGUJERO, 7, {"W*", "W*"}, 0, 0},
        {"polígono que se cruza, W", CRUZADO, 7, {"W", "W"}, 0, 0},
        {"polígono que se cruza, W*", CRUZADO, 7, {"W*", "W*"}, 0, 0},
        {"polígono que se cruza, las dos", CRUZADO, 8, {"W", "W*"}, 0, 0},
        {"dos rectángulos", EJES, 0, {"W", "W*"}, 0, 0},
        {"estrella que se sale de la página", FUERA, 7, {"W", "W*"}, 0, 0},
        {"vértices al azar", AZAR, 9, {"W", "W*"}, 0, 0},
        {"muchos vértices al azar", AZAR, 40, {"W*", "W"}, 0, 0},
        {"alternada con círculos", ESTRELLA, 8, {"W", "W"}, 1, 0},
        {"alternada con hexágonos", ESTRELLA, 8, {"W", "W"}, 2, 0},
        {"alternada con círculos, rellenos parciales", ESTRELLA, 8, {"W", "W"}, 1, 2},
        {"alternada con hexágonos, casi sin rellenos", ESTRELLA, 8, {"W", "W"}, 2, 3},
        {"rellenos con alfa", ESTRELLA, 8, {"W", "W*"}, 0, 1},
        {"rellenos parciales", AGUJERO, 6, {"W", "W*"}, 0, 2},
        {"casi sin rellenos", ESTRELLA, 8, {"W", "W"}, 0, 3},
    };
    for (size_t i = 0; i < sizeof casos / sizeof casos[0]; i++) probar(&casos[i]);
    probar_bandas();
    return resultado("recortes_varios");
}
