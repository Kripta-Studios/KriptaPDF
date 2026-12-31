/* SPDX-License-Identifier: AGPL-3.0-only */
/* Parches vecinos que comparten un borde curvo (Kripta Studios; ISO 32000-1, 8.7.4.5.7 y 8.7.4.5.8): entre ellos no asoma el fondo, aunque
 * uno sea mucho mayor que el otro y se parta en más trozos. Una malla que tapa la página, de columnas y filas de 2 a 150 píxeles, con cada
 * parche entero en el flujo y empezando por cualquier esquina y sentido. El fondo es verde y los parches no llevan verde: todo píxel con
 * verde es un hueco. Coons y tensor, opaca y translúcida, a cuatro tamaños, con 1, 2, 4 y 8 hilos y por ventanas. La última página lleva
 * tantos parches pequeños muy ondulados que no caben todos los triángulos que piden sus bordes: se pinta entera igual. Y otra, casi todo ese cupo
 * fuera de ella y luego cientos de parches uno sobre otro en una franja: tampoco falta ninguno con varios hilos. Sale con 0 si todo va bien. */
#include <math.h>

#include "prueba.h"

enum { LADO = 300, PAGINAS = 24, MAX = 40, GRANDE = 611, ENORME = 1500 };

static uint32_t semilla = 30122026u;

static double azar(double a, double b) {
    semilla ^= semilla << 13;
    semilla ^= semilla >> 17;
    semilla ^= semilla << 5;
    return a + (b - a) * (double)(semilla >> 8) / 16777216.0;
}

static uint8_t *dos_bytes(uint8_t *p, double v) { /* /Decode de -100 a 412 */
    const unsigned n = (unsigned)((fmin(fmax(v, -100.0), 412.0) + 100.0) * 65535.0 / 512.0 + 0.5);
    *p++ = (uint8_t)(n >> 8);
    *p++ = (uint8_t)n;
    return p;
}

/* Cortes de -10 a 310, a distancias muy distintas. */
static int cortes(double *c) {
    int n = 0;
    double x = -10.0;
    for (c[n++] = x; x < 310.0 && n < MAX; c[n++] = x) x += azar(0, 1) < 0.3 ? azar(60, 150) : azar(2, 30);
    if (c[n - 1] < 310.0) c[n - 1] = 310.0;
    return n - 1;
}

/* Los dos puntos de control de dentro de cada lado de la cuadrícula: [0] horizontales, [1] verticales. */
static double lados[2][MAX][MAX][2][2];

static void malla(texto *t, bool tensor) {
    /* el contorno, con el paso de una esquina a la siguiente: en el orden del flujo, (columna, fila) de las cuatro */
    static const int esquina[4][2] = {{0, 0}, {0, 1}, {1, 1}, {1, 0}};
    static const int pos[4][2] = {{1, 1}, {1, 2}, {2, 2}, {2, 1}}; /* los de dentro del tensor */
    double cx[MAX], cy[MAX];
    const int nx = cortes(cx), ny = cortes(cy);
    for (int j = 0; j <= ny; j++)
        for (int i = 0; i <= nx; i++)
            for (int k = 0; k < 2; k++)
                for (int o = 0; o < 2; o++) {
                    const double *a = o ? cy : cx, *b = o ? cx : cy; /* a, a lo largo del lado */
                    const int x = o ? j : i, y = o ? i : j, nl = o ? ny : nx, nt = o ? nx : ny;
                    if (x >= nl) continue;
                    double ancho = a[x + 1] - a[x];
                    if (y > 0) ancho = fmin(ancho, b[y] - b[y - 1]);
                    if (y < nt) ancho = fmin(ancho, b[y + 1] - b[y]);
                    const double m = y == 0 || y == nt ? 0.0 : 0.6 * ancho; /* el contorno, recto */
                    lados[o][j][i][k][o] = a[x] + (a[x + 1] - a[x]) * (k + 1) / 3.0 + azar(-0.2, 0.2) * ancho;
                    lados[o][j][i][k][1 - o] = b[y] + azar(-m, m);
                }
    for (int j = 0; j < ny; j++)
        for (int i = 0; i < nx; i++) {
            const int gira = (int)azar(0, 4), al_reves = (int)azar(0, 2);
            uint8_t b[1 + 16 * 4 + 4 * 3], *p = b;
            *p++ = 0;
            for (int l = 0; l < 4; l++) {
                const int e = al_reves ? (gira - l + 8) % 4 : (gira + l) % 4, s = al_reves ? (e + 3) % 4 : (e + 1) % 4;
                const int x0 = i + esquina[e][0], y0 = j + esquina[e][1], x1 = i + esquina[s][0], y1 = j + esquina[s][1];
                const int o = x0 == x1;
                const double(*q)[2] = (const double(*)[2])lados[o][y0 < y1 ? y0 : y1][x0 < x1 ? x0 : x1];
                const bool atras = o ? y0 > y1 : x0 > x1;
                p = dos_bytes(dos_bytes(p, cx[x0]), cy[y0]);
                for (int k = 0; k < 2; k++) p = dos_bytes(dos_bytes(p, q[atras ? 1 - k : k][0]), q[atras ? 1 - k : k][1]);
            }
            for (int k = 0; k < (tensor ? 4 : 0); k++) { /* (u, v) del tensor, a las esquinas de esta vuelta */
                const int e0 = gira % 4, e1 = al_reves ? (gira + 3) % 4 : (gira + 1) % 4, e3 = al_reves ? (gira + 1) % 4 : (gira + 3) % 4;
                const double u = pos[k][0] / 3.0, v = pos[k][1] / 3.0;
                double w[2];
                for (int c = 0; c < 2; c++) w[c] = esquina[e0][c] + v * (esquina[e1][c] - esquina[e0][c]) + u * (esquina[e3][c] - esquina[e0][c]);
                p = dos_bytes(dos_bytes(p, cx[i] + (cx[i + 1] - cx[i]) * w[0]), cy[j] + (cy[j + 1] - cy[j]) * w[1]);
            }
            for (int k = 0; k < 4; k++) {
                *p++ = (uint8_t)azar(0, 256);
                *p++ = 0;
                *p++ = (uint8_t)azar(0, 256);
            }
            anadir(t, b, (size_t)(p - b));
        }
}

/* De abajo arriba, 360 x 360 parches de 16 píxeles a LADO, casi uno por píxel, con los lados muy doblados: 162 triángulos cada uno en vez de 8. */
static void ondulada(texto *t) {
    static const double p[12][2] = {{0, 0}, {-8, 8}, {8, -8}, {0, 3}, {-8, -8}, {8, 8}, {3, 3}, {-8, 8}, {8, -8}, {3, 0}, {8, 8}, {-8, -8}};
    for (int k = 0; k < 360 * 360; k++) {
        uint8_t b[1 + 12 * 4 + 4 * 3], *q = b;
        *q++ = 0;
        for (int i = 0; i < 12; i++) q = dos_bytes(dos_bytes(q, k % 360 * 0.9 - 10 + p[i][0]), k / 360 * 0.9 - 10 + p[i][1]);
        for (int i = 0; i < 4; i++) {
            *q++ = (uint8_t)(k * 7 + i * 60);
            *q++ = 0;
            *q++ = (uint8_t)(k / 360 * 5 + i * 60);
        }
        anadir(t, b, (size_t)(q - b));
    }
}

/* El rectángulo de x0, y0 a x1, y1; o, si ondas, uno muy fino en diagonal cuyos lados largos van y vuelven. De un solo color. */
static void liso(texto *t, double x0, double y0, double x1, double y1, bool ondas, const uint8_t col[3]) {
    const double v[4][2] = {{x0, y0}, {x0, y1}, {x1, y1}, {x1, y0}}, d[4][2] = {{x0, y0}, {x1, y1}, {x1 + 0.2, y1 - 0.2}, {x0 + 0.2, y0 - 0.2}};
    uint8_t b[1 + 12 * 4 + 4 * 3], *p = b;
    *p++ = 0;
    for (int l = 0; l < 4; l++)
        for (int k = 0; k < 3; k++) {
            const double *a = ondas ? d[l] : v[l], *c = ondas ? d[(l + 1) % 4] : v[(l + 1) % 4];
            const double w = ondas && l % 2 == 0 ? k % 2 : k / 3.0;
            p = dos_bytes(dos_bytes(p, a[0] + (c[0] - a[0]) * w), a[1] + (c[1] - a[1]) * w);
        }
    for (int k = 0; k < 4; k++, p += 3) memcpy(p, col, 3);
    anadir(t, b, (size_t)(p - b));
}

/* A ENORME y con 2 hilos: 16.100 parches de 1.040 triángulos de más, que no se ven, hasta llenar dos lotes; y 400 que pintan 250 filas, las
 * de la última franja: 150 millones de píxeles, el último azul. */
static void amontonada(texto *t) {
    static const uint8_t rojo[3] = {255, 0, 0}, azul[3] = {0, 0, 255};
    for (int k = 0; k < 16384; k++) liso(t, -90, -90, k < 16100 ? -58 : -88, k < 16100 ? -58 : -88, k < 16100, rojo);
    liso(t, 0, 296, 4, 300, false, rojo);
    for (int k = 1; k <= 400; k++) liso(t, 0, 0, 300, 50, false, k < 400 ? rojo : azul);
}

int main(void) {
    pdf doc = {0};
    pdf_arbol(&doc, PAGINAS + 2, 3, 3);
    for (int p = 0; p < PAGINAS + 2; p++) {
        pdf_objeto(&doc, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 300] /Contents %d 0 R /Resources << /ExtGState << /E << /ca 0.5 >> >>"
                   " /Shading << /S %d 0 R >> >> >>", 4 + 3 * p, 5 + 3 * p);
        pdf_contenido(&doc, p % 4 < 2 ? "0 1 0 rg -5 -5 310 310 re f /S sh" : "0 1 0 rg -5 -5 310 310 re f /E gs /S sh");
        texto f = {0};
        if (p < PAGINAS) malla(&f, p % 2);
        else if (p == PAGINAS) ondulada(&f);
        else amontonada(&f);
        pdf_flujo(&doc, f.b, f.n, "/ShadingType %d /ColorSpace /DeviceRGB /BitsPerCoordinate 16 /BitsPerComponent 8 /BitsPerFlag 8"
                  " /Decode [-100 412 -100 412 0 1 0 1 0 1]", p < PAGINAS && p % 2 ? 7 : 6);
        free(f.b);
    }
    pdf_acabar(&doc);
    bp_doc *d = pdf_abrir(&doc);
    static uint8_t uno[GRANDE * GRANDE * 4], px[GRANDE * GRANDE * 4];
    static const int tam[4] = {97, LADO, 450, GRANDE};
    for (int p = 0; p < PAGINAS; p++) {
        const int tope = p % 4 < 2 ? 0 : 128;
        for (int s = 0; s < 4; s++) {
            const int n = tam[s];
            dibujar(d, p, n, n, 1, uno);
            int huecos = 0;
            for (int i = 0; i < n * n; i++) huecos += uno[4 * i + 1] > tope;
            COMPROBAR(huecos == 0, "página %d a %d píxeles: el fondo asoma en %d", p + 1, n, huecos);
            for (int h = 2; h <= 8; h *= 2) {
                dibujar(d, p, n, n, h, px);
                COMPROBAR(memcmp(uno, px, (size_t)n * (size_t)n * 4u) == 0, "página %d a %d píxeles: con %d hilos sale otra cosa que con uno", p + 1, n, h);
            }
        }
        comprobar_ventanas(d, p, LADO, 60);
    }
    int huecos = 0;
    dibujar(d, PAGINAS, LADO, LADO, 1, uno);
    for (int i = 0; i < LADO * LADO; i++) huecos += uno[4 * i + 1] > 0;
    COMPROBAR(huecos == 0, "parches ondulados: quedan %d píxeles sin pintar", huecos);
    dibujar(d, PAGINAS, LADO, LADO, 8, px);
    COMPROBAR(memcmp(uno, px, (size_t)LADO * LADO * 4u) == 0, "parches ondulados: con 8 hilos sale otra cosa que con uno");
    comprobar_ventanas(d, PAGINAS, LADO, 100);
    static uint8_t a[ENORME * ENORME * 4], b[ENORME * ENORME * 4];
    dibujar(d, PAGINAS + 1, ENORME, ENORME, 1, a);
    const uint8_t *abajo = a + 4 * ((size_t)(ENORME - 20) * ENORME + ENORME / 2);
    COMPROBAR(abajo[0] == 0 && abajo[1] == 0 && abajo[2] == 255, "parches amontonados: encima no queda el último");
    for (int h = 2; h <= 8; h *= 2) {
        dibujar(d, PAGINAS + 1, ENORME, ENORME, h, b);
        COMPROBAR(memcmp(a, b, sizeof(a)) == 0, "parches amontonados: con %d hilos sale otra cosa que con uno", h);
    }
    bp_close(d);
    pdf_liberar(&doc);
    return resultado("mallas_costuras");
}
